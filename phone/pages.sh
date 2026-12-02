#!/bin/sh
# The page, public: phone/poc/build/phone.html as index.html on the public repository's gh-pages branch (that branch
# holds the page only; main and the releases are untouched). GitHub Pages serves it at
# https://rubenbass.github.io/fm1-reel1/ once Settings > Pages has the gh-pages branch as its source.
#   phone/pages.sh          (after phone/bundle.sh; it replaces the page there, each time a commit of its own)
set -e
cd "$(dirname "$0")/.."
P=phone/poc/build/phone.html
[ -f "$P" ] || { echo "pages: no $P (phone/bundle.sh first)"; exit 1; }
ver=$(grep -o 'id="ver">page [0-9]*' "$P" | grep -o '[0-9]*$')
H=$(git hash-object -w "$P")
E=$(printf '' | git hash-object -w --stdin)
T=$(printf '100644 blob %s\tindex.html\n100644 blob %s\t.nojekyll\n' "$H" "$E" | git mktree)
PARENT=$(git ls-remote public refs/heads/gh-pages | cut -f1)
git fetch -q public gh-pages 2>/dev/null || true
M="REEL-1 phone mode: the page (page $ver), built from phone-mode with phone/bundle.sh"
if [ -n "$PARENT" ]; then
    C=$(echo "$M" | git commit-tree "$T" -p "$PARENT")
else
    C=$(echo "$M" | git commit-tree "$T")
fi
git push public "$C:refs/heads/gh-pages"
echo "pages: page $ver pushed (https://rubenbass.github.io/fm1-reel1/)"
