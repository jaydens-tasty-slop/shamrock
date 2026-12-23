#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Puts the test music and books (tools/builds.py extras) into the site. They
# are a prerelease's file, so the repository stays small.
set -eu
cd "$(dirname "$0")/.."
tag=test-files-261223
sum=dd6171664625d579f3da8b547d06286ad3c1a71064a7388ad5efe45c3fa5f0f2
mkdir -p build/packages
rm -rf build/packages/test-files
mkdir build/packages/test-files
curl -fsSL -o build/packages/$tag.tar \
    "https://github.com/jaydens-tasty-slop/shamrock/releases/download/$tag/shamrock-$tag.tar"
echo "$sum  build/packages/$tag.tar" | sha256sum -c
tar -xf build/packages/$tag.tar -C build/packages/test-files
python3 tools/builds.py extras build/packages/test-files
