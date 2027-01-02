# Contributing to nui-sftp

Thanks for your interest in nui-sftp. This document covers how to build the
project, where the moving pieces live, the conventions the code follows, and
how changes are validated in CI.

## About the project

nui-sftp is a cross-platform (Linux and Windows) SSH/SFTP workbench. The
frontend is written in C++ and compiled to WebAssembly via Emscripten using
[Nui](https://github.com/NuiCpp/Nui); the backend is a native C++ application
that hosts the page in Chromium (Nui's CEF engine) on Linux and macOS and in
WebView2 on Windows, and talks to libssh. Frontend and backend communicate
through Nui's RPC bridge.

Submodules pin most C++ dependencies. System packages (libssh, boost, fmt,
crypto++) are pulled from the distro or MSYS2. CEF is downloaded by the
configure step, see [Browser engine](#browser-engine).

## Reporting bugs and asking questions

- Use the templates under [.github/ISSUE_TEMPLATE/](.github/ISSUE_TEMPLATE/) for
  bug reports, feature requests, and general questions.
- **Do not** file security issues publicly. The disclosure process is in
  [SECURITY.md](SECURITY.md).

## Getting the source

```bash
git clone https://github.com/5cript/nui-sftp.git
cd nui-sftp
./setup.sh   # equivalent to: git submodule update --init --recursive
```

All twelve submodules under [dependencies/](dependencies/) (Nui, roar, gimo,
traits, 5cript-nui-components, portable-file-dialogs, webview, yaml-cpp,
rapidfuzz, spdlog, efsw, promise-cpp) must be present before configuring.

## Toolchain requirements

The project uses C++23. CI builds with Clang and Ninja, and I recommend the
same locally. The full package list for each platform lives in the workflow
files; treat those as authoritative.

### Linux (Arch reference)

See [.github/workflows/archlinux.yml](.github/workflows/archlinux.yml). The
minimum packages CI installs are:

```
cmake ninja clang lld git python nodejs
curl crypto++ libssh fmt boost boost-libs glib2
nlohmann-json zlib bzip2 zstd xz
```

`webkitgtk-6.0` is only needed for `-DNUI_BROWSER_ENGINE=native`. The CEF
library needs `nss`, `alsa-lib`, `at-spi2-core`, `libcups`, `mesa` and a few X11
libraries, which desktop systems have; the full list for a bare container is
in [.github/workflows/archlinux.yml](.github/workflows/archlinux.yml).

Node.js 24 is required for the frontend build (Nui invokes `parcel` and
`npm`).

### Windows (MSYS2 clang64)

See [.github/workflows/windows.yml](.github/workflows/windows.yml). Builds run
inside the `clang64` MSYS2 environment with:

```
mingw-w64-clang-x86_64-{clang,cmake,ninja,boost,crypto++,python,
                       pugixml,fmt,libssh,cppwinrt,zlib,bzip2,zstd,xz,
                       imagemagick,librsvg}
```

Visual Studio's MSVC toolchain is not supported.

## Building

All builds are plain CMake + Ninja invocations. I use VS Code tasks to drive them
locally; the editor configuration is not committed
(`.vscode/`, `.clangd`, and `build/` are all gitignored), so this section
documents the raw commands. A minimal `tasks.json` / `launch.json` you can drop
into your own `.vscode/` is provided at the end of this document.

### Debug build (frontend + backend)

```bash
cmake -B build/clang_debug -S . -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DCMAKE_CXX_STANDARD=23 \
  -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
  -DNUI_FETCH_TRAITS=OFF -DNUI_FETCH_ROAR=OFF \
  -DNUI_SFTP_ENABLE_TESTING=ON \
  -DNUI_BUILD_XML_TOOL=ON \
  -DNUI_SFT_ENABLE_LANGUAGE_TOOLING=ON

cmake --build build/clang_debug
```

The frontend WASM module is built as the `nui-sftp-emscripten` sub-target and
copied into `build/clang_debug/bin/../frontend/` as a post-build step, so the
debug binary at `build/clang_debug/bin/nui-sftp` finds it at runtime. The
frontend can be rebuilt on its own:

```bash
cmake --build build/clang_debug --target nui-sftp-emscripten   # frontend only
cmake --build build/clang_debug --target nui-sftp              # backend and frontend
```

There is no backend-only target. `nui-sftp` depends on the `nui-sftp-emscripten`
ExternalProject, which is declared with `BUILD_ALWAYS`, so building `nui-sftp`
always runs the frontend sub-build as well.

### Release build

```bash
cmake -B build/clang_release -S . -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DCMAKE_CXX_STANDARD=23 \
  -DNUI_FETCH_TRAITS=OFF -DNUI_FETCH_ROAR=OFF \
  -DCMAKE_INSTALL_PREFIX="$PWD/install"

cmake --build   build/clang_release --target nui-sftp
# Installs into build/install:
./scripts/deploy.sh
```

The release configure omits tests and the XML tool by default. On Linux and
macOS `deploy.sh` runs `cmake --install`: `bin/nui-sftp` with `frontend/`,
`assets/` and `themes/` next to `bin/` and the CEF runtime in `lib/nui-sftp/`
(libcef is stripped while installing), on macOS `nui-sftp.app`.

### Browser engine

`NUI_BROWSER_ENGINE` is `cef` on Linux and macOS and `native` (WebView2) on
Windows. `-DNUI_BROWSER_ENGINE=native` builds the Linux and macOS versions with
WebKitGTK or WKWebView instead. The engine is described in
[dependencies/Nui/docs/cef_engine.md](dependencies/Nui/docs/cef_engine.md).

- CEF: the configure step downloads the pinned minimal distribution once into
  `~/.cache/nui/cef` (SHA256 checked) and shares it between build trees.
  Offline builds pass `-DNUI_FETCH_CEF=OFF` with `-DNUI_CEF_ARCHIVE=<file>` or
  `-DNUI_CEF_SYSTEM=ON` (Arch: the `cef` package).
- All Chromium child processes run `nui-cef-helper`, built next to libcef in
  `build/<dir>/nui-cef/`. The main process never runs in a child, so option
  parsing and the ForkPool stay as they are.
- On macOS the build tree has `bin/nui-sftp.app`, run the executable inside it.

### Standalone marketing webpage

A separate Emscripten module under [webpage/](webpage/) is built with
`-DBUILD_WEBPAGE=ON`. It produces its own `bin/` independent of the main
frontend:

```bash
cmake -B build/clang_webpage -S . -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DCMAKE_CXX_STANDARD=23 \
  -DNUI_FETCH_TRAITS=OFF -DNUI_FETCH_ROAR=OFF \
  -DBUILD_WEBPAGE=ON

cmake --build build/clang_webpage --target nui-sftp-webpage-emscripten
```

`webpage/scripts/serve.sh` and `webpage/scripts/build_and_deploy.sh` handle
local preview and remote deployment.

### Flatpak

The Flatpak is not built from this repository. Its manifest and build scripts
live in the companion [nui-sftp-deploy](https://github.com/5cript/nui-sftp-deploy)
repo alongside the PKGBUILD, AppImage Dockerfile, and AppStream metainfo. To
build a Flatpak locally:

```bash
git clone https://github.com/5cript/nui-sftp-deploy.git
cd nui-sftp-deploy
./scripts/build_flatpak.sh         # produces build/nui-sftp.flatpak
flatpak install --user --reinstall build/nui-sftp.flatpak
flatpak run org.nuicpp.nui_sftp
```

The manifest pins `OFFLINE_BUILD=ON` and `OMIT_FRONTEND_BUILD=ON`; the frontend
ships as a pre-built artifact (the `nui-sftp-frontend` tarball from the
matching release) rather than being compiled inside the sandbox.

## Useful CMake options

These are declared at the top of [CMakeLists.txt](CMakeLists.txt). The defaults
are sensible; override them only when needed.

| Option | Default | Purpose |
| --- | --- | --- |
| `NUI_SFTP_ENABLE_TESTING` | `OFF` | Build the GoogleTest suites under `application/*/test/` |
| `NUI_SFTP_ENABLE_BENCHMARKS` | `OFF` | Build the transfer benchmark (Linux only), see [Transfer benchmark](#transfer-benchmark) |
| `NUI_SFT_ENABLE_LANGUAGE_TOOLING` | `OFF` | Build the `language-check` CLI tool |
| `NUI_BUILD_XML_TOOL` | (via Nui) | Build the `xml-to-nui` SVG/XML converter |
| `OMIT_FRONTEND_BUILD` | `OFF` | Skip the Emscripten frontend |
| `OFFLINE_BUILD` | `OFF` | Adjust dependency fetching for sandboxed builds (Flatpak, Yocto) |
| `NUI_SFTP_FLATPAK` | `OFF` | Install for Flatpak: the executable next to CEF in `lib/nui-sftp`, `bin/nui-sftp` starts it through zypak |
| `BUILD_WEBPAGE` | `OFF` | Build the marketing webpage module |
| `FETCH_YAML_CPP` / `FETCH_RAPIDFUZZ` / `FETCH_SPDLOG` / `FETCH_EFSW` | `ON` | Fetch vs. use system version |
| `NUI_BROWSER_ENGINE` | `cef` (`native` on Windows) | Chromium through CEF, or the platform webview |
| `WEBKIT_PATH` | "" | Use a custom WebKit build instead of system pkg-config (native engine) |
| `TAR_ARCHIVE_HAS_XZ` | `ON` | Enable liblzma compression in the tar-archive library |

## Debugging

The backend is a normal native binary; debug it directly with gdb or lldb:

```bash
gdb --args build/clang_debug/bin/nui-sftp
```

Worth knowing:

- DevTools: debug builds (and release builds started with `--enable-dev-tools`)
  serve the Chrome DevTools Protocol on the port in
  `NUI_CEF_REMOTE_DEBUGGING_PORT`, open `http://127.0.0.1:<port>` or
  `chrome://inspect`. Extra Chromium switches go into `NUI_CEF_ARGUMENTS`, for
  example `--ozone-platform=headless` for runs without a display.

- With DevTools on, the page has `nuiAutomation.connect(name, userIndex = 0)`,
  which opens the saved session `name` and resolves `{success, info}` once it
  opened or failed (also for an unknown name). Release builds without
  `--enable-dev-tools` do not register it and the call rejects.

- With the native engine, tell the debugger to ignore `SIGUSR1` and `SIGXCPU`,
  otherwise the WebKit and JS runtimes will repeatedly trip it. For gdb:

  ```
  handle SIGUSR1 nostop noprint
  handle SIGXCPU nostop noprint pass
  ```

- With the native engine, the WebKitGTK DMABUF renderer is disabled at startup
  unless every GPU uses amdgpu, i915 or xe (see
  `Nui::configureWebKitGtkRendering`), the log states why. Export
  `WEBKIT_DISABLE_DMABUF_RENDERER=0` to force it on or `=1` to force it off.

Test binaries live under `build/clang_debug/test/` and can be launched the
same way.

## Tests

Test sources live next to the code they cover, under `application/*/test/`:

```
application/remote_io/test/remote_io
application/ssh/test/ssh
application/ftp/test/ftp
application/backend/test/backend
application/utility/test/utility
application/shared_data/test/shared_data
application/tar-archive/test/tar_archive
application/command-store/test/command-store
```

They are enabled only when `NUI_SFTP_ENABLE_TESTING=ON`. Build and run them
explicitly, or use ctest:

```bash
# Build every test target in one go.
cmake --build build/clang_debug --target \
  nui-tests nui-sftp-backend-test nui-sftp-utility-test \
  nui-sftp-shell-images \
  nui-sftp-shared-data-test nui-sftp-remote-io-test nui-sftp-ssh-test \
  nui-sftp-ftp-test nui-sftp-ftp-fleet nui-sftp-character-set-test \
  nui-sftp-tar-archive-test nui-sftp-command-store-test

# Run the whole suite. Tests run in parallel; the timeout makes a hang fail
# after two minutes instead of blocking the run.
ctest --test-dir build/clang_debug --output-on-failure --timeout 120 -j$(nproc)

# Or run an individual binary.
./build/clang_debug/test/nui-sftp-utility-test
```

Tests must place transient files under the build tree (typically `programDirectory / "temp"`),
not `/tmp` or `std::filesystem::temp_directory_path()`. This keeps runs isolated
and reproducible across machines.

The remote_io, ssh and FTP tests are also built with ThreadSanitizer (`Tsan.*`), the
remote_io and FTP tests with AddressSanitizer too (`Asan.*`). Configure with
`-DNUI_SFTP_SANITIZED_TESTS=OFF` to leave these copies and the fuzz targets out, as
CI does.

The shell suites (`Shells/*`, `Bash/*`, label `shells`) start a docker container per
test, one at a time for each shell. A new container shell gets an entry in
`application/backend/test/backend/CMakeLists.txt`.

### FTP tests

`nui-sftp-ftp-test` covers the FTP client, `nui-sftp-ftp-asan-test` and
`nui-sftp-ftp-tsan-test` run the same tests instrumented. `application/ftp/test/ftp/support`
holds what the tests are built on: `ScriptedFtpServer`, a mock that runs one script
per control connection, the certificates of `testPki`, and `TestFtpClient`.

The `Conformance/*` suites talk to real servers in docker. Under ctest a fixture
starts every variant of every server once, a test binary run directly starts its
own. Without docker they skip. A server is a directory below
`application/ftp/test/ftp/servers/` with a `Dockerfile`, its configs and a `profile.json`, which
holds what it does where servers disagree. Add its name to the CMake cache list
`NUI_SFTP_FTP_TEST_SERVERS` to run the suites against it. An environment variable of that
name overrides the list for a test binary run directly, `vsftpd,proftpd` for example.

`application/ftp/test/ftp/compliance/requirements.md` lists what the RFCs ask of the client and
the tests that cover each requirement. Update it when a test covers a requirement
or changes its name.

With clang on Linux the build has two libFuzzer targets, one for the reply framer and
one for the reply parsers. ctest runs every input of `application/ftp/test/ftp/fuzz/seeds` once
through each (`FtpFuzzSeeds.*`), with the same result every time. Fuzzing finds inputs
by chance, so a retry of a failed run can pass, and CI retries failed tests: it stays
off unless configured with `-DNUI_SFTP_FTP_FUZZ=ON`, which lets ctest fuzz each target
for `NUI_SFTP_FTP_FUZZ_SECONDS` (30) under the label `fuzz`. To fuzz longer, run a
target with its corpus in the build tree and the seeds:

```bash
./build/clang_debug/test/fuzz/nui-sftp-ftp-fuzz-reply-framer -max_total_time=600 \
  build/clang_debug/test/fuzz/nui-sftp-ftp-fuzz-reply-framer-corpus application/ftp/test/ftp/fuzz/seeds
```

The corpus grows with every run. `-merge=1 <new directory> <corpus>` keeps only the
inputs that add coverage, the new directory then replaces the corpus.

A crashing input is written to the working directory, under ctest to
`build/<dir>/test/fuzz/<target>-crash-*`. Add it as a unit test and as a seed before
fixing the bug.

Coverage has a configure of its own. Its numbers are there to look at and to show
where tests are missing, no test fails on them. Build only the coverage targets
there, the rest of the tree does not link against the instrumented libraries:

```bash
cmake -B build/clang_coverage -S . -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_CXX_STANDARD=23 \
  -DNUI_SFTP_ENABLE_TESTING=ON -DCODE_COVERAGE=ON

# Runs the ftp and remote_io tests, then prints the coverage of every file. Run
# ccov-all-run first, ccov-all-report alone fails once after a rebuilt test.
cmake --build build/clang_coverage --target ccov-all-run
cmake --build build/clang_coverage --target ccov-all-report

# The same as HTML, in build/clang_coverage/ccov/all-merged.
cmake --build build/clang_coverage --target ccov-all
```

### Transfer benchmark

`application/backend/benchmark/backend` measures how fast transfers are: it starts OpenSSH in a
docker container and moves a large file, medium files and small files both ways with
the app's operations, with libssh directly and with the host's `sftp` program for
comparison. It runs on Linux only and only on demand, ctest and CI never start it.
Measure with a release build:

```bash
cmake build/clang_release -DNUI_SFTP_ENABLE_BENCHMARKS=ON
cmake --build build/clang_release --target run-transfer-benchmark
```

The summary goes to `build/clang_release/benchmark/transfer-benchmark.md`.
`nui-sftp-transfer-benchmark --help` lists the options for sizes, file counts, runs
and the output file.

## Code style

- C++ source is formatted by clang-format using [.clang-format](.clang-format)
  (LLVM-derived, 120-column, 4-space indent, braces on their own line). Run it
  manually if your editor does not format on save:

  ```bash
  clang-format -i path/to/file.cpp
  ```

- I recommend clangd as the language server. The repository's own
  per-directory configuration is not committed (`.clangd` is gitignored), but
  generating `compile_commands.json` via `-DCMAKE_EXPORT_COMPILE_COMMANDS=ON`
  (already set in the build invocations above) is enough for most setups. A
  minimal local `.clangd` that points at the debug build is:

  ```yaml
  CompileFlags:
    CompilationDatabase: "build/clang_debug"
    Add:
      - "-std=c++23"
  ```

  Frontend translation units compile through Emscripten and need a separate
  block matching paths under `application/frontend/`,
  `application/nui-file-explorer/`, and
  `dependencies/Nui/nui/include/nui/frontend/`. Point that block at
  `build/clang_debug/module_nui-sftp` instead.
- Include order: project and library headers first, then system headers, then
  the C++ standard library.
- Naming: spell types out (`Implementation`, not `Impl`; `Channel`, not `Ch`).
  Short names are tolerated for hot-path members like `impl_`. Trailing `_` is
  reserved for `private`/`protected` members; public struct fields have no
  suffix. Strongly-typed IDs from `application/ids/` (`Ids::ChannelId`, `Ids::SessionId`,
  `Ids::OperationId`) replace bare `std::string` for identifiers.
- Doc comments use the `/** @brief ... @param ... */` block form, placed above
  the member they document. Do not write trailing comments and do not align
  doc comments across adjacent members.
- Default locals to `const` where they are not reassigned. Suffix unsigned
  integer literals with `u`. Avoid the `k`-prefix convention.
- Keep regular comments terse. Drop banner and "what does this do" comments;
  comment only when the *why* is not obvious from the code.

## Frontend (Nui) notes

The frontend uses Nui's C++ DSEL for the DOM. A few points worth knowing if
you are touching it:

- Empty children must be expressed with `Nui::nil()`. A default-constructed
  `Nui::ElementRenderer{}` is undefined behaviour.
- Do not call `eval()` from C++. Put support JS under `application/static/source/`, expose
  it on `globalThis`, and call it from C++ via `Nui::val::global(...)`.
- `Observed<T>::modifyNow()` syncs the UI immediately. Component setters
  should not sync; assign the `Observed` (or call `.modify()` for full-range
  invalidation) and let the caller batch.
- Themes use a `--brightness-mixin` variable: `black` on dark themes, `white`
  on light. Several rules mix it in at 80%, so flipping it across themes
  affects surface tones.

## Third-party licenses

The build runs [scripts/check_licenses.py](scripts/check_licenses.py) as part
of the main target. It fails the build if a CMake-declared dependency is
missing from [licenses/third_party.spdx.json](licenses/), if any referenced
license text file is empty, or if a placeholder slipped through. When adding a
new dependency, update the manifest and add its license file before pushing.

A standalone licenses tarball is produced in CI by
[scripts/build_licenses_bundle.py](scripts/build_licenses_bundle.py) and
attached to tagged releases.

## Continuous integration

Two workflows under [.github/workflows/](.github/workflows/) run on every PR
into `main` and on `v*` tag pushes:

- [archlinux.yml](.github/workflows/archlinux.yml) builds a Release config
  inside an `archlinux:base-devel` container, runs `ctest`, packages the
  frontend tarball and licenses tarball, and on tag pushes uploads them to the
  GitHub release and to MEGA S4.
- [windows.yml](.github/workflows/windows.yml) builds the same Release config
  under MSYS2 `clang64` and runs `scripts/deploy.sh` to produce the Windows
  artifacts.

PRs should pass both workflows. If you add a new CMake option or dependency,
update both workflows if it changes the build surface.

## Submitting a pull request

1. Fork the repository and create a feature branch from `main`.
2. Keep commits focused; prefer small, reviewable changes over large rewrites.
3. Run a debug build with tests enabled locally and make sure `ctest
   --output-on-failure --timeout 120 -j$(nproc)` passes from `build/clang_debug`.
4. Format any C++ changes with clang-format.
5. Open the PR against `main`. Describe the user-visible behaviour, the
   motivation, and anything reviewers should pay particular attention to.
6. CI will run the Arch and Windows workflows; address any failures before
   requesting review.

## VS Code starter configuration

`.vscode/` is gitignored. If you want a VS Code setup similar to mine, drop
the snippets below into `.vscode/tasks.json` and `.vscode/launch.json`. They
cover the configure/build/test cycle and a single debug launch; extend them as
needed.

### `.vscode/tasks.json`

```json
{
    "version": "2.0.0",
    "options": { "cwd": "${workspaceFolder}" },
    "tasks": [
        {
            "label": "configure_debug",
            "type": "shell",
            "command": "cmake",
            "args": [
                "-S", ".", "-B", "build/clang_debug", "-G", "Ninja",
                "-DCMAKE_BUILD_TYPE=Debug",
                "-DCMAKE_C_COMPILER=clang", "-DCMAKE_CXX_COMPILER=clang++",
                "-DCMAKE_CXX_STANDARD=23",
                "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON",
                "-DNUI_FETCH_TRAITS=OFF", "-DNUI_FETCH_ROAR=OFF",
                "-DNUI_SFTP_ENABLE_TESTING=ON"
            ],
            "problemMatcher": []
        },
        {
            "label": "build_debug",
            "type": "shell",
            "dependsOn": "configure_debug",
            "command": "cmake",
            "args": ["--build", "build/clang_debug"],
            "group": { "kind": "build", "isDefault": true }
        },
        {
            "label": "ctest",
            "type": "shell",
            "dependsOn": "build_debug",
            "command": "ctest",
            "args": ["--test-dir", "build/clang_debug", "--output-on-failure", "--timeout", "120", "-j", "8"],
            "group": "test"
        }
    ]
}
```

### `.vscode/launch.json`

```json
{
    "version": "0.2.0",
    "configurations": [
        {
            "type": "gdb",
            "request": "launch",
            "name": "Build & Debug",
            "target": "${workspaceFolder}/build/clang_debug/bin/nui-sftp",
            "cwd": "${workspaceFolder}",
            "preLaunchTask": "build_debug",
            "debugger_args": [
                "--init-eval-command", "handle SIGUSR1 nostop noprint",
                "--init-eval-command", "handle SIGXCPU nostop noprint pass"
            ]
        }
    ]
}
```

(The `gdb` debug type comes from the
[Native Debug](https://marketplace.visualstudio.com/items?itemName=webfreak.debug)
extension. Substitute your preferred extension's schema if you use a different
one.)

## License

By contributing, you agree that your contributions are licensed under the same
terms as the rest of the project. See [LICENSE](LICENSE).
