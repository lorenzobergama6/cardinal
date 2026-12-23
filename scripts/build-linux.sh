#!/usr/bin/env bash
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
variant=desktop
case ${1:-} in
    desktop|cli) variant=$1; shift ;;
esac
tests=OFF
if [[ ${1:-} == test ]]; then tests=ON; shift; fi
if (( $# )) && [[ $1 != -* ]]; then
    echo "Usage: $0 [desktop|cli] [test] [CMake options...]" >&2
    exit 2
fi
gui=ON
if [[ $variant == cli ]]; then gui=OFF; fi
build="$root/build/linux-$variant"

cmake -S "$root" -B "$build" -DCARDINAL_INSTALLER=OFF "$@" -DCMAKE_BUILD_TYPE=Release \
    -DCARDINAL_BUILD_GUI="$gui" -DBUILD_TESTING="$tests"
cmake --build "$build" --parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-2}"
if [[ $tests == ON ]]; then
    ctest --test-dir "$build" --output-on-failure --no-tests=error
fi
cpack --config "$build/CPackConfig.cmake" -C Release
