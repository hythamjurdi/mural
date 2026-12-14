#!/bin/bash
# Uploads the current version of Mural to its openSUSE Build Service package, which then builds
# the Fedora and Debian packages. One-time setup is in docs/OBS.md.
#
#   scripts/obs-update.sh ~/obs/home:YOUR-OBS-NAME/mural
#
# The argument is the folder `osc checkout` made for the package.
set -euo pipefail
src="$(cd "$(dirname "$0")/.." && pwd)"
pkg="$(realpath "${1:?usage: obs-update.sh <osc checkout folder of the mural package>}")"
[ -d "$pkg/.osc" ] || { echo "$pkg is not an osc checkout (run: osc checkout home:YOU/mural)"; exit 1; }
command -v osc >/dev/null || { echo "Install osc first (Arch: sudo pacman -S osc)"; exit 1; }

ver=$(sed -n 's/^project(mural VERSION \([0-9.]*\).*/\1/p' "$src/CMakeLists.txt")
echo "Mural $ver"

(cd "$pkg" && osc update -q)
rm -f "$pkg"/mural-*.tar.xz
"$src/scripts/make-dist.sh" "$pkg"

date_spec=$(LC_ALL=C date '+%a %b %d %Y')
date_rfc=$(LC_ALL=C date -R)
for f in mural.spec mural.dsc debian.control debian.rules debian.changelog; do
    sed -e "s/@VERSION@/$ver/g" -e "s/@DATE@/$date_spec/g" -e "s/@RFCDATE@/$date_rfc/g" \
        "$src/packaging/obs/$f" > "$pkg/$f"
done

cd "$pkg"
osc addremove -q
osc commit -m "Mural $ver"
echo
echo "Uploaded. Build status: osc results   (or the package page on build.opensuse.org)"
