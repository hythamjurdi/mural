#!/bin/bash
# Mural: where each running wallpaper renderer's memory goes (PSS per mapping, MiB).
# Read-only; takes a few seconds. Writes .mural-diag/mem-breakdown.txt in the project folder.
here="$(cd "$(dirname "$0")/.." && pwd)"
out="$here/.mural-diag"
mkdir -p "$out"
exec > >(tee "$out/mem-breakdown.txt") 2>&1
date
for p in $(pgrep -x mural-scene) $(pgrep -x mpv); do
    cmd=$(tr '\0' ' ' < /proc/$p/cmdline | cut -c1-160)
    echo
    echo "== pid $p: $cmd"
    awk '/^Pss:/{p=$2} /^Rss:/{r=$2} /^Anonymous:/{a=$2} /^Pss_Shmem:/{s=$2} END{printf "   total PSS %d MiB, RSS %d, anonymous %d, shmem PSS %d\n", p/1024, r/1024, a/1024, s/1024}' /proc/$p/smaps_rollup
    echo "   threads: $(ls /proc/$p/task | wc -l)"
    awk '/^[0-9a-f]+-[0-9a-f]+ /{n=($6==""?"[anon]":$6); for(i=7;i<=NF;i++) n=n" "$i} /^Pss:/{s[n]+=$2} END{for(k in s) if (s[k]>=1024) printf "%8.1f  %s\n", s[k]/1024, k}' /proc/$p/smaps | sort -rn | head -18
    # big anonymous blocks (frame buffers show up as many-MiB blocks)
    echo "   largest single anonymous blocks (MiB):"
    awk '/^[0-9a-f]+-[0-9a-f]+ /{n=$6} /^Pss:/{if (n=="") print $2/1024}' /proc/$p/smaps | sort -rn | head -8 | awk '{printf "     %.1f\n", $1}'
done
echo; echo "done"
