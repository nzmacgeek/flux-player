#!/usr/bin/env bash
# Build this package from source: fetch the pinned flux-os SDK source (deps.lock), build the SDK,
# compile and link the programs, and pack and sign the package into out/.
#
#   ./build.sh
#
#   FLUX_OS=<flux-os checkout>  build against that tree instead of the pinned commit
#   PKG_SEED=<seed file>        sign with another key (default: the SDK's development key)
#   CC=..., LD=...              toolchain (default: clang, ld.lld)
set -euo pipefail
cd "$(dirname "$0")"

sdk="${FLUX_OS:-}"
if [[ -z "${sdk}" ]]; then
    read -r url commit < <(awk '$1 == "sdk" {print $2, $3}' deps.lock)
    [[ "${commit:-}" =~ ^([0-9a-f]{40}|[0-9a-f]{64})$ ]] || { echo "error: deps.lock has no pinned sdk line" >&2; exit 1; }
    sdk="$PWD/.deps/sdk"
    if [[ ! -d "${sdk}/.git" || "$(git -C "${sdk}" rev-parse HEAD 2>/dev/null)" != "${commit}" ]]; then
        rm -rf "${sdk}"
        format=sha1
        [[ ${#commit} == 64 ]] && format=sha256
        git init -q --object-format="${format}" "${sdk}"
        git -C "${sdk}" fetch -q --depth 1 "${url}" "${commit}"
        git -C "${sdk}" -c advice.detachedHead=false checkout -q --detach FETCH_HEAD
    fi
fi
sdk="$(cd "${sdk}" && pwd)"

tools=(CC="${CC:-clang}" LD="${LD:-ld.lld}")
make --no-print-directory -C "${sdk}" sdk "${tools[@]}"
python3 -I "${sdk}/tools/sdk/flux_build.py" --pkg . --sdk "${sdk}/build/sdk" --out out \
    --cc "${CC:-clang}" --ld "${LD:-ld.lld}" --seed "${PKG_SEED:-${sdk}/packages/dev-vendor.seed}"
