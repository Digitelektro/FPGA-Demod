#!/usr/bin/env bash
set -euo pipefail

host_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
satdump_source="$host_dir/external/SatDump"
build_root="${FPGA_DEMOD_BUILD_DIR:-$host_dir/build}"
build_type="${CMAKE_BUILD_TYPE:-Release}"
build_jobs="${CMAKE_BUILD_PARALLEL_LEVEL:-$(nproc 2>/dev/null || sysctl -n hw.logicalcpu 2>/dev/null || printf '1')}"

configure_only=false
if [[ "${1:-}" == --configure-only ]]; then
    configure_only=true
    shift
fi

if [[ ! -f "$satdump_source/CMakeLists.txt" ]]; then
    printf '%s\n' 'SatDump is missing. Run git submodule update --init --recursive.' >&2
    exit 1
fi

mkdir -p "$build_root"
build_root="$(cd -- "$build_root" && pwd)"
driver_build="$build_root/libfpga_demod"
driver_stage="$build_root/driver-stage"
satdump_build="$build_root/satdump"

cmake -S "$host_dir/libfpga_demod" -B "$driver_build" \
    -DCMAKE_BUILD_TYPE="$build_type" \
    -DCMAKE_INSTALL_LIBDIR=lib \
    -DFPGA_DEMOD_BUILD_TOOLS=OFF
cmake --build "$driver_build" --config "$build_type" --parallel "$build_jobs"
cmake --install "$driver_build" --config "$build_type" --prefix "$driver_stage"

cmake -S "$satdump_source" -B "$satdump_build" \
    -DCMAKE_BUILD_TYPE="$build_type" \
    -DEXTERNAL_PLUGINS="$host_dir/satdump-fpga-demod" \
    -Dfpga_demod_DIR="$driver_stage/lib/cmake/fpga_demod" \
    "$@"

if [[ "$configure_only" == false ]]; then
    cmake --build "$satdump_build" --config "$build_type" --parallel "$build_jobs"
fi
