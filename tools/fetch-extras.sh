#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Puts the test music and books (tools/builds.py extras) into the site. They
# are a prerelease's file, so the repository stays small.
set -eu
cd "$(dirname "$0")/.."
tag=test-files-261223b
sum=503081afe0a722febdbbaaab9dde62c0fc4af080bdea001fe60650c2514eaf70
mkdir -p build/packages
rm -rf build/packages/test-files
mkdir build/packages/test-files
curl -fsSL -o build/packages/$tag.tar \
    "https://github.com/jaydens-tasty-slop/shamrock/releases/download/$tag/shamrock-$tag.tar"
echo "$sum  build/packages/$tag.tar" | sha256sum -c
tar -xf build/packages/$tag.tar -C build/packages/test-files
python3 tools/builds.py extras build/packages/test-files
