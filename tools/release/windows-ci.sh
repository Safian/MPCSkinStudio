#!/bin/bash
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
# Usage: tools/release/windows-ci.sh TAG [FLUTTER_VERSION]
# Builds the Windows x64 package of TAG on GitHub Actions, adds it to the release of TAG, and removes
# the temporary ci/windows-<tag> branch. The release must exist. No workflow stays in the repository.
set -euo pipefail

[[ $# -ge 1 && "$1" != --help ]] || { sed -n 4,6p "$0"; exit 1; }
tag=$1
version=${2:-$(flutter --version | awk 'NR==1{print $2}')}
root=$(cd "$(dirname "$0")/../.." && pwd)
branch=ci/windows-${tag#v}
work=$(mktemp -d)
cleanup() {
    git -C "$root" worktree remove --force "$work/tree" 2>/dev/null || true
    git -C "$root" branch -qD "$branch" 2>/dev/null || true
    rm -rf "$work"
}
trap cleanup EXIT

git -C "$root" worktree add -q -b "$branch" "$work/tree" "$tag"
mkdir -p "$work/tree/.github/workflows"
sed -e "s#@BRANCH@#$branch#g" -e "s#@TAG@#$tag#g" -e "s#@FLUTTER@#$version#g" \
    "$root/tools/release/windows-release.yml.in" >"$work/tree/.github/workflows/windows-release.yml"
git -C "$work/tree" add .github
git -C "$work/tree" commit -qm "ci: one-off Windows package build for $tag"
git -C "$work/tree" push -q origin "$branch"

repo=$(cd "$root" && gh repo view --json nameWithOwner -q .nameWithOwner)
commit=$(git -C "$work/tree" rev-parse HEAD)
run=
for _ in $(seq 30); do
    sleep 10
    run=$(gh run list -R "$repo" --commit "$commit" --json databaseId -q '.[0].databaseId')
    [[ -n "$run" ]] && break
done
[[ -n "$run" ]] || { echo "No run started; branch $branch is still on origin" >&2; exit 1; }
# A failed run keeps the remote branch, so it can be fixed and pushed again.
gh run watch "$run" -R "$repo" --interval 30 --exit-status >/dev/null
git -C "$root" push -q origin --delete "$branch"
echo "Windows package added to release $tag (run $run)"
