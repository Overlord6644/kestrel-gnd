#!/bin/bash
# Brings this branch onto gehee's latest next: fetch, rebase, build, test.
#   wyvern/update.sh [upstream remote, default origin]
# Stops on a conflict and names the files (wyvern/HOOKS.md says what ours
# there does); then: fix, git add, git rebase --continue, and run it again.
set -e
cd "$(git rev-parse --show-toplevel)"
UP=${1:-origin}
if ! git diff --quiet || ! git diff --cached --quiet; then
	echo "update: uncommitted changes here: commit or stash them first"
	exit 1
fi
git fetch -q "$UP" next
old_base=$(git merge-base HEAD "$UP/next")
echo "update: gehee's next: $(git rev-list --count "$old_base..$UP/next") new commits"
# his changes to the files we hook into: the places to look at first
hooked=$(git diff --name-only "$old_base" "$UP/next" -- $(git diff --name-only --diff-filter=M "$old_base" HEAD -- . ':!wyvern'))
[ -n "$hooked" ] && { echo "update: he changed files we hook into:"; echo "$hooked" | sed 's/^/  /'; }
if ! git rebase "$UP/next"; then
	echo "update: conflicts in:"
	git diff --name-only --diff-filter=U | sed 's/^/  /'
	echo "update: fix them, git add, git rebase --continue, then run this again"
	exit 1
fi
mkdir -p .local; B=.local/wyvern-test
cmake -S . -B "$B" -DKESTREL_TESTS=ON > "$B.cfg.log" 2>&1 || { tail -20 "$B.cfg.log"; exit 1; }
cmake --build "$B" -j"$(nproc)" -- -k > "$B.build.log" 2>&1 || echo "update: some targets did not build (see $B.build.log)"
(cd "$B" && ctest -j"$(nproc)" --output-on-failure) | tail -15
echo "update: now on $(git log --oneline -1 "$UP/next")"
