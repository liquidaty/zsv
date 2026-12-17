#!/bin/sh
# Tests for echo --overflow-error / ZSV_OVERFLOW_ERROR.
#
# With the option off, a row with more cells than --max-column-count, or too long for
# the parse buffer, is truncated with a warning and echo exits 0. With the option on,
# echo prints an error, writes nothing for that row or any later row, and exits 1.
# Rows discarded by -R only warn. Every case runs under both parse engines.
#
# Usage: overflow-error.sh <zsv_echo> <tmp_dir> [runner]
#   runner: command that runs zsv_echo, e.g. node for an emcc (*.em.js) build
set -u
unset ZSV_OVERFLOW_ERROR

ECHO="$1"
TMP="$2/overflow-error"
RUN="${3:-}"
mkdir -p "$TMP" || exit 1

CMP=${CMP:-"cmp -s"}

W9='1,2,3,4,5,6,7,8,9'
H10='h1,h2,h3,h4,h5,h6,h7,h8,h9,h10'
# 40 cells in more than 64 bytes, so the fast engine stores them in its SIMD block loop
W40=11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50
LONG=$(awk 'BEGIN { while (n++ < 5000) printf "x" }')
# a cut row's truncated head: with -B 4096 the row fills the buffer
CUT=$(awk 'BEGIN { while (n++ < 4096) printf "x" }')
WARN9='Warning: number of columns (9) exceeds row max (8)'

printf 'a,b,c\n1,2,3\n%s\n4,5,6\n' "$W9" > "$TMP/mid.csv"
printf 'a,b\n1,2\n%s' "$W40" > "$TMP/last-no-newline.csv"
printf '%s\n1,2\n' "$H10" > "$TMP/wide-header.csv"
printf 'x\n%s\n1,2\n' "$H10" > "$TMP/wide-header-after-skip.csv"
printf ',,,,,,,,,data\na,b\n' > "$TMP/blank-looking.csv"
printf '%s\na,b\n1,2\n' "$W9" > "$TMP/wide-ignored.csv"
printf 'x\n%s\na,b\n' "$W9" > "$TMP/wide-ignored-last.csv"
printf 'h1,h2\n%s\n1,2\n' "$W9" > "$TMP/wide-header-span.csv"
printf 'a,b\n1,2\n%s,%s\n3,4\n' "$LONG" "$LONG" > "$TMP/long-row.csv"
printf 'a,b\n1,2\n"%s' "$LONG" > "$TMP/long-unclosed.csv"
printf '%s\na,b\n1,2\n' "$LONG" > "$TMP/long-first-row.csv"
printf '%s,1,2,3,4,5,6,7,8,9,10\na,b\n1,2\n' "$LONG" > "$TMP/long-wide-first-row.csv"
printf '%s%s\na,b\n1,2\n' "$LONG" "$LONG" > "$TMP/longer-first-row.csv"
printf 'h1\na,b\n1,2\n' > "$TMP/h1.csv"
printf 'a,b\n%s\n' "$W40" > "$TMP/count.csv"

rc=0
n=0

# check <label> <want_exit> <want_stdout> <want_stderr> <env assignment or ""> <echo args...>
check() {
  label=$1 want_exit=$2 want_out=$3 want_err=$4 envset=$5
  shift 5
  n=$((n + 1))
  # $RUN is unquoted so that an empty runner adds no argument
  if [ -n "$envset" ]; then
    # shellcheck disable=SC2086
    env "$envset" $RUN "$ECHO" "$@" > "$TMP/out" 2> "$TMP/err"
  else
    # shellcheck disable=SC2086
    $RUN "$ECHO" "$@" > "$TMP/out" 2> "$TMP/err"
  fi
  code=$?
  printf '%s' "$want_out" > "$TMP/want-out"
  printf '%s' "$want_err" > "$TMP/want-err"
  if [ "$code" != "$want_exit" ] || ! $CMP "$TMP/out" "$TMP/want-out" || ! $CMP "$TMP/err" "$TMP/want-err"; then
    echo "  FAIL [$label]: exit $code (want $want_exit)"
    echo "    stdout: $(cat "$TMP/out")"
    echo "    stderr: $(cat "$TMP/err")"
    rc=1
  fi
}

for p in compat fast; do
  check "$p off" 0 "a,b,c
1,2,3
1,2,3,4,5,6,7,8
4,5,6
" "$WARN9
" "" --parser "$p" -c 8 "$TMP/mid.csv"
  check "$p on" 1 "a,b,c
1,2,3
" "Error: number of columns (9) exceeds row max (8) in row 2
" "" --parser "$p" -c 8 --overflow-error "$TMP/mid.csv"
  check "$p env 1" 1 "a,b,c
1,2,3
" "Error: number of columns (9) exceeds row max (8) in row 2
" ZSV_OVERFLOW_ERROR=1 --parser "$p" -c 8 "$TMP/mid.csv"
  check "$p env 0" 0 "a,b,c
1,2,3
1,2,3,4,5,6,7,8
4,5,6
" "$WARN9
" ZSV_OVERFLOW_ERROR=0 --parser "$p" -c 8 "$TMP/mid.csv"
  check "$p env empty" 0 "a,b,c
1,2,3
1,2,3,4,5,6,7,8
4,5,6
" "$WARN9
" ZSV_OVERFLOW_ERROR= --parser "$p" -c 8 "$TMP/mid.csv"
  check "$p last row no newline" 1 "a,b
1,2
" "Error: number of columns (40) exceeds row max (8) in row 2
" "" --parser "$p" -c 8 --overflow-error "$TMP/last-no-newline.csv"
  check "$p wide header" 1 "" "Error: number of columns (10) exceeds row max (8) in row 0
" "" --parser "$p" -c 8 --overflow-error "$TMP/wide-header.csv"
  check "$p wide header after -R 1" 1 "" "Error: number of columns (10) exceeds row max (8) in row 1
" "" --parser "$p" -c 8 -R 1 --overflow-error "$TMP/wide-header-after-skip.csv"
  check "$p blank-looking header" 1 "" "Error: number of columns (10) exceeds row max (8) in row 0
" "" --parser "$p" -c 8 --overflow-error "$TMP/blank-looking.csv"
  check "$p -R 1 ignored row" 0 "a,b
1,2
" "$WARN9
" "" --parser "$p" -c 8 -R 1 --overflow-error "$TMP/wide-ignored.csv"
  check "$p -R 2 last ignored row" 0 "a,b
" "$WARN9
" "" --parser "$p" -c 8 -R 2 --overflow-error "$TMP/wide-ignored-last.csv"
  check "$p -d 2 header span" 1 "" "Error: number of columns (9) exceeds row max (8) in row 1
" "" --parser "$p" -c 8 -d 2 --overflow-error "$TMP/wide-header-span.csv"
  check "$p -0 wide inserted header" 1 "" "Error: number of columns (10) exceeds row max (8) in row 0
" "" --parser "$p" -c 8 -0 "$H10" --overflow-error "$TMP/wide-ignored.csv"
  check "$p -0 inserted header too long" 1 "" "Error: row 0 truncated (exceeds buffer size 4096)
" "" --parser $p -r 1024 -B 4096 -0 "$LONG" --overflow-error "$TMP/wide-ignored.csv"
  check "$p --trim-columns" 1 "" "Error: number of columns (9) exceeds row max (8) in row 2
" "" --parser "$p" -c 8 --trim-columns --overflow-error "$TMP/mid.csv"
  check "$p long row off" 0 "a,b
1,2
$CUT
3,4
" "Warning: row 2 truncated
" "" --parser $p -r 1024 -B 4096 "$TMP/long-row.csv"
  check "$p long ignored row -R 1" 0 "a,b
1,2
" "Warning: row 0 truncated
" "" --parser $p -r 1024 -B 4096 -R 1 --overflow-error "$TMP/long-first-row.csv"
  check "$p long ignored row, wide rest -R 1" 0 "a,b
1,2
" "Warning: row 0 truncated
Warning: number of columns (11) exceeds row max (8)
" "" --parser "$p" -c 8 -r 1024 -B 4096 -R 1 --overflow-error "$TMP/long-wide-first-row.csv"
  check "$p longer ignored row -R 1" 0 "a,b
1,2
" "Warning: row 0 truncated
" "" --parser $p -r 1024 -B 4096 -R 1 --overflow-error "$TMP/longer-first-row.csv"
  check "$p -0 inserted header too long, -R 1" 0 "h1
a,b
1,2
" "Warning: row 0 truncated
" "" --parser $p -r 1024 -B 4096 -R 1 -0 "$LONG" --overflow-error "$TMP/h1.csv"
  check "$p long row on" 1 "a,b
1,2
" "Error: row 2 truncated (exceeds buffer size 4096)
" "" --parser $p -r 1024 -B 4096 --overflow-error "$TMP/long-row.csv"
  check "$p long unclosed row on" 1 "a,b
1,2
" "Error: row 2 truncated (exceeds buffer size 4096)
" "" --parser $p -r 1024 -B 4096 --overflow-error "$TMP/long-unclosed.csv"
  check "$p column count" 0 "a,b
11,12,13,14,15,16,17,18
" "Warning: number of columns (40) exceeds row max (8)
" "" --parser "$p" -c 8 "$TMP/count.csv"
done

[ $rc = 0 ] || echo "  overflow-error: failures in $n checks"
rm -rf "$TMP"
exit $rc
