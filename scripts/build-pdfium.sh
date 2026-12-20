#!/usr/bin/env bash
#
# Fetch the pinned PDFium sources and build the static library used by the
# offline-pdf-worker process. All fetched sources and build outputs stay under
# the ignored build/ directory.

set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd -- "${SCRIPT_DIR}/.." && pwd)"

# shellcheck source=scripts/pdfium-pin.sh
source "${SCRIPT_DIR}/pdfium-pin.sh"

BUILD_ROOT="${REPO_ROOT}/build"
DEPOT_TOOLS_DIR="${BUILD_ROOT}/depot_tools"
SOURCE_ROOT="${BUILD_ROOT}/pdfium-src"
PDFIUM_ROOT="${SOURCE_ROOT}/pdfium"
OUT_DIR="${PDFIUM_ROOT}/out/offlinepdf"
STAGE_ROOT="${BUILD_ROOT}/pdfium"
GN_BIN="${PDFIUM_ROOT}/buildtools/linux64/gn"
NINJA_BIN="${PDFIUM_ROOT}/third_party/ninja/ninja"

for tool in git python3; do
    if ! command -v "${tool}" >/dev/null 2>&1; then
        echo "error: required tool '${tool}' was not found in PATH" >&2
        exit 1
    fi
done

mkdir -p "${BUILD_ROOT}"

if [[ ! -d "${DEPOT_TOOLS_DIR}/.git" ]]; then
    git clone "${DEPOT_TOOLS_REPOSITORY}" "${DEPOT_TOOLS_DIR}"
fi

if [[ -n "$(git -C "${DEPOT_TOOLS_DIR}" status --porcelain)" ]]; then
    echo "error: ${DEPOT_TOOLS_DIR} has local changes; refusing to continue" >&2
    exit 1
fi

if ! git -C "${DEPOT_TOOLS_DIR}" cat-file -e "${DEPOT_TOOLS_REVISION}^{commit}" 2>/dev/null; then
    git -C "${DEPOT_TOOLS_DIR}" fetch --depth 1 origin "${DEPOT_TOOLS_REVISION}"
fi
git -C "${DEPOT_TOOLS_DIR}" checkout --quiet --detach "${DEPOT_TOOLS_REVISION}"

export PATH="${DEPOT_TOOLS_DIR}:${PATH}"
export DEPOT_TOOLS_UPDATE=0

mkdir -p "${SOURCE_ROOT}"
cat > "${SOURCE_ROOT}/.gclient" <<'EOF'
solutions = [
  {
    "name": "pdfium",
    "url": "https://pdfium.googlesource.com/pdfium.git",
    "deps_file": "DEPS",
    "managed": False,
    "custom_deps": {},
    "custom_vars": {
      "checkout_configuration": "minimal",
    },
  },
]
EOF

(
    cd "${SOURCE_ROOT}"
    gclient sync --no-history --shallow --revision "pdfium@${PDFIUM_REVISION}"
)

ACTUAL_REVISION="$(git -C "${PDFIUM_ROOT}" rev-parse HEAD)"
if [[ "${ACTUAL_REVISION}" != "${PDFIUM_REVISION}" ]]; then
    echo "error: PDFium checkout is at ${ACTUAL_REVISION}, expected ${PDFIUM_REVISION}" >&2
    exit 1
fi

if [[ -n "$(git -C "${PDFIUM_ROOT}" status --porcelain)" ]]; then
    echo "error: ${PDFIUM_ROOT} has local changes; refusing to build" >&2
    exit 1
fi

if [[ ! -x "${GN_BIN}" || ! -x "${NINJA_BIN}" ]]; then
    echo "error: bundled GN or Ninja tool is missing from the PDFium checkout" >&2
    exit 1
fi

mkdir -p "${OUT_DIR}"
cat > "${OUT_DIR}/args.gn" <<'EOF'
# Pinned build configuration for offline-pdf-worker.
#
# Compile with the bundled Chromium Clang, but use the host libstdc++ ABI and
# GNU ld instead of Chromium's custom libc++, sysroot, LLD, GLib, or allocator
# shims so the static archive links cleanly into the Qt worker.
is_debug = false
use_remoteexec = false
pdf_is_standalone = true
pdf_is_complete_lib = true
is_component_build = false
pdf_enable_v8 = false
pdf_enable_xfa = false
pdf_use_skia = false
pdf_enable_fontations = false
pdf_enable_brotli = false
use_sysroot = false
clang_use_chrome_plugins = false
symbol_level = 1
use_custom_libcxx = false
use_custom_libcxx_for_host = false
use_lld = false
use_glib = false
pdf_use_partition_alloc = false
use_safe_libstdcxx = false
EOF

(
    cd "${PDFIUM_ROOT}"
    "${GN_BIN}" gen "${OUT_DIR}"
)

if grep -R -q --include='*.ninja' -- '--crel' "${OUT_DIR}"; then
    echo "error: generated build files contain unsupported CREL flags" >&2
    exit 1
fi

"${NINJA_BIN}" -C "${OUT_DIR}" pdfium

rm -rf "${STAGE_ROOT}"
mkdir -p "${STAGE_ROOT}/include" "${STAGE_ROOT}/lib"
cp "${PDFIUM_ROOT}"/public/*.h "${STAGE_ROOT}/include/"
cp "${OUT_DIR}/obj/libpdfium.a" "${STAGE_ROOT}/lib/libpdfium.a"

ARCHIVE_SHA256="$(sha256sum "${STAGE_ROOT}/lib/libpdfium.a" | awk '{print $1}')"
cat > "${STAGE_ROOT}/BUILD_INFO.txt" <<EOF
pdfium_revision=${PDFIUM_REVISION}
depot_tools_revision=${DEPOT_TOOLS_REVISION}
gn_out_dir=build/pdfium-src/pdfium/out/offlinepdf
archive_sha256=${ARCHIVE_SHA256}
EOF

echo "Built PDFium ${PDFIUM_REVISION}"
echo "Staged library: ${STAGE_ROOT}/lib/libpdfium.a"
echo "Staged headers: ${STAGE_ROOT}/include"
