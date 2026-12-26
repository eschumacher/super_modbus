# Sourced by the hooks. Sets CLANG_FORMAT_WANTED, and has clang_format_is_the_right_one say whether the clang-format
# on the PATH is the version this repository is formatted with (.clang-format-version, which CI installs too).
# Other versions format some code differently, so a hook that used one would complain about, or change, files that
# are fine.

CLANG_FORMAT_WANTED=$(tr -d '[:space:]' < "$(git rev-parse --show-toplevel)/.clang-format-version")

clang_format_is_the_right_one() {
  local yellow='\033[1;33m' none='\033[0m' found
  if ! command -v clang-format >/dev/null 2>&1; then
    echo -e "${yellow}clang-format is not installed, so the formatting was not checked.${none}"
  else
    # "clang-format version 21.1.8", "Ubuntu clang-format version 18.1.3 (1ubuntu1)", ...
    found=$(clang-format --version | sed -n 's/.*version \([0-9][0-9.]*\).*/\1/p' | head -n 1)
    if [ "$found" = "$CLANG_FORMAT_WANTED" ]; then
      return 0
    fi
    echo -e "${yellow}clang-format is version ${found:-unknown} here ($(command -v clang-format)), but this repository is"
    echo -e "formatted with $CLANG_FORMAT_WANTED. Versions format some code differently, so the formatting was not checked.${none}"
  fi
  echo "CI will check it. To have the hooks do it, install the same version and put it first on your PATH:"
  echo "  pipx install clang-format==$CLANG_FORMAT_WANTED      (or: python -m pip install clang-format==$CLANG_FORMAT_WANTED)"
  return 1
}
