#!/bin/sh
# Usage: tool/render_screens.sh OUTPUT_DIR
# Renders the main screens with made-up data into PNG files (see tool/render_screens.dart). The run gets an
# empty home folder, so no real settings, keys or files can appear in the pictures.
set -eu
[ $# -eq 1 ] && [ "$1" != "--help" ] || { sed -n '2,4p' "$0"; exit 1; }
mkdir -p "$1"
out=$(cd "$1" && pwd)
cd "$(dirname "$0")/.."
home=$(mktemp -d /private/tmp/render-home.XXXXXX)
trap 'rm -rf "$home"' EXIT
for name in Desktop Documents Downloads Music; do mkdir "$home/$name"; done
for name in "Downloads/Loops" "Downloads/One Shots"; do mkdir "$home/$name"; done
for name in "Drum Loop 92.wav" "Bass Riff.wav" "Vocal Take.wav" "Project Backup.zip"; do
  : > "$home/Downloads/$name"
done
pub_cache=${PUB_CACHE:-$HOME/.pub-cache}
HOME="$home" PUB_CACHE="$pub_cache" CI=true flutter test tool/render_screens.dart \
  --dart-define=OUT="$out" --no-pub
