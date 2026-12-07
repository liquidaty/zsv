#!/bin/sh
# Run a command under leaks(1) for LEAKS=1 test runs; exit with leaks' status.
#
# leaks --atExit leaves the target process stopped after it reports, still holding its
# stdout, so a reader on a pipe would wait forever and stopped processes would pile up
# over a test run. This script resumes the target once leaks exits, and writes the output
# to a file first so that a reader gets its end of input.
#
# A terminal (the tmux-driven sheet tests) gets the output as it happens. There, stderr
# goes to /dev/null: the program's children inherit the malloc logging settings of leaks
# and print warnings that would corrupt the screen. Elsewhere, stderr passes through
# without the notice leaks prints for every program it cannot fully inspect.
#
# Usage: leaks-run.sh <command> [args...]

out= err= pidf= sig=
trap 'rm -f ${out:+"$out"} ${err:+"$err"} ${pidf:+"$pidf"}' EXIT
# a signal (e.g. <ctrl>\ in a terminal) reaches this script with leaks and the target: note
# it, then resume the target and clean up as usual. sh runs the handler once leaks returns,
# and the commands started here get the default action rather than this handler. A signal
# sent to this script alone therefore takes effect only when the target ends; to stop a run,
# signal its process group.
trap 'sig=130' INT
trap 'sig=131' QUIT
trap 'sig=143' TERM
trap 'sig=129' HUP
out=$(mktemp "${TMPDIR:-/tmp}/zsv-leaks.XXXXXX") || exit 1
err=$(mktemp "${TMPDIR:-/tmp}/zsv-leaks.XXXXXX") || exit 1
pidf=$(mktemp "${TMPDIR:-/tmp}/zsv-leaks.XXXXXX") || exit 1

# leaks runs in the foreground: sh starts a background command with SIGINT and SIGQUIT
# ignored, and the target would inherit that. A background poller records the target, the
# child of leaks, while leaks runs.
(
  while kill -0 $$ 2>/dev/null; do
    l=$(pgrep -P $$ -x leaks | head -n 1)
    t=
    [ -n "$l" ] && t=$(pgrep -P "$l" | head -n 1)
    if [ -n "$t" ]; then
      echo "$t" > "$pidf"
      exit 0
    fi
    sleep 0.02
  done
) &
poller=$!

if [ -t 1 ]; then
  leaks --atExit -- "$@" 2>/dev/null
else
  leaks --atExit -- "$@" > "$out" 2> "$err"
fi
rc=$?
kill "$poller" 2>/dev/null
wait "$poller" 2>/dev/null

# resume the target and give it up to 5s to finish exiting
target=$(cat "$pidf")
if [ -n "$target" ]; then
  kill -CONT "$target" 2>/dev/null
  n=250
  while [ $n -gt 0 ] && kill -0 "$target" 2>/dev/null; do
    sleep 0.02
    n=$((n - 1))
  done
fi

if ! [ -t 1 ]; then
  cat "$out"
  grep -v 'is not debuggable' "$err" >&2
fi
exit ${sig:-$rc}
