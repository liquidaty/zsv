# shellcheck shell=sh
# shellcheck disable=SC2034 # rc, n, EXE: used by the sourcing script
# Shared harness for the regression scripts (cell-regressions.sh, overwrite-apply.sh). A script sets REGRESS_NAME
# and sources this file, which reads the script's arguments (POSIX sh passes none to the dot command):
#   REGRESS_NAME=<name>
#   . "$(dirname "$0")/lib-regress.sh"
# The script's arguments are <bin_dir> <tmp_dir> <exe suffix> [runner]: bin_dir holds the standalone zsv_<command>
# binaries; runner is a command that runs them, e.g. node for an emcc build.
# Sets BIN, TMP (<tmp_dir>/<name>, emptied), EXE, RUN, rc (0 until a check fails) and n (checks run).

BIN="$1"
TMP="$2/$REGRESS_NAME"
EXE="${3:-}"
RUN="${4:-}"
rm -rf "$TMP" && mkdir -p "$TMP" || exit 1

CMP=${CMP:-"cmp -s"}

rc=0
n=0

# regress_run <want_stdout> <want_stderr> <label> <command> <args...>: run zsv_<command>; record a failure unless it
# exits 0 and prints want_stdout and want_stderr (- for either: any output)
regress_run() {
  want_out=$1 want_err=$2 label=$3 cmd=$4
  shift 4
  n=$((n + 1))
  # $RUN is unquoted so that an empty runner adds no argument
  # shellcheck disable=SC2086
  $RUN "$BIN/zsv_$cmd$EXE" "$@" > "$TMP/out" 2> "$TMP/err"
  code=$?
  printf '%s' "$want_out" > "$TMP/want-out"
  printf '%s' "$want_err" > "$TMP/want-err"
  if [ "$code" != 0 ] || { [ "$want_out" != - ] && ! $CMP "$TMP/out" "$TMP/want-out"; } ||
    { [ "$want_err" != - ] && ! $CMP "$TMP/err" "$TMP/want-err"; }; then
    echo "  FAIL [$label]: exit $code"
    echo "    stdout: $(head -c 300 "$TMP/out")"
    echo "    stderr: $(head -c 300 "$TMP/err")"
    rc=1
  fi
}

# check <label> <want_stdout> <command> <args...>: exit 0 and want_stdout (- for any); stderr is not checked
check() {
  label=$1 want=$2
  shift 2
  regress_run "$want" - "$label" "$@"
}

# check_err <label> <want_stdout> <want_stderr> <command> <args...>: as check, and stderr must be want_stderr (- for
# any)
check_err() {
  label=$1 want=$2 want_e=$3
  shift 3
  regress_run "$want" "$want_e" "$label" "$@"
}
