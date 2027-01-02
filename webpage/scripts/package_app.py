#!/usr/bin/env python3
"""Puts the frontend of the app into the dist directory of the webpage, where the "A session, step by step" section
loads it into an iframe. The bundle stays what the app ships, apart from where it finds its files.

Usage: package_app.py --bundle <module_nui-sftp/bin> --output <dist>/app [--wasm-opt <path>] [--languages en_US]

  --bundle     a release build of the app's frontend (index.html, index.js, index.wasm and the scripts of Monaco)
  --output     replaced, the webpage expects <dist>/app
  --wasm-opt   Binaryen's wasm-opt (emsdk/upstream/bin), shrinks the module. Without it the module is copied.
  --languages  language files of the interface to pack, comma separated

What changes:
  - nui://app.example/ becomes ./././././././././ in the HTML and in the module. It has the same length, so the strings
    of the module stay where they are, and it resolves next to index.html.
  - Source files named in the module lose the folders of the computer that built it.
  - Absolute script and style paths become relative, the page does not have to live at the root of a host.
  - Monaco languages that no file of the simulated server uses are left out. They are only loaded when such a file is
    opened.
Writes manifest.json with the files of the first load and their sizes, plain and compressed.
"""

import argparse
import gzip
import json
import pathlib
import re
import shutil
import subprocess
import sys

repository = pathlib.Path(__file__).resolve().parents[2]

APP_URL = "nui://app.example/"
RELATIVE_URL = "./" * 9
KEPT_LANGUAGES = {
    "css", "dockerfile", "html", "ini", "javascript", "markdown", "php", "python", "scss", "shell", "sql",
    "typescript", "xml", "yaml",
}
# Scripts of the bundle that are no language of the editor.
ALWAYS_KEPT = {"index", "jsonMode", "editorWebWorkerMain", "json", "htmlMode", "cssMode", "tsMode"}
WASM_FEATURES = [
    "nontrapping-float-to-int", "bulk-memory", "bulk-memory-opt", "sign-ext", "mutable-globals", "multivalue",
    "reference-types", "exception-handling", "call-indirect-overlong",
]


def fail(message):
    sys.exit(f"package_app: {message}")


def relocate(content):
    """Rewrites the address of the app's own scheme, the lengths are equal."""
    assert len(APP_URL) == len(RELATIVE_URL)
    return content.replace(APP_URL.encode(), RELATIVE_URL.encode())


def withoutBuildPaths(module):
    """Source files named in the module lose the folders of the computer that built it, at the same length."""
    return re.sub(
        rb"/[\w./-]+/(?=[\w-]+/source/[\w./-]+\.[ch]pp\0)",
        lambda folder: b"/source".ljust(len(folder[0]) - 1, b"_") + b"/",
        module,
    )


def relativePaths(html, files):
    """Turns "/name" of every file of the bundle into "./name"."""
    for name in files:
        html = re.sub(rf'(?<=[="\'(])/{re.escape(name)}(?=["\' >)])', f"./{name}", html)
    return html


def convertLanguages(names, target):
    try:
        import yaml
    except ImportError:
        fail("PyYAML is missing, it reads application/static/assets/languages")
    languages = {}
    for name in names:
        source = repository / "application" / "static" / "assets" / "languages" / f"{name}.yaml"
        # The app keeps every scalar as a string, so does the base loader.
        languages[name] = yaml.load(source.read_text(encoding="utf-8"), Loader=yaml.BaseLoader)
    target.write_text(json.dumps(languages, ensure_ascii=False, separators=(",", ":")), encoding="utf-8")


def brotliSize(path):
    if not shutil.which("brotli"):
        return None
    return len(subprocess.run(["brotli", "-q", "11", "-c", str(path)], capture_output=True, check=True).stdout)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--bundle", type=pathlib.Path, required=True)
    parser.add_argument("--output", type=pathlib.Path, required=True)
    parser.add_argument("--wasm-opt", type=pathlib.Path)
    parser.add_argument("--languages", default="en_US")
    options = parser.parse_args()

    bundle, output = options.bundle.resolve(), options.output.resolve()
    for name in ("index.html", "index.js", "index.wasm", "monaco/editor.worker.js"):
        if not (bundle / name).is_file():
            fail(f"{bundle} is no frontend bundle of the app, {name} is missing")
    if (bundle / "index.wasm").stat().st_size > 60_000_000:
        fail("the module is that of a debug build, a release build is needed")
    if output.exists():
        if not (output / "manifest.json").is_file() and any(output.iterdir()):
            fail(f"{output} exists and was not made by this script")
        shutil.rmtree(output)
    output.mkdir(parents=True)

    html = relocate((bundle / "index.html").read_bytes()).decode("utf-8")
    dropped = []
    for source in sorted(bundle.iterdir()):
        name = source.name
        if not source.is_file() or name.endswith(".map") or name in ("index.html", "index.wasm"):
            continue
        stem = name.split(".")[0]
        if source.suffix == ".js" and stem not in KEPT_LANGUAGES | ALWAYS_KEPT:
            dropped.append(stem)
            continue
        shutil.copyfile(source, output / name)
    shutil.copytree(bundle / "monaco", output / "monaco", ignore=shutil.ignore_patterns("*.map"))
    shutil.copytree(repository / "application" / "static" / "assets" / "icons", output / "icons")
    shutil.copytree(repository / "application" / "themes", output / "themes")

    html = relativePaths(html, [each.name for each in output.iterdir() if each.is_file()])
    (output / "index.html").write_text(html, encoding="utf-8")
    convertLanguages(options.languages.split(","), output / "languages.json")

    module = output / "index.wasm"
    module.write_bytes(withoutBuildPaths(relocate((bundle / "index.wasm").read_bytes())))
    if options.wasm_opt:
        subprocess.run(
            [str(options.wasm_opt), *(f"--enable-{feature}" for feature in WASM_FEATURES), "-Oz", "--strip-debug",
             "--strip-producers", str(module), "-o", str(module)],
            check=True,
        )

    eager = ["index.html", "index.js", "index.wasm", "languages.json"]
    loadedByTheHtml = set(re.findall(r'(?:\b(?:src|href)=|\bfrom|\bimport)["\']?\./([\w.-]+)', html))
    eager += sorted(name for name in loadedByTheHtml if name not in eager and (output / name).is_file())
    files = {}
    for name in eager:
        path = output / name
        files[name] = {
            "bytes": path.stat().st_size,
            "gzip": len(gzip.compress(path.read_bytes(), 9)),
            "brotli": brotliSize(path),
        }
    totals = {
        key: sum(each[key] for each in files.values()) if all(each[key] is not None for each in files.values()) else None
        for key in ("bytes", "gzip", "brotli")
    }
    (output / "manifest.json").write_text(
        json.dumps({"firstLoad": totals, "files": files}, indent=4) + "\n", encoding="utf-8"
    )
    print(f"package_app: {output}, first load {totals}, left out {len(dropped)} languages of the editor")


if __name__ == "__main__":
    main()
