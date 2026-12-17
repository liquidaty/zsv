#!/bin/sh
# Regression tests for applying overwrites (-1, echo --overwrite) and for bulk operations:
# - cells read in any order or more than once get their overwrite: select with reordered or repeated columns,
#   select -s / --regex-search (which read each row twice), under both engines and the pull parser
# - a search of a row with an overwrite matches each cell as cleaned (-w, trimming), in select as in select-pull
# - fixed-width input (--fixed): each row gets its own overwrites, a cut row's warning names its row; -L counts
#   the rows CSV input would (the header, a skipped -R row, merged -d rows, a cut row once)
# - row 0 is the header row after -R (also with --keep-blank-headers or --fixed), skipped blank rows and merged
#   header rows (-d)
# - a CSV overwrite source: blank rows and rows with an invalid row or column are skipped; columns within a row may
#   come in any order; rows may come in any order, also from a pipe, including the raw order check's edge cases
#   (long indexes, a line longer than its buffer or across two reads); indexes above INT64_MAX stay distinct
# - a sqlite3 overwrite source whose query fails on an entry fails the command
# - bulk operations save all of their entries or none, and name the entry that failed; bulk-add stores no entry for
#   a skipped row; an entry's old value (the file's "old value" column, else --old-value) must match the value of
#   its target cell; a sqlite3 bulk file is read on its own connection
# - a saved overwrite source (-1) applies in unsigned row order; one that fails on an entry fails each command that
#   reads with it, whether the entry is the first, one in the row being loaded, or one reached by skipping the header
#   row's entries; desc and flatten reject -1
# - an empty or NULL overwrite value is a value
#
# Usage: overwrite-apply.sh <bin_dir> <tmp_dir> <exe suffix> [runner] (see lib-regress.sh)
set -u

CMP=${CMP:-"cmp -s"}

REGRESS_NAME=overwrite-apply
# shellcheck source-path=SCRIPTDIR source=lib-regress.sh
. "$(dirname "$0")/lib-regress.sh"

# a source that repeats an error without end (have left set after a failure) must fail its check rather than fill
# the disk: cap each file a command writes at 10-20 MB (512- or 1024-byte blocks, by shell). SIGXFSZ exits 153
ulimit -f 20480 2> /dev/null || true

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

# check_fail <label> <want_stdout> <want_stderr> <command> <args...>: zsv_<command> exits with a failure status
# (1-127, so not killed by a signal) and prints want_stdout (- for any) and want_stderr
check_fail() {
  label=$1 want_out=$2 want_err=$3 cmd=$4
  shift 4
  n=$((n + 1))
  # shellcheck disable=SC2086
  $RUN "$BIN/zsv_$cmd$EXE" "$@" > "$TMP/out" 2> "$TMP/err"
  code=$?
  printf '%s' "$want_out" > "$TMP/want-out"
  printf '%s' "$want_err" > "$TMP/want-err"
  if [ "$code" = 0 ] || [ "$code" -ge 128 ] || { [ "$want_out" != - ] && ! $CMP "$TMP/out" "$TMP/want-out"; } ||
    ! $CMP "$TMP/err" "$TMP/want-err"; then
    echo "  FAIL [$label]: exit $code"
    echo "    stdout: $(head -c 300 "$TMP/out")"
    echo "    stderr: $(head -c 300 "$TMP/err")"
    rc=1
  fi
}

cd "$TMP" || exit 1

### applying overwrites in any cell read order

# A2=X and C2=Z on the first data row, B3=Y on the second
printf 'a,b,c\n1,2,3\n4,5,6\n' > t.csv
add t.csv A2 X C2 Z B3 Y
# --unescape rewrites the overwrite value A2 and the input value B2 once, however often they are output
printf 'a,b\n1,x\\ty\n' > un.csv
add un.csv A2 'p\tq'
for p in compat fast; do
  check_err "select $p" 'a,b,c
X,2,Z
4,Y,6
' '' select --parser $p -1 t.csv
  check_err "select $p reordered" 'c,b,a
Z,2,X
6,Y,4
' '' select --parser $p -1 t.csv -- c b a
  check_err "select $p repeated" 'a,c,a,b
X,Z,X,2
4,6,4,Y
' '' select --parser $p -1 t.csv -- a c a b
  check_err "select $p repeated unescaped" 'a,a,b,b
p	q,p	q,x	y,x	y
' '' select --parser $p -1 --unescape un.csv -- a a b b
  check_err "select $p search input value" 'a,b,c
X,2,Z
' '' select --parser $p -1 -s 2 t.csv
  check_err "select $p search overwrite value" 'a,b,c
X,2,Z
' '' select --parser $p -1 -s X t.csv
  check_err "select $p search second overwritten row" 'a,b,c
4,Y,6
' '' select --parser $p -1 -s Y t.csv
  check_err "select $p regex search" 'a,b,c
X,2,Z
4,Y,6
' '' select --parser $p -1 --regex-search 'Z|Y' t.csv
done
check_err "select-pull reordered" 'c,b,a
Z,2,X
6,Y,4
' '' select-pull -1 t.csv -- c b a
# a search of a row with an overwrite reads each cell cleaned (-w, trimming), the overwrite value included, as
# select-pull's search does: C2 cleans to "k m", the overwrite B3 to "p q"
printf 'a,b,c\n1,2,"  k  m "\n4,5,6\n' > w.csv
add w.csv A2 X B3 '  p  q '
for c in select select-pull; do
  check_err "$c search cleaned input value" 'a,b,c
' '' $c -1 -w -s mm w.csv
  check_err "$c search cleaned overwrite value" 'a,b,c
4,p q,6
' '' $c -1 -w -s 'p q' w.csv
  check_err "$c search trimmed overwrite value" 'a,b,c
' '' $c -1 -s ' p' w.csv
done
check_err "select regex search cleaned" 'a,b,c
X,2,k m
' '' select -1 -w --regex-search 'k m' w.csv
check_err "select regex search cleaned no match" 'a,b,c
' '' select -1 -w --regex-search 'k mm' w.csv
check_err "2tsv" 'a	b	c
X	2	Z
4	Y	6
' '' 2tsv -1 t.csv

### fixed width

# header overwrite B1=H, and B3=Q on the second data row
printf 'name val\nal   1  \nbo   2  \n' > f.txt
add f.txt B1 H B3 Q
check_err "fixed" 'name,H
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
check_err "fixed cut rows" 'ab,c
xx,xx
ef,g
ij,k
yy,yy
mn,o
' 'Warning: row 1 truncated
Warning: row 4 truncated
' select --fixed 2,4 -r 1024 -B 4096 cut.txt
# -L counts rows as for CSV: the header, and a cut row once
check_err "fixed limit" 'name,H
al,1
' '' select --fixed 5,9 -1 -L 2 f.txt
check_err "fixed cut rows limit" 'ab,c
xx,xx
ef,g
' 'Warning: row 1 truncated
' select --fixed 2,4 -r 1024 -B 4096 -L 3 cut.txt

### the header row

# row 0 is the header row: after -R, after skipped blank rows, and for merged header rows
printf 'junk\na,b\n1,2\n' > r.csv
add r.csv B1 H B2 Q
check_err "skip-head" 'a,H
1,Q
' '' select -1 -R 1 r.csv
check_err "skip-head keep blank headers" 'a,H
1,Q
' '' select -1 -R 1 --keep-blank-headers r.csv
printf 'junk\nname val\nal   1  \nbo   2  \n' > rf.txt
add rf.txt A2 R1
check_err "skip-head fixed" 'name,val
R1,1
bo,2
' '' select --fixed 5,9 -1 -R 1 rf.txt
check_err "skip-head fixed limit" 'name,val
R1,1
' '' select --fixed 5,9 -1 -R 1 -L 3 rf.txt
printf '\n\na,b\n1,2\n' > blank.csv
add blank.csv B1 H B2 Q
check_err "skipped blank rows" 'a,H
1,Q
' - select -1 blank.csv
printf 'a,b\nc,d\n1,2\n' > merged.csv
add merged.csv B1 H B2 Q
check_err "merged header" 'a c,H
1,Q
' '' select -1 -d 2 merged.csv
printf 'name\nunit\nal  \nbo  \n' > mf.txt
check_err "merged header fixed limit" 'name unit
al
' '' select --fixed 4 -d 2 -L 3 mf.txt

### CSV overwrite source

# a blank row, an empty key, a non-numeric key, columns out of order within a row
printf 'a,b,c\n1,2,3\n4,5,6\n' > d.csv
printf 'row,col,value\n\n,1,E\nr1,1,N\n1,2,Z\n1,0,X\n2,1,\n' > src.csv
check_err "csv source" 'a,b,c
X,2,Z
4,,6
' "Warning: overwrite source row skipped: invalid row or column ',1'
Warning: overwrite source row skipped: invalid row or column 'r1,1'
" echo --overwrite src.csv d.csv

# a CSV source in any row order gives the result of the same entries sorted: rows out of order, a cell given twice
# (the first entry wins), an invalid row (warned about once)
printf 'a,b,c\n1,2,3\n4,5,6\n7,8,9\n' > u.csv
printf 'row,col,value,author\n3,2,R3,ann\n2,1,first,bo\nx,1,N\n1,0,R1,cy\n2,1,second,di\n0,1,H\n' > u-src.csv
printf 'row,col,value,author\n0,1,H\n1,0,R1,cy\n2,1,first,bo\n3,2,R3,ann\n' > u-sorted.csv
U_WANT='a,H,c
R1,2,3
4,first,6
7,8,R3
'
check_err "unsorted csv source" "$U_WANT" "Warning: overwrite source row skipped: invalid row or column 'x,1'
" echo --overwrite u-src.csv u.csv
check_err "sorted csv source" "$U_WANT" '' echo --overwrite u-sorted.csv u.csv
# a quoted index is an index: its entry out of row order is sorted too
printf 'row,col,value,author\n3,2,R3\n"2","1",first\n"1",0,R1\n0,"1",H\n' > u-quoted.csv
check_err "unsorted csv source, quoted index" "$U_WANT" '' echo --overwrite u-quoted.csv u.csv
# rows as the parser reads them, whether the raw order check decides (BOM, CRLF) or the parser does (a quote, a
# lone CR); empty rows before the header are skipped, with one warning
SKIP2='Warning: skipped 2 empty header rows; suggest using:
  --skip-head 2
'
printf '\357\273\277\r\n,,\r\nrow,col,value\r\n3,2,R3\r\n2,1,first\r\n1,0,R1\r\n0,1,H\r\n' > u-crlf.csv
printf '\357\273\277\r\n,,\r\nrow,col,value\r\n0,1,H\r\n1,0,R1\r\n2,1,first\r\n3,2,R3' > u-crlf-sorted.csv
printf '\n,\nrow,col,value\n3,2,R3\n2,1,"first"\n1,0,R1\n0,1,H\n' > u-quote-value.csv
printf '\r,\rrow,col,value\r3,2,R3\r2,1,first\r1,0,R1\r0,1,H\r' > u-cr.csv
for f in u-crlf.csv u-crlf-sorted.csv u-quote-value.csv u-cr.csv; do
  check_err "csv source rows: $f" "$U_WANT" "$SKIP2" echo --overwrite "$f" u.csv
done
# the raw order check's edge cases. An index of 10 or more digits (leading zeros, one above 32 bits, one above
# SIZE_MAX that is invalid); a line longer than the check's 64 KB buffer, which the parser then checks
printf 'row,col,value\n0000000000,1,H\n1,0,R1\n5000000000,0,X\n00000000002,1,first\n3,2,R3\n99999999999999999999,1,N\n' \
  > u-digits.csv
# a build whose size_t has 32 bits (wasm) also skips the index above 32 bits, and cannot hold an index above INT64_MAX
printf 'row,col,value\n4294967296,0,X\n' > u-probe.csv
IDX64=1
$RUN "$BIN/zsv_echo$EXE" --overwrite u-probe.csv u.csv 2>&1 > /dev/null | grep -q 'invalid row' && IDX64=
U_DIGITS_ERR=''
[ -z "$IDX64" ] && U_DIGITS_ERR="Warning: overwrite source row skipped: invalid row or column '5000000000,0'
"
check_err "unsorted csv source, long indexes" "$U_WANT" "${U_DIGITS_ERR}Warning: overwrite source row skipped: invalid row or column '99999999999999999999,1'
" echo --overwrite u-digits.csv u.csv
LONG64K=$(awk 'BEGIN { while (k++ < 66000) printf "y" }')
printf 'row,col,value\n0,1,H\n1,0,R1\n5,0,%s\n2,1,first\n3,2,R3\n' "$LONG64K" > u-long.csv
printf 'row,col,value\n0,1,H\n1,0,R1\n2,1,first\n3,2,R3\n5,0,%s\n' "$LONG64K" > u-long-sorted.csv
for f in u-long.csv u-long-sorted.csv; do
  check_err "csv source, a line longer than the order check buffer: $f" "$U_WANT" '' echo --overwrite "$f" u.csv
done
# 16-byte lines after a 26-byte header: the line at byte 65530 spans the check's first two reads after its row
# index, and is the one out of row order
awk 'BEGIN {
  print "row,col,value,author,note"
  for (k = 0; k < 4094; k++) print "000002,1,first2"
  print "000001,0,R1xxxx"
  print "000003,2,R3xxxx"
}' > u-split.csv
check_err "unsorted csv source, a line across two reads" 'a,b,c
R1xxxx,2,3
4,first2,6
7,8,R3xxxx
' '' echo --overwrite u-split.csv u.csv
if [ -z "$RUN" ] && mkfifo u-fifo 2> /dev/null; then # a stream that cannot be reread, sorted or not
  for f in u-src.csv u-sorted.csv; do
    cat "$f" > u-fifo &
    writer=$!
    check "csv source from a pipe: $f" "$U_WANT" echo --overwrite u-fifo u.csv
    kill "$writer" 2> /dev/null # a run that failed before opening the fifo leaves the writer blocked
    wait "$writer"
  done
fi
# indexes above INT64_MAX are distinct, and sort after the others (none matches an input row)
printf 'a,b\n1,2\n' > h.csv
printf 'row,col,value\n9223372036854775809,1,big2\n1,1,one\n9223372036854775808,1,big1\n18446744073709551615,0,max\n' \
  > h-src.csv
if [ -n "$IDX64" ]; then
  check_err "unsorted csv source, indexes above INT64_MAX" 'a,b
1,one
' '' echo --overwrite h-src.csv h.csv
fi

### sqlite3 overwrite source

# a query that fails on an entry fails the command: on its first entry (at the start), or on a later one (the rows
# before it are written)
printf 'a,b\n1,2\n3,4\n5,6\n' > e.csv
add e.csv B2 ok B3 bad B4 z
E_DB=.zsv/data/e.csv/overwrite.sqlite3
# abs() of the lowest integer fails with "integer overflow" when the query reaches the entry whose value is "bad"
E_SQL="select row, column, case when value = 'bad' then abs(-9223372036854775807 - 1 - row * 0) else value end from overwrites"
check_fail "sqlite3 source fails on its first entry" '' "Overwrite source sqlite3://$E_DB?sql=$E_SQL order by value = 'bad' desc: integer overflow
" echo --overwrite "sqlite3://$E_DB?sql=$E_SQL order by value = 'bad' desc" e.csv
check_fail "sqlite3 source fails on a later entry" 'a,b
1,ok
' "Overwrite source sqlite3://$E_DB?sql=$E_SQL order by row: integer overflow
" echo --overwrite "sqlite3://$E_DB?sql=$E_SQL order by row" e.csv

# a NULL value from a sqlite3 source is an empty value
printf 'a,b\n1,2\n' > null-value.csv
add null-value.csv B2 V
check_err "sqlite3 NULL value" 'a,b
1,
' '' echo --overwrite "sqlite3://.zsv/data/null-value.csv/overwrite.sqlite3?sql=select row, column, NULL from overwrites order by row, column" null-value.csv

### bulk operations

printf 'a,b\n1,2\n' > bulk.csv
printf 'row,col,value\n1,1,X\n\n' > bulk-src.csv
check_err "bulk-add skips blank rows" '' '' overwrite bulk.csv bulk-add bulk-src.csv
check_err "bulk-add list" 'row,column,value,timestamp,author
1,1,X,,
' '' overwrite bulk.csv list

# a bulk operation saves all of its entries or none: a failed entry fails the command, names the entry's data row
# (in file order, also from a file out of row order) and saves nothing
printf 'a,b,c\n1,2,3\n4,5,6\n7,8,9\n' > atomic.csv
add atomic.csv B3 existing
printf 'row,col,value\n1,0,first\n2,1,conflict\n3,2,third\n' > atomic-src.csv
check_fail "bulk-add all or none" - 'Value already exists at row 2 and column 1, use --force to force insert
Saved no entries from atomic-src.csv: its data row 2 (row 2, column 1) failed
' overwrite atomic.csv bulk-add atomic-src.csv
printf 'row,col,value\n3,2,third\n1,0\n2,2,x\n' > atomic-novalue.csv
check_fail "bulk-add all or none, missing value" - 'No value for row 1 and column 0
Saved no entries from atomic-novalue.csv: its data row 2 (row 1, column 0) failed
' overwrite atomic.csv bulk-add atomic-novalue.csv
check_err "bulk-add all or none: list" 'row,column,value,timestamp,author
2,1,existing,,
' '' overwrite atomic.csv list

# bulk-add from a file out of row order stores every entry; the sqlite source then applies them the same way
printf 'row,col,value,author\n3,2,R3,ann\n2,1,first,bo\n1,0,R1,cy\n0,1,H\n' > u-bulk.csv
check_err "bulk-add unsorted" '' '' overwrite u.csv bulk-add u-bulk.csv
check_err "bulk-add unsorted: apply" "$U_WANT" '' echo --apply-overwrites u.csv
# and keeps each entry's old value: an old value replaces the cell that holds it
printf 'row,col,value,timestamp,old value\n3,2,R3b,1731620001,R3\n1,2,Y,,\n' > u-old.csv
check_err "bulk-add unsorted old value" '' '' overwrite u.csv bulk-add u-old.csv
U_OLD_LIST='row,column,value,timestamp,author
0,1,H,,
1,0,R1,,cy
1,2,Y,,
2,1,first,,bo
3,2,R3b,1731620001,
'
check_err "bulk-add unsorted old value: list" "$U_OLD_LIST" '' overwrite u.csv list

# an old value must match the target cell, not any saved value: a mismatch fails add, and fails a bulk-add whole
check_fail "add old value of another cell" - 'Old value does not match the value at row 2 and column 1
' overwrite u.csv add 2-1 X --old-value H --no-timestamp
printf 'row,col,value,old value\n3,1,Z,\n2,1,X,H\n' > u-old-bad.csv
check_fail "bulk-add old value of another cell" - 'Old value does not match the value at row 2 and column 1
Saved no entries from u-old-bad.csv: its data row 2 (row 2, column 1) failed
' overwrite u.csv bulk-add u-old-bad.csv
check_err "old value mismatch: list unchanged" "$U_OLD_LIST" '' overwrite u.csv list

# an entry's old value comes from the bulk file's "old value" column when it has one (an empty cell: none), else from
# --old-value
printf 'a,b,c\n1,2,3\n4,5,6\n' > ov.csv
add ov.csv B2 Y C2 Z
printf 'row,col,value,old value\n1,1,Y2,Y\n2,0,new,\n' > ov-col.csv
check_err "bulk-add old value column over --old-value" '' '' overwrite ov.csv bulk-add ov-col.csv --old-value nope
printf 'row,col,value\n1,2,Z2\n' > ov-nocol.csv
check_fail "bulk-add --old-value without the column, mismatch" - 'Old value does not match the value at row 1 and column 2
Saved no entries from ov-nocol.csv: its data row 1 (row 1, column 2) failed
' overwrite ov.csv bulk-add ov-nocol.csv --old-value nope
check_err "bulk-add --old-value without the column" '' '' overwrite ov.csv bulk-add ov-nocol.csv --old-value Z
# from a file out of row order too: the entry for 1-1 holds Y2 and passes, the one for 2-0 does not
printf 'row,col,value\n2,0,new2\n1,1,Y3\n' > ov-nocol-unsorted.csv
check_fail "bulk-add --old-value without the column, unsorted" - 'Old value does not match the value at row 2 and column 0
Saved no entries from ov-nocol-unsorted.csv: its data row 1 (row 2, column 0) failed
' overwrite ov.csv bulk-add ov-nocol-unsorted.csv --old-value Y2
check_err "bulk-add old value: list" 'row,column,value,timestamp,author
1,1,Y2,,
1,2,Z2,,
2,0,new,,
' '' overwrite ov.csv list

# a sqlite3 bulk file is read on its own connection: its entries are added to the target's overwrites; a failed
# entry is named by its row and column
printf 'a,b\n1,2\n' > from-db.csv
check_err "bulk-add from sqlite3" '' '' overwrite from-db.csv bulk-add .zsv/data/u.csv/overwrite.sqlite3
check_err "bulk-add from sqlite3: list" "$U_OLD_LIST" '' overwrite from-db.csv list
check_fail "bulk-add from sqlite3, conflict" - 'Value already exists at row 0 and column 1, use --force to force insert
Saved no entries from .zsv/data/u.csv/overwrite.sqlite3: its entry for row 0, column 1 failed
' overwrite from-db.csv bulk-add .zsv/data/u.csv/overwrite.sqlite3

# indexes above INT64_MAX are distinct entries, from a file out of row order too; list shows them in unsigned order
if [ -n "$IDX64" ]; then
  check_err "bulk-add indexes above INT64_MAX" '' '' overwrite h.csv bulk-add h-src.csv
  check_err "bulk-add indexes above INT64_MAX: list" 'row,column,value,timestamp,author
1,1,one,,
9223372036854775808,1,big1,,
9223372036854775809,1,big2,,
18446744073709551615,0,max,,
' '' overwrite h.csv list
  # the saved overwrites apply in unsigned row order too: the rows above INT64_MAX come after row 1
  check_err "bulk-add indexes above INT64_MAX: apply" 'a,b
1,one
' '' echo --apply-overwrites h.csv
  check_err "bulk-add indexes above INT64_MAX: select -1" 'a,b
1,one
' '' select -1 h.csv
fi

### desc and flatten read raw cells, which overwrites do not reach: they reject -1

printf 'k,b\n1,2\n' > raw.csv
for opt in -1 --apply-overwrites; do
  check_fail "desc $opt" '' "(desc) 1: cannot apply overwrites (-1, --apply-overwrites)
" desc "$opt" raw.csv
  check_fail "flatten $opt" '' "(flatten) 1: cannot apply overwrites (-1, --apply-overwrites)
" flatten "$opt" raw.csv --row-id k --col-name b -V b
done

### a saved overwrite source (-1) that fails on an entry fails each command that reads with it

# the saved "overwrites" is a view whose value fails with "integer overflow" (abs() of the lowest integer) at the
# entry "bad": the first entry of first.csv, and the second of mid.csv and skip.csv. The (row, column) index lets the
# source read the view an entry at a time, so mid.csv fails after its first data row. skip.csv's first entry is for
# the header row, which takes no overwrites: loading data row 1 skips it, and fails on the next
if [ -n "$RUN" ] || ! command -v sqlite3 > /dev/null; then
  echo "  overwrite-apply: failing -1 source checks skipped (no sqlite3 command)"
else
  for f in first mid skip; do
    printf 'k,b\n1,2\n3,4\n5,6\n' > "$f.csv"
    if [ "$f" = first ]; then
      entries="(1, 1, 'bad', null, null)"
    elif [ "$f" = skip ]; then
      entries="(0, 1, 'ok', null, null), (1, 1, 'bad', null, null)"
    else
      entries="(1, 1, 'ok', null, null), (2, 1, 'bad', null, null)"
    fi
    mkdir -p ".zsv/data/$f.csv"
    sqlite3 ".zsv/data/$f.csv/overwrite.sqlite3" "create table ow(row integer, column integer, value string,
      timestamp varchar(25), author varchar(25)); create unique index ow_uix on ow(row, column);
      insert into ow values $entries; create view overwrites as select row, column, case when value = 'bad'
      then abs(-9223372036854775807 - 1 - row * 0) else value end as value, timestamp, author from ow"
  done
  # a sheet that does not fail would wait for keys: perl ends any command after 20 s (exit 142)
  ALARM=
  command -v perl > /dev/null && ALARM="perl -e alarm(20);exec(@ARGV)"
  # mid.csv and skip.csv: the commands whose output uses the overwrites. count loads none past the first
  for args in 'select -1 F' 'select-pull -1 F' 'echo -1 F' '2json -1 F' '2toon -1 F' '2tsv -1 F' 'check -1 F' \
    'pretty -1 F' 'serialize -1 F' 'stack -1 F F' 'paste -1 F F' 'compare -1 F F' '2db -1 -o out.db F' 'sheet -1 F' \
    'count -1 F' 'count-pull -1 F'; do
    for f in first mid skip; do
      case "$f $args" in "mid count"* | "skip count"*) continue ;; esac
      # shellcheck disable=SC2046 # one command's words
      set -- $(echo "$args" | sed "s/F/$f.csv/g")
      cmd=$1
      shift
      [ -f "$BIN/zsv_$cmd$EXE" ] || continue # e.g. sheet, in a build without curses
      [ "$cmd" = sheet ] && [ -z "$ALARM" ] && continue
      n=$((n + 1))
      rm -f out.db
      $ALARM "$BIN/zsv_$cmd$EXE" "$@" < /dev/null > "$TMP/out" 2> "$TMP/err"
      code=$?
      awk '{ gsub(/\\/, "/"); sub(/\r$/, ""); print }' "$TMP/err" > "$TMP/err.normalized"
      # 255: sheet exits -1 on any failure; 128-254: a signal or the alarm
      if [ "$code" = 0 ] || { [ "$code" -ge 128 ] && [ "$code" != 255 ]; } ||
        ! grep -qx "Overwrite source .zsv/data/$f.csv/overwrite.sqlite3: integer overflow" "$TMP/err.normalized"; then
        echo "  FAIL [failing -1 source, $f entry: $cmd]: exit $code, stderr: $(head -c 300 "$TMP/err")"
        rc=1
      fi
    done
  done
fi

### the row buffer

# columns 63 (the last direct slot), 64 and 70 (the sorted entries above it) of an 80-column file. In row 1 a long
# value grows the value buffer after other values are loaded, and a CSV source repeats a slot and an entry column
# (the first entry wins); row 2 has only a column above 63
awk 'BEGIN { for (r = 0; r < 3; r++) { for (c = 0; c < 80; c++) printf "%s%s", (c ? "," : ""), (r ? "v" r "_" c : "h" c); print "" } }' > wide.csv
LONGV=$(awk 'BEGIN { while (k++ < 300) printf "w" }')
printf 'row,col,value\n1,63,A63\n1,64,A64_v6\n1,70,%s\n1,63,dup63\n1,70,dup70\n1,0,B0\n2,64,C64_value_12\n' "$LONGV" > wide-src.csv
awk -v long="$LONGV" 'BEGIN { FS = OFS = "," }
  NR == 2 { $1 = "B0"; $64 = "A63"; $65 = "A64_v6"; $71 = long }
  NR == 3 { $65 = "C64_value_12" } { print }' wide.csv > wide-want.csv
check_err "wide row, CSV source" "$(cat wide-want.csv)
" '' echo --overwrite wide-src.csv wide.csv
add wide.csv BL2 A63 BM2 A64_v6 BS2 "$LONGV" A2 B0 BM3 C64_value_12
for p in compat fast; do
  check_err "wide row $p reordered" "h70,h64,h63,h0,h1
$LONGV,A64_v6,A63,B0,v1_1
v2_70,C64_value_12,v2_63,v2_0,v2_1
" '' select --parser $p -1 wide.csv -- h70 h64 h63 h0 h1
done

echo "  overwrite-apply: $n checks"
exit $rc
