#!/bin/bash
# Mural: second video memory test. Builds a small FFmpeg program (scripts/video-leak-test.c) and
# decodes a looping video on the GPU (Vulkan Video) three ways - flushing between loops like
# Mural does, reopening the decoder every 5 loops, and also recreating the GPU device every 5
# loops - to see which of them gives the growing memory back. No Mural involved; read-only apart
# from the result file; about 10 minutes.
#   usage: mural-video-leak-test2.sh [video file] [loops]
here="$(cd "$(dirname "$0")/.." && pwd)"
out="$here/.mural-diag"
mkdir -p "$out"
video="${1:?usage: $0 VIDEO-FILE [loops]}"
loops="${2:-30}"
file="$out/video-leak-test2-$(date +%Y%m%d-%H%M).txt"
exec > >(tee "$file") 2>&1
bin="$(mktemp -d)/video-leak-test"
gcc -O2 -o "$bin" "$here/scripts/video-leak-test.c" $(pkg-config --cflags --libs libavformat libavcodec libavutil) \
    || { echo "build failed (needs gcc and pkg-config: sudo pacman -S --needed base-devel)"; exit 1; }
date; ffmpeg -hide_banner -version 2>/dev/null | head -1
for mode in flush reopen redevice; do
    echo; "$bin" "$video" $mode "$loops" 5 vulkan
done
rm -rf "$(dirname "$bin")"
echo; echo "done: $file"
