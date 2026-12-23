#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Publishes a dev build (tools/dev_build.py) as a prerelease of this repository,
# the package with the archive of its exact source, and has the site take it up:
# tools/publish_dev.sh VERSION [--yes]. Without --yes it only says what it would
# do. The prereleases past the newest KEEP go, with their tags.
set -eu
cd "$(dirname "$0")/.."
KEEP=10
repo=jaydens-tasty-slop/shamrock
version=$1
dir=build/dev/$version
source=$dir/shamrock-dev-source-$version.tar.xz
do=echo
[ "${2:-}" = --yes ] && do=

[ -f "$source" ] || { echo "no $source" >&2; exit 1; }
set --
for p in "$dir"/shamrock-dev-*.tar.xz; do
    [ "$p" = "$source" ] || set -- "$@" "$p"
done
[ $# -gt 0 ] || { echo "no package in $dir" >&2; exit 1; }
of() { tar -xOf "$package" MANIFEST | sed -n "s/^$1=//p"; }
package=$1
[ "$(of version)" = "$version" ] || { echo "$package isn't $version" >&2; exit 1; }
# the commit the archive says it is
[ "$(xz -dc "$source" | git get-tar-commit-id)" = "$(of commit)" ] ||
    { echo "$source isn't of $(of commit)" >&2; exit 1; }

$do gh release create "dev-$version" "$@" "$source" --repo "$repo" --prerelease \
    --title "Emulator only, don't flash: $version" \
    --notes "Rockbox dev build for https://jaydens-tasty-slop.github.io/shamrock/, not for a player: don't flash it.
Branch $(of branch), commit $(of commit). $(basename "$source") is its exact source."
gh release list --repo "$repo" --limit 200 --json tagName,isPrerelease,createdAt,publishedAt \
    --jq '[.[] | select(.isPrerelease and (.tagName | startswith("dev-")))]
          | sort_by(.publishedAt) | reverse | .['$KEEP':][].tagName' |
while read -r tag; do
    $do gh release delete "$tag" --repo "$repo" --cleanup-tag --yes
done
$do gh workflow run pages.yml --repo "$repo"
