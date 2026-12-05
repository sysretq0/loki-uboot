#!/bin/sh
# SPDX-License-Identifier: GPL-2.0+
# Install the repo's git hooks, from scripts/githooks/.
# Run once per clone:
#   ./scripts/setup-githooks.sh
#
# This copies scripts/githooks/commit-msg into .git/hooks/,
# where plain git runs it. After this, every new commit
# gets a Signed-off-by trailer appended, if it does not
# already have one. Existing commits are not rewritten.
#
# Note, in the Muse sandbox the git wrapper disables
# hooks by default (core.hooksPath=/dev/null), and moves
# .git/hooks aside. There, use this instead of plain
# `git commit`:
#   git -c core.hooksPath=scripts/githooks commit
# That flag is the caller's own choice, so it wins over
# the wrapper default, and the hook runs.
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
chmod +x "$ROOT/scripts/githooks/commit-msg"
cp "$ROOT/scripts/githooks/commit-msg" "$ROOT/.git/hooks/commit-msg"
chmod +x "$ROOT/.git/hooks/commit-msg"
echo "hooks installed: $ROOT/.git/hooks/commit-msg"
echo "in the Muse sandbox, commit with: git -c core.hooksPath=scripts/githooks commit"
