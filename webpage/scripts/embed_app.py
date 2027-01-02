#!/usr/bin/env python3
"""Puts the packed app into a page that has to work from one file, without a server and without a network.

Usage: embed_app.py <dist>/app <page.html>

The page is a build of the webpage whose scripts are inlined already. It is changed in place: the files of the app go
into it compressed, together with embedded_app.js, which starts the app from them (an iframe with srcdoc, scripts and
icons as blob addresses, the module through DecompressionStream).
"""

import base64
import gzip
import json
import pathlib
import re
import sys

TYPES = {
    ".css": "text/css",
    ".html": "text/html",
    ".js": "text/javascript",
    ".json": "application/json",
    ".png": "image/png",
    ".svg": "image/svg+xml",
    ".ttf": "font/ttf",
    ".wasm": "application/wasm",
}


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    application = pathlib.Path(sys.argv[1])
    page = pathlib.Path(sys.argv[2])

    files = {}
    for path in sorted(application.rglob("*")):
        name = path.relative_to(application).as_posix()
        if path.is_dir() or name == "manifest.json":
            continue
        content = base64.b64encode(gzip.compress(path.read_bytes(), 9, mtime=0)).decode()
        files[name] = {"type": TYPES[path.suffix], "content": content}

    script = (pathlib.Path(__file__).resolve().parent / "embedded_app.js").read_text()
    script = script.replace("<script>", "<\\x73cript>").replace("</script", "<\\/script")
    addition = (
        f'<script type="application/json" id="embedded-app">{json.dumps(files, separators=(",", ":"))}</script>'
        f"<script type=module>{script}</script>"
    )
    text = page.read_text()
    # Modules run in the order of the page: after app_frame.js, before the program.
    modules = list(re.finditer(r'<script type="?module"?', text))
    if len(modules) < 2 or "nuiSftpAppFrame" not in text[: modules[-1].start()]:
        sys.exit(f"{page} does not have app_frame.js inside before the program")
    place = modules[-1].start()
    page.write_text(text[:place] + addition + text[place:])
    print(f"{page}: {len(addition) / 1e6:.1f} MB added for the app")


if __name__ == "__main__":
    main()
