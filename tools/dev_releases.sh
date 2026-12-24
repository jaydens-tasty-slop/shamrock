#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# The tags of the dev builds' prereleases, newest first: tools/dev_releases.sh kept
# says which stay, the newest two and any older one with a player's last package;
# tools/dev_releases.sh old the others. Needs gh, and GH_TOKEN on GitHub.
set -eu
gh api "repos/jaydens-tasty-slop/shamrock/releases?per_page=100" --jq '
    [.[] | select(.prerelease and (.draft | not) and (.tag_name | startswith("dev-")))]
    | sort_by(.published_at) | reverse
    | reduce .[] as $r ({n: 0, players: [], kept: [], old: []};
        [$r.assets[].name | capture("^shamrock-dev-(?<p>.+)-[0-9a-f]+-[0-9]+[.]tar[.]xz$").p
            | select(. != "source")] as $p
        | .[if .n < 2 or $p - .players != [] then "kept" else "old" end] += [$r.tag_name]
        | .n += 1 | .players += $p)
    | .'"$1"'[]'
