#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Puts the test music, books and videos (tools/builds.py extras) into the site. They
# are a prerelease's file, so the repository stays small.
set -eu
cd "$(dirname "$0")/.."
tag=test-files-261231
# the checksum of the page's file of 261223b, which this one begins with
start=d8c7faac5a5a1e5e625b4b39be474911a8eb9ed6f32dfb103bff03ce7e8f0815
sum=6da25fc8f6a765a687e9087e7d5f674e9ee3fdbe7e6e2334392f1058e6b7153f
mkdir -p build/packages
rm -rf build/packages/test-files
mkdir build/packages/test-files
curl -fsSL -o build/packages/$tag.tar \
    "https://github.com/jaydens-tasty-slop/shamrock/releases/download/$tag/shamrock-$tag.tar"
echo "$sum  build/packages/$tag.tar" | sha256sum -c
tar -xf build/packages/$tag.tar -C build/packages/test-files
python3 tools/builds.py extras build/packages/test-files --start $start
