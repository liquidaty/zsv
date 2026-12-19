#!/bin/sh
# Tests for the environment variables ZSV_MAX_COLUMN_COUNT and ZSV_MAX_ROW_SIZE.
#
# Each variable sets the default for its option (-c / -r); the option overrides it. An
# empty variable counts as unset. An invalid or out-of-range value fails the command.
# Row size, from either source, may not exceed ZSV_ROW_MAX_SIZE_MAX (1 GiB).
#
# Usage: env-limits.sh <zsv_echo> <zsv_prop> <tmp_dir>
set -u
unset ZSV_MAX_COLUMN_COUNT ZSV_MAX_ROW_SIZE ZSV_OVERFLOW_ERROR

ECHO="$1"
PROP="$2"
TMP="$3/env-limits"
mkdir -p "$TMP" || exit 1

CMP=${CMP:-"cmp -s"}

# 1025 columns: one more than the default column limit
awk 'BEGIN { printf "a"; for (i = 2; i <= 1025; i++) printf ",%d", i; printf "\n" }' > "$TMP/wide.csv"
awk 'BEGIN { printf "a"; for (i = 2; i <= 1024; i++) printf ",%d", i; printf "\n" }' > "$TMP/wide-cut.csv"
# 200001 bytes: one more than the buffer (2 x max row size) for ZSV_MAX_ROW_SIZE=100000
awk 'BEGIN { while (n++ < 200000) printf "x"; printf "\n" }' > "$TMP/long.csv"
# the cut row's truncated head: the default buffer (2 x the default max row size, 64K) holds 131072 bytes
awk 'BEGIN { while (n++ < 131072) printf "x"; printf "\n" }' > "$TMP/long-cut.csv"

WARN_COLS='Warning: number of columns (1025) exceeds row max (1024)
'
WARN_LONG='Warning: row 0 truncated
'
ERR_COLS='Error: number of columns (1025) exceeds row max (1000) in row 0
'
ERR_LONG='Error: row 0 truncated (exceeds buffer size 200000)
'

rc=0
n=0

ERR_EXIT=5 # zsv_status_error, as for an invalid -c or -r

# check [-p] <label> <want_exit> <want_stdout_file or ""> <want_stderr> <env assignments...> -- <args...>
# Runs zsv_echo, or zsv_prop with -p. An empty <want_stdout_file> means stdout must be empty
check() {
  cmd=$ECHO
  if [ "$1" = "-p" ]; then
    cmd=$PROP
    shift
  fi
  label=$1 want_exit=$2 want_out=$3 want_err=$4
  shift 4
  envs=
  while [ "$1" != "--" ]; do
    envs="$envs $1"
    shift
  done
  shift
  n=$((n + 1))
  # shellcheck disable=SC2086
  env $envs "$cmd" "$@" > "$TMP/out" 2> "$TMP/err"
  code=$?
  [ -n "$want_out" ] || want_out=/dev/null
  printf '%s' "$want_err" > "$TMP/want-err"
  if [ "$code" != "$want_exit" ] || ! $CMP "$TMP/out" "$want_out" || ! $CMP "$TMP/err" "$TMP/want-err"; then
    echo "  FAIL [$label]: exit $code (want $want_exit)"
    echo "    stderr: $(cat "$TMP/err")"
    rc=1
  fi
}

# columns
check "cols unset" 0 "$TMP/wide-cut.csv" "$WARN_COLS" -- "$TMP/wide.csv"
check "cols empty" 0 "$TMP/wide-cut.csv" "$WARN_COLS" ZSV_MAX_COLUMN_COUNT= -- "$TMP/wide.csv"
check "cols high" 0 "$TMP/wide.csv" "" ZSV_MAX_COLUMN_COUNT=1025 -- "$TMP/wide.csv"
check "cols low, overflow error" 1 "" "$ERR_COLS" ZSV_MAX_COLUMN_COUNT=1000 -- --overflow-error "$TMP/wide.csv"
check "cols flag wins" 0 "$TMP/wide-cut.csv" "$WARN_COLS" ZSV_MAX_COLUMN_COUNT=1025 -- -c 1024 "$TMP/wide.csv"
check "cols flag wins, high" 0 "$TMP/wide.csv" "" ZSV_MAX_COLUMN_COUNT=8 -- -c 1025 "$TMP/wide.csv"
check "cols minimum" 0 "" "" ZSV_MAX_COLUMN_COUNT=8 -- /dev/null
check "cols below minimum" $ERR_EXIT "" "Error: ZSV_MAX_COLUMN_COUNT may not be less than 8 (got 7)
" ZSV_MAX_COLUMN_COUNT=7 -- "$TMP/wide.csv"
check "cols not a number" $ERR_EXIT "" "Error: ZSV_MAX_COLUMN_COUNT may not be less than 8 (got 2000x)
" ZSV_MAX_COLUMN_COUNT=2000x -- "$TMP/wide.csv"
check "cols negative" $ERR_EXIT "" "Error: ZSV_MAX_COLUMN_COUNT may not be less than 8 (got -2000)
" ZSV_MAX_COLUMN_COUNT=-2000 -- "$TMP/wide.csv"
check "cols too large" $ERR_EXIT "" "Error: ZSV_MAX_COLUMN_COUNT may not be greater than 4294967295 (got 4294967296)
" ZSV_MAX_COLUMN_COUNT=4294967296 -- "$TMP/wide.csv"
check "cols invalid, flag set" $ERR_EXIT "" "Error: ZSV_MAX_COLUMN_COUNT may not be less than 8 (got 7)
" ZSV_MAX_COLUMN_COUNT=7 -- -c 2000 "$TMP/wide.csv"
check "both invalid" $ERR_EXIT "" "Error: ZSV_MAX_ROW_SIZE may not be less than 1024 (got 1023)
Error: ZSV_MAX_COLUMN_COUNT may not be less than 8 (got 7)
" ZSV_MAX_ROW_SIZE=1023 ZSV_MAX_COLUMN_COUNT=7 -- "$TMP/wide.csv"

# a command that discarded the status of zsv_args_to_opts()
check -p "prop, cols invalid" 1 "" "Error: ZSV_MAX_COLUMN_COUNT may not be less than 8 (got 7)
" ZSV_MAX_COLUMN_COUNT=7 -- "$TMP/wide.csv" --auto

# row size
check "row unset" 0 "$TMP/long-cut.csv" "$WARN_LONG" -- "$TMP/long.csv"
check "row empty" 0 "$TMP/long-cut.csv" "$WARN_LONG" ZSV_MAX_ROW_SIZE= -- "$TMP/long.csv"
check "row high" 0 "$TMP/long.csv" "" ZSV_MAX_ROW_SIZE=100001 -- "$TMP/long.csv"
check "row low, overflow error" 1 "" "$ERR_LONG" ZSV_MAX_ROW_SIZE=100000 -- --overflow-error "$TMP/long.csv"
check "row flag wins" 1 "" "$ERR_LONG" ZSV_MAX_ROW_SIZE=100001 -- -r 100000 --overflow-error "$TMP/long.csv"
check "row flag wins, high" 0 "$TMP/long.csv" "" ZSV_MAX_ROW_SIZE=100000 -- -r 100001 "$TMP/long.csv"
check "row minimum" 0 "" "" ZSV_MAX_ROW_SIZE=1024 -- /dev/null
check "row below minimum" $ERR_EXIT "" "Error: ZSV_MAX_ROW_SIZE may not be less than 1024 (got 1023)
" ZSV_MAX_ROW_SIZE=1023 -- "$TMP/long.csv"
check "row above maximum" $ERR_EXIT "" "Error: ZSV_MAX_ROW_SIZE may not be greater than 1073741824 (got 1073741825)
" ZSV_MAX_ROW_SIZE=1073741825 -- "$TMP/long.csv"
check "row flag above maximum" $ERR_EXIT "" "Error: max row size may not be greater than 1073741824 (got 2147483648)
" -- -r 2147483648 "$TMP/long.csv"
check "row not a number" $ERR_EXIT "" "Error: ZSV_MAX_ROW_SIZE may not be less than 1024 (got 1m)
" ZSV_MAX_ROW_SIZE=1m -- "$TMP/long.csv"

[ $rc = 0 ] || echo "  env-limits: failures in $n checks"
rm -rf "$TMP"
exit $rc
