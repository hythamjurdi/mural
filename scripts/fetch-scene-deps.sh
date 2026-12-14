#!/bin/bash
# Downloads the third-party sources Mural's scene renderer builds against, at pinned versions.
#   scripts/fetch-scene-deps.sh <folder>
# packaging/arch/PKGBUILD runs this in prepare(); you only need it when building by hand.
set -euo pipefail
dest=${1:?usage: fetch-scene-deps.sh <folder>}
mkdir -p "$dest"
cd "$dest"

fetch() { # name git-url commit
    local name=$1 url=$2 commit=$3
    if [ -e "$name/.mural-commit" ] && [ "$(cat "$name/.mural-commit")" = "$commit" ]; then
        echo "$name: already there"
        return
    fi
    echo "$name: downloading ${commit:0:10}"
    rm -rf "$name.tmp"
    git init -q "$name.tmp"
    git -C "$name.tmp" fetch -q --depth 1 "$url" "$commit"
    git -C "$name.tmp" -c advice.detachedHead=false checkout -q FETCH_HEAD
    rm -rf "$name.tmp/.git" "$name"
    echo "$commit" > "$name.tmp/.mural-commit"
    mv "$name.tmp" "$name"
}

# Pinned versions
fetch glslang       https://github.com/KhronosGroup/glslang.git      e1b562a8bed273a02f30b59b66a5d499793cede5
fetch SPIRV-Reflect https://github.com/KhronosGroup/SPIRV-Reflect.git f3e261fda74ca81b44d1941931c6b7b5fe236d0e
fetch miniaudio     https://github.com/mackron/miniaudio.git         877ea4a7c2601c7b0f2a44e83dfac42e6470fea6
fetch nlohmann      https://github.com/nlohmann/json.git             55f93686c01528224f448c19128836e7df245f72
fetch quickjs       https://github.com/quickjs-ng/quickjs.git        d7215b0ad3fc2c562e8317fd9bca058fd4863804
echo "done: $dest"
