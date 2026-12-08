#!/bin/sh
# Regression tests for wrong or missing cell values:
# - --only-crlf: a cell holding only a lone \n or \r, and an unquoted cell after a quoted one
# - a row longer than the parse buffer (a cut row): the cut row delivers its truncated last cell, a quoted cell
#   after the cut point is parsed as quoted, and a cut that falls just after a delimiter starts a new cell
# - flatten --row-id matches the whole column name, also on a cut header
# - stack -d 2 (merged header rows), and a header-only file with no final newline
# - select --parser fast trims quoted cells, giving the values compat gives, also for repeated output columns
# - select --parser fast -j: the same output as a serial run
# - check --display-row shows a row as CSV built from its values under both engines, with any delimiter; check
#   finds a character split by a "" pair after a closing quote
# - overwrites (-1): values are quoted as needed, -S applies them, 2tsv and check read them, overwrite list quotes them
# Every parser case runs under both engines.
#
# Usage: cell-regressions.sh <bin_dir> <tmp_dir> <exe suffix> [runner]
#   bin_dir holds the standalone zsv_<command> binaries; runner: command that runs them, e.g. node for an emcc build
set -u

BIN="$1"
TMP="$2/cell-regressions"
EXE="${3:-}"
RUN="${4:-}"
rm -rf "$TMP" && mkdir -p "$TMP" || exit 1

rc=0
n=0

# check <label> <want_stdout> <command> <args...>: the command must exit 0 and print want_stdout (any output if
# want_stdout is -)
check() {
  label=$1 want_out=$2 cmd=$3
  shift 3
  n=$((n + 1))
  # $RUN is unquoted so that an empty runner adds no argument
  # shellcheck disable=SC2086
  $RUN "$BIN/zsv_$cmd$EXE" "$@" > "$TMP/out" 2> "$TMP/err"
  code=$?
  printf '%s' "$want_out" > "$TMP/want-out"
  if [ "$code" != 0 ] || { [ "$want_out" != - ] && ! cmp -s "$TMP/out" "$TMP/want-out"; }; then
    echo "  FAIL [$label]: exit $code"
    echo "    stdout: $(head -c 300 "$TMP/out")"
    echo "    stderr: $(head -c 300 "$TMP/err")"
    rc=1
  fi
}

# check_err <label> <want> <args>: zsv_check exits 1 and prints <want> (printf %b escapes) on stdout and stderr
check_err() {
  label=$1 want_out=$2
  shift 2
  n=$((n + 1))
  # shellcheck disable=SC2086
  $RUN "$BIN/zsv_check$EXE" "$@" > "$TMP/out" 2>&1
  code=$?
  printf '%b' "$want_out" > "$TMP/want-out"
  if [ "$code" != 1 ] || ! cmp -s "$TMP/out" "$TMP/want-out"; then
    echo "  FAIL [$label]: exit $code"
    echo "    output: $(head -c 300 "$TMP/out")"
    rc=1
  fi
}

# repeat <n> <char>: the char n times
repeat() {
  awk -v n="$1" -v c="$2" 'BEGIN { while (k++ < n) printf "%s", c }'
}

LONG=$(repeat 5000 x)
CR=$(printf '\r')
printf 'x\r\n\n\r\n' > "$TMP/crlf-lone-lf.csv"
printf '"ab",xy\nz\r\n"q",\r\r\r\n' > "$TMP/crlf-after-quoted.csv"
printf 'a,b\n%s,"q\nz",t\n1,2\n3,4\n' "$LONG" > "$TMP/cut-then-quote.csv"
# with -B 4096 the cut falls just after the delimiter that follows the 4095 x's
printf 'a,b\n%s,"p\nq",z\n1,2\n' "$(repeat 4095 x)" > "$TMP/cut-at-delim.csv"
printf '%s\na,b\n1,2\n' "$LONG" > "$TMP/cut-header.csv"
# 3000 two-byte characters: with -B 4096 the cut splits one, which the cut cell drops
printf 'a,b\n12,%s\n1,2\n' "$(repeat 3000 "$(printf '\303\251')")" > "$TMP/cut-utf8.csv"
printf 'a,b\n"%s\n%s",z\n1,2\n' "$LONG" "$LONG" > "$TMP/cut-in-quote.csv"
printf 'h,%s\n1,2\n' "$LONG" > "$TMP/cut-header-flatten.csv"
# --row-id abc must not match column a, whose name is a prefix of abc
printf 'a,abc,n,v\n1,x,c1,v1\n2,x,c2,v2\n' > "$TMP/flatten-names.csv"
# a row cut more than once: flatten's cell handler must not run on the rest of the cut row
printf 'h,n,v\n1,"%s%s",a\n1,c,b\n' "$LONG" "$LONG" > "$TMP/recut-flatten.csv"
printf 'a,b\n1,2\n3,4\n' > "$TMP/stack.csv"
printf 'a,b' > "$TMP/header-no-newline.csv"
printf 'a,b\n  x  ," y "\n\t1\t,"  "\n"p""q"," r""s "\n" a, b ","\302\240z\302\240"\n"\000w"," \000"\n v,w \n"a""x" b,"a\000 "\n"q\000" ,"c" \n' > "$TMP/trim.csv"

for p in compat fast; do
  check "$p only-crlf lone lf" 'x
"
"
' echo --parser $p --only-crlf "$TMP/crlf-lone-lf.csv"
  check "$p only-crlf after quoted" "ab,\"xy
z\"
q,\"$CR$CR\"
" echo --parser $p --only-crlf "$TMP/crlf-after-quoted.csv"
  check "$p cut row then quote" '3
' count --parser $p -r 1024 -B 4096 "$TMP/cut-then-quote.csv"
  check "$p cut row at delimiter" '2
' count --parser $p -r 1024 -B 4096 "$TMP/cut-at-delim.csv"
  check "$p cut row at delimiter, cells" "a,b
$(repeat 4095 x)
1,2
" echo --parser $p -r 1024 -B 4096 "$TMP/cut-at-delim.csv"
  check "$p cut splits a character" "a,b
12,$(repeat 2046 "$(printf '\303\251')")
1,2
" echo --parser $p -r 1024 -B 4096 "$TMP/cut-utf8.csv"
  check "$p cut inside quote" '2
' count --parser $p -r 1024 -B 4096 "$TMP/cut-in-quote.csv"
  check "$p cut row cell" "a,b
$(repeat 4096 x),
1,2
3,4
" select --parser $p -r 1024 -B 4096 "$TMP/cut-then-quote.csv"
  check "$p cut header" "$(repeat 4096 x)
a
1
" select --parser $p -r 1024 -B 4096 "$TMP/cut-header.csv"
  check "$p cut header -S" "$(repeat 4096 x)
a
1
" select --parser $p -r 1024 -B 4096 -S "$TMP/cut-header.csv"
  # values: the output, re-read by compat echo, equals compat's
  # each column is read more than once: a cell's cleaning must leave it to read the same again
  $RUN "$BIN/zsv_select$EXE" --parser $p "$TMP/trim.csv" -- a b a b b 2> /dev/null |
    $RUN "$BIN/zsv_echo$EXE" --parser compat > "$TMP/trim.$p" 2> /dev/null
done
n=$((n + 1))
if ! printf 'a,b,a,b,b\nx,y,x,y,y\n1,,1,,\n"p""q","r""s","p""q","r""s","r""s"\n"a, b",z,"a, b",z,z\nw,,w,,\nv,w,v,w,w\n"a""x b",a\000,"a""x b",a\000,a\000\nq\000,c,q\000,c,c\n' |
  cmp -s - "$TMP/trim.compat" ||
  ! cmp -s "$TMP/trim.compat" "$TMP/trim.fast"; then
  echo "  FAIL [select trim]: compat $(cat "$TMP/trim.compat"); fast $(cat "$TMP/trim.fast")"
  rc=1
fi

# parallel select (-j; a file over 2 MB) under the fast engine: each chunk trims in its own scratch buffer
# shellcheck disable=SC2086
if $RUN "$BIN/zsv_select$EXE" --help 2> /dev/null | grep -q -- --jobs; then # not built with ZSV_NO_PARALLEL
  # test-cell-regressions (Makefile) reruns par.csv under PREFIX, i.e. under leaks(1) with LEAKS=1
  awk 'BEGIN { for (i = 0; i < 150000; i++) printf "\" a%d \",x%d ,\"b\"\"%d\"\n", i, i, i }' > "$TMP/par.csv"
  n=$((n + 1))
  # shellcheck disable=SC2086
  $RUN "$BIN/zsv_select$EXE" --parser fast -n "$TMP/par.csv" -- 1 2 1 3 > "$TMP/par.serial" 2> /dev/null
  # shellcheck disable=SC2086
  $RUN "$BIN/zsv_select$EXE" --parser fast -j 4 -n "$TMP/par.csv" -- 1 2 1 3 > "$TMP/par.j4" 2> "$TMP/par.err"
  if [ "$(wc -l < "$TMP/par.j4")" -ne 150000 ] || ! cmp -s "$TMP/par.serial" "$TMP/par.j4" ||
    [ "$(sed -n 2p "$TMP/par.j4")" != '"a1",x1,"a1","b""1"' ]; then
    echo "  FAIL [select fast -j 4]: $(head -c 300 "$TMP/par.err")"
    rc=1
  fi
fi

check "flatten --row-id whole name" 'abc,c1,c2
x,v1,v2
' flatten --row-id abc --col-name n -V v "$TMP/flatten-names.csv"
check "flatten --row-id on cut header" - flatten --row-id 1 -r 1024 -B 4096 "$TMP/cut-header-flatten.csv"
check "flatten --row-id, cut header" 'h,2
1,
' flatten --row-id h -V 1 -r 1024 -B 4096 "$TMP/cut-header-flatten.csv"

check "flatten on a row cut twice" "h,$(repeat 4093 x),c
1,,b
" flatten --row-id h --col-name n -V v -r 1024 -B 4096 "$TMP/recut-flatten.csv"

check "stack -d 2" 'a 1,b 2
3,4
3,4
' stack -d 2 "$TMP/stack.csv" "$TMP/stack.csv"
check "stack header no newline" 'a,b
' stack "$TMP/header-no-newline.csv"

# check --display-row shows a row as CSV built from its cell values, the same under both engines: quotes only where
# needed, a quoted first or last cell, "" pairs, text after a closing quote, CRLF, and a last row with no newline
printf 'a,b\n1,"x,y","q"\n"x",2,"a""b"\r\n"q"  ,"r" s,t\n"p",q,"\303\251"' > "$TMP/display-row.csv"
# a valid value with a "" pair before text after its closing quote
printf 'a,b\n"a""b"\303\251,x\n' > "$TMP/display-row-utf8.csv"
printf 'a,b\n"\377",x,y\n' > "$TMP/display-row-bad-utf8.csv"
# a split character after a "" pair and a closing quote: collapsing the pair must not make the row's bytes valid
printf 'h1,h2\n""""\342\202,x\n' > "$TMP/split-utf8-3.csv"
printf 'h1,h2\n""""\360\237\230,x\n' > "$TMP/split-utf8-4.csv"
# other delimiters: a value holding the delimiter is quoted, a comma is not
printf 'a;b\n"x;y";"p,q";z\n' > "$TMP/display-row-semi.csv"
printf 'a\tb\n"x\ty"\tq\tz\n' > "$TMP/display-row-tab.tsv"
for p in compat fast; do
  check_err "$p check --display-row" 'Row 1 column count (3) differs from header (2): 1,"x,y",q
Row 2 column count (3) differs from header (2): x,2,"a""b"
Row 3 column count (3) differs from header (2): q  ,r s,t
Row 4 column count (3) differs from header (2): p,q,\0303\0251
' --parser $p --display-row "$TMP/display-row.csv"
  check "$p check quoted valid utf8" '' check --parser $p "$TMP/display-row-utf8.csv"
  check_err "$p check --display-row invalid utf8" 'Row 1 column count (3) differs from header (2): \0377,x,y
Row 1 invalid utf8: \0377,x,y
' --parser $p --display-row "$TMP/display-row-bad-utf8.csv"
  check_err "$p check split 3-byte character" 'Row 1 invalid utf8\n' --parser $p "$TMP/split-utf8-3.csv"
  check_err "$p check split 4-byte character" 'Row 1 invalid utf8\n' --parser $p "$TMP/split-utf8-4.csv"
  check_err "$p check -O ; --display-row" 'Row 1 column count (3) differs from header (2): "x;y";p,q;z\n' --parser $p \
    -O ';' --display-row "$TMP/display-row-semi.csv"
  check_err "$p check -t --display-row" 'Row 1 column count (3) differs from header (2): "x\ty"\tq\tz\n' --parser $p \
    -t --display-row "$TMP/display-row-tab.tsv"
done

# a failed write to -o is an error: a file size limit of 0 makes each write to a file fail (EFBIG once SIGXFSZ is
# ignored). The limit covers every file the subshell writes, so stderr and the exit code leave through pipes.
# Native builds only: a runner would write under the same limit
if [ -z "$RUN" ]; then
  for out in -o stdout; do
    n=$((n + 1))
    code=$({ (
      trap '' XFSZ
      ulimit -f 0 || exit 2
      if [ $out = -o ]; then
        "$BIN/zsv_check$EXE" -o "$TMP/write-error.out" "$TMP/split-utf8-3.csv" 2>&1 > /dev/null
      else
        "$BIN/zsv_check$EXE" "$TMP/split-utf8-3.csv" 2>&1 > "$TMP/write-error.out"
      fi
      echo $? >&3
    ) | cat > "$TMP/err"; } 3>&1)
    if [ "$code" = 0 ] || ! grep -q "Error writing output" "$TMP/err"; then
      echo "  FAIL [check write error, $out]: exit $code"
      echo "    stderr: $(head -c 300 "$TMP/err")"
      rc=1
    fi
  done
fi

# overwrites: needs a build with overwrite support and the sqlite3 command (-f: wasm outputs are not executable)
if ! [ -f "$BIN/zsv_overwrite$EXE" ]; then
  echo "  cell-regressions: overwrite checks skipped (no zsv_overwrite)"
elif ! command -v sqlite3 > /dev/null; then
  echo "  cell-regressions: overwrite checks skipped (no sqlite3 command)"
else
  printf 'name,val\nal,1\nbo,2\ncy,3\n' > "$TMP/ow.csv"
  mkdir -p "$TMP/.zsv/data/ow.csv"
  sqlite3 "$TMP/.zsv/data/ow.csv/overwrite.sqlite3" "create table overwrites(row integer, column integer, value string, timestamp varchar(25), author varchar(25)); insert into overwrites values(1, 1, 'x,y', null, null), (2, 0, '\"q\"', null, null), (3, 0, 'tab' || char(9) || 'here', null, null);"
  TAB=$(printf '\t')
  WANT="name,val
al,\"x,y\"
\"\"\"q\"\"\",2
tab${TAB}here,3
"
  (
    cd "$TMP" || exit 1
    for p in compat fast; do
      check "$p select -1" "$WANT" select --parser $p -1 ow.csv
      check "$p select -S -1" "$WANT" select --parser $p -S -1 ow.csv
      check "$p 2tsv -1" "name${TAB}val
al${TAB}x,y
\"q\"${TAB}2
tab\\there${TAB}3
" 2tsv --parser $p -1 ow.csv
    done
    check "echo -1" "$WANT" echo -1 ow.csv
    check "echo -S -1" "$WANT" echo -S -1 ow.csv
    # check validates each cell when overwrites are applied (it read one span from the row's first cell to its last)
    check "check -1" '' check -1 ow.csv
    # --display-row with overwrites: rows with and without one (row 3's overwrite is past its last cell) show their
    # cell values as CSV
    printf 'a,b\n1,"x,y","q"\n2,"3,x",4\n3,"4",5\n' > ow2.csv
    mkdir -p .zsv/data/ow2.csv
    sqlite3 .zsv/data/ow2.csv/overwrite.sqlite3 "create table overwrites(row integer, column integer, value string, timestamp varchar(25), author varchar(25)); insert into overwrites values(2, 0, 'O,W', null, null), (3, 7, 'n', null, null);"
    for p in compat fast; do
      check_err "$p check -1 --display-row" 'Row 1 column count (3) differs from header (2): 1,"x,y",q
Row 2 column count (3) differs from header (2): "O,W","3,x",4
Row 3 column count (3) differs from header (2): 3,4,5
' --parser $p -1 --display-row ow2.csv
    done
    # invalid utf8 in a row with an overwrite: in an input cell (row 1) and in an overwrite value (row 2)
    printf 'a,b\nk,\377x\nm,n\n' > ow3.csv
    mkdir -p .zsv/data/ow3.csv
    sqlite3 .zsv/data/ow3.csv/overwrite.sqlite3 "create table overwrites(row integer, column integer, value string, timestamp varchar(25), author varchar(25)); insert into overwrites values(1, 0, 'O', null, null), (2, 1, cast(x'ff41' as text), null, null);"
    check_err "check -1 invalid utf8" 'Row 1 invalid utf8: O,\0377x\nRow 2 invalid utf8: m,\0377A\n' -1 --display-row ow3.csv
    check "overwrite list" 'row,column,value,timestamp,author
1,1,"x,y",,
2,0,"""q""",,
3,0,tab	here,,
' overwrite ow.csv list
    exit $rc
  ) || rc=1
fi

[ $rc = 0 ] || echo "  cell-regressions: failures in $n checks"
exit $rc
