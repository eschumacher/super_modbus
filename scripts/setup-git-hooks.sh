#!/bin/bash
# Makes git use the hooks in .githooks, for this clone

set -e

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$REPO_ROOT"

echo "Setting up git hooks..."

for hook in pre-commit pre-push; do
  if [ ! -f ".githooks/$hook" ]; then
    echo "✗ $hook hook not found"
    exit 1
  fi
  chmod +x ".githooks/$hook"
done

# Git runs the hooks from the repository itself, so they stay current when .githooks changes. (Links from .git/hooks
# become copies on Windows, and went stale.)
git config core.hooksPath .githooks
echo "✓ git now runs the hooks in .githooks (core.hooksPath)"

echo ""
echo "The hooks will now:"
echo "  - Format staged C++ files before each commit (pre-commit)"
echo "  - Check formatting before each push (pre-push)"
echo ""
echo "They only do so with clang-format $(cat .clang-format-version), the version the repository is formatted with."
if command -v clang-format >/dev/null 2>&1; then
  echo "Yours: $(clang-format --version) ($(command -v clang-format))"
else
  echo "Yours: none found"
fi
echo "To get it: pipx install clang-format==$(cat .clang-format-version)"
echo ""
echo "To bypass hooks (not recommended):"
echo "  git commit --no-verify"
echo "  git push --no-verify"
