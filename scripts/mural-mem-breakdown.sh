#!/bin/bash
# Mural: where each running wallpaper renderer's memory goes (PSS per mapping, MiB), plus open
# files by kind and Mural's own log, so growth over hours can be traced to its source.
# Read-only; takes a few seconds. Writes .mural-diag/mem-breakdown-<time>.txt in the project folder
# (each run keeps its own file, so runs hours apart can be compared).
here="$(cd "$(dirname "$0")/.." && pwd)"
out="$here/.mural-diag"
mkdir -p "$out"
file="$out/mem-breakdown-$(date +%Y%m%d-%H%M).txt"
exec > >(tee "$file") 2>&1
date
echo "uptime: $(uptime -p)"
tree() { echo "$1"; for c in $(pgrep -P "$1"); do tree "$c"; done; }   # a process and all below it
web=""
for w in $(pgrep -x mural-web); do web="$web $(tree $w)"; done
for p in $(pgrep -x mural-scene) $(pgrep -x mpv) $web $(pgrep -x plasmashell); do
    [ -r /proc/$p/cmdline ] || continue
    cmd=$(tr '\0' ' ' < /proc/$p/cmdline | cut -c1-160)
    case "$cmd" in *QtWebEngineProcess*) cmd="QtWebEngineProcess $(tr '\0' ' ' < /proc/$p/cmdline | grep -oE -- '--(type|utility-sub-type)=[^ ]+' | tr '\n' ' ')";; esac
    echo
    echo "== pid $p: $cmd"
    echo "   running for: $(ps -o etime= -p $p | tr -d ' ')"
    awk '/^Pss:/{p=$2} /^Rss:/{r=$2} /^Anonymous:/{a=$2} /^Pss_Shmem:/{s=$2} END{printf "   total PSS %d MiB, RSS %d, anonymous %d, shmem PSS %d\n", p/1024, r/1024, a/1024, s/1024}' /proc/$p/smaps_rollup
    grep -E "^(VmHWM|VmRSS|RssAnon|RssFile|RssShmem)" /proc/$p/status | tr -s ' ' | sed 's/^/   /'
    echo "   threads: $(ls /proc/$p/task | wc -l)   mappings: $(wc -l < /proc/$p/maps)"
    awk '/^[0-9a-f]+-[0-9a-f]+ /{n=($6==""?"[anon]":$6); for(i=7;i<=NF;i++) n=n" "$i; c[n]++} /^Pss:/{s[n]+=$2} END{for(k in s) if (s[k]>=1024) printf "%8.1f  (%d maps)  %s\n", s[k]/1024, c[k], k}' /proc/$p/smaps | sort -rn | head -18
    echo "   largest single anonymous blocks (MiB):"
    awk '/^[0-9a-f]+-[0-9a-f]+ /{n=$6} /^Pss:/{if (n=="") print $2/1024}' /proc/$p/smaps | sort -rn | head -8 | awk '{printf "     %.1f\n", $1}'
    echo "   anonymous blocks by size: $(awk '/^[0-9a-f]+-[0-9a-f]+ /{n=$6} /^Pss:/{if (n=="") {k=$2/1024; b=(k<1?"<1M":(k<4?"1-4M":(k<16?"4-16M":">16M"))); c[b]++; s[b]+=k}} END{for(b in c) printf "%s:%d(%.0fM) ", b, c[b], s[b]}' /proc/$p/smaps)"
    echo "   open files by kind:"
    ls -l /proc/$p/fd 2>/dev/null | awk 'NR>1{t=$NF; sub(/:\[?[0-9]+\]?$/,"",t); sub(/^\/dev\/dri\/.*/,"/dev/dri/*",t); sub(/^\/memfd:.*/,"memfd",t); c[t]++} END{for(k in c) printf "     %4d  %s\n", c[k], k}' | sort -rn | head -12
done
if command -v muralctl >/dev/null; then
    echo; echo "== Mural renderer log (last lines per screen)"
    muralctl diag 2>/dev/null | grep -vE 'read json|read puppet' | tail -n 120
fi
echo; echo "done: $file"
