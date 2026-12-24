#!/usr/bin/env bash
#
# THE THIRD-PARTY NOTICES, held to the sources they were taken from (S33).
#
#   tools/verify-notices.sh [--root DIR]
#   tools/verify-notices.sh --selftest [--root DIR]
#
# WHY IT EXISTS. A shipped folder carries no third_party/, so the licence texts travel as files of their own, in licences/, and a
# packaged game holds a copy of that folder (editor/GamePackager). A committed copy goes stale the first time a vendored library is
# upgraded, silently. licences/index.tsv says where every byte of every file comes from, one line per piece:
#
#   <output file> TAB <source, from the root> TAB <first line> TAB <last line> TAB <row name in THIRD_PARTY_LICENSES.md>
#
# `-` for both lines means the whole file; several lines with one output file are concatenated in order. Lines starting with # are
# comments. What is held (a CR is ignored on both sides):
#
#   (1) every output equals its pieces, and every file in licences/ is named by the index;
#   (2) every directory under third_party/ is the source (or the licence's home) of a piece;
#   (3) every row name is a row of THIRD_PARTY_LICENSES.md's table, `| [Name](`, and every row of that table has a piece;
#   (4) every third_party/, src/ or tests/ path THIRD_PARTY_LICENSES.md names exists (a path after a space, a backtick or at the
#       start of a line: `game/third_party/...` is a path in another repository and is not read).
#
# What it does NOT say: that the texts are legally sufficient, or that a line range still holds the notice it was chosen for. A
# vendored upgrade moves the range, this check goes red, and the fix is to READ the new source and choose the range again.
#
# --selftest is the gate's own control: it runs the check against copies with one thing wrong each and requires each to fail
# for its own reason, and the untouched copy to pass. It prints CONTROL BROKEN and exits 1 when one does not.
#
# Exit status: 0 held; 1 a failure (every problem is printed) or a CONTROL BROKEN; 2 a usage error.

set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SELFTEST=0

while [ "$#" -gt 0 ]; do
    case "$1" in
        --root) ROOT="${2:?--root needs a path}"; shift 2 ;;
        --selftest) SELFTEST=1; shift ;;
        -h|--help) sed -n '2,/^set -uo pipefail/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done

# check <root>: prints one line per problem and returns 1 if there is any.
check() {
    local root="$1" bad=0
    local index="$root/licences/index.tsv" list="$root/THIRD_PARTY_LICENSES.md"
    say() { printf '  notices: %s\n' "$*"; bad=1; }
    [ -f "$index" ] || { say "there is no licences/index.tsv"; return 1; }
    [ -f "$list" ] || { say "there is no THIRD_PARTY_LICENSES.md"; return 1; }

    local outputs=() sources=() names=() work
    work="$(mktemp -d)"
    local out source first last name extra line number=0
    while IFS= read -r line || [ -n "$line" ]; do
        number=$((number + 1))
        line="${line%$'\r'}"
        case "$line" in ''|'#'*) continue ;; esac
        IFS=$'\t' read -r out source first last name extra <<<"$line"
        if [ -z "${name:-}" ] || [ -n "${extra:-}" ]; then say "index line $number is not five tab-separated fields"; continue; fi
        case "$out" in */*|..|.|index.tsv) say "index line $number: '$out' is not a plain file name"; continue ;; esac
        if [ ! -f "$root/$source" ]; then say "index line $number: the source $source is not there"; continue; fi
        if [ "$first" = "-" ] && [ "$last" = "-" ]; then
            tr -d '\r' <"$root/$source" >>"$work/$out"
        elif [[ "$first" =~ ^[1-9][0-9]*$ && "$last" =~ ^[1-9][0-9]*$ ]] && [ "$first" -le "$last" ] \
             && [ "$last" -le "$(awk 'END { print NR }' "$root/$source")" ]; then
            sed -n "${first},${last}p" "$root/$source" | tr -d '\r' >>"$work/$out"
        else
            say "index line $number: lines $first to $last are not lines of $source"; continue
        fi
        outputs+=("$out"); sources+=("$source"); names+=("$name")
    done <"$index"
    [ "${#outputs[@]}" -gt 0 ] || say "licences/index.tsv lists nothing"

    # The lists as text, for `grep -q` to read from a here-string and never from a pipe: grep stops at the first match, and a writer still writing a list longer than a pipe holds
    # then dies of SIGPIPE, which pipefail turns into "not found" for a line that is there.
    local listed from named
    listed="$(printf '%s\n' ${outputs[@]+"${outputs[@]}"})"
    from="$(printf '%s\n' ${sources[@]+"${sources[@]}"})"
    named="$(printf '%s\n' ${names[@]+"${names[@]}"})"

    local file
    for out in $(printf '%s\n' ${outputs[@]+"${outputs[@]}"} | sort -u); do
        if [ ! -f "$root/licences/$out" ]; then
            say "licences/$out is in the index and is not there"
        elif ! tr -d '\r' <"$root/licences/$out" | cmp -s - "$work/$out"; then
            say "licences/$out differs from the lines the index names"
        fi
    done
    for file in "$root"/licences/* "$root"/licences/.[!.]*; do
        [ -e "$file" ] || continue
        out="${file##*/}"
        [ "$out" = index.tsv ] && continue
        grep -qxF "$out" <<<"$listed" || say "licences/$out is not named by the index"
    done

    local folder
    for folder in "$root"/third_party/*/; do
        [ -d "$folder" ] || continue
        folder="${folder%/}"; folder="${folder##*/}"
        grep -q "^third_party/$folder/" <<<"$from" || say "third_party/$folder has no line in the index"
    done

    local rows
    rows="$(tr -d '\r' <"$list" | sed -n 's/^| \[\([^]]*\)\](.*/\1/p')"
    for name in ${names[@]+"${names[@]}"}; do
        grep -qxF "$name" <<<"$rows" || say "the index names '$name', which is no row of the table in THIRD_PARTY_LICENSES.md"
    done
    while IFS= read -r name; do
        [ -n "$name" ] || continue
        grep -qxF "$name" <<<"$named" || say "the table row '$name' has no line in the index"
    done <<<"$rows"

    local path
    while IFS= read -r path; do
        path="${path#[ \`]}"
        path="${path%.}"
        [ -n "$path" ] || continue
        [ -e "$root/$path" ] || say "THIRD_PARTY_LICENSES.md names $path, which is not there"
    done < <(tr -d '\r' <"$list" | grep -oE '(^|[ `])(third_party|src|tests)/[A-Za-z0-9_./-]+' | sort -u)

    rm -rf "$work"
    return "$bad"
}

if [ "$SELFTEST" -eq 0 ]; then
    if check "$ROOT"; then
        echo "The third-party notices are the lines of the sources their index names."
        exit 0
    fi
    exit 1
fi

SCRATCH="$(mktemp -d)"
trap 'rm -rf "$SCRATCH"' EXIT
broken=0

# A copy of what the check reads. third_party, src and tests are linked folder by folder, so a control can add one or replace one.
copy() {
    local to="$SCRATCH/$1" folder
    rm -rf "$to"
    mkdir -p "$to/third_party"
    cp -r "$ROOT/licences" "$ROOT/THIRD_PARTY_LICENSES.md" "$ROOT/LICENSE" "$to/"
    ln -s "$ROOT/src" "$to/src"
    ln -s "$ROOT/tests" "$to/tests"
    for folder in "$ROOT"/third_party/*/; do ln -s "${folder%/}" "$to/third_party/$(basename "$folder")"; done
    printf '%s' "$to"
}

# expect <name> <root> <words the failure must say>
expect() {
    local output
    if output="$(check "$2")"; then
        echo "CONTROL BROKEN: $1 passed"; broken=1
    elif ! grep -qF -- "$3" <<<"$output"; then
        echo "CONTROL BROKEN: $1 failed, but not saying '$3':"; printf '%s\n' "$output"; broken=1
    else
        echo "control held: $1"
    fi
}

tree="$(copy untouched)"
if output="$(check "$tree")"; then echo "control held: the untouched copy passes"; else echo "CONTROL BROKEN: the untouched copy fails:"; printf '%s\n' "$output"; broken=1; fi

tree="$(copy byte)"
victim="$(find "$tree/licences" -type f -name '*.txt' | sort | head -1)"
printf 'X' | dd of="$victim" bs=1 seek=20 count=1 conv=notrunc status=none
expect "one changed byte in a copy" "$tree" "differs from the lines"

tree="$(copy extra)"
echo "a notice from nowhere" >"$tree/licences/extra.txt"
expect "a file the index does not name" "$tree" "extra.txt is not named"

tree="$(copy folder)"
mkdir "$tree/third_party/newlib-1.0"
expect "a vendored folder with no line" "$tree" "newlib-1.0 has no line"

tree="$(copy path)"
printf '\nSee `src/core/NoSuchFile.cpp` for more.\n' >>"$tree/THIRD_PARTY_LICENSES.md"
expect "a named path that is not there" "$tree" "src/core/NoSuchFile.cpp, which is not there"

tree="$(copy otherrepo)"
printf '\nCopied from `game/third_party/nothing/at_all.h`.\n' >>"$tree/THIRD_PARTY_LICENSES.md"
if output="$(check "$tree")"; then echo "control held: another repository's path is not read"; else echo "CONTROL BROKEN: another repository's path was read:"; printf '%s\n' "$output"; broken=1; fi

tree="$(copy row)"
printf '| [Nobody](https://example.invalid) | 1 | MIT | nobody |\n' >>"$tree/THIRD_PARTY_LICENSES.md"
expect "a table row with no text" "$tree" "'Nobody' has no line"

tree="$(copy name)"
awk -F'\t' -v OFS='\t' '!done && !/^#/ && NF == 5 { $5 = "Somebody"; done = 1 } { print }' "$ROOT/licences/index.tsv" >"$tree/licences/index.tsv"
expect "a text for no table row" "$tree" "'Somebody', which is no row"

tree="$(copy range)"
awk -F'\t' -v OFS='\t' '!done && !/^#/ && NF == 5 && $3 != "-" { $4 = 99999999; done = 1 } { print }' "$ROOT/licences/index.tsv" >"$tree/licences/index.tsv"
expect "a range past the end of its source" "$tree" "are not lines of"

# The lists the checks read can be longer than a pipe holds (65536 bytes): 500 pieces with 200 character names, all of them in order. A `grep -q` at the end of a pipe stops at the
# first match, the writer then dies of SIGPIPE, and under pipefail a line that IS there reads as missing.
tree="$(copy long)"
long="$(printf 'n%.0s' $(seq 1 200))"
printf 'x\n' >"$tree/$long.src"
printf '| [%s](https://example.invalid) | 1 | MIT | long |\n' "$long" >>"$tree/THIRD_PARTY_LICENSES.md"
printf '\n' >>"$tree/licences/index.tsv"
for i in $(seq 1 500); do
    printf '%s\t%s\t-\t-\t%s\n' "$i-$long.txt" "$long.src" "$long" >>"$tree/licences/index.tsv"
    cp "$tree/$long.src" "$tree/licences/$i-$long.txt"
done
if output="$(check "$tree")"; then
    echo "control held: lists longer than a pipe holds are read whole"
else
    echo "CONTROL BROKEN: lists longer than a pipe holds are read short:"; head -n 5 <<<"$output"; broken=1
fi

tree="$(copy gone)"
rm "$tree/licences/index.tsv"
expect "no index at all" "$tree" "there is no licences/index.tsv"

if [ "$broken" -ne 0 ]; then exit 1; fi
echo "selftest: every control held."
