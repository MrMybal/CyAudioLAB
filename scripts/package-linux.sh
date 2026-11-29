#!/usr/bin/env bash
set -euo pipefail

skip_build=false
if [[ ${1:-} == --skip-build ]]; then
    skip_build=true
    shift
fi

if (( $# < 3 || $# > 4 )); then
    echo "Usage: bash scripts/package-linux.sh [--skip-build] BUILD_DIR CYINSTALL OUTPUT [PREVIOUS_UPDATE_JSON]" >&2
    exit 2
fi
if [[ $(uname -s) != Linux || $(uname -m) != x86_64 ]]; then
    echo "Ce paquet doit être produit sous Linux x86_64." >&2
    exit 2
fi

project=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
build=$(realpath -e -- "$1")
engine=$(realpath -e -- "$2")
output=$(realpath -m -- "$3")
if [[ -d "$output" && -n $(find "$output" -mindepth 1 -maxdepth 1 -print -quit) ]]; then
    echo "Le dossier de sortie doit être vide." >&2
    exit 2
fi
manifest="$project/.cyinstaller/cyinstaller-release.json"
version=$(sed -n 's/^CMAKE_PROJECT_VERSION:STATIC=\([0-9]\+\.[0-9]\+\.[0-9]\+\)$/\1/p' "$build/CMakeCache.txt")
if [[ -z "$version" || ! -x "$engine" || ! -x "$(dirname -- "$engine")/cyinstall-ui" ]]; then
    echo "Vérifiez la version du build CMake et la présence de cyinstall et cyinstall-ui." >&2
    exit 2
fi

"$engine" manifest validate "$manifest"
if [[ $skip_build == false ]]; then
    cmake --build "$build" --config Release --target CyAudioLab
fi
payload=$(mktemp -d "$build/cyaudiolab-payload.XXXXXXXX")
staging=$(mktemp -d "$build/cyaudiolab-release.XXXXXXXX")
trap 'rm -rf -- "$payload" "$staging"' EXIT
cmake --install "$build" --config Release --component Desktop --prefix "$payload"

# The ZIP stores regular files. Keep each loader name from an SDK symlink chain.
for library in "$payload"/lib/*.so*; do
    if [[ -L "$library" ]]; then
        cp -L -- "$library" "$library.regular"
        mv -T -- "$library.regular" "$library"
    fi
done

arguments=(release --manifest "$manifest" --changelog "$project/CHANGELOG.md" --app-dir "$payload"
    --version "$version" --out "$staging" --platform linux-x64 --no-websetup)
if (( $# == 4 )); then
    arguments+=(--previous "$(realpath -e -- "$4")")
fi
"$engine" "${arguments[@]}"
mkdir -p -- "$output"
cp -a -- "$staging/." "$output/"
