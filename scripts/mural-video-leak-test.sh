#!/bin/bash
# Mural: does decoding a looping video grow memory, and in which decoder?
# Decodes a video many times over with FFmpeg's own command-line tool (no Mural involved) in three
# ways - Vulkan Video (what Mural uses on NVIDIA), NVDEC/CUDA, and CPU - and samples the process
# memory as it goes. Read-only apart from the result file; takes about 5-10 minutes; the video
# wallpaper can keep running (the GPU is shared, so it may stutter briefly).
#   usage: mural-video-leak-test.sh [video file] [loops]
here="$(cd "$(dirname "$0")/.." && pwd)"
out="$here/.mural-diag"
mkdir -p "$out"
video="${1:?usage: $0 VIDEO-FILE [loops]}"
loops="${2:-40}"
file="$out/video-leak-test-$(date +%Y%m%d-%H%M).txt"
exec > >(tee "$file") 2>&1
command -v ffmpeg >/dev/null || { echo "ffmpeg is not installed (sudo pacman -S ffmpeg)"; exit 1; }
[ -f "$video" ] || { echo "video not found: $video"; exit 1; }
frames=$(ffprobe -v error -select_streams v:0 -show_entries stream=nb_frames -of csv=p=0 "$video")
date; ffmpeg -hide_banner -version | head -1
echo "video: $video ($frames frames per loop), $loops loops per test"

run() { # name loops ffmpeg-args...
    local name=$1 n=$2; shift 2
    local prog; prog=$(mktemp)
    echo; echo "== $name"
    ffmpeg -hide_banner -nostats -loglevel error -progress "$prog" "$@" -stream_loop $((n - 1)) -i "$video" -an -f null - &
    local pid=$! t=0 first="" last=""
    while kill -0 $pid 2>/dev/null; do
        sleep 3; t=$((t + 3))
        local rss anon fr
        rss=$(awk '/^VmRSS/{print int($2/1024)}' /proc/$pid/status 2>/dev/null) || break
        anon=$(awk '/^RssAnon/{print int($2/1024)}' /proc/$pid/status 2>/dev/null)
        fr=$(grep -a '^frame=' "$prog" 2>/dev/null | tail -1 | cut -d= -f2)
        [ -n "$rss" ] || break
        local lp; lp=$(awk -v f="${fr:-0}" -v n="${frames:-1}" 'BEGIN{printf "%.1f", f/n}')
        printf "  %4ds  loop %5s  RSS %5d MiB  anonymous %5d MiB\n" $t "$lp" "$rss" "$anon"
        [ -z "$first" ] && awk -v l="$lp" 'BEGIN{exit !(l>=2)}' && first="$lp $anon"
        last="$lp $anon"
    done
    wait $pid; local rc=$?
    rm -f "$prog"
    [ $rc -ne 0 ] && echo "  (ffmpeg exited with $rc: this decoder may not be available)"
    if [ -n "$first" ] && [ -n "$last" ]; then
        awk -v a="$first" -v b="$last" 'BEGIN{split(a,x," "); split(b,y," "); d=y[1]-x[1];
            if (d>0) printf "  => %+.1f MiB anonymous over %.1f loops (%+.2f MiB per loop)\n", y[2]-x[2], d, (y[2]-x[2])/d}'
    fi
}

run "Vulkan Video, frames stay on the GPU (like Mural)" "$loops" \
    -init_hw_device vulkan=vk:0 -hwaccel vulkan -hwaccel_device vk -hwaccel_output_format vulkan
run "NVDEC (CUDA), frames stay on the GPU" "$loops" \
    -hwaccel cuda -hwaccel_output_format cuda
run "CPU decoding (4 threads)" $(( loops / 5 > 2 ? loops / 5 : 2 )) -threads 4
echo; echo "done: $file"
