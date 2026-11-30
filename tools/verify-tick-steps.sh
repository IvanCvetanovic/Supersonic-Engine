#!/usr/bin/env bash
#
# THE TICK'S STEP NAMES, held to the code they name (HU17, C8).
#
#   tools/verify-tick-steps.sh [--arch ARCHITECTURE.md] [--source src/core/SimulationDriver.cpp]
#   tools/verify-tick-steps.sh --selftest
#
# WHY IT EXISTS. The tick is twenty named steps in a fixed order, and other cards (S1, S6, S11, S12, S14, S19, S22a, S26 and the hidden rows that consume the
# driver) cite a step by NAME where they used to cite a line of SupersonicApp.cpp, because a line number is true for one commit and a name is true until the
# step moves. A name is only as good as the table that gives it a place, so the table in ARCHITECTURE.md (8f, "The tick's twenty steps") is held to the source:
#
#   (1) every one of the twenty names has exactly ONE row, and the rows are in the tick's order;
#   (2) every statement a row quotes in backticks in its LAST cell is found in `SimulationDriver::Simulate`, on exactly one line that is not a comment (a quoted
#       statement that matches two lines names neither);
#   (3) the statements are found in the order of the rows (a step that moved above its predecessor is the edit a card about the tick makes on purpose, and it
#       edits the table in the same commit; one that moved by accident fails here).
#
# This is the TEXT of the order, which tests/test_simdriver.cpp (`driverPhases`, held with mutants) already pins as markers; what this adds is that the DOCUMENT that
# other cards read says the same thing, so a card citing "tracker" and a card citing "layers" are talking about the order the code has. It reads no binary.
#
# --selftest is the gate's own control, because a table check that cannot fail is the failure this repository has shipped before: it runs the check against copies in a
# scratch folder with one thing wrong each (no table, a missing row, two rows swapped, a quoted statement that is not in the source, one that matches two lines, one that
# is only in a comment, a statement moved above its predecessor in the SOURCE) and requires each to fail, and the untouched copy to pass. It prints CONTROL BROKEN and
# exits 1 when one does not.
#
# Exit status: 0 held; 1 a failure (every problem is printed) or a CONTROL BROKEN; 2 a usage error.

set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ARCH="$ROOT/ARCHITECTURE.md"
SRC="$ROOT/src/core/SimulationDriver.cpp"
SELFTEST=0

while [ "$#" -gt 0 ]; do
    case "$1" in
        --arch) ARCH="${2:?--arch needs a path}"; shift 2 ;;
        --source) SRC="${2:?--source needs a path}"; shift 2 ;;
        --selftest) SELFTEST=1; shift ;;
        -h|--help) sed -n '2,/^set -uo pipefail/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done

# The names, in the tick's order. They are the contract: a card that cites one is citing this list.
NAMES=(contacts-clear interp-begin input-latch input-phase plan events-begin physics clock sprites layers contacts-fold debug-contacts tracker scripts commands events-end interp-end input-end pace load-break)

# check <architecture file> <source file>: prints one line per problem and returns 1 if there is any.
check() {
    local arch="$1" src="$2" problems=0
    [ -f "$arch" ] || { echo "FAIL no such file: $arch"; return 1; }
    [ -f "$src" ] || { echo "FAIL no such file: $src"; return 1; }

    # The body of Simulate: from its definition to the closing brace in column 0. Comment lines are dropped so that a quoted statement that appears in a
    # comment does not count (the driver's comments quote its own statements often). Output: "<line number>\t<text>".
    local body
    body="$(awk '
        /^void SimulationDriver::Simulate\(/ { inside = 1; next }
        inside && /^}/ { inside = 0 }
        inside && $0 !~ /^[[:space:]]*\/\// { printf "%d\t%s\n", NR, $0 }
    ' "$src")"
    if [ -z "$body" ]; then
        echo "FAIL $src has no body of SimulationDriver::Simulate to read"
        return 1
    fi

    # The rows: "| `name` | ... | `anchor` and `anchor` |". The name is the first cell, the anchors are every backticked string of the LAST cell.
    local rows
    rows="$(grep -E '^\| *`[a-z-]+` *\|' "$arch" || true)"

    local name count row last previous_line=0 previous_name="the start" found_any=0
    for name in "${NAMES[@]}"; do
        count="$(grep -cE "^\| *\`${name}\` *\|" <<< "$rows" || true)"
        if [ "$count" != "1" ]; then
            echo "FAIL step '${name}' has ${count} row(s) in $arch (exactly one is required)"
            problems=1
            continue
        fi
        found_any=1
        row="$(grep -E "^\| *\`${name}\` *\|" <<< "$rows")"
        # The last cell: everything after the last bar before the final one (trailing blanks first).
        row="${row%"${row##*[![:space:]]}"}"
        last="${row%|}"
        last="${last##*|}"
        local anchors=() a
        while IFS= read -r a; do
            [ -n "$a" ] && anchors+=("${a#\`}")
        done < <(grep -o '`[^`]*`' <<< "$last")
        if [ "${#anchors[@]}" -eq 0 ]; then
            echo "FAIL step '${name}' quotes no statement in its last cell"
            problems=1
            continue
        fi
        for a in "${anchors[@]}"; do
            a="${a%\`}"
            local hits n lines
            hits="$(awk -F'\t' -v needle="$a" 'index($2, needle) > 0 { print $1 }' <<< "$body")"
            n="$(grep -c . <<< "$hits" || true)"
            if [ "$n" = "0" ] || [ -z "$hits" ]; then
                echo "FAIL step '${name}': the statement  ${a}  is not in SimulationDriver::Simulate (renamed, deleted, or only in a comment)"
                problems=1
                continue
            fi
            if [ "$n" != "1" ]; then
                lines="$(tr '\n' ' ' <<< "$hits")"
                echo "FAIL step '${name}': the statement  ${a}  is on ${n} lines (${lines}): quote a longer one so that it names one"
                problems=1
                continue
            fi
            if [ "$hits" -lt "$previous_line" ]; then
                echo "FAIL step '${name}': the statement  ${a}  (line ${hits}) is ABOVE the one quoted for '${previous_name}' (line ${previous_line}): the rows and the source disagree about the order"
                problems=1
            fi
            previous_line="$hits"
            previous_name="$name"
        done
    done
    if [ "$found_any" -eq 0 ] && [ "$problems" -eq 0 ]; then
        echo "FAIL no row of the tick's step table in $arch"
        problems=1
    fi
    # The rows are in the tick's order IN THE DOCUMENT too (the table is read top to bottom by a person who is asking what comes before what): the names of the rows,
    # in the order they stand, must be the contract's list. A swap of two rows passes every check above, which take the rows by name; this one does not pass it.
    local seen expected
    seen="$(grep -oE '^\| *`[a-z-]+`' <<< "$rows" | sed -E 's/^\| *`//; s/`$//' | tr '\n' ' ')"
    expected="${NAMES[*]} "
    if [ "$found_any" -eq 1 ] && [ "$seen" != "$expected" ]; then
        # Only an ORDER problem when every name is there once (a missing or doubled row has been said already).
        if [ "$problems" -eq 0 ]; then
            echo "FAIL the rows are in this order:  ${seen}"
            echo "     the tick's order is:          ${expected}"
            echo "     (a row moved in the table without the source moving, or the other way round)"
            problems=1
        fi
    fi
    # A row for a name that is not one of the twenty is a name the contract does not have.
    local listed
    while IFS= read -r listed; do
        [ -n "$listed" ] || continue
        local known=0 n2
        for n2 in "${NAMES[@]}"; do [ "$n2" = "$listed" ] && known=1; done
        if [ "$known" -eq 0 ]; then
            echo "FAIL a row names '${listed}', which is not one of the tick's twenty steps"
            problems=1
        fi
    done < <(grep -oE '^\| *`[a-z-]+`' <<< "$rows" | sed -E 's/^\| *`//; s/`$//')
    return "$problems"
}

if [ "$SELFTEST" -eq 0 ]; then
    if out="$(check "$ARCH" "$SRC")"; then
        echo "the tick's ${#NAMES[@]} step names: every row of the table in $(basename "$ARCH") quotes statements found once each in SimulationDriver::Simulate, in the tick's order."
        exit 0
    fi
    echo "$out"
    echo "the tick's step names do NOT hold: see the lines above."
    exit 1
fi

# --- the controls ---------------------------------------------------------------------------------------------------------------------------------------------
T="$(mktemp -d "${TMPDIR:-/tmp}/verify-tick-steps.XXXXXX")"
trap 'rm -rf "$T"' EXIT
broken=0

# The untouched pair must pass, or every control below proves nothing.
if ! out="$(check "$ARCH" "$SRC")"; then
    echo "CONTROL BROKEN: the real table does not hold, so the controls cannot be read:"
    echo "$out"
    exit 1
fi

expect_fail() {   # <name> <arch> <source> <text the output must contain>
    local name="$1" arch="$2" source="$3" needle="$4" out
    if out="$(check "$arch" "$source")"; then
        echo "CONTROL BROKEN: ${name}: the check passed"
        broken=1
    elif ! grep -qF -- "$needle" <<< "$out"; then
        echo "CONTROL BROKEN: ${name}: the check failed, but not for its own reason (wanted '${needle}'):"
        echo "$out" | sed 's/^/    /'
        broken=1
    else
        echo "control held: ${name}"
    fi
}

# (1) no table at all: what the repository had before the table was written.
grep -v -E '^\| *`[a-z-]+` *\|' "$ARCH" > "$T/no-table.md"
expect_fail "no table" "$T/no-table.md" "$SRC" "has 0 row(s)"

# (2) one row missing.
grep -v -E '^\| *`tracker` *\|' "$ARCH" > "$T/no-tracker.md"
expect_fail "a missing row" "$T/no-tracker.md" "$SRC" "step 'tracker' has 0 row(s)"

# (3) two rows swapped (the layers and the tracker: the edit S1 makes on purpose, made here without the source).
# Put the tracker row where the layers row was and the layers row where the tracker was.
awk -v layers="$(grep -E '^\| *`layers` *\|' "$ARCH")" -v tracker="$(grep -E '^\| *`tracker` *\|' "$ARCH")" '
    /^\| *`layers` *\|/  { print tracker; next }
    /^\| *`tracker` *\|/ { print layers; next }
    { print }
' "$ARCH" > "$T/swapped.md"
expect_fail "two rows swapped" "$T/swapped.md" "$SRC" "the rows are in this order"

# (4) a quoted statement that is not in the source.
sed -E 's/`m_debugContacts\.OnTick\(m_contacts\);`/`m_debugContacts.OnTickk(m_contacts);`/' "$ARCH" > "$T/typo.md"
expect_fail "a statement that is not in the source" "$T/typo.md" "$SRC" "is not in SimulationDriver::Simulate"

# (5) a quoted statement that matches two lines: `.clear();` is on several lines of the function.
sed -E 's/`m_contacts\.clear\(\);`/`.clear();`/' "$ARCH" > "$T/ambiguous.md"
expect_fail "a statement on two lines" "$T/ambiguous.md" "$SRC" "lines ("

# (6) a quoted statement that is only in a comment: the comment lines of the driver quote its statements; one that exists nowhere else must not count.
sed -E 's/`m_contacts\.clear\(\);`/`THE GAME TICK IS THE OUTER LOOP`/' "$ARCH" > "$T/comment.md"
expect_fail "a statement that is only in a comment" "$T/comment.md" "$SRC" "is not in SimulationDriver::Simulate"

# (7) the SOURCE moved: the tracker's statement placed above the layers' (S1's edit, made in the code and not in the table).
awk '
    /m_p\.layers\.FixedUpdate\(m_p\.registry, gameTick\);/ { hold_layers = NR }
    { lines[NR] = $0 }
    END {
        # Find the tracker statement and the layers statement, swap the two LINES (single-statement lines).
        for (i = 1; i <= NR; i++) {
            if (lines[i] ~ /m_p\.layers\.FixedUpdate\(m_p\.registry, gameTick\);/) a = i
            if (lines[i] ~ /m_p\.contactTracker\.Update\(m_contacts\);/) b = i
        }
        t = lines[a]; lines[a] = lines[b]; lines[b] = t
        for (i = 1; i <= NR; i++) print lines[i]
    }
' "$SRC" > "$T/moved-source.cpp"
if cmp -s "$SRC" "$T/moved-source.cpp"; then
    echo "CONTROL BROKEN: the source control could not move a line (the statements it looks for are gone)"
    broken=1
else
    expect_fail "the source moved a statement above its predecessor" "$ARCH" "$T/moved-source.cpp" "ABOVE the one quoted for"
fi

# (8) a row for a name the contract does not have.
{ cat "$ARCH"; echo '| `made-up-step` | nothing | nothing | `m_contacts.clear();` |'; } > "$T/extra.md"
expect_fail "a row for an unknown step" "$T/extra.md" "$SRC" "not one of the tick's twenty steps"

if [ "$broken" -ne 0 ]; then
    echo "selftest: a control is broken."
    exit 1
fi
echo "selftest: every control held."
exit 0
