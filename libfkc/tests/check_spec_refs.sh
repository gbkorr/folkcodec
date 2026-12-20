#!/bin/sh
# SPDX-License-Identifier: MIT
#
# Every section reference in libfkc's sources and documentation ("§5.7",
# "§6.6.1", "Appendix A") must name a heading of ../SPEC.md, so that the
# references stay valid when the specification is renumbered.
#
#   check_spec_refs.sh [LIBFKC_SOURCE_DIR]
#
# Exit status 0 if every reference resolves, 1 otherwise (each broken one is
# listed), 77 (skipped) when SPEC.md is not next to the libfkc directory, as
# when libfkc is vendored on its own. POSIX sh, sed, grep and awk only.

set -u
src=${1:-$(dirname "$0")/..}
spec=$src/../SPEC.md
if [ ! -f "$spec" ]; then
    echo "check_spec_refs: no SPEC.md next to $src: skipped"
    exit 77
fi
# byte-wise matching: "§" is the two bytes C2 A7 in UTF-8
LC_ALL=C
export LC_ALL

# the section numbers of the headings: "## 5. Bitstream" -> 5,
# "### 5.2 Header" -> 5.2, "## Appendix A. Trained noise prior" -> Appendix A
sections=$(awk '/^##+ / {
    if ($2 == "Appendix") { print "Appendix " substr($3, 1, 1); next }
    t = $2; sub(/\.$/, "", t)
    if (t ~ /^[0-9]+(\.[0-9]+)*$/) print t
}' "$spec")

pat='§[0-9]+(\.[0-9]+)*|Appendix [A-Z]'
# file:line:reference, with the section sign removed
refs=$( { find "$src/src" "$src/include" "$src/cli" "$src/tests" -type f \
              \( -name '*.c' -o -name '*.h' -o -name '*.md' \) \
              -exec grep -H -n -o -E "$pat" {} +
          grep -H -n -o -E "$pat" "$src/README.md" "$src/CMakeLists.txt"
        } | sed 's/§//')

# the known sections ("S ...") and the references ("R file:line:ref") go
# through one stream: some awks reject a newline in a -v value
{
    printf '%s\n' "$sections" | sed 's/^/S /'
    printf '%s\n' "$refs" | sed 's/^/R /'
} | awk -v spec="$spec" '
$1 == "S" { known[substr($0, 3)] = 1; next }
$1 == "R" && NF > 1 {
    line = substr($0, 3)
    ref = line; sub(/.*:/, "", ref)          # what follows the last colon
    where = substr(line, 1, length(line) - length(ref) - 1)
    total++
    if (!(ref in known)) {
        sign = "\302\247"
        if (ref ~ /^Appendix/) sign = ""
        printf "check_spec_refs: %s: %s%s is not a section of %s\n", where, sign, ref, spec
        bad++
    }
}
END {
    if (total == 0) { print "check_spec_refs: no references found (broken extraction?)"; exit 1 }
    if (bad) { printf "check_spec_refs: %d of %d references are broken\n", bad, total; exit 1 }
    printf "check_spec_refs: %d references, all valid\n", total
}'
