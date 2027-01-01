#!/usr/bin/env python3
"""Cuts the pictures of the webpage's side by side sections out of raw captures of take.sh --scale 2.

Usage: webpage_excerpts.py <dark|light> <output directory> <directory with raw captures>...

A capture is taken from the first directory that has it in the size its cut was made for. Needs Pillow.
"""

import os
import sys
from typing import NamedTuple

from PIL import Image


class Cut(NamedTuple):
    scene: str
    # Width and height of the capture in pixels, twice the --size of take.sh.
    size: tuple
    left: int
    top: int
    width: int
    height: int


LARGE = (3800, 2000)
MEDIUM = (2560, 1600)
SMALL = (2000, 1240)

CUTS = {
    "sync_both": Cut("synchronize", SMALL, 84, 80, 1812, 1080),
    "sync_upload": Cut("synchronize_upload", SMALL, 84, 80, 1812, 1080),
    "sync_download": Cut("synchronize_download", SMALL, 84, 80, 1812, 1080),
    "editor_text": Cut("editor", LARGE, 0, 172, 1516, 1092),
    "editor_raw": Cut("editor_raw", LARGE, 0, 172, 1516, 1092),
    "editor_hex": Cut("editor_hex", LARGE, 0, 172, 1516, 1092),
    "host_key": Cut("host_key", SMALL, 500, 224, 1000, 790),
    "certificate": Cut("ftp", LARGE, 1146, 491, 1502, 1012),
    "snippets": Cut("snippets", MEDIUM, 1036, 174, 1524, 1000),
    "snippet_variables": Cut("snippet_variables", MEDIUM, 1036, 174, 1524, 1000),
    "history": Cut("history", MEDIUM, 1036, 174, 1524, 1000),
    "archive_tar": Cut("download_as_archive_tar", SMALL, 496, 356, 1008, 528),
    "archive_gz": Cut("download_as_archive", SMALL, 496, 284, 1008, 670),
    "archive_bz2": Cut("download_as_archive_tar_bz2", SMALL, 496, 268, 1008, 704),
    "archive_zst": Cut("download_as_archive_tar_zst", SMALL, 496, 285, 1008, 670),
    "archive_xz": Cut("download_as_archive_tar_xz", SMALL, 496, 243, 1008, 754),
    "file_tracking": Cut("live_edit", LARGE, 0, 1262, 1516, 500),
}


def main():
    if len(sys.argv) < 4 or sys.argv[1] not in ("dark", "light"):
        sys.exit(__doc__)
    mode, output, inputs = sys.argv[1], sys.argv[2], sys.argv[3:]
    os.makedirs(output, exist_ok=True)
    missing = []
    for name, cut in CUTS.items():
        for directory in inputs:
            path = os.path.join(directory, f"{cut.scene}.png")
            if not os.path.exists(path):
                continue
            with Image.open(path) as capture:
                if capture.size != cut.size:
                    continue
                box = (cut.left, cut.top, cut.left + cut.width, cut.top + cut.height)
                capture.convert("RGB").crop(box).save(
                    os.path.join(output, f"{name}-{mode}.webp"), quality=86, method=6
                )
            break
        else:
            missing.append(f"{name} ({cut.scene} at {cut.size[0]}x{cut.size[1]})")
    if missing:
        sys.exit(f"no capture for: {', '.join(missing)}")


if __name__ == "__main__":
    main()
