#!/bin/bash
# Mural: third video-memory test (OpenGL variants). Plays your video wallpaper's file in three ways, 150 s each,
# and measures how fast memory grows after the first minute (warm-up excluded). About 13
# minutes (about 8); a small test window opens near the top-left for each run and closes by itself.
# Writes .mural-diag/mpv-leak3.txt in the project folder. Changes no settings.
set -u
here="$(cd "$(dirname "$0")/.." && pwd)"
out="$here/.mural-diag"
mkdir -p "$out"
exec > >(tee "$out/mpv-leak3.txt") 2>&1

pid=$(pgrep -f -- '--title=mural$' | head -1)
[ -n "$pid" ] || pid=$(pgrep -f -- '--title=mural ' | head -1)
file=""
[ -n "$pid" ] && file=$(tr '\0' '\n' < "/proc/$pid/cmdline" | awk 'f{print; exit} $0=="--"{f=1}')
[ -n "$file" ] || file=$(ls "$HOME"/.local/share/Steam/steamapps/workshop/content/431960/3465617442/*.mp4 2>/dev/null | head -1)
[ -f "$file" ] || { echo "video file not found"; exit 1; }
echo "file: $file"; date

pss() { awk '/^Pss:/{p=$2} /^Rss:/{r=$2} END{printf "%d %d", p/1024, r/1024}' "/proc/$1/smaps_rollup" 2>/dev/null; }

run() {
    local label=$1 envv=$2; shift 2
    env $envv mpv --no-config --really-quiet --loop-file=inf --no-audio --cache=no --demuxer-max-bytes=8MiB \
        --demuxer-max-back-bytes=0 --hr-seek=no --framedrop=vo --msg-level=all=error,vd=info \
        --geometry=480x200+40+40 --title=mural-test "$@" -- "$file" > "$out/run3-$label.log" 2>&1 &
    local p=$!
    sleep 60; read -r p60 r60 <<< "$(pss $p)"
    sleep 90; read -r p150 r150 <<< "$(pss $p)"
    local cpu; cpu=$(ps -o %cpu= -p $p 2>/dev/null | tr -d ' ')
    kill $p 2>/dev/null; wait $p 2>/dev/null
    local dec; dec=$(grep -o 'Using hardware decoding ([^)]*)' "$out/run3-$label.log" | head -1)
    awk -v l="$label" -v a="${p60:-0}" -v b="${p150:-0}" -v ra="${r60:-0}" -v rb="${r150:-0}" -v c="${cpu:-?}" -v d="${dec:-software decoding}" \
        'BEGIN{printf "  %-26s PSS %4d -> %4d MiB (%+.3f MiB/s)   RSS %4d -> %4d   CPU %s%%   %s\n", l, a, b, (b-a)/90, ra, rb, c, d}'
}

echo "== 60 s warm-up, then growth over the next 90 s"
run "classic OpenGL+nvdec"   MURAL_TEST=1               --vo=gpu --gpu-context=wayland --hwdec=nvdec
run "classic, no expl. sync"   __NV_DISABLE_EXPLICIT_SYNC=1 --vo=gpu --gpu-context=wayland --hwdec=nvdec
run "gpu-next, no expl. sync"  __NV_DISABLE_EXPLICIT_SYNC=1 --vo=gpu-next --gpu-context=wayland --hwdec=nvdec
echo; echo "done"
