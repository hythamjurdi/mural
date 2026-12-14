#!/bin/bash
# Takes the README screenshots into docs/screenshots/ with Spectacle.
# The Mural app pages are captured by themselves; for the desktop, the right-click menu and
# the Plasma settings the script tells you what to show, then captures after a countdown.
set -u
here="$(cd "$(dirname "$0")/.." && pwd)"
out="$here/docs/screenshots"
mkdir -p "$out"
command -v spectacle >/dev/null || { echo "Spectacle is needed: sudo pacman -S spectacle"; exit 1; }
if pgrep -x mural >/dev/null; then
    echo "Close the Mural app first (it is open), then run this again."; exit 1
fi

shot() { # mode file delay-ms   (mode: a = active window, m = monitor under the mouse)
    spectacle -b -n -"$1" -d "$3" -o "$out/$2" >/dev/null 2>&1
    [ -s "$out/$2" ] && echo "  saved $2" || echo "  ! $2 was not saved"
}

echo "1/4  Mural app pages (don't touch anything for about 40 seconds)"
for page in browse library monitor settings; do
    mural --page "$page" >/dev/null 2>&1 &
    pid=$!
    sleep 8            # window up, Workshop thumbnails loaded
    shot a "app-$page.png" 0
    kill "$pid" 2>/dev/null; wait "$pid" 2>/dev/null
    sleep 1
done

echo
echo "2/4  Desktop: minimise windows so the wallpaper shows (Meta+D) on the screen you want."
read -rp "     Put the mouse on that screen and press Enter; capture in 5 s... "
shot m desktop.png 5000

echo
echo "3/4  Right-click menu: after Enter you have 6 s to right-click empty desktop. Leave the menu open."
read -rp "     Press Enter... "
shot m menu.png 6000

echo
echo "4/4  Plasma settings: right-click desktop → Desktop and Wallpaper… (Mural selected), make that window active."
read -rp "     Press Enter; capture of the active window in 5 s... "
shot a plasma-settings.png 5000

echo
echo "Done. Screenshots are in docs/screenshots/ — tell Claude, who will check and trim them."
