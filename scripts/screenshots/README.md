# Screenshots

Takes the screenshots used by the README, the webpage and the flatpak metainfo, with a demo profile and demo files
instead of real hosts and paths.

```sh
scripts/screenshots/take.sh
```

- Runs `build/clang_debug` (a CEF build) of the main checkout headless, also when started from a worktree, so no
  window opens. It drives the app over the DevTools protocol. `--build-dir` picks another build.
- bubblewrap mounts a fresh home at `/home/demo`, and `HOME` and `XDG_*` point into it. The real profile, command
  history and `~/.ssh` stay untouched.
- The demo tree is copied to the SFTP server (default: the sftp-container `sftpuser@192.168.178.70:5000`) under
  `/home/sftpuser/demo`, which is replaced on every run. A directory there that this script did not create is never
  touched.
- `server_copy` copies a folder of 6 GB on the server, which needs 12 GB free there. Both are removed after the scenes.
- Output goes to `build/screenshots/`: framed PNGs (rounded corners, an outline and a drop shadow on a transparent
  border, like Spectacle), raw captures in `raw/`, and the profile and app logs in `work/`.
- `ftp` takes the certificate dialog over an anonymous session, with the vsftpd test container on the same host:
  explicit TLS on port 5021, implicit TLS on 5990, both with a self-signed certificate. The certificates are trusted
  once or refused, never saved.
- Pick scenes with `--scenes session,settings`, `--help` lists all of them. `host_key` needs `--server-name`.
  Use `--scale 2` for HiDPI images and `--mode light` for the light mode of the app.

## Webpage pictures

The webpage shows the app in its Nebula theme, in the mode of the page, as WebP without a frame. Every picture is taken
once per mode at twice the size, with `--server-name`, so that no real address is in it:

```sh
scripts/screenshots/take.sh --no-upload --scale 2 --theme Nebula --mode dark --server-name files.example.com \
    --output build/webpage-large-dark
```

There are three sources:

- **Carousel:** `webpage_images.sh` turns raw captures into pictures that are uploaded:
  `scripts/screenshots/webpage_images.sh dark build/webpage-large-dark/raw build/website-upload`
- **Side by side sections:** `webpage_excerpts.py` cuts parts out of raw captures for `webpage/static/assets/excerpts`,
  which are in the repository. Its table names the window size every cut was made for, take the scenes with that
  `--size`. The pictures of the themes are the scene `session` in each theme, scaled to 1900x1000.
- **Walkthrough:** `webpage/scripts/take_app_pictures.mjs` takes them from the page itself. They are uploaded too.

## Upload

The upload happens only when a token is given, through `NUI_SFTP_S4_TOKEN` or `--token-file <path>`. The token is
`<access key id>:<secret access key>` of the MEGA S4 account; a token file may also hold the two parts on two
lines, or be the key file MEGA S4 offers for download (`aws_access_key_id=...`, `aws_secret_access_key=...`). The upload needs the aws CLI and is skipped when a scene failed. To upload a run you checked first:

```sh
scripts/screenshots/upload.sh --token-file ~/s4-token.txt build/screenshots
```

Every `<name>.png` goes to `nui-sftp-releases/images/Screenshots/<name>.png` (README). `session.png` also goes to
`nui-scp/images/nui-sftp-session.png`, the flatpak metainfo screenshot. Flathub copies screenshots when it builds, so
the store page changes with the next Flathub build. The `<name>.webp` files of a directory with webpage pictures go to
`nui-sftp-releases/images/Website/<name>.webp`.

Upload with this script only. It stores the files as `image/png` and then checks that the public URLs answer with
that type. GitHub shows README images through a proxy that refuses every other content type ("Non-Image
content-type returned"), so a PNG stored as `binary/octet-stream` is a broken image in the README while the webpage
still shows it. To check the URLs without uploading, no token needed:

```sh
scripts/screenshots/upload.sh --verify build/screenshots
```

## Working on a scene

```sh
scripts/screenshots/take.sh --scenes snippets --keep-running
node scripts/screenshots/drive.mjs --port 9460 --output build/screenshots/raw --scenes snippets
```

`--keep-running` leaves the app up after the run. `drive.mjs` can then run a scene again; the page-side helpers are
in `page_driver.js`. Pass it the `--scale` and `--mode` of the run: take.sh starts the app itself with the scale,
because a scale that is only emulated draws the terminals at the wrong size. Stop the app with
`kill $(cat build/screenshots/work/app.pid)`.
