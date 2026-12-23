#!/usr/bin/env bash
# Writes dist/content.txt, the list the game reads to find updates.
#   release-manifest.sh <dist dir> <release tag>
set -euo pipefail
cd "$(dirname "$0")/.."
shopt -s nullglob
dist="$1"
tag="$2"
out="${dist}/content.txt"
version="$(sed -nE 's/^project\(reeot VERSION ([0-9.]+).*/\1/p' CMakeLists.txt)"
built="$(git log -1 --format=%ct)"

entry() {
    local kind="$1" key="$2" file="$3"
    printf '%s\t%s\t%s\t%s\t%s\n' "${kind}" "${key}" "$(basename "${file}")" \
        "$(wc -c <"${file}" | tr -d ' ')" "$(sha256sum "${file}" | cut -d' ' -f1)"
}

{
    printf 'reeot-content\t1\n'
    printf 'tag\t%s\n' "${tag}"
    printf 'version\t%s\n' "${version}"
    printf 'built\t%s\n' "${built}"
    for f in "${dist}"/*-win-amd64.zip; do entry app win-amd64 "$f"; done
    for f in "${dist}"/*-mac-arm64.zip; do entry app mac-arm64 "$f"; done
    for f in "${dist}"/*.AppImage; do entry app linux-amd64 "$f"; done
    for f in "${dist}"/*.pkz; do entry content "Data/custom/$(basename "$f")" "$f"; done
} >"${out}"
cat "${out}"
