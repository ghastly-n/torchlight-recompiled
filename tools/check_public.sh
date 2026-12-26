#!/bin/bash
# Makes sure nothing that comes from the game is about to be published. Run it before pushing.
# Looks at every file git tracks, and at the whole history.
cd "$(dirname "$0")/.." || exit 1
bad=0; say() { echo "NOT OK: $1"; bad=1; }
[ -d .git ] || { echo "Not a git repository yet: run  git init && git add -A  first."; exit 1; }
names='(^|/)(units|weak|regen_work|obj|res|game)/|(^|/)(image\.bin|Pak\.zip|dispatch\.c|imports_linked\.c|eh_tables\.c|stubs\.h|entry\.h|torchlight(\.previous)?)$|\.(app|icns|SVT|svt|ogg|dds|mesh|layout|ppm|zip|gz|o|pcode)$|\.app/'
while read -r f; do say "in the repository: $f"; done < <(git ls-files | grep -E "$names")
while read -r f; do say "in the history: $f"; done < <(git log --all --name-only --format= 2>/dev/null | sort -u | grep -E "$names")
while read -r size f; do [ "$size" -gt 200000 ] && say "unusually large ($size bytes): $f"; done < <(git ls-files -z | xargs -0 stat -c '%s %n' 2>/dev/null || git ls-files -z | xargs -0 stat -f '%z %N')
while read -r f; do say "translated game code: $f"; done < <(git grep -lE '^void f_[0-9a-f]+\(void\) \{$|^  /\* [0-9a-f]{8}: [A-Z]' -- '*.c' '*.h' '*.inc' ':!tools' 2>/dev/null | while read -r f; do [ "$(grep -cE '^  /\* [0-9a-f]{8}: [A-Z]' "$f")" -gt 0 ] && echo "$f"; done)
while read -r f; do [ -s "$f" ] && say "a program or image, not text: $f"; done < <(git ls-files -z | xargs -0 grep -LI . 2>/dev/null)
[ $bad = 0 ] && echo "OK: $(git ls-files | wc -l | tr -d ' ') files, nothing from the game found."
exit $bad
