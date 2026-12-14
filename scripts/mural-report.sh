#!/bin/bash
# Mural health report: system, GPU drivers, video decoding, and 3 minutes of RAM / VRAM / CPU /
# GPU measurements of the running wallpapers. Read-only apart from pausing the wallpapers for
# 20 seconds (and resuming them) to measure what a paused wallpaper costs.
#
#   bash mural-report.sh            (takes about 4 minutes; leave the desktop alone meanwhile)
#
# Writes ~/mural-report-DATE.txt. Your home folder, user name and computer name are replaced
# with ~, "user" and "host", and the Steam API key is never included.
set -u
export LC_ALL=C

SAMPLES=${SAMPLES:-36}     # 36 x 5 s = 3 minutes
INTERVAL=${INTERVAL:-5}
out="$HOME/mural-report-$(date +%Y%m%d-%H%M).txt"
raw=$(mktemp)
trap 'rm -f "$raw"' EXIT
HZ=$(getconf CLK_TCK)

say() { echo "$*" >&2; }
section() { printf '\n========== %s ==========\n' "$1"; }
have() { command -v "$1" >/dev/null 2>&1; }

if ! pgrep -x plasmashell >/dev/null; then say "Plasma is not running here."; exit 1; fi
if ! busctl --user status io.github.hythamjurdi.Mural >/dev/null 2>&1; then
    say "Mural isn't running: set the desktop's wallpaper type to Mural and pick wallpapers first."
    exit 1
fi

# Optional tools for a fuller report
missing=()
have vulkaninfo || missing+=(vulkan-tools)
have vainfo || missing+=(libva-utils)
if [ ${#missing[@]} -gt 0 ] && [ -t 0 ]; then
    read -rp "Install ${missing[*]} for GPU video-decoding details? [y/N] " a
    [[ "$a" =~ ^[Yy] ]] && sudo pacman -S --needed --noconfirm "${missing[@]}"
fi

# ---------- helpers ----------
tree_of() { # pid and all its descendants
    local p=$1 c
    echo "$p"
    for c in $(pgrep -P "$p"); do tree_of "$c"; done
}
renderers() { # "pid kind" for every wallpaper renderer
    local p
    for p in $(pgrep -x mural-scene); do
        if tr '\0' ' ' < /proc/$p/cmdline | grep -q -- '--video'; then echo "$p video(mural)"; else echo "$p scene"; fi
    done
    for p in $(pgrep -x mural-web); do echo "$p web"; done
    for p in $(pgrep -x mpv); do
        tr '\0' ' ' < /proc/$p/cmdline | grep -q -- '--title=mural' && echo "$p video(mpv)"
    done
}
pss_kb() { # PSS of a process tree, KiB
    local t=0 p v
    for p in "$@"; do
        v=$(awk '/^Pss:/{print $2; exit}' /proc/$p/smaps_rollup 2>/dev/null)
        t=$((t + ${v:-0}))
    done
    echo $t
}
ticks() { # CPU ticks used by a process tree
    local t=0 p v
    for p in "$@"; do
        v=$(awk '{print $14+$15}' /proc/$p/stat 2>/dev/null)
        t=$((t + ${v:-0}))
    done
    echo $t
}
vram_kb() { # dedicated VRAM of a process tree from DRM fdinfo (shared/GTT if no VRAM), KiB
    local files=() p
    for p in "$@"; do files+=(/proc/$p/fdinfo/*); done
    awk '
        function kib(v, u) { return u == "MiB" ? v * 1024 : u == "GiB" ? v * 1048576 : u == "B" ? v / 1024 : v }
        function flush() { if (id != "" && !(id in seen)) { seen[id] = 1; tv += vram; tg += gtt } id = ""; vram = 0; gtt = 0 }
        FNR == 1 { flush() }
        /^drm-client-id:/ { id = $2 }
        /^drm-(memory|total)-vram0?:/ || /^drm-total-local0:/ { x = kib($2, $3); if (x > vram) vram = x }
        /^drm-(memory|total)-gtt:/ || /^drm-total-system0:/ { x = kib($2, $3); if (x > gtt) gtt = x }
        END { flush(); printf "%d %d\n", tv, tg }
    ' "${files[@]}" 2>/dev/null || echo "0 0"
}
cards() { # DRM card folders of real GPUs
    local c
    for c in /sys/class/drm/card[0-9]*; do [[ "$c" == *-* ]] || echo "$c"; done
}
card_line() { # busy% vram_used_MiB power_W for one card (blank when unknown)
    local d=$1/device busy="" used="" pw="" h
    [ -r "$d/gpu_busy_percent" ] && busy=$(cat "$d/gpu_busy_percent")
    [ -r "$d/mem_info_vram_used" ] && used=$(( $(cat "$d/mem_info_vram_used") / 1048576 ))
    for h in "$d"/hwmon/hwmon*; do
        if [ -r "$h/power1_average" ]; then pw=$(awk '{printf "%.1f", $1/1e6}' "$h/power1_average"); break; fi
        if [ -r "$h/power1_input" ]; then pw=$(awk '{printf "%.1f", $1/1e6}' "$h/power1_input"); break; fi
    done
    echo "${busy:--} ${used:--} ${pw:--}"
}
mem_breakdown() { # top mappings by PSS
    awk '/^[0-9a-f]+-[0-9a-f]+ /{n=($6==""?"[anon]":$6); for(i=7;i<=NF;i++) n=n" "$i} /^Pss:/{s[n]+=$2}
         END{for(k in s) if (s[k]>=1024) printf "    %7.1f MiB  %s\n", s[k]/1024, k}' /proc/$1/smaps 2>/dev/null | sort -rn | head -14
}

sample_block() { # label count -> rows into $raw: label,t,pid,kind,pss_mib,cpu_pct,vram_mib,gtt_mib + card rows
    local label=$1 n=$2 i pid kind tree prev now
    declare -A last
    while read -r pid kind; do last[$pid]=$(ticks $(tree_of "$pid")); done < <(renderers)
    for ((i = 1; i <= n; i++)); do
        sleep "$INTERVAL"
        while read -r pid kind; do
            tree=$(tree_of "$pid")
            now=$(ticks $tree)
            prev=${last[$pid]:-$now}
            last[$pid]=$now
            read -r vk gk < <(vram_kb $tree)
            echo "$label,$((i * INTERVAL)),$pid,$kind,$(( $(pss_kb $tree) / 1024 )),$(awk -v d=$((now - prev)) -v hz=$HZ -v s=$INTERVAL 'BEGIN{printf "%.1f", 100*d/hz/s}'),$((vk / 1024)),$((gk / 1024))" >> "$raw"
        done < <(renderers)
        for c in $(cards); do echo "$label,$((i * INTERVAL)),card,${c##*/},$(card_line "$c" | tr ' ' ',')" >> "$raw"; done
        printf '\r  %s: %d/%d' "$label" "$i" "$n" >&2
    done
    echo >&2
}

summary() { # label
    awk -F, -v L="$1" '
        $1 == L && $3 != "card" { k = $3 " " $4; n[k]++; pss[k] += $5; cpu[k] += $6; vr[k] += $7; gt[k] += $8
                                  if (n[k] == 1) { first[k] = $5; firstt[k] = $2 } lastp[k] = $5; lastt[k] = $2; if ($5 > mx[k]) mx[k] = $5 }
        $1 == L && $3 == "card" { c = $4; cn[c]++; if ($5 != "-") { b[c] += $5; bn[c]++ } if ($6 != "-") { u[c] += $6; un[c]++ } if ($7 != "-") { w[c] += $7; wn[c]++ } }
        END {
            printf "  %-22s %9s %9s %9s %8s %9s %9s\n", "renderer (pid kind)", "RAM avg", "RAM max", "growth", "CPU avg", "VRAM avg", "GTT avg"
            for (k in n) {
                mins = (lastt[k] - firstt[k]) / 60; g = mins > 0 ? (lastp[k] - first[k]) / mins : 0
                printf "  %-22s %7.0f M %7.0f M %+6.1f M/min %6.1f %% %7.0f M %7.0f M\n", k, pss[k]/n[k], mx[k], g, cpu[k]/n[k], vr[k]/n[k], gt[k]/n[k]
            }
            for (c in cn) printf "  GPU %-6s busy %s %%   VRAM used (whole card) %s MiB   power %s W\n", c,
                bn[c] ? sprintf("%.0f", b[c]/bn[c]) : "n/a", un[c] ? sprintf("%.0f", u[c]/un[c]) : "n/a", wn[c] ? sprintf("%.1f", w[c]/wn[c]) : "n/a"
        }' "$raw"
}

# ---------- report ----------
say "Mural report: about $(( (SAMPLES * INTERVAL + 45) / 60 )) minutes. Leave the desktop idle (no fullscreen apps)."
{
    echo "Mural report $(date '+%Y-%m-%d %H:%M %Z')"

    section "System"
    grep -E '^(PRETTY_NAME|BUILD_ID)=' /etc/os-release
    echo "kernel: $(uname -r)"
    echo "session: ${XDG_SESSION_TYPE:-?} / ${XDG_CURRENT_DESKTOP:-?}"
    plasmashell --version 2>/dev/null
    echo "CPU: $(awk -F: '/model name/{print $2; exit}' /proc/cpuinfo | sed 's/^ *//') ($(nproc) threads)"
    awk '/MemTotal|MemAvailable/{printf "%s %.1f GiB\n", $1, $2/1048576}' /proc/meminfo
    echo; echo "Screens:"
    if have kscreen-doctor; then kscreen-doctor -o 2>/dev/null | sed 's/\x1b\[[0-9;]*m//g' | grep -E 'Output:|Modes:|Geometry|Scale|enabled|connected' | head -30
    else for s in /sys/class/drm/card*-*/status; do [ "$(cat "$s")" = connected ] && echo "  $(basename "$(dirname "$s")"): $(head -1 "$(dirname "$s")/modes")"; done; fi

    section "GPU and drivers"
    lspci -nnk 2>/dev/null | grep -EA3 'VGA|3D|Display' | grep -v -i 'subsystem'
    for c in $(cards); do
        d=$c/device
        echo "${c##*/}: vendor $(cat "$d/vendor" 2>/dev/null) device $(cat "$d/device" 2>/dev/null) driver $(basename "$(readlink "$d/driver" 2>/dev/null)")" \
             "VRAM $(( $(cat "$d/mem_info_vram_total" 2>/dev/null || echo 0) / 1048576 )) MiB"
        [ -r "$d/vbios_version" ] && echo "  VBIOS $(cat "$d/vbios_version")"
    done
    echo; echo "Packages:"
    pacman -Q mural mural-git mesa vulkan-radeon lib32-vulkan-radeon libva-mesa-driver vulkan-icd-loader linux-firmware \
              linux-firmware-amdgpu ffmpeg mpv qt6-base qt6-wayland plasma-workspace nvidia-utils 2>/dev/null
    pacman -Qq | grep -E '^linux-cachyos' | head -5 | xargs -r pacman -Q 2>/dev/null
    echo; echo "Vulkan:"
    if have vulkaninfo; then
        vulkaninfo --summary 2>/dev/null | grep -E 'deviceName|driverName|driverInfo|apiVersion|deviceType' | head -12
        echo "  video extensions:"; vulkaninfo 2>/dev/null | grep -oE 'VK_KHR_video_[a-z0-9_]+' | sort -u | sed 's/^/    /'
        echo "  queue families with video:"; vulkaninfo 2>/dev/null | grep -E 'queueFlags' | grep -i video | sort | uniq -c | sed 's/^/   /'
    else echo "  (vulkan-tools not installed)"; fi
    echo; echo "VA-API:"
    if have vainfo; then vainfo 2>&1 | grep -E 'Driver version|VAProfile(H264|HEVC|AV1|VP9).*VAEntrypointVLD' | sed 's/^/  /'
    else echo "  (libva-utils not installed)"; fi
    echo "env: RADV_PERFTEST=${RADV_PERFTEST:-} RADV_DEBUG=${RADV_DEBUG:-} AMD_VULKAN_ICD=${AMD_VULKAN_ICD:-} LIBVA_DRIVER_NAME=${LIBVA_DRIVER_NAME:-}"

    section "Mural status"
    muralctl status 2>&1
    echo; echo "Mural settings (~/.config/mural/mural.conf, keys and cookies removed):"
    grep -viE 'key|token|cookie|session|password' "$HOME/.config/mural/mural.conf" 2>/dev/null | sed 's/^/  /'
    echo; echo "Per-screen Mural settings (Plasma):"
    awk '/^\[/{show = ($0 ~ /Wallpaper\]\[io.github.hythamjurdi.mural\]/)} show' \
        "$HOME/.config/plasma-org.kde.plasma.desktop-appletsrc" 2>/dev/null | grep -viE 'key|token' | sed 's/^/  /'

    section "Renderers right now"
    while read -r pid kind; do
        tree=$(tree_of "$pid")
        echo "pid $pid ($kind): $(tr '\0' ' ' < /proc/$pid/cmdline | cut -c1-400)"
        echo "  processes: $(echo $tree | wc -w), threads: $(ls /proc/$pid/task | wc -l), PSS $(( $(pss_kb $tree) / 1024 )) MiB"
        read -r vk gk < <(vram_kb $tree); echo "  VRAM $((vk / 1024)) MiB, GTT $((gk / 1024)) MiB (from fdinfo)"
        echo "  largest mappings:"; mem_breakdown "$pid"
    done < <(renderers)
    echo "plasmashell PSS: $(( $(pss_kb $(pgrep -x plasmashell)) / 1024 )) MiB"
} > "$out" 2>&1

if [ -z "$(renderers)" ]; then
    say "No wallpaper renderer is running (stopped, paused by a fullscreen app, or image wallpapers)."
    say "Close fullscreen apps and set a video/scene/web wallpaper, then run this again."
    echo "NOTE: no renderer was running when measuring started." >> "$out"
fi
say "Measuring the running wallpapers..."
sample_block running "$SAMPLES"

# Pause test, unless a wallpaper is already paused or stopped by the user
paused_already=$(busctl --user --json=short call io.github.hythamjurdi.Mural /Mural io.github.hythamjurdi.Mural Status 2>/dev/null \
                 | grep -oE '\\"state\\":\\"(paused|stopped)\\"' | head -1)
if [ -z "$paused_already" ]; then
    say "Pausing the wallpapers for 20 seconds to measure a paused wallpaper..."
    muralctl pause >/dev/null 2>&1; sleep 3
    sample_block paused 4
    muralctl resume >/dev/null 2>&1
    say "Wallpapers resumed."
fi

{
    section "Summary while playing ($((SAMPLES * INTERVAL)) s)"
    summary running
    if grep -q '^paused,' "$raw"; then section "Summary while paused (20 s)"; summary paused; fi

    section "Mural diagnostics (muralctl diag)"
    muralctl diag 2>&1 | head -400

    section "Plasma / KWin log lines (this boot)"
    journalctl --user -b --no-pager -o cat 2>/dev/null | grep -iE 'mural|waylandcompositor|dmabuf|radv|amdgpu|vk_|vulkan' | tail -60

    section "Raw samples (label,t,pid,kind,pss_MiB,cpu_pct,vram_MiB,gtt_MiB | label,t,card,name,busy_pct,vram_used_MiB,power_W)"
    cat "$raw"
} >> "$out" 2>&1

# privacy: home folder, user name, host name
host=$(cat /proc/sys/kernel/hostname)
me=${USER:-$(id -un)}
sed -i -e "s|$HOME|~|g" -e "s|\b$me\b|user|g" -e "s|\b$host\b|host|g" "$out"

say ""
say "Done: $out"
say "Send that file back. (It contains no passwords or keys; your folder, user and computer names are replaced.)"
