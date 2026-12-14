#!/bin/bash
# Builds the release tarball mural-VERSION.tar.xz: the project plus the scene renderer's
# third-party sources (third_party/scene-deps), so packages build without network access
# (openSUSE Build Service, Fedora, Debian). Usage: scripts/make-dist.sh [output-folder]
set -euo pipefail
src="$(cd "$(dirname "$0")/.." && pwd)"
out="$(realpath -m "${1:-$src/dist}")"
ver=$(sed -n 's/^project(mural VERSION \([0-9.]*\).*/\1/p' "$src/CMakeLists.txt")
name="mural-$ver"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/$name" "$out"

# project files: what git tracks when this is a git checkout, else the folder minus local stuff
if git -C "$src" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
    git -C "$src" ls-files -z --cached --others --exclude-standard | (cd "$src" && xargs -0 cp --parents -t "$work/$name")
else
    tar -C "$src" --exclude=./build --exclude=./build-v --exclude=./dist --exclude=./.git \
        --exclude='./packaging/arch/src' --exclude='./packaging/arch/pkg' --exclude='./packaging/arch/scene-deps' \
        --exclude='./packaging/arch/*.pkg.tar.*' --exclude='./third_party/scene-renderer/deps' \
        --exclude='./Claude outputs' --exclude=./.mural-diag --exclude=./docs/screenshots -cf - . | tar -C "$work/$name" -xf -
fi
rm -rf "$work/$name/docs/screenshots"

# pinned third-party sources (reuses an existing download when there is one)
deps="$work/$name/third_party/scene-deps"
for have in "$src/third_party/scene-deps" "$src/packaging/arch/scene-deps" "$src/third_party/scene-renderer/deps"; do
    if [ -d "$have/glslang" ]; then mkdir -p "$deps" && cp -a "$have"/. "$deps"/; break; fi
done
"$src/scripts/fetch-scene-deps.sh" "$deps" >/dev/null

tar -C "$work" --sort=name --owner=0 --group=0 --numeric-owner --mtime="@${SOURCE_DATE_EPOCH:-$(date +%s)}" \
    -cJf "$out/$name.tar.xz" "$name"
echo "$out/$name.tar.xz ($(du -h "$out/$name.tar.xz" | cut -f1))"
