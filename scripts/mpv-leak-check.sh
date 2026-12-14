#!/bin/bash
# Mural: finds where a video wallpaper's memory grows. Run it while the video wallpaper plays.
# Writes its findings to .mural-diag/mpv-leak.txt in the project folder. Takes about 5 minutes
# and briefly opens two small test video windows (they close by themselves).
set -u
here="$(cd "$(dirname "$0")/.." && pwd)"
out="$here/.mural-diag"
mkdir -p "$out"
rep="$out/mpv-leak.txt"
exec > >(tee "$rep") 2>&1

rss() { awk '/^VmRSS/{r=$2} /^RssAnon/{a=$2} /^RssFile/{f=$2} /^RssShmem/{s=$2} END{printf "%d %d %d %d", r/1024, a/1024, f/1024, s/1024}' "/proc/$1/status" 2>/dev/null; }
fds() { ls -l "/proc/$1/fd" 2>/dev/null | awk '{print $NF}' | sed -E 's/[0-9]+//g' | sort | uniq -c | sort -rn | head -6 | tr '\n' ';'; }
maps() { awk '/^[0-9a-f]+-[0-9a-f]+ /{n=($6==""?"[anon]":$6)} /^Rss:/{r[n]+=$2} END{for(k in r) print r[k], k}' "/proc/$1/smaps" 2>/dev/null | sort -k2; }

echo "== system"
date; uname -r
cat /proc/driver/nvidia/version 2>/dev/null | head -1
mpv --version 2>/dev/null | head -2
pacman -Q mpv libplacebo ffmpeg egl-wayland libva-nvidia-driver nvidia-utils 2>/dev/null
echo "LIBVA_DRIVER_NAME=${LIBVA_DRIVER_NAME:-} NVD_BACKEND=${NVD_BACKEND:-}"

echo; echo "== Mural's wallpaper settings (display-related keys only)"
grep -E '^(WallpaperPath|Scaling|SpanScreens|SceneRenderScale|SceneTextureLimit|SceneShadows|VideoOutput|Hwdec|Fps|MemoryLimitMb)=' \
    "$HOME/.config/plasma-org.kde.plasma.desktop-appletsrc" 2>/dev/null | sed 's/^/  /'
echo; echo "== scene renderers running"
for sp in $(pgrep -x mural-scene); do
    echo "  pid $sp: $(tr '\0' ' ' < /proc/$sp/cmdline)"
done

pid=$(pgrep -f -- '--title=mural' | head -1)
file=""
if [ -n "$pid" ]; then
    echo; echo "== Mural's video wallpaper (pid $pid)"
    tr '\0' ' ' < "/proc/$pid/cmdline"; echo
    file=$(tr '\0' '\n' < "/proc/$pid/cmdline" | awk 'f{print; exit} $0=="--"{f=1}')
    sock=$(tr '\0' '\n' < "/proc/$pid/cmdline" | sed -n 's/^--input-ipc-server=//p')
    if [ -n "$sock" ]; then
        for p in hwdec-current current-vo current-gpu-context video-params/pixelformat video-params/hw-pixelformat frame-drop-count vo-delayed-frame-count; do
            q="{\"command\":[\"get_property\",\"$p\"]}"
            if command -v socat >/dev/null; then a=$(echo "$q" | socat - "$sock" 2>/dev/null | head -1)
            elif command -v python3 >/dev/null; then a=$(python3 -c "import socket,sys;s=socket.socket(socket.AF_UNIX);s.connect(sys.argv[1]);s.sendall((sys.argv[2]+'\n').encode());s.settimeout(2);print(s.recv(4096).decode().splitlines()[0])" "$sock" "$q" 2>/dev/null)
            else a="(no socat/python3)"; fi
            echo "  $p: $a"
        done
    fi
    echo "  RSS/anon/file/shmem MiB, every 10 s for 60 s:"
    maps "$pid" > "$out/maps-before.txt"
    for i in 0 1 2 3 4 5 6; do echo "   t=$((i*10))s $(rss "$pid")  fds: $(fds "$pid")"; [ $i -lt 6 ] && sleep 10; done
    maps "$pid" > "$out/maps-after.txt"
    echo "  mappings that grew (KiB):"
    join -1 2 -2 2 -a 2 -e 0 -o 0,1.1,2.1 "$out/maps-before.txt" "$out/maps-after.txt" 2>/dev/null \
        | awk '{d=$3-$2; if (d>256) printf "   +%d  %s\n", d, $1}' | sort -t+ -k2 -rn | head -12
else
    echo "Mural's video wallpaper is not running (no mpv with --title=mural)."
fi

[ -n "$file" ] && [ -f "$file" ] || { echo "no video file to test with"; exit 0; }
echo; echo "== the same video in a separate mpv, 40 s each (RSS MiB at 5 s and 40 s)"
run() {
    local label=$1; shift
    mpv --no-config --really-quiet --loop-file=inf --no-audio --cache=no --demuxer-max-bytes=8MiB \
        --demuxer-max-back-bytes=0 --hr-seek=no --framedrop=vo --msg-level=all=error,vd=info \
        "$@" -- "$file" > "$out/run-$label.log" 2>&1 &
    local p=$!
    sleep 5; local a; a=$(rss $p | cut -d' ' -f1)
    sleep 35; local b; b=$(rss $p | cut -d' ' -f1)
    kill $p 2>/dev/null; wait $p 2>/dev/null
    local dec; dec=$(grep -o 'Using hardware decoding ([^)]*)' "$out/run-$label.log" | head -1)
    printf "  %-28s %5s -> %5s MiB  (%+.2f MiB/s)  %s\n" "$label" "$a" "$b" "$(awk -v a="${a:-0}" -v b="${b:-0}" 'BEGIN{print (b-a)/35}')" "${dec:-software decoding}"
}
run "no-window nvdec"        --vo=null --hwdec=nvdec
run "no-window nvdec-copy"   --vo=null --hwdec=nvdec-copy
run "no-window vaapi"        --vo=null --hwdec=vaapi
run "no-window software"     --vo=null --hwdec=no
run "window OpenGL nvdec"    --vo=gpu-next --gpu-context=wayland --hwdec=nvdec --geometry=480x200+40+40 --title=mural-test
run "window Vulkan nvdec"    --vo=gpu-next --gpu-api=vulkan --gpu-context=waylandvk --hwdec=nvdec --geometry=480x200+40+40 --title=mural-test
echo; echo "done: $rep"
