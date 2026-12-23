#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Puts one player's package of a public release into the site:
# tools/fetch-release.sh VERSION PLAYER, e.g. d6e563558b-261222 yp3
set -e
cd "$(dirname "$0")/.."
name=rockbox-$2-$1.tar.xz
url=https://github.com/jaydens-tasty-slop/rockbox/releases/download/$1
mkdir -p build/packages
cd build/packages
curl -fsSLO "$url/$name"
curl -fsSLO "$url/$name.sha256"
sha256sum -c "$name.sha256"
cd ../..
python3 tools/builds.py add "build/packages/$name"
