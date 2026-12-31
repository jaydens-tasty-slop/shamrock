#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Puts the dev builds that tools/dev_releases.sh keeps into the site, each with the
# address of its source: all six players' packages take some 280 MB, and a Pages
# site 1 GB. Needs gh, and GH_TOKEN on GitHub.
set -eu
cd "$(dirname "$0")/.."
repo=jaydens-tasty-slop/shamrock
mkdir -p build/packages
tools/dev_releases.sh kept > build/dev-tags
while read -r tag; do
    version=${tag#dev-}
    source=shamrock-dev-source-$version.tar.xz
    rm -rf "build/packages/$tag"
    # every player's package, without the source (large, and only linked to). A
    # release without it says in its notes how to get it: then the link goes there
    gh release view "$tag" --repo "$repo" --json assets --jq '.assets[].name' > build/dev-assets
    address=https://github.com/$repo/releases/tag/$tag
    grep -q "^$source\$" build/dev-assets &&
        address=https://github.com/$repo/releases/download/$tag/$source
    grep -v "^$source\$" build/dev-assets > build/dev-packages
    while read -r package; do
        gh release download "$tag" --repo "$repo" --dir "build/packages/$tag" \
            --pattern "$package" < /dev/null
    done < build/dev-packages
    python3 tools/builds.py add --dev \
        --source "$address" \
        "build/packages/$tag"/*.tar.xz
done < build/dev-tags
