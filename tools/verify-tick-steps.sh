#!/usr/bin/env bash
#
# THE TICK'S STEP NAMES, held to the code they name (HU17, C8).
#
#   tools/verify-tick-steps.sh [--arch ARCHITECTURE.md] [--source src/core/SimulationDriver.cpp]
#   tools/verify-tick-steps.sh --selftest
#
# WHY IT EXISTS. The tick is twenty named steps in a fixed order, and other cards (S1, S6, S11, S12, S14, S19, S22a, S26 and the hidden rows that consume the
# driver) cite a step by NAME where they used to cite a line of SupersonicApp.cpp, because a line number is true for one commit and a name is true until the
# step moves. A name is only as good as the table that gives it a place, so the table in ARCHITECTURE.md (section 8f, "The tick's twenty steps") is held to the source:
#
#   (1) every one of the twenty names has exactly ONE row IN SECTION 8f (a table-shaped row of any other section is not read), and the rows are in the tick's order;
#   (2) every statement a row quotes in backticks in its LAST cell is found in `SimulationDriver::Simulate`, on exactly one line once the comments are removed (a
#       quoted statement that matches two lines names neither). A comment is `//` to the end of the line, `/* ... */` over any number of lines, and an `#if 0` region;
#       a string or character literal is skipped whole, so a `//` or `/*` inside one opens nothing;
#   (3) the statements are found in the order of the rows (a step that moved above its predecessor is the edit a card about the tick makes on purpose, and it
#       edits the table in the same commit; one that moved by accident fails here);
#   (4) the other way round: every TOP-LEVEL statement of the tick's loop (a simple statement, or a block with its `else` branches, at the loop body's own brace depth)
#       contains a statement some row quotes, so a step added to the tick without a row fails here. Statements nested inside a step's own block (the substep loop, the
#       profile scopes, the tracker's `SetSortedExits`) are the step's, described in its row and not read.
#
# What it does NOT read, and says: MEANING. `if (false)` over a statement, a statement behind a condition that never holds, a nested statement added to a step's block,
# and a step whose function changed while its statement did not all pass; `tests/test_simdriver.cpp` (`driverPhases`, with mutants) and the frozen `LegacyFrame` are what
# hold the order by source text and by behaviour. Nor does it check that two rows that are coupled in the data flow move together (S1's edit moved `tracker` above
# `layers` and so had to move `contacts-fold` too, since the tracker is fed the list that step completes: the `tracker` row says so, and no gate can).
#
# This is the TEXT of the order, which tests/test_simdriver.cpp already pins as markers; what this adds is that the DOCUMENT that other cards read says the same thing,
# so a card citing "tracker" and a card citing "layers" are talking about the order the code has. It reads no binary.
#
# --selftest is the gate's own control, because a table check that cannot fail is the failure this repository has shipped before: it runs the check against copies in a
# scratch folder with one thing wrong each (no table, a missing row, two rows swapped, a quoted statement that is not in the source, one that matches two lines, one that
# is only in a comment, a statement moved above its predecessor in the SOURCE, a row for an unknown step, a step disabled in a block comment, in a block comment of several
# lines, in a trailing comment and with #if 0, a statement in the tick that no row quotes, no section 8f) and requires each to fail, and the untouched copy to pass, and
# three that must NOT fail (a table-shaped row elsewhere in the document, a line comment holding a block opener, and, with exactly one failure, a string holding comment
# openers beside an unlisted statement). It prints CONTROL BROKEN and exits 1 when one does not.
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
NAMES=(contacts-clear interp-begin input-latch input-phase plan events-begin physics clock sprites contacts-fold debug-contacts tracker layers scripts commands events-end interp-end input-end pace load-break)

# check <architecture file> <source file>: prints one line per problem and returns 1 if there is any.
check() {
    local arch="$1" src="$2" problems=0
    [ -f "$arch" ] || { echo "FAIL no such file: $arch"; return 1; }
    [ -f "$src" ] || { echo "FAIL no such file: $src"; return 1; }

    # The body of Simulate: from its definition to the closing brace in column 0, with the COMMENTS REMOVED (the driver's comments quote its own statements often, and a step
    # disabled by commenting it out must read as gone): `//` to the end of the line, `/* ... */` over any number of lines, and a `#if 0` region up to its `#else` or `#endif`.
    # A string or character literal is skipped over whole, so a `//` or `/*` inside one opens nothing. A line that is left empty is dropped.
    # Output: "<line number>\t<text>". It reads spelling and never meaning: `if (false)` over a statement, or a statement behind a condition that never holds, is a statement.
    local body
    body="$(awk '
        function clean(line,    out, i, n, c, d, q) {
            out = ""; n = length(line); i = 1
            while (i <= n) {
                c = substr(line, i, 1); d = substr(line, i, 2)
                if (inblock) {
                    if (d == "*/") { inblock = 0; i += 2; out = out " " } else i++
                    continue
                }
                if (d == "/*") { inblock = 1; i += 2; out = out " "; continue }
                if (d == "//") break
                if (c == "\"" || c == "\047") {
                    q = c; out = out c; i++
                    while (i <= n) {
                        c = substr(line, i, 1); out = out c; i++
                        if (c == "\\") { out = out substr(line, i, 1); i++ }
                        else if (c == q) break
                    }
                    continue
                }
                if (c == "\t") c = " "
                out = out c; i++
            }
            return out
        }
        { sub(/\r$/, "") }   # a CRLF checkout (core.autocrlf=true) reads as the same lines
        /^void SimulationDriver::Simulate\(/ { inside = 1; next }
        inside && /^}/ { inside = 0 }
        !inside { next }
        {
            if (dead) {
                if ($0 ~ /^[[:space:]]*#[[:space:]]*if/) depth++
                else if ($0 ~ /^[[:space:]]*#[[:space:]]*endif/) { depth--; if (depth == 0) dead = 0 }
                else if ($0 ~ /^[[:space:]]*#[[:space:]]*(else|elif)/ && depth == 1) dead = 0
                next
            }
            if (!inblock && $0 ~ /^[[:space:]]*#[[:space:]]*if[[:space:]]+0([[:space:]]|$)/) { dead = 1; depth = 1; next }
            text = clean($0)
            if (text ~ /^[[:space:]]*$/) next
            printf "%d\t%s\n", NR, text
        }
    ' "$src")"
    if [ -z "$body" ]; then
        echo "FAIL $src has no body of SimulationDriver::Simulate to read"
        return 1
    fi

    # The rows: "| `name` | ... | `anchor` and `anchor` |". The name is the first cell, the anchors are every backticked string of the LAST cell. Only SECTION 8f is read (from its
    # heading to the next heading): another table of the document whose first cell is a backticked word is not this one.
    local section rows
    section="$(awk '{ sub(/\r$/, "") } /^### 8f\./ { on = 1; print; next } on && /^##/ { exit } on { print }' "$arch")"
    if [ -z "$section" ]; then
        echo "FAIL no section '### 8f.' in $arch (the tick's step table is read from it and from nowhere else)"
        return 1
    fi
    rows="$(grep -E '^\| *`[a-z-]+` *\|' <<< "$section" || true)"

    local all_anchors=()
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
            all_anchors+=("$a")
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
    # The complement of the rows' checks above, which read each row's statements in the source and never the source's statements in the table: every TOP-LEVEL statement of
    # the tick's loop has to contain a statement some row quotes, so a step added to the tick without a row (a twenty-first, which this table says there is not) fails here.
    # A top-level statement is what the loop's own body is made of at brace depth 0: a simple statement up to its `;`, or a block with its `else` branches (so `if (...) { ... }
    # else { ... }` is one, and is covered by the statement its branch quotes). A statement nested inside a covered one is not read: this is the table's grain, the steps.
    # Only when every row held, or it would report every statement of a row the table lost.
    if [ "$problems" -eq 0 ] && [ "${#all_anchors[@]}" -gt 0 ]; then
        local top ln text covered
        top="$(awk -F'\t' '
            function emit(s, l) { if (s != "") printf "%d\t%s\n", l, s }
            function flush() { emit(cur, curline); cur = ""; curline = 0 }
            {
                ln = $1; text = substr($0, length($1) + 2)
                if (!started) { if (index(text, "while (m_p.pacer.NextTick()) {") > 0) started = 1; next }
                if (done) next
                n = length(text)
                for (i = 1; i <= n; i++) {
                    c = substr(text, i, 1)
                    if (c == " ") { if (cur != "" && substr(cur, length(cur)) != " ") cur = cur " "; continue }
                    if (depth == 0 && parens == 0 && cur == "" ) {
                        # a new statement starts here, unless it is the `else` of the block that just closed
                        if (pending != "") {
                            if (substr(text, i, 4) == "else" && substr(text, i + 4, 1) !~ /[A-Za-z0-9_]/) { cur = pending " "; curline = pendingline }
                            else emit(pending, pendingline)
                            pending = ""
                        }
                        if (cur == "") curline = ln
                    }
                    if (c == "}" && depth == 0 && parens == 0) { flush(); emit(pending, pendingline); pending = ""; done = 1; break }
                    cur = cur c
                    if (c == "(") parens++
                    else if (c == ")") parens--
                    else if (c == "{") depth++
                    else if (c == "}") {
                        depth--
                        if (depth == 0) { pending = cur; pendingline = curline; cur = "" }
                    }
                    else if (c == ";" && depth == 0 && parens == 0) { sub(/ $/, "", cur); if (cur != ";") emit(cur, curline); cur = "" }
                }
                if (cur != "" && substr(cur, length(cur)) != " ") cur = cur " "
            }
            END { if (!done) { flush(); emit(pending, pendingline) } }
        ' <<< "$body")"
        if [ -z "$top" ]; then
            echo "FAIL the tick's loop (while (m_p.pacer.NextTick()) {) is not in SimulationDriver::Simulate, so its statements cannot be read"
            problems=1
        fi
        while IFS=$'\t' read -r ln text; do
            [ -n "$ln" ] || continue
            covered=0
            for a in "${all_anchors[@]}"; do
                if [[ "$text" == *"$a"* ]]; then covered=1; break; fi
            done
            if [ "$covered" -eq 0 ]; then
                echo "FAIL the statement at line ${ln}  ${text:0:110}  is in the tick's loop and in no row's quoted statements: a step the table does not have (add its row, and its name to NAMES in tools/verify-tick-steps.sh), or a statement of a step whose row does not quote it"
                problems=1
            fi
        done <<< "$top"
    fi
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

expect_pass() {   # <name> <arch> <source>
    local name="$1" arch="$2" source="$3" out
    if out="$(check "$arch" "$source")"; then
        echo "control held: ${name}"
    else
        echo "CONTROL BROKEN: ${name}: the check failed where it must pass:"
        echo "$out" | sed 's/^/    /'
        broken=1
    fi
}

expect_only() {   # <name> <arch> <source> <text of the ONE failure the output must have>
    local name="$1" arch="$2" source="$3" needle="$4" out count
    if out="$(check "$arch" "$source")"; then
        echo "CONTROL BROKEN: ${name}: the check passed"
        broken=1
        return
    fi
    count="$(grep -c '^FAIL' <<< "$out" || true)"
    if [ "$count" = "1" ] && grep -qF -- "$needle" <<< "$out"; then
        echo "control held: ${name}"
    else
        echo "CONTROL BROKEN: ${name}: wanted exactly one failure, '${needle}', and got ${count}:"
        echo "$out" | sed 's/^/    /'
        broken=1
    fi
}

# (1) no table at all: what the repository had before the table was written.
grep -v -E '^\| *`[a-z-]+` *\|' "$ARCH" > "$T/no-table.md"
expect_fail "no table" "$T/no-table.md" "$SRC" "has 0 row(s)"

# (2) one row missing.
grep -v -E '^\| *`tracker` *\|' "$ARCH" > "$T/no-tracker.md"
expect_fail "a missing row" "$T/no-tracker.md" "$SRC" "step 'tracker' has 0 row(s)"

# (3) two rows swapped (the layers and the tracker: the order before S1's edit, put back in the table without the source).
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

# (7) the SOURCE moved: the layers' statement placed above the tracker's (S1's edit undone in the code and not in the table).
awk '
    /m_p\.layers\.FixedUpdate\(m_p\.registry, gameTick\);/ { hold_layers = NR }
    { lines[NR] = $0 }
    END {
        # Find the tracker statement and the layers statement, swap the two LINES (single-statement lines).
        for (i = 1; i <= NR; i++) {
            if (lines[i] ~ /m_p\.layers\.FixedUpdate\(m_p\.registry, gameTick\);/) a = i
            if (lines[i] ~ /m_p\.contactTracker\.Update\(m_contacts, m_approaching\);/) b = i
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

# (8) a row for a name the contract does not have, inside the section (after the last row of the table).
awk '{ print } /^\| *`load-break` *\|/ { print "| `made-up-step` | nothing | nothing | `m_contacts.clear();` |" }' "$ARCH" > "$T/extra.md"
expect_fail "a row for an unknown step" "$T/extra.md" "$SRC" "not one of the tick's twenty steps"

# (9) a table-shaped row ELSEWHERE in the document is not the table's: only section 8f is read, so an unrelated table whose first cell is a backticked lowercase word
# (an option, a command) must not fail the docs step. Appended after the last section; the same row inside 8f is control (8).
{ cat "$ARCH"; printf '\n| `made-up-step` | an unrelated table | `m_contacts.clear();` |\n'; } > "$T/elsewhere.md"
expect_pass "a table-shaped row outside section 8f" "$T/elsewhere.md" "$SRC"

# (10) no section 8f at all (the heading renamed): the rows are not read from wherever they happen to be.
sed -E 's/^### 8f\. /### 8x. /' "$ARCH" > "$T/no-section.md"
expect_fail "no section 8f" "$T/no-section.md" "$SRC" "no section '### 8f.'"

# The next controls edit the SOURCE: a copy of the driver with one line changed, the table untouched.
mutate_source() {   # <out file> <the line to change, as it stands, trimmed> <its replacement; \n makes more lines>
    awk -v target="$2" -v repl="$3" '
        { t = $0; sub(/^[[:space:]]+/, "", t); sub(/[[:space:]]+$/, "", t) }
        !done && t == target { print repl; done = 1; next }
        { print }
        END { exit(done ? 0 : 1) }
    ' "$SRC" > "$1" || { echo "CONTROL BROKEN: the source control could not find the line  $2"; broken=1; return 1; }
}

# (11) a step disabled with a BLOCK comment: its statement is still in the file, on a line that does not start with //.
if mutate_source "$T/block-comment.cpp" 'm_p.pacer.EndTick();' '        /* m_p.pacer.EndTick(); */'; then
    expect_fail "a step disabled in a block comment" "$ARCH" "$T/block-comment.cpp" "step 'pace': the statement  m_p.pacer.EndTick();  is not in SimulationDriver::Simulate"
fi

# (12) the same over several lines.
if mutate_source "$T/block-comment-lines.cpp" 'Input::EndReplayedTick();' '        /*\n        Input::EndReplayedTick();\n        */'; then
    expect_fail "a step disabled in a block comment of several lines" "$ARCH" "$T/block-comment-lines.cpp" "step 'input-end': the statement  Input::EndReplayedTick();  is not in SimulationDriver::Simulate"
fi

# (13) a step replaced by something else and its old statement kept in a trailing // comment.
if mutate_source "$T/trailing-comment.cpp" 'Input::EndReplayedTick();' '        Input::EndReplayedTickNow(); // Input::EndReplayedTick();'; then
    expect_fail "a step's statement left in a trailing comment" "$ARCH" "$T/trailing-comment.cpp" "step 'input-end': the statement  Input::EndReplayedTick();  is not in SimulationDriver::Simulate"
fi

# (14) a step disabled with #if 0.
if mutate_source "$T/if-zero.cpp" 'ScriptEngine::ApplyPendingCommands(m_p.registry);' '#if 0\n        ScriptEngine::ApplyPendingCommands(m_p.registry);\n#endif'; then
    expect_fail "a step disabled with #if 0" "$ARCH" "$T/if-zero.cpp" "step 'commands': the statement  ScriptEngine::ApplyPendingCommands(m_p.registry);  is not in SimulationDriver::Simulate"
fi

# (15) a statement in the tick that no row quotes: a twenty-first step added without the table (the complement of 2 and 3, which read the table's statements in the source and
# never the source's statements in the table).
if mutate_source "$T/unlisted.cpp" 'm_p.pacer.EndTick();' '        NewSystem::Update(m_p.registry, gameTick);\n        m_p.pacer.EndTick();'; then
    expect_fail "a statement in the tick that no row quotes" "$ARCH" "$T/unlisted.cpp" "in no row's quoted statements"
fi

# (16) comments are not statements the other way round: a line comment that holds the start of a block comment, and a string that holds one, hide nothing after them.
if mutate_source "$T/comment-opener.cpp" 'm_p.pacer.EndTick();' '        m_p.pacer.EndTick(); // see http://example and /* this is not a block'; then
    expect_pass "a line comment holding a block opener hides nothing" "$ARCH" "$T/comment-opener.cpp"
fi
if mutate_source "$T/string-opener.cpp" 'm_p.pacer.EndTick();' '        m_p.pacer.EndTick();\n        NewSystem::Note("/* // not comments");'; then
    expect_only "a string holding comment openers is not a comment" "$ARCH" "$T/string-opener.cpp" "in no row's quoted statements"
fi

if [ "$broken" -ne 0 ]; then
    echo "selftest: a control is broken."
    exit 1
fi
echo "selftest: every control held."
exit 0
