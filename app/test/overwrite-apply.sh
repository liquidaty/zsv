#!/bin/sh
# Regression tests for applying overwrites (-1, echo --overwrite):
# - cells read in any order or more than once get their overwrite: select with reordered or repeated columns,
#   select -s / --regex-search (which read each row twice), under both engines and the pull parser
# - a search of a row with an overwrite matches each cell as cleaned (-w, trimming), in select as in select-pull
# - fixed-width input (--fixed): each row gets its own overwrites, a cut row's warning names its row; -L counts
#   the rows CSV input would (the header, a skipped -R row, merged -d rows, a cut row once)
# - row 0 is the header row after -R (also with --keep-blank-headers or --fixed), skipped blank rows and merged
#   header rows (-d)
# - a CSV overwrite source: blank rows and rows with an invalid row or column are skipped; columns within a row may
#   come in any order; bulk-add stores no entry for them
# - an empty or NULL overwrite value is a value
#
# Usage: overwrite-apply.sh <bin_dir> <tmp_dir> <exe suffix> [runner] (see lib-regress.sh)
set -u

REGRESS_NAME=overwrite-apply
# shellcheck source-path=SCRIPTDIR source=lib-regress.sh
. "$(dirname "$0")/lib-regress.sh"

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
# --unescape rewrites the overwrite value A2 and the input value B2 once, however often they are output
printf 'a,b\n1,x\\ty\n' > u.csv
add u.csv A2 'p\tq'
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
' '' select --parser $p -1 --unescape u.csv -- a a b b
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

# fixed width: header overwrite B1=H, and B3=Q on the second data row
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

# CSV overwrite source: a blank row, an empty key, a non-numeric key, columns out of order within a row
printf 'a,b,c\n1,2,3\n4,5,6\n' > d.csv
printf 'row,col,value\n\n,1,E\nr1,1,N\n1,2,Z\n1,0,X\n2,1,\n' > src.csv
check_err "csv source" 'a,b,c
X,2,Z
4,,6
' "Warning: overwrite source row skipped: invalid row or column ',1'
Warning: overwrite source row skipped: invalid row or column 'r1,1'
" echo --overwrite src.csv d.csv
printf 'a,b\n1,2\n' > bulk.csv
printf 'row,col,value\n1,1,X\n\n' > bulk-src.csv
check_err "bulk-add skips blank rows" '' '' overwrite bulk.csv bulk-add bulk-src.csv
check_err "bulk-add list" 'row,column,value,timestamp,author
1,1,X,,
' '' overwrite bulk.csv list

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

# a NULL value from a sqlite3 source is an empty value
printf 'a,b\n1,2\n' > nul.csv
add nul.csv B2 V
check_err "sqlite3 NULL value" 'a,b
1,
' '' echo --overwrite "sqlite3://.zsv/data/nul.csv/overwrite.sqlite3?sql=select row, column, NULL from overwrites order by row, column" nul.csv

echo "  overwrite-apply: $n checks"
exit $rc
