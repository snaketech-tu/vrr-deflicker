#!/bin/bash
# Runs every test. From the repository root: bash tests/run.sh
#   1. unit tests of the portable logic (any C++17 compiler)
#   2. driver interface declarations vs. the vendors' SDK headers (downloads them)
#   3. end-to-end run of the real exe under Wine against mock drivers
set -eu
cd "$(dirname "$0")/.."
echo "### unit tests"
unit=$(mktemp)   # outside the tree, which may sit on a no-exec mount
g++ -std=c++17 -Wall -Wextra -o "$unit" tests/core_test.cpp
"$unit"
rm -f "$unit"
echo "### vendor header check"
bash tests/abi_check.sh
echo "### build"
sh build.sh
echo "### end-to-end under Wine"
bash tests/wine_test.sh
