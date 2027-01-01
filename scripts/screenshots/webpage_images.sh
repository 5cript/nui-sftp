#!/usr/bin/env bash
# Turns raw captures of take.sh --scale 2 into the WebP pictures of the webpage.
# Usage: webpage_images.sh <dark|light> <raw png directory> <output directory>
# Writes <scene>-<mode>.webp for the scenes of the carousel, see sections/features.cpp, 2400 pixels wide, without the
# frame and the shadow of the README pictures.
set -euo pipefail

mode="${1:?dark or light}"
input="${2:?directory with the raw captures}"
output="${3:?output directory}"
[[ "$mode" == dark || "$mode" == light ]] || { echo "the mode has to be dark or light" >&2; exit 2; }

mkdir -p -- "$output"
for scene in two_local transfers session ftp settings local; do
    magick "$input/$scene.png" -resize 2400x -define webp:method=6 -quality 84 "$output/$scene-$mode.webp"
done
