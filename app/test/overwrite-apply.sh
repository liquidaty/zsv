#!/bin/sh
# Regression tests for applying overwrites (-1, echo --overwrite):
# - cells read in any order or more than once get their overwrite: select with reordered or repeated columns,
#   select -s / --regex-search (which read each row twice), under both engines and the pull parser
# - fixed-width input (--fixed): each row gets its own overwrites, -L limits rows, a cut row's warning names its row
# - row 0 is the header row after -R (also with --keep-blank-headers or --fixed), skipped blank rows and merged
#   header rows (-d)
# - a CSV overwrite source: blank rows and rows with an invalid row or column are skipped; columns within a row may
#   come in any order; bulk-add stores no entry for them
# - an empty or NULL overwrite value is a value
#
# Usage: overwrite-apply.sh <bin_dir> <tmp_dir> <exe suffix> [runner]
#   bin_dir holds the standalone zsv_<command> binaries; runner: command that runs them, e.g. node for an emcc build
set -u

BIN="$1"
TMP="$2/overwrite-apply"
EXE="${3:-}"
RUN="${4:-}"
rm -rf "$TMP" && mkdir -p "$TMP" || exit 1

rc=0
n=0

# check <label> <want_stdout> <want_stderr> <command> <args...>: the command must exit 0 and print want_stdout and
# want_stderr (any stderr if want_stderr is -)
check() {
  label=$1 want_out=$2 want_err=$3 cmd=$4
  shift 4
  n=$((n + 1))
  # $RUN is unquoted so that an empty runner adds no argument
  # shellcheck disable=SC2086
  $RUN "$BIN/zsv_$cmd$EXE" "$@" > "$TMP/out" 2> "$TMP/err"
  code=$?
  printf '%s' "$want_out" > "$TMP/want-out"
  printf '%s' "$want_err" > "$TMP/want-err"
  if [ "$code" != 0 ] || ! cmp -s "$TMP/out" "$TMP/want-out" ||
    { [ "$want_err" != - ] && ! cmp -s "$TMP/err" "$TMP/want-err"; }; then
    echo "  FAIL [$label]: exit $code"
    echo "    stdout: $(head -c 300 "$TMP/out")"
    echo "    stderr: $(head -c 300 "$TMP/err")"
    rc=1
  fi
}

# add <file> <cell> <value>...: overwrite entries for <file>
add() {
  f=$1
  shift
  while [ $# -gt 1 ]; do
    # shellcheck disable=SC2086
    $RUN "$BIN/zsv_overwrite$EXE" "$f" add "$1" "$2" --no-timestamp > /dev/null || { echo "  FAIL: add $f $1"; rc=1; }
    shift 2
  done
}

cd "$TMP" || exit 1

# A2=X and C2=Z on the first data row, B3=Y on the second
printf 'a,b,c\n1,2,3\n4,5,6\n' > t.csv
add t.csv A2 X C2 Z B3 Y
for p in compat fast; do
  check "select $p" 'a,b,c
X,2,Z
4,Y,6
' '' select --parser $p -1 t.csv
  check "select $p reordered" 'c,b,a
Z,2,X
6,Y,4
' '' select --parser $p -1 t.csv -- c b a
  check "select $p repeated" 'a,c,a,b
X,Z,X,2
4,6,4,Y
' '' select --parser $p -1 t.csv -- a c a b
  check "select $p search input value" 'a,b,c
X,2,Z
' '' select --parser $p -1 -s 2 t.csv
  check "select $p search overwrite value" 'a,b,c
X,2,Z
' '' select --parser $p -1 -s X t.csv
  check "select $p search second overwritten row" 'a,b,c
4,Y,6
' '' select --parser $p -1 -s Y t.csv
  check "select $p regex search" 'a,b,c
X,2,Z
4,Y,6
' '' select --parser $p -1 --regex-search 'Z|Y' t.csv
done
check "select-pull reordered" 'c,b,a
Z,2,X
6,Y,4
' '' select-pull -1 t.csv -- c b a
check "2tsv" 'a	b	c
X	2	Z
4	Y	6
' '' 2tsv -1 t.csv

# fixed width: header overwrite B1=H, and B3=Q on the second data row
printf 'name val\nal   1  \nbo   2  \n' > f.txt
add f.txt B1 H B3 Q
check "fixed" 'name,H
al,1
bo,Q
' '' select --fixed 5,9 -1 f.txt
# rows 1 and 4 are longer than the 4096-byte buffer
{
  printf 'ab cd\n'
  i=0
  while [ $i -lt 512 ]; do printf 'xxxxxxxxxx'; i=$((i + 1)); done
  printf '\nef gh\nij kl\n'
  i=0
  while [ $i -lt 512 ]; do printf 'yyyyyyyyyy'; i=$((i + 1)); done
  printf '\nmn op\n'
} > cut.txt
check "fixed cut rows" 'ab,c
xx,xx
ef,g
ij,k
yy,yy
mn,o
' 'Warning: row 1 truncated
Warning: row 4 truncated
' select --fixed 2,4 -r 1024 -B 4096 cut.txt

# row 0 is the header row: after -R, after skipped blank rows, and for merged header rows
printf 'junk\na,b\n1,2\n' > r.csv
add r.csv B1 H B2 Q
check "skip-head" 'a,H
1,Q
' '' select -1 -R 1 r.csv
check "skip-head keep blank headers" 'a,H
1,Q
' '' select -1 -R 1 --keep-blank-headers r.csv
printf 'junk\nname val\nal   1  \nbo   2  \n' > rf.txt
add rf.txt A2 R1
check "skip-head fixed" 'name,val
R1,1
bo,2
' '' select --fixed 5,9 -1 -R 1 rf.txt
printf '\n\na,b\n1,2\n' > blank.csv
add blank.csv B1 H B2 Q
check "skipped blank rows" 'a,H
1,Q
' - select -1 blank.csv
printf 'a,b\nc,d\n1,2\n' > merged.csv
add merged.csv B1 H B2 Q
check "merged header" 'a c,H
1,Q
' '' select -1 -d 2 merged.csv

# CSV overwrite source: a blank row, an empty key, a non-numeric key, columns out of order within a row
printf 'a,b,c\n1,2,3\n4,5,6\n' > d.csv
printf 'row,col,value\n\n,1,E\nr1,1,N\n1,2,Z\n1,0,X\n2,1,\n' > src.csv
check "csv source" 'a,b,c
X,2,Z
4,,6
' "Warning: overwrite source row skipped: invalid row or column ',1'
Warning: overwrite source row skipped: invalid row or column 'r1,1'
" echo --overwrite src.csv d.csv
printf 'a,b\n1,2\n' > bulk.csv
printf 'row,col,value\n1,1,X\n\n' > bulk-src.csv
check "bulk-add skips blank rows" '' '' overwrite bulk.csv bulk-add bulk-src.csv
check "bulk-add list" 'row,column,value,timestamp,author
1,1,X,,
' '' overwrite bulk.csv list

# a NULL value from a sqlite3 source is an empty value
printf 'a,b\n1,2\n' > nul.csv
add nul.csv B2 V
check "sqlite3 NULL value" 'a,b
1,
' '' echo --overwrite "sqlite3://.zsv/data/nul.csv/overwrite.sqlite3?sql=select row, column, NULL from overwrites order by row, column" nul.csv

echo "  overwrite-apply: $n checks"
exit $rc
