#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# esp_idf_build.sh [--all-hot] PROJECT TARGET BUILD_DIR [idf.py options...]
#
# Builds one of this repository's ESP-IDF projects for a target, as CI does and as AGENTS.md asks after a change the
# board compiles: from a fresh build folder, with ldgen's mapping check on (LDGEN_CHECK_MAPPING=1: a mapping entry it
# can't find, such as an object renamed away from iram.lf.in, stops the build) and the sdkconfig kept in the build
# folder. The output goes to BUILD_DIR.log too. Then idf_check.py checks the build: no warnings in Lampwork's own
# sources, and the engine's hot code in IRAM (with --all-hot, all of it linked). It never flashes.
#
# Run it from anywhere, with ESP-IDF's environment set up (. "$IDF_PATH/export.sh"). For example, from the checkout:
#   tools/ci/esp_idf_build.sh --all-hot examples/esp32/bench esp32p4 build/bench-esp32p4
#   tools/ci/esp_idf_build.sh components/lampwork_esp32/test_apps/spin esp32p4 build/spin-minimal-esp32p4 \
#       -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.ci.minimal"
# The ESP32-S31 is a preview target in ESP-IDF 6.2: for esp32s31 the script adds --preview.
set -eu -o pipefail

all_hot=""
if [ "${1-}" = --all-hot ]; then
    all_hot=--all-hot
    shift
fi
if [ $# -lt 3 ]; then
    echo "usage: $0 [--all-hot] PROJECT TARGET BUILD_DIR [idf.py options...]" >&2
    exit 2
fi
project=$1
target=$2
build=$3
shift 3
here=$(cd "$(dirname "$0")" && pwd)
preview=""
if [ "$target" = esp32s31 ]; then
    preview=--preview
fi

rm -rf "$build"
mkdir -p "$build"
build=$(cd "$build" && pwd)
log=$build.log
export LDGEN_CHECK_MAPPING=1
echo "== $project for $target, in $build"
idf.py ${preview:+"$preview"} -C "$project" -B "$build" -D SDKCONFIG="$build/sdkconfig" "$@" set-target "$target" 2>&1 |
    tee "$log"
idf.py ${preview:+"$preview"} -C "$project" -B "$build" -D SDKCONFIG="$build/sdkconfig" "$@" build 2>&1 | tee -a "$log"
python3 "$here/idf_check.py" ${all_hot:+"$all_hot"} --log "$log" "$build"
