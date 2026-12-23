#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Puts the newest dev builds (tools/publish_dev.sh's prereleases) into the site,
# each with the address of its source. Needs gh, and GH_TOKEN on GitHub.
set -eu
cd "$(dirname "$0")/.."
KEEP=3          # all six players' packages take some 280 MB, and a Pages site 1 GB
repo=jaydens-tasty-slop/shamrock
mkdir -p build/packages
gh release list --repo "$repo" --limit 200 --json tagName,isPrerelease,publishedAt \
    --jq '[.[] | select(.isPrerelease and (.tagName | startswith("dev-")))]
          | sort_by(.publishedAt) | reverse | .[:'$KEEP'][].tagName' > build/dev-tags
while read -r tag; do
    version=${tag#dev-}
    source=shamrock-dev-source-$version.tar.xz
    rm -rf "build/packages/$tag"
    # every player's package, without the source (large, and only linked to)
    gh release view "$tag" --repo "$repo" --json assets --jq '.assets[].name' |
    grep -v "^$source\$" > build/dev-packages
    while read -r package; do
        gh release download "$tag" --repo "$repo" --dir "build/packages/$tag" \
            --pattern "$package" < /dev/null
    done < build/dev-packages
    python3 tools/builds.py add --dev \
        --source "https://github.com/$repo/releases/download/$tag/$source" \
        "build/packages/$tag"/*.tar.xz
done < build/dev-tags
