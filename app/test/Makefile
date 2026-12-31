# Makefile for use with GNU make

# Tests assert default (non-agent) output formats, so neutralize AI_AGENT (which
# the harness running these tests may set) for all recipes. Tests that exercise
# the AI_AGENT=TOON default set it explicitly per command (e.g. `AI_AGENT=1 ...`).
unexport AI_AGENT
# Tests assume the built-in column and row size limits
unexport ZSV_MAX_COLUMN_COUNT ZSV_MAX_ROW_SIZE

THIS_MAKEFILE_DIR:=$(shell dirname $(realpath $(lastword $(MAKEFILE_LIST))))
THIS_DIR:=$(shell basename "${THIS_MAKEFILE_DIR}")
THIS_MAKEFILE:=$(lastword $(MAKEFILE_LIST))

CONFIGFILE ?= ../../config.mk
ifneq ($(QUIET),1)
  $(info # Using config file ${CONFIGFILE})
endif
include ${CONFIGFILE}

CONFIGFILEPATH=$(shell ls ${CONFIGFILE} >/dev/null 2>/dev/null && realpath ${CONFIGFILE})
ifeq ($(CONFIGFILEPATH),)
  $(error Config file ${CONFIGFILE} not found)
endif

CC ?= cc

WIN=
ifeq ($(WIN),)
  # MINGW = 1 in config.mk (configure's host check; not the environment, and a CC given
  # on the command line does not undo it), or a w64 compiler
  WIN=$(if $(and $(filter file,$(origin MINGW)),$(filter 1,$(MINGW))),1,$(if $(findstring w64,$(CC)),1,0))
endif

ifeq ($(DEBUG),1)
  DBG_SUBDIR+=dbg
else
  DBG_SUBDIR+=rel
endif

ifeq ($(WIN),0)
  BUILD_SUBDIR=$(shell uname)/${DBG_SUBDIR}
  EXE=
else
  BUILD_SUBDIR=win/${DBG_SUBDIR}
  EXE=.exe
endif
# suffix the compiler gives a host-compiled test binary (test_*.c): mingw adds .exe
# to the -o name, so the rule's target must carry it. Under emcc EXE names the
# zsv_* wrappers, while these binaries keep their bare name
HOST_EXE=$(if $(filter 1,${WIN}),.exe,)

# WSL passes a Windows executable only the environment variables WSLENV names, so
# the variables these tests set per command (VAR=x ${PREFIX} ...) are added to it
ifeq ($(WIN),1)
  export WSLENV:=$(if ${WSLENV},${WSLENV}:)SOURCE_DATE_EPOCH:AI_AGENT:ZSV_SELECT_TEST_FAIL
endif

# Windows executables write stdout in text mode, ending each line in \r\n. A check
# that compares a line of a program's output exactly passes it through STRIP_CR,
# which on Windows drops the trailing \r (as CMP, diff --strip-trailing-cr there, does), so
# there it cannot tell \r\n output from \n output. Elsewhere it changes nothing
ifeq ($(WIN),1)
  STRIP_CR=awk '{sub(/\r$$/,"")}1'
else
  STRIP_CR=cat
endif

export THIS_LIB_BASE=$(shell cd ../.. && pwd)
CCBN=$(shell basename ${CC})
BUILD_DIR=${THIS_LIB_BASE}/build/${BUILD_SUBDIR}/${CCBN}
LIBZSV_BUILD_DIR=${BUILD_DIR}/lib
ifeq ($(BUILD_SHAREDLIB),1)
  include ${THIS_LIB_BASE}/make/sharedlib.mk
endif

LIBZSV_BUILD=${BUILD_DIR}/lib/libzsv.a
LIBZSV_LINK=${LIBZSV_BUILD}
ifeq ($(ZSV_LIB_LINK_MODE),shared)
  LIBZSV_BUILD=${BUILD_DIR}/lib/libzsv.${SHAREDLIB_EXT_LINK_NAME}
  LIBZSV_LINK=-L${BUILD_DIR}/lib -lzsv ${LIBZSV_BUILD_RPATH}
endif

export TMP_DIR=${THIS_LIB_BASE}/tmp

# sheet's status messages must stay up for as long as a test needs to compare a fixture
# against the screen: 0 keeps each message until another replaces it. test-sheet-status-timeout
# sets a value of its own. tmux passes the environment of the recipe that starts its server on
# to the session, and every sheet test starts its server fresh
export ZSVSHEET_STATUS_TIMEOUT_MS=0
TEST_DATA_DIR=${THIS_LIB_BASE}/data

ifeq ($(WIN),1)
  TEST_DATA_DIR=./../../data
  TMP_DIR=./../../tmp
endif

SOURCES=count echo count-pull select select-pull sql 2json serialize flatten pretty desc stack 2db 2tsv jq compare
ifneq ($(ZSV_EXTRAS),)
  SOURCES+=overwrite
endif
# 2toon exists only when TOON features are enabled (configure --disable-toon omits it)
ifneq ($(ZSV_NO_TOON),1)
  SOURCES+=2toon
  # test-compare's --toon equivalence check pipes through 2toon (empty under --disable-toon)
  COMPARE_TOON_DEP=${BUILD_DIR}/bin/zsv_2toon${EXE}
endif
TARGETS=$(addprefix ${BUILD_DIR}/bin/zsv_,$(addsuffix ${EXE},${SOURCES}))

TESTS=$(addprefix test-,${SOURCES}) test-blank-leading-rows test-rm test-mv test-mv-utf8 test-2json-help test-paste test-flatten-2 test-flatten-file test-flatten-dupcol test-flatten-dupcol-nul test-scaling-flatten
ifneq ($(ZSV_NO_TOON),1)
  TESTS+=test-2toon-help
endif

ifeq ($(ZSVSHEET_BUILD),1)
  SOURCES+=sheet
  CFLAGS+=-DZSVSHEET_BUILD
  CFLAGS+=${CFLAGS_NCURSES}
  LDFLAGS+=${LDFLAGS_NCURSES}
  TESTS+=test-sheet test-sheet-subcommand
endif

ifneq ($(ZSV_NO_PARALLEL),1)
  TESTS+=test-parallel
  ifneq ($(CCBN),emcc)
    TESTS+=test-select-chunk-alloc test-select-jobs-serial
  endif
endif
TESTS+=test-check test-overflow-error test-cell-regressions
ifneq ($(ZSV_EXTRAS),)
  TESTS+=test-limit-rows-pull test-overwrite-apply
endif
TESTS+=test-rename-select
TESTS+=test-quoted-nonstandard
TESTS+=test-fast-fallback test-fast-cut-row test-fast-quote-across-buffers test-header-row-limit test-header-span-cut
TESTS+=test-fixed-max-columns
TESTS+=test-fast-count-row-ends test-select-overwrite-header test-fast-header-quoted test-fixed-auto-merged test-pretty-invalid-utf8
TESTS+=test-blank-quoted-rows test-cut-row-numbers test-select-help-options test-count-cut-row test-parser-fast
TESTS+=test-tab-auto-recognize
# select and select-pull cell cleaning; test-select-chunk-alloc and test-select-jobs-serial are with the parallel tests
TESTS+=test-select-clean-once test-select-pull-clean-once test-select-search-nul test-select-raw-bytes
# The redline tests pin output determinism via SOURCE_DATE_EPOCH and exercise the unified
# `cli` / `--help-topic` routing. emscripten's getenv does not see host env vars (only a
# minimal built-in ENV), and that multi-binary orchestration is not set up in the emcc/wasm
# test sandbox, so register these on native builds only. The --json-redline feature is plain
# C and is covered on every native platform (cf. the CROSS_COMPILING guard below).
ifneq ($(CCBN),emcc)
TESTS+=test-compare-redline
TESTS+=test-compare-redline-v2
# test-2db-csv pipes zsv_2json | zsv_2db and orchestrates multiple standalone
# binaries; like the redline tests, this multi-binary orchestration is not set
# up in the emcc/wasm sandbox (binaries are *.em.js run via node, not directly
# executable). The CSV->DB path is plain C and is covered on every native build.
TESTS+=test-2db-csv test-scaling-2db
# Uniform unrecognized-option rejection across commands; execs the standalone
# binaries directly, so native-only (like the redline/2db-csv orchestration above).
TESTS+=test-unrecognized-option
# the limit variables need the host environment, which emscripten's getenv does not see
TESTS+=test-env-limits
# --stdin-filename applies saved props to stdin input, so its tests pipe data via
# stdin (< data.csv); emscripten's node sandbox has no usable stdin, so wire these
# into the select/sql aggregates on native builds only. Left empty under emcc.
STDIN_FILENAME_SELECT_TESTS=test-stdin-filename-%
STDIN_FILENAME_SQL_TESTS=test-stdin-filename-sql test-stdin-filename-sql-second-input test-sql-stdin-first
# a stdin read error (stdin redirected from a directory); same native-only wiring, and
# POSIX-only: a Windows program reading a directory handle behaves differently
ifneq ($(WIN),1)
STDIN_ERROR_SQL_TESTS=test-sql-err-stdin
endif
# --sample-size pipes input via stdin and uses a FIFO; same native-only wiring
TESTS+=test-sample-select
endif

TRACE_PC=-fsanitize-coverage=trace-pc
TRACE_PC_OK:=$(if $(filter emcc,${CCBN}),,$(shell printf 'int f(int x){return x;}\n' | ${CC} ${TRACE_PC} -x c -c - -o /dev/null 2>/dev/null && echo yes))

# Host-compiled, library API and security regression tests: every build except one
# cross-compiled for Windows
ifneq ($(WIN)-$(CROSS_COMPILING),1-yes)
  TESTS+=test-vuln-cve-underflow
  TESTS+=test-overflow-error-api # host-compiled check of overflow_error via the library API
  TESTS+=test-cut-row-cells-api # host-compiled check of cut-row cells via the library API
  ifneq ($(ZSV_EXTRAS),)
    TESTS+=test-overwrite-api # host-compiled check of overwrites via the library API
  endif
  TESTS+=test-rng # host-compiled reference-vector check of zsv/utils/rng
  TESTS+=test-strcasestr # host-compiled unit test of the caseless UTF-8 search in zsv/utils/string
  TESTS+=test-eof-quote-chunk # host-compiled check of parse_bytes chunk boundaries inside a quoted cell
  TESTS+=test-fast-chunk-parity # host-compiled check: fast engine equals compat at every parse_bytes chunk size
  TESTS+=test-sheet-edits # host-compiled unit test of the sheet cell-edit container
  TESTS+=test-sheet-lexer # host-compiled unit test of the sheet command lexer
  TESTS+=test-sheet-hidden-columns # host-compiled unit test of the sheet hidden-column set and name matcher
  TESTS+=test-index # host-compiled unit test of the row index sheet seeks through
  # the overlay reaches curses through sheet/terminal.h, so it is built only where sheet is
  ifeq ($(ZSVSHEET_BUILD),1)
    TESTS+=test-sheet-cell-overlay # host-compiled unit test of the sheet whole-cell overlay
    TESTS+=test-sheet-stats # host-compiled unit test of sheet numeric values and selection statistics
    TESTS+=test-sheet-status-message # host-compiled unit test of the sheet status message lifetime
    ifeq ($(WIN),0)
      TESTS+=test-sheet-clipboard # host-compiled unit test of the sheet clipboard module
    endif
  endif
  TESTS+=test-args # host-compiled unit test of the common option matching in zsv/utils/arg
  ifeq ($(WIN),0)
    TESTS+=test-mkdirs # host-compiled check that zsv_mkdirs folders follow the umask (POSIX only)
    ifneq ($(CCBN),emcc)
      TESTS+=test-temp-filename # host-compiled check of zsv_get_temp_filename directory fallback (POSIX only)
    endif
  endif
  # under emcc the test runs in node's in-memory filesystem, where ${TMP_DIR} does not exist
  ifneq ($(CCBN),emcc)
    TESTS+=test-replace-file # host-compiled unit test of the zsv/utils/os file helpers, incl. Windows long paths
  endif
  # ASan-instrumented regression for the zsv_finish->cell_dl OOB. Skipped
  # if SAN_CC (clang+sanitizers) is unavailable; build target itself runs
  # the sanitizer.
  ifneq ($(shell command -v clang 2>/dev/null),)
    TESTS+=test-vuln-finish-cell-dl-oob
    TESTS+=test-vuln-fast-nonstandard-oob
    TESTS+=test-vuln-parser-state
  endif
  # counts control-flow edges, so it needs a compiler with -fsanitize-coverage=trace-pc
  ifeq ($(TRACE_PC_OK),yes)
    TESTS+=test-parser-scaling
  endif
  # SQL-command security regressions, native-only: the 2db case reads its result
  # with the host sqlite3 CLI, the authorizer unit test is a host-compiled pure-C
  # policy check, and the crossjoin case is registered with them.
  ifneq ($(CCBN),emcc)
    TESTS+=test-vuln-2db-injection
    TESTS+=test-vuln-sql-crossjoin
    TESTS+=test-vuln-sql-readonly
  endif
endif

COLOR_NONE=\033[0m
COLOR_GREEN=\033[1;32m
COLOR_RED=\033[1;31m
COLOR_BLUE=\033[1;34m
COLOR_PINK=\033[1;35m
COLOR_YELLOW=\033[1;33m

TEST_INIT=mkdir -p ${TMP_DIR} && printf "${COLOR_PINK}$@: ${COLOR_NONE}\n"
TEST_SKIP=printf "${COLOR_BLUE}$@: ${COLOR_YELLOW}Skipped${COLOR_NONE}\n"
TEST_PASS=printf "${COLOR_BLUE}$@: ${COLOR_GREEN}Passed${COLOR_NONE}\n"
TEST_FAIL=(printf "${COLOR_BLUE}$@: ${COLOR_RED}Failed!${COLOR_NONE}\n" && exit 1)
# a graceful failure: the nonzero exit status in shell variable rc is not a death by signal
EXIT_GRACEFUL_FAIL=[ "$$rc" -ne 0 ] && [ "$$rc" -lt 128 ]

ARGS-sql='select [Loan Number] from data'

LEAKS=
ifneq ($(LEAKS),)
  PREFIX=${THIS_MAKEFILE_DIR}/leaks-run.sh
  REDIRECT=>${TMP_DIR}/leaks.txt; grep leak ${TMP_DIR}/leaks.txt | grep bytes \# # stop processing at this step
  REDIRECT1=>${TMP_DIR}/leaks.txt; grep leak ${TMP_DIR}/leaks.txt | grep bytes ) \# # stop processing at this step
  REDIRECT2=>${TMP_DIR}/leaks.txt; grep leak ${TMP_DIR}/leaks.txt | grep bytes ) \# # stop processing at this step
  # skip the comparison and succeed: the output of a command run under PREFIX holds the leaks
  # report. A no-op command (rather than "#") keeps a recipe valid wherever ${CMP} appears
  export CMP=true
else
  PREFIX=
  REDIRECT=>
  REDIRECT1=>
  REDIRECT2=-o
  ifeq ($(WIN),1)
    # Windows programs end their output lines in \r\n
    CMP ?= diff --text --strip-trailing-cr
  endif
  CMP ?= cmp
  export CMP
endif

# compares output that holds no leaks report (it ran without the leaks wrapper, or is a
# screen capture), so the comparison runs even under LEAKS=1
PLAIN_CMP=$(if ${LEAKS},cmp,${CMP})

# prefix for an invocation that cannot run under leaks(1) when LEAKS=1: its exit code or
# parsed output is asserted (leaks replaces the exit code and adds its report to the output),
# or its PATH cannot find leaks (a sheet test that hides every clipboard tool). It still runs
# under any required runner PREFIX (e.g. node for emcc, below).
ifneq ($(LEAKS),)
  RC_PREFIX=
else
  RC_PREFIX=${PREFIX}
endif

ifeq ($(CCBN),emcc)
ifeq ($(TESTING),1)
  NODE_EXISTS := $(shell command -v node 2>/dev/null)
  ifeq ($(NODE_EXISTS),)
    $(error "NodeJS not found. Install NodeJS to run wasm tests.")
  endif
  PREFIX="node"
  EXE=.em.js
endif
endif

BIG_FILE ?= none
EXPECT_TIMEOUT ?= 5
EXPECT=TMUX_SOCKET=$@ CMP="${PLAIN_CMP}" ../../scripts/test-expect.sh
export EXPECTED_PATH=expected

MAKE_BIN=$(notdir ${MAKE})

DATE_TIME:=$(shell date +%F-%H-%M-%S)
export TIMINGS_CSV:=${TMP_DIR}/timings-${DATE_TIME}.csv

help:
	@echo "To run all tests:"
	@echo "  ${MAKE_BIN} test-all [LEAKS=1]"
	@echo ""
	@echo "Main tests:"
	@echo "  ${MAKE_BIN} test"
	@echo ""
	@echo "Only extension tests:"
	@echo "  ${MAKE_BIN} test-ext"
	@echo ""
	@echo "To run individual test:"
	@echo "  ${MAKE_BIN} test-xxx"
	@echo "where xxx can be: blank-leading-rows ${SOURCES}"
	@echo ""
	@echo "To run on cli:"
	@echo "  ${MAKE_BIN} CLI"

clean:
	rm -rf ${TMP_DIR}
	@${MAKE} -C parallel clean

CLI:
	@echo "Testing CLI..."
	@${MAKE} CLI1=1 test -n | sed 's/\/[^ ]*\/bin\/zsv_/zsv /g' | sh

test-ext:
	(cd ${THIS_MAKEFILE_DIR}/../ext_example && "${MAKE}" CONFIGFILE=${CONFIGFILE} test)

test-all: test test-ext

test: ${TESTS}

test-paste:
	@echo "TO DO: test paste"

${TIMINGS_CSV}:
	@mkdir -p ${TMP_DIR}
	@echo -n "Test, Stage, Time" > ${TIMINGS_CSV}

.SECONDARY: worldcitiespop_mil.csv

.PHONY: help test test-% test-stack clean FORCE

test-prop:
	@${TEST_INIT}
	@EXE=${BUILD_DIR}/bin/zsv_prop${EXE} ${MAKE} -C prop test

ifneq ($(ZSV_NO_PARALLEL),1)
test-parallel: ${BUILD_DIR}/bin/zsv_select${EXE} ${BUILD_DIR}/bin/zsv_count${EXE} worldcitiespop_mil.csv
	@${TEST_INIT}
	@# these tests do not run under ${PREFIX}
	@CMP="${PLAIN_CMP}" \
	SELECT_EXE=${BUILD_DIR}/bin/zsv_select${EXE} \
	COUNT_EXE=${BUILD_DIR}/bin/zsv_count${EXE} \
	${MAKE} -C parallel test
endif

test-unrecognized-option: ${TARGETS} ${BUILD_DIR}/bin/zsv_paste${EXE} ${BUILD_DIR}/bin/zsv_check${EXE} ${BUILD_DIR}/bin/zsv_prop${EXE}
	@${TEST_INIT}
	@sh unrecognized-option.sh "${BUILD_DIR}/bin" "${EXE}" "${TMP_DIR}" && ${TEST_PASS} || ${TEST_FAIL}

test-check: test-check-1 test-check-2

test-check-1: ${BUILD_DIR}/bin/zsv_check${EXE}
	@${TEST_INIT}
	@${PREFIX} $< ${TEST_DATA_DIR}/test/check.csv -o ${TMP_DIR}/$@.out1 && (echo "should have failed!") || true
	@${CMP} ${TMP_DIR}/$@.out1 expected/$@.out1 && ${TEST_PASS} || ${TEST_FAIL}
	@${PREFIX} $< ${TEST_DATA_DIR}/test/check.csv --display-row -o ${TMP_DIR}/$@.out2 && (echo "should have failed!" && exit 1) || true
	@${CMP} ${TMP_DIR}/$@.out2 expected/$@.out2 && ${TEST_PASS} || ${TEST_FAIL}

test-check-2: ${BUILD_DIR}/bin/zsv_check${EXE}
	@${TEST_INIT}
	@${PREFIX} $< --display-row ${TEST_DATA_DIR}/test/latin1.csv -o ${TMP_DIR}/$@.out && (echo "should have failed!") || true
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}

test-overflow-error: ${BUILD_DIR}/bin/zsv_echo${EXE}
	@${TEST_INIT}
	@sh overflow-error.sh "$<" "${TMP_DIR}" ${RC_PREFIX} && ${TEST_PASS} || ${TEST_FAIL}

CELL_REGRESSIONS_CMDS=echo select count flatten stack 2tsv check
ifneq ($(ZSV_EXTRAS),)
CELL_REGRESSIONS_CMDS+=overwrite
endif
# a parallel select on the script's 4 MB file, under leaks(1) with LEAKS=1: each chunk frees its own scratch buffer
ifneq ($(ZSV_NO_PARALLEL),1)
CELL_REGRESSIONS_PARALLEL=${PREFIX} ${BUILD_DIR}/bin/zsv_select${EXE} --parser fast -j 4 ${TMP_DIR}/cell-regressions/par.csv > /dev/null
else
CELL_REGRESSIONS_PARALLEL=true
endif
test-cell-regressions: $(foreach c,${CELL_REGRESSIONS_CMDS},${BUILD_DIR}/bin/zsv_$c${EXE})
	@${TEST_INIT}
	@sh cell-regressions.sh "${BUILD_DIR}/bin" "${TMP_DIR}" "${EXE}" ${RC_PREFIX} && ${CELL_REGRESSIONS_PARALLEL} && \
	${TEST_PASS} || ${TEST_FAIL}

test-env-limits: ${BUILD_DIR}/bin/zsv_echo${EXE} ${BUILD_DIR}/bin/zsv_prop${EXE}
	@${TEST_INIT}
	@sh env-limits.sh $^ "${TMP_DIR}" && ${TEST_PASS} || ${TEST_FAIL}

test-overflow-error-api: ${TMP_DIR}/test_overflow_error${HOST_EXE}
	@${TEST_INIT}
	@$< && ${TEST_PASS} || ${TEST_FAIL}

${TMP_DIR}/test_overflow_error${HOST_EXE}: test_overflow_error.c ${LIBZSV_BUILD}
	@mkdir -p ${TMP_DIR}
	@${CC} ${CFLAGS} -I../../include test_overflow_error.c ${LIBZSV_LINK} ${LIBZSV_RUNTIME_FLAGS} -o $@

test-cut-row-cells-api: ${TMP_DIR}/test_cut_row_cells${HOST_EXE}
	@${TEST_INIT}
	@$< && ${TEST_PASS} || ${TEST_FAIL}

${TMP_DIR}/test_cut_row_cells${HOST_EXE}: test_cut_row_cells.c ${LIBZSV_BUILD}
	@mkdir -p ${TMP_DIR}
	@${CC} ${CFLAGS} -I../../include test_cut_row_cells.c ${LIBZSV_LINK} ${LIBZSV_RUNTIME_FLAGS} -o $@

# Security regression test for integer underflow vulnerability
test-vuln-cve-underflow: ${TMP_DIR}/test_vuln_cve_underflow${HOST_EXE}
	@${TEST_INIT}
	@$< && ${TEST_PASS} || ${TEST_FAIL}

${TMP_DIR}/test_vuln_cve_underflow${HOST_EXE}: test_vuln_cve_underflow.c ${LIBZSV_BUILD}
	@mkdir -p ${TMP_DIR}
	@${CC} ${CFLAGS} -I../../include test_vuln_cve_underflow.c ${LIBZSV_LINK} ${LIBZSV_RUNTIME_FLAGS} -o $@

ifneq ($(ZSV_EXTRAS),)
  test-limit-rows-pull: ${TMP_DIR}/test_limit_rows_pull${HOST_EXE}
	@${TEST_INIT}
	@$< && ${TEST_PASS} || ${TEST_FAIL}

  ${TMP_DIR}/test_limit_rows_pull${HOST_EXE}: test_limit_rows_pull.c ${LIBZSV_BUILD}
	@mkdir -p ${TMP_DIR}
	@${CC} ${CFLAGS} -I../../include test_limit_rows_pull.c ${LIBZSV_LINK} ${LIBZSV_RUNTIME_FLAGS} -o $@
ifeq ($(WIN),1)
ifeq ($(ZSV_LIB_LINK_MODE),shared)
	cp -p ${LIBZSV_BUILD_DIR}/libzsv.dll ${TMP_DIR}/
endif
endif

  test-overwrite-api: ${TMP_DIR}/test_overwrite_api${HOST_EXE}
	@${TEST_INIT}
	@$< && ${TEST_PASS} || ${TEST_FAIL}

  ${TMP_DIR}/test_overwrite_api${HOST_EXE}: test_overwrite_api.c ${LIBZSV_BUILD}
	@mkdir -p ${TMP_DIR}
	@${CC} ${CFLAGS} -I../../include test_overwrite_api.c ${LIBZSV_LINK} ${LIBZSV_RUNTIME_FLAGS} -o $@

  # overwrites applied in any cell read order, in fixed-width mode, and from a CSV source
  OVERWRITE_APPLY_CMDS=select select-pull 2tsv echo overwrite 2json check count desc flatten pretty serialize stack paste \
    compare 2db
  test-overwrite-apply: $(foreach c,${OVERWRITE_APPLY_CMDS},${BUILD_DIR}/bin/zsv_$c${EXE})
	@${TEST_INIT}
	@sh overwrite-apply.sh "${BUILD_DIR}/bin" "${TMP_DIR}" "${EXE}" ${RC_PREFIX} && ${TEST_PASS} || ${TEST_FAIL}
endif

# zsv_parse_bytes() chunk boundary immediately after a quoted cell's opening
# quote: zsv_finish() must not drop the final cell byte.
test-eof-quote-chunk: ${TMP_DIR}/test_eof_quote_chunk${HOST_EXE}
	@${TEST_INIT}
	@$< && ${TEST_PASS} || ${TEST_FAIL}

${TMP_DIR}/test_eof_quote_chunk${HOST_EXE}: test_eof_quote_chunk.c ${LIBZSV_BUILD}
	@mkdir -p ${TMP_DIR}
	@${CC} ${CFLAGS} -I../../include test_eof_quote_chunk.c ${LIBZSV_LINK} ${LIBZSV_RUNTIME_FLAGS} -o $@

# Parsing any repeated byte costs work linear in the input size, for each engine and main option
test-parser-scaling: ${TMP_DIR}/test_parser_scaling${HOST_EXE}
	@${TEST_INIT}
	@$< && ${TEST_PASS} || ${TEST_FAIL}

# only zsv.c is instrumented: the test itself defines the function called at each edge
${TMP_DIR}/test_parser_scaling${HOST_EXE}: test_parser_scaling.c sec/work_count.h ../../include/zsv.h \
    $(wildcard ${THIS_LIB_BASE}/src/*.[ch] ${THIS_LIB_BASE}/include/zsv/*.h ${THIS_LIB_BASE}/include/zsv/utils/*.h)
	@mkdir -p ${TMP_DIR}
	@${CC} ${CFLAGS} ${CFLAGS_AUTO} ${TRACE_PC} -include sec/work_count.h -DZSV_VERSION=\"test\" -I../../include \
	  -I../external/sqlite3 -c ${THIS_LIB_BASE}/src/zsv.c -o $@.o
	@${CC} ${CFLAGS} ${CFLAGS_AUTO} -I../../include test_parser_scaling.c $@.o -o $@

# The fast engine, fed through zsv_parse_bytes() in chunks of every size up to 300 bytes, gives the
# rows and cells compat gives (stray quotes, CRLF, unclosed quotes at the end of input)
FAST_CHUNK_PARITY_FILES=$(addprefix ${TEST_DATA_DIR}/test/,count_stray_quote_tail.csv quote_mid_cell.csv \
  quote_mid_cell_buffer.csv quote_mid_cell_short.csv quoted_nonstandard.csv crlf_quoted_cells.csv)
# under emcc the test runs in node, whose in-memory filesystem does not hold the data files
test-fast-chunk-parity: ${TMP_DIR}/test_fast_chunk_parity${HOST_EXE}
	@${TEST_INIT}
	@$< -r 300 1 $(if $(filter emcc,${CCBN}),,${FAST_CHUNK_PARITY_FILES}) && ${TEST_PASS} || ${TEST_FAIL}

${TMP_DIR}/test_fast_chunk_parity${HOST_EXE}: test_fast_chunk_parity.c ../utils/rng.c ${LIBZSV_BUILD}
	@mkdir -p ${TMP_DIR}
	@${CC} ${CFLAGS} ${CFLAGS_AUTO} -I../../include test_fast_chunk_parity.c ../utils/rng.c ${LIBZSV_LINK} ${LIBZSV_RUNTIME_FLAGS} -o $@

# -----------------------------------------------------------------------------
# Sanitizer-driven reproduction of the integer-underflow investigation.
#
#   make test-vuln-asan-repro
#     Builds sec/repro.c with the parser unity TU under
#     -fsanitize=address,undefined and runs it against every payload in
#     sec/poc/. Any sanitizer report aborts the process and fails the target.
#
#   make test-vuln-asan-fuzz [FUZZ_ITERS=N]
#     Builds sec/fuzz.c (a portable in-process random-mutation fuzzer that
#     does not require libFuzzer or AFL toolchains), seeds it from sec/poc/,
#     and runs FUZZ_ITERS iterations under ASan+UBSan. Default 1,000,000.
#
# Neither target is part of the default `make test`. Both require a clang
# with sanitizer runtimes (override via `make ... SAN_CC=/path/to/clang`).
# -----------------------------------------------------------------------------
SAN_CC ?= clang
SAN_BUILD_FLAGS = -fsanitize=address,undefined -fno-omit-frame-pointer \
                  -fno-sanitize-recover=all -O1 -g -std=gnu11 -fsigned-char \
                  -DZSV_VERSION=\"sec-review\" -DZSV_HAVE_NEON \
                  -DHAVE_MEMMEM -DHAVE___BUILTIN_EXPECT \
                  -I${THIS_LIB_BASE}/include -I${THIS_LIB_BASE}/src \
                  -I${THIS_LIB_BASE}/app/external/sqlite3
FUZZ_ITERS ?= 1000000

${TMP_DIR}/sec_repro: sec/repro.c ${THIS_LIB_BASE}/src/zsv.c
	@mkdir -p ${TMP_DIR}
	@${SAN_CC} ${SAN_BUILD_FLAGS} ${THIS_LIB_BASE}/src/zsv.c sec/repro.c -o $@

${TMP_DIR}/sec_fuzz: sec/fuzz.c ${THIS_LIB_BASE}/src/zsv.c
	@mkdir -p ${TMP_DIR}
	@${SAN_CC} ${SAN_BUILD_FLAGS} ${THIS_LIB_BASE}/src/zsv.c sec/fuzz.c -o $@

${TMP_DIR}/sec_repro_finish_oob: sec/repro_finish_cell_dl_OOB.c ${THIS_LIB_BASE}/src/zsv.c
	@mkdir -p ${TMP_DIR}
	@${SAN_CC} ${SAN_BUILD_FLAGS} ${THIS_LIB_BASE}/src/zsv.c sec/repro_finish_cell_dl_OOB.c -o $@

${TMP_DIR}/sec_repro_fast_nonstandard_oob: sec/repro_fast_nonstandard_OOB.c ${THIS_LIB_BASE}/src/zsv.c
	@mkdir -p ${TMP_DIR}
	@${SAN_CC} ${SAN_BUILD_FLAGS} ${THIS_LIB_BASE}/src/zsv.c sec/repro_fast_nonstandard_OOB.c -o $@

${TMP_DIR}/sec_repro_parser_state: sec/repro_parser_state.c $(wildcard ${THIS_LIB_BASE}/src/*.c ${THIS_LIB_BASE}/src/*.h)
	@mkdir -p ${TMP_DIR}
	@${SAN_CC} ${SAN_BUILD_FLAGS} -DZSV_EXTRAS sec/repro_parser_state.c -o $@

test-vuln-asan-repro: ${TMP_DIR}/sec_repro
	@${TEST_INIT}
	@for f in sec/poc/*.bin; do \
	  printf "  -- %s --\n" "$$f"; \
	  ${TMP_DIR}/sec_repro "$$f" || ${TEST_FAIL}; \
	done
	@${TEST_PASS}

# Tight-buffer regression for the zsv_finish->cell_dl heap-buffer-overflow.
# The PoC payload is generated programmatically inside the binary so the
# repro is self-contained.
test-vuln-finish-cell-dl-oob: ${TMP_DIR}/sec_repro_finish_oob
	@${TEST_INIT}
	@${TMP_DIR}/sec_repro_finish_oob && ${TEST_PASS} || ${TEST_FAIL}

# Regression for the FAST SIMD scanner OOB on non-standard CSV (mid-cell
# quote that fills the buffer with no row terminator). Verifies that:
#   (a) ASan does not report heap-buffer-overflow in zsv_finish, AND
#   (b) the fast engine falls back to compat: same status and cells (detection on).
test-vuln-fast-nonstandard-oob: ${TMP_DIR}/sec_repro_fast_nonstandard_oob
	@${TEST_INIT}
	@${TMP_DIR}/sec_repro_fast_nonstandard_oob && ${TEST_PASS} || ${TEST_FAIL}

# Parser state under ASan+UBSan: fixed-width offsets beyond max_columns, the remainder of a cut
# row, and an inserted header after a buffered partial row
test-vuln-parser-state: ${TMP_DIR}/sec_repro_parser_state
	@${TEST_INIT}
	@${TMP_DIR}/sec_repro_parser_state && ${TEST_PASS} || ${TEST_FAIL}

test-vuln-asan-fuzz: ${TMP_DIR}/sec_fuzz
	@${TEST_INIT}
	@printf "  fuzzing parser for ${FUZZ_ITERS} iterations under ASan+UBSan\n"
	@${TMP_DIR}/sec_fuzz sec/poc ${FUZZ_ITERS} || ${TEST_FAIL}
	@${TEST_PASS}

# Security regression: a malicious JSON index "on" expression must not be able to
# inject extra SQL statements (advisory GHSA-98m3-r6j4-7mpw). Pre-fix, the
# unescaped %s fed to sqlite3_exec() ran every ;-separated statement; here the
# injected second statement is a CREATE TABLE whose presence is the observable
# side effect. Post-fix the multi-statement is refused (non-zero exit) and the
# injected statement never runs.
test-vuln-2db-injection: ${BUILD_DIR}/bin/zsv_2db${EXE}
	@${TEST_INIT}
	@rm -f ${TMP_DIR}/$@.db
	@printf '%s\n' '[{"columns":[{"name":"id"}],"indexes":{"ix1":{"on":"id); CREATE TABLE injected(x); --"}}},[["1"]]]' > ${TMP_DIR}/$@.json
	@# the injection must be refused (non-zero exit)
	@(! ${RC_PREFIX} ${BUILD_DIR}/bin/zsv_2db${EXE} -o ${TMP_DIR}/$@.db --overwrite --from-json --table mytable ${TMP_DIR}/$@.json >/dev/null 2>&1) && ${TEST_PASS} || ${TEST_FAIL}
	@(${PREFIX} ${BUILD_DIR}/bin/zsv_2db${EXE} -o ${TMP_DIR}/$@.db --overwrite --from-json --table mytable ${TMP_DIR}/$@.json 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.leakchk.out) || true
	@# and the injected statement must not have executed (no "injected" table)
	@sqlite3 ${TMP_DIR}/$@.db "SELECT count(*) FROM sqlite_master WHERE type='table' AND name='injected'" 2>/dev/null > ${TMP_DIR}/$@.chk || printf '0\n' > ${TMP_DIR}/$@.chk
	@printf '0\n' > ${TMP_DIR}/$@.chk.expected
	@${CMP} ${TMP_DIR}/$@.chk.expected ${TMP_DIR}/$@.chk && ${TEST_PASS} || ${TEST_FAIL}

# Security regression: concurrent cursors over one CSV vtab (self join /
# correlated subquery) must keep independent scan state (GHSA-6gxc-p95v-24wg).
# Pre-fix all cursors shared one parser, so a self cross join of a 5-row table
# returned 5 rows instead of 25 (and a correlated subquery hit a
# heap-use-after-free); post-fix each cursor owns its parser. The deterministic
# count check catches the regression without a sanitizer.
test-vuln-sql-crossjoin: ${BUILD_DIR}/bin/zsv_sql${EXE}
	@${TEST_INIT}
	@printf 'id,value\n1,A\n2,B\n3,C\n4,D\n5,E\n' > ${TMP_DIR}/$@.csv
	@printf 'count(*)\n25\n' > ${TMP_DIR}/$@.cross.expected
	@printf 'id,v\n1,A\n2,B\n3,C\n4,D\n5,E\n' > ${TMP_DIR}/$@.corr.expected
	@(${PREFIX} $< --memory ${TMP_DIR}/$@.csv 'select count(*) from data a cross join data b' 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.cross.out)
	@${CMP} ${TMP_DIR}/$@.cross.expected ${TMP_DIR}/$@.cross.out && ${TEST_PASS} || ${TEST_FAIL}
	@(${PREFIX} $< --memory ${TMP_DIR}/$@.csv 'select a.id,(select b.value from data b where b.id=a.id) v from data a order by cast(a.id as integer)' 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.corr.out)
	@${CMP} ${TMP_DIR}/$@.corr.expected ${TMP_DIR}/$@.corr.out && ${TEST_PASS} || ${TEST_FAIL}

# Security regression: unit-test the real zsv_sql_authorizer read-only policy
# used by `zsv sql` to sandbox uncontrolled user SQL (CodeQL cpp/sql-injection
# defense-in-depth). Verifies SELECT/READ/FUNCTION/RECURSIVE are allowed and
# every write/DDL/ATTACH action is denied.
test-vuln-sql-readonly: ${TMP_DIR}/test_sql_authorizer${HOST_EXE}
	@${TEST_INIT}
	@$< && ${TEST_PASS} || ${TEST_FAIL}

${TMP_DIR}/test_sql_authorizer${HOST_EXE}: test_sql_authorizer.c ../sql_authorizer.h
	@mkdir -p ${TMP_DIR}
	@${CC} ${CFLAGS} -I.. test_sql_authorizer.c -o $@

test-overwrite: ${BUILD_DIR}/bin/zsv_overwrite${EXE} ${BUILD_DIR}/bin/zsv_echo${EXE} ${BUILD_DIR}/bin/zsv_sql${EXE}
	@${TEST_INIT}
	@CMP="${CMP}" \
	EXE=${BUILD_DIR}/bin/zsv_overwrite${EXE} \
	ECHO_EXE=${BUILD_DIR}/bin/zsv_echo${EXE} \
	SQL_EXE=${BUILD_DIR}/bin/zsv_sql${EXE} \
	${MAKE} -C overwrite test

test-echo: \
	test-echo1 test-echo-overwrite-all test-echo-eol test-echo-chars test-echo-trim \
	test-echo-skip-until test-echo-contiguous test-echo-trim-columns test-echo-trim-columns-2 test-echo-buffsize \
	test-echo-trim-columns-pad test-echo-quoted test-echo-rows

test-echo-rows: ${BUILD_DIR}/bin/zsv_echo${EXE}
	@${TEST_INIT}
	@${PREFIX} $< ${TEST_DATA_DIR}/test/6x3.csv --start-row 3 ${REDIRECT} ${TMP_DIR}/$@.out1
	@${CMP} ${TMP_DIR}/$@.out1 expected/$@.out1 && ${TEST_PASS} || ${TEST_FAIL}
	@${PREFIX} $< ${TEST_DATA_DIR}/test/6x3.csv --end-row 3 ${REDIRECT} ${TMP_DIR}/$@.out2
	@${CMP} ${TMP_DIR}/$@.out2 expected/$@.out2 && ${TEST_PASS} || ${TEST_FAIL}
	@${PREFIX} $< ${TEST_DATA_DIR}/test/6x3.csv --between-row 2 4 ${REDIRECT} ${TMP_DIR}/$@.out3
	@${CMP} ${TMP_DIR}/$@.out3 expected/$@.out3 && ${TEST_PASS} || ${TEST_FAIL}

test-echo-overwrite-all: test-echo-overwrite test-echo-overwrite-csv test-echo-overwrite-auto test-echo-overwrite-order

test-echo1: ${BUILD_DIR}/bin/zsv_echo${EXE}
	@${TEST_INIT}
	@${PREFIX} $< ${TEST_DATA_DIR}/loans_1.csv ${REDIRECT} ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}

test-echo-eol: test-echo-eol-1 test-echo-eol-2 test-echo-eol-3 test-echo-eol-4 test-echo-eol-5

test-echo-eol-%: ${BUILD_DIR}/bin/zsv_echo${EXE}
	@${TEST_INIT}
	@${PREFIX} $< ${TEST_DATA_DIR}/test/no-eol-$*.csv ${REDIRECT} ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}

test-echo-trim: ${BUILD_DIR}/bin/zsv_echo${EXE}
	@${TEST_INIT}
	@${PREFIX} $< --trim ${TEST_DATA_DIR}/test/echo-trim.csv ${REDIRECT} ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}

test-echo-skip-until: ${BUILD_DIR}/bin/zsv_echo${EXE}
	@${TEST_INIT}
	@${PREFIX} $< --skip-until ASF ${TEST_DATA_DIR}/test/echo-skip-until.csv ${REDIRECT} ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}

test-echo-contiguous: ${BUILD_DIR}/bin/zsv_echo${EXE}
	@${TEST_INIT}
	@${PREFIX} $< --contiguous ${TEST_DATA_DIR}/test/../../data/test/echo-contiguous.csv ${REDIRECT} ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}

test-echo-trim-columns: ${BUILD_DIR}/bin/zsv_echo${EXE}
	@${TEST_INIT}
	@${PREFIX} $< --trim-columns ${TEST_DATA_DIR}/test/echo-trim-columns.csv ${REDIRECT} ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}

test-echo-trim-columns-2: ${BUILD_DIR}/bin/zsv_echo${EXE}
	@${TEST_INIT}
	@${PREFIX} $< --trim --trim-columns ${TEST_DATA_DIR}/test/echo-trim-columns.csv ${REDIRECT} ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}

# short rows (incl. header) are padded with blank columns so every output row has equal width
test-echo-trim-columns-pad: ${BUILD_DIR}/bin/zsv_echo${EXE}
	@${TEST_INIT}
	@${PREFIX} $< --trim-columns ${TEST_DATA_DIR}/test/echo-trim-columns-pad.csv ${REDIRECT} ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}
	@${PREFIX} $< --trim-columns --start-row 2 ${TEST_DATA_DIR}/test/echo-trim-columns-pad.csv ${REDIRECT} ${TMP_DIR}/$@.out2
	@${CMP} ${TMP_DIR}/$@.out2 expected/$@.out2 && ${TEST_PASS} || ${TEST_FAIL}

test-echo-quoted: ${BUILD_DIR}/bin/zsv_echo${EXE}
	@${TEST_INIT}
	@${PREFIX} $< ${TEST_DATA_DIR}/test/echo-quoted.csv ${REDIRECT} ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}

test-echo-buffsize: ${BUILD_DIR}/bin/zsv_echo${EXE} ${TEST_DATA_DIR}/bigger-than-buff.csv
	@${TEST_INIT}
	@${PREFIX} $< ${TEST_DATA_DIR}/bigger-than-buff.csv --buff-size 131072 ${REDIRECT} ${TMP_DIR}/$@.out 2> ${TMP_DIR}/$@.err
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out || ${TEST_FAIL}
	@${CMP} ${TMP_DIR}/$@.err expected/$@.err && ${TEST_PASS} || ${TEST_FAIL}

test-echo-chars: ${BUILD_DIR}/bin/zsv_echo${EXE}
	@${TEST_INIT}
	@echo '東京都' | ${PREFIX} $< -u '?' ${REDIRECT} ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}

test-echo-overwrite: ${BUILD_DIR}/bin/zsv_echo${EXE}
ifneq ($(ZSV_EXTRAS),)
	@${TEST_INIT}
	@${PREFIX} $< ${TEST_DATA_DIR}/loans_1.csv --overwrite 'sqlite3://${TEST_DATA_DIR}/loans_1-overwrite.db?sql=select row,col,value from overwrites order by row,col' ${REDIRECT} ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}
endif

test-echo-overwrite-auto: ${BUILD_DIR}/bin/zsv_echo${EXE}
ifneq ($(ZSV_EXTRAS),)
	@${TEST_INIT}
	@rm -f ${TEST_DATA_DIR}/.zsv/data/loans_2.csv/overwrite.sqlite3
	@cp -p ${TEST_DATA_DIR}/loans_1.csv ${TEST_DATA_DIR}/loans_2.csv
	@${PREFIX} $< ${TEST_DATA_DIR}/loans_2.csv ${REDIRECT} ${TMP_DIR}/$@-before.out
	@${CMP} ${TMP_DIR}/$@-before.out expected/$@-before.out && ${TEST_PASS} || ${TEST_FAIL}
	@mkdir -p ${TEST_DATA_DIR}/.zsv/data/loans_2.csv
	@sqlite3 ${TEST_DATA_DIR}/.zsv/data/loans_2.csv/overwrite.sqlite3 < ${TEST_DATA_DIR}/loans_2_overwrite.sql
	@${PREFIX} $< ${TEST_DATA_DIR}/loans_2.csv ${REDIRECT} ${TMP_DIR}/$@-after-ignored.out
	@${CMP} ${TMP_DIR}/$@-after-ignored.out expected/$@-after-ignored.out && ${TEST_PASS} || ${TEST_FAIL}
	@${PREFIX} $< ${TEST_DATA_DIR}/loans_2.csv --apply-overwrites ${REDIRECT} ${TMP_DIR}/$@-after-applied.out
	@${CMP} ${TMP_DIR}/$@-after-applied.out expected/$@-after-applied.out && ${TEST_PASS} || ${TEST_FAIL}
endif

test-echo-overwrite-csv: ${BUILD_DIR}/bin/zsv_echo${EXE} ${TEST_DATA_DIR}/loans_1-overwrite.csv
ifneq ($(ZSV_EXTRAS),)
	@${TEST_INIT}
	@${PREFIX} $< ${TEST_DATA_DIR}/loans_1.csv --overwrite '${TEST_DATA_DIR}/loans_1-overwrite.csv' ${REDIRECT} ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}
endif

worldcitiespop_mil.csv:
	curl -LOk 'https://burntsushi.net/stuff/worldcitiespop_mil.csv'

worldcitiespop_mil.tsv: worldcitiespop_mil.csv ${BUILD_DIR}/bin/zsv_2tsv${EXE}
	@${BUILD_DIR}/bin/zsv_2tsv${EXE} $< > $@

test-count test-count-pull: test-% : test-1-% test-2-% test-longcell-% test-longcell-quotes-%

ifeq ($(ZSV_NO_PARALLEL),1)
  ifeq ($(HAVE_PCRE2_8),1)
    HELP_SELECT_LINES=52
    HELP_COUNT_LINES=6
  else
    HELP_SELECT_LINES=50
    HELP_COUNT_LINES=6
  endif
else
  ifeq ($(HAVE_PCRE2_8),1)
    HELP_SELECT_LINES=54
    HELP_COUNT_LINES=8
  else
    HELP_SELECT_LINES=53
    HELP_COUNT_LINES=8
  endif
endif
test-cli: ${CLI}
	@${TEST_INIT}
	@[ "${CLI}" = "" ] && echo 1>&2 'test-cli: missing CLI env var' && exit 1 || exit 0
	@${PREFIX} $< help select 2>&1 > ${TMP_DIR}/$@.out
# help/usage now prefixes the command with the host program name (e.g. `zsv select`,
# or whatever argv[0]/$$ZSV_PROG_NAME resolves to), so match the text as a suffix.
	@head -1 ${TMP_DIR}/$@.out | tr -d '\r\n' | grep -qE 'select: extracts and outputs specified columns$$' && [ $$(( `cat ${TMP_DIR}/$@.out | wc -l` )) = "${HELP_SELECT_LINES}" ] && ${TEST_PASS} || ${TEST_FAIL}
	@${PREFIX} $< help count 2>&1 > ${TMP_DIR}/$@.out
	@head -1 ${TMP_DIR}/$@.out | tr -d '\r\n' | grep -qE 'Usage: .*count \[options\]$$' && [ $$(( `cat ${TMP_DIR}/$@.out | wc -l` )) = "${HELP_COUNT_LINES}" ] && ${TEST_PASS} || ${TEST_FAIL}

test-1-count test-1-count-pull: test-1-% : ${BUILD_DIR}/bin/zsv_%${EXE} worldcitiespop_mil.csv
	@${TEST_INIT}
	@cat worldcitiespop_mil.csv | ${PREFIX} $< ${REDIRECT} ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/test-1-count.out && ${TEST_PASS} || ${TEST_FAIL}
	@cat worldcitiespop_mil.csv | ${PREFIX} $< --parser fast ${REDIRECT} ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/test-1-count.out && ${TEST_PASS} || ${TEST_FAIL}

test-2-count test-2-count-pull: ${BUILD_DIR}/bin/zsv_count${EXE} ${TEST_DATA_DIR}/test/buffsplit_quote.csv
	@${TEST_INIT}
	@for x in 5000 5002 5004 5006 5008 5010 5013 5015 5017 5019 5021 5101 5105 5111 5113 5115 5117 5119 5121 5123 5125 5127 5129 5131 5211 5213 5215 5217 5311 5313 5315 5317 5413 5431 5433 5455 6133; do \
	${PREFIX} $< -r $$x ${TEST_DATA_DIR}/test/buffsplit_quote.csv; \
	done > ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/test-2-count.out && ${TEST_PASS} || ${TEST_FAIL}

# Test nonstandard quoting: compat parser always, fast parser never
# Verifies count and select produce correct output for CSV with mid-cell quotes,
# standard quoted fields with commas, multiline quoted fields, and mixed patterns.
test-quoted-nonstandard: ${BUILD_DIR}/bin/zsv_count${EXE} ${BUILD_DIR}/bin/zsv_select${EXE} ${TEST_DATA_DIR}/test/quoted_nonstandard.csv
	@${TEST_INIT}
	@${PREFIX} ${BUILD_DIR}/bin/zsv_count${EXE} --parser compat ${TEST_DATA_DIR}/test/quoted_nonstandard.csv ${REDIRECT} ${TMP_DIR}/$@-count-compat.out
	@${CMP} ${TMP_DIR}/$@-count-compat.out expected/test-quoted-nonstandard-count.out && ${TEST_PASS} || ${TEST_FAIL}
	@${PREFIX} ${BUILD_DIR}/bin/zsv_select${EXE} --parser compat ${TEST_DATA_DIR}/test/quoted_nonstandard.csv ${REDIRECT} ${TMP_DIR}/$@-select-compat.out
	@${CMP} ${TMP_DIR}/$@-select-compat.out expected/test-quoted-nonstandard-select.out && ${TEST_PASS} || ${TEST_FAIL}

# The fast engine meets a quote inside an unquoted cell: it hands the rest of the parse to the
# compat engine, so echo, select and count give compat's output byte for byte. Cases: the quote
# in a SIMD block, in the scalar tail, in a row that crosses a buffer boundary, after a cut row
# (whose remainder compat parses before the fast engine resumes), and in count's row-only scan
# past the first buffer, in a SIMD block and in the scalar tail of the last buffer
FAST_FALLBACK_FILES=quote_mid_cell quote_mid_cell_short
FAST_FALLBACK_SMALL_BUFFER_FILES=quote_mid_cell_buffer cut_row_then_quote cut_quoted_cell count_stray_quote count_stray_quote_tail
test-fast-fallback: ${BUILD_DIR}/bin/zsv_echo${EXE} ${BUILD_DIR}/bin/zsv_select${EXE} ${BUILD_DIR}/bin/zsv_count${EXE}
	@${TEST_INIT}
	@(for f in ${FAST_FALLBACK_FILES} ${FAST_FALLBACK_SMALL_BUFFER_FILES}; do for c in echo select count; do \
	  case " ${FAST_FALLBACK_SMALL_BUFFER_FILES} " in *" $$f "*) b="-r 1024 -B 4096";; *) b="";; esac; \
	  ${PREFIX} ${BUILD_DIR}/bin/zsv_$$c${EXE} ${TEST_DATA_DIR}/test/$$f.csv --parser fast $$b > ${TMP_DIR}/$@.$$f.$$c.fast 2>&1 && \
	  ${PREFIX} ${BUILD_DIR}/bin/zsv_$$c${EXE} ${TEST_DATA_DIR}/test/$$f.csv --parser compat $$b > ${TMP_DIR}/$@.$$f.$$c.compat 2>&1 && \
	  ${CMP} ${TMP_DIR}/$@.$$f.$$c.fast ${TMP_DIR}/$@.$$f.$$c.compat || exit 1; \
	done; done) && ${TEST_PASS} || ${TEST_FAIL}

# Rows longer than the buffer are cut, the remainder discarded: both engines give the same rows.
# Outputs pass through the compat echo, which drops the fast engine's passthrough of unneeded
# quotes; a difference in quoting alone is therefore not detected
test-fast-cut-row: ${BUILD_DIR}/bin/zsv_echo${EXE} ${THIS_MAKEFILE_DIR}/../../data/quoted5.csv
	@${TEST_INIT}
	@(for p in fast compat; do \
	  ${PREFIX} $< ${THIS_MAKEFILE_DIR}/../../data/quoted5.csv --parser $$p -r 1024 -B 4096 2>/dev/null > ${TMP_DIR}/$@.$$p.raw && \
	  ${PREFIX} $< --parser compat ${TMP_DIR}/$@.$$p.raw > ${TMP_DIR}/$@.$$p || exit 1; \
	done) || ${TEST_FAIL}
	@${CMP} ${TMP_DIR}/$@.fast ${TMP_DIR}/$@.compat && ${TEST_PASS} || ${TEST_FAIL}
	@(${PREFIX} $< ${THIS_MAKEFILE_DIR}/../../data/quoted5.csv --parser fast -r 1024 -B 4096 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.leakchk.out) || true

# A quoted cell crossing a buffer boundary, followed by a 1-byte last cell (select's column
# filter path): select exits 0 and gives the compat engine's rows (normalized as above)
test-fast-quote-across-buffers: QAB_FILES=stack2-1 stack2-2
test-fast-quote-across-buffers: ${BUILD_DIR}/bin/zsv_select${EXE} ${BUILD_DIR}/bin/zsv_echo${EXE}
	@${TEST_INIT}
	@(for f in ${QAB_FILES}; do for p in fast compat; do \
	  ${PREFIX} $< ${TEST_DATA_DIR}/$$f.csv --parser $$p -r 1024 -B 4096 > ${TMP_DIR}/$@.$$f.$$p.raw && \
	  ${PREFIX} ${BUILD_DIR}/bin/zsv_echo${EXE} --parser compat ${TMP_DIR}/$@.$$f.$$p.raw > ${TMP_DIR}/$@.$$f.$$p || exit 1; \
	done; done) || ${TEST_FAIL}
	@$(foreach f,${QAB_FILES},${CMP} ${TMP_DIR}/$@.$f.fast ${TMP_DIR}/$@.$f.compat &&) ${TEST_PASS} || ${TEST_FAIL}
	@(${PREFIX} $< ${TEST_DATA_DIR}/stack2-1.csv --parser fast -r 1024 -B 4096 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.leakchk.out) || true

# More fixed-width columns (given or detected) than max columns: select fails with no output and
# one error line (the auto-detection preview is not then parsed as CSV)
test-fixed-max-columns: ${BUILD_DIR}/bin/zsv_select${EXE}
	@${TEST_INIT}
	@(for o in "--fixed 1,3,5,7,9,11,13,15,17,19" "--fixed-auto"; do \
	  if ${RC_PREFIX} $< $$o -c 8 ${TEST_DATA_DIR}/test/fixed_ten_columns.txt > ${TMP_DIR}/$@.out 2>${TMP_DIR}/$@.err; then exit 1; fi; \
	  test ! -s ${TMP_DIR}/$@.out && test `wc -l < ${TMP_DIR}/$@.err` -eq 1 || exit 1; \
	done; \
	if ${RC_PREFIX} $< --fixed-auto -c 8 ${TEST_DATA_DIR}/loans_1.csv > ${TMP_DIR}/$@.out 2>${TMP_DIR}/$@.err; then exit 1; fi; \
	test `wc -l < ${TMP_DIR}/$@.err` -eq 1) && ${TEST_PASS} || ${TEST_FAIL}
	@(${PREFIX} $< --fixed-auto -c 8 ${TEST_DATA_DIR}/loans_1.csv 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.leakchk.out) || true

# -L 1 with an inserted header row: the header is the one row read
test-header-row-limit: ${BUILD_DIR}/bin/zsv_echo${EXE}
	@${TEST_INIT}
	@printf 'h1,h2\n' > ${TMP_DIR}/$@.expected
	@(${PREFIX} $< -L 1 -0 h1,h2 ${TEST_DATA_DIR}/test/quote_mid_cell.csv ${REDIRECT1} ${TMP_DIR}/$@.out)
	@${CMP} ${TMP_DIR}/$@.out ${TMP_DIR}/$@.expected && ${TEST_PASS} || ${TEST_FAIL}

# count --parser fast gives compat's count: with the row-only scan (from the second buffer on), a
# CRLF split across 64-byte blocks or buffers is one row end (select-merge.csv is larger than the
# default buffer); and input that ends with a row end at the end of a 64-byte block has no extra row
FAST_CRLF_SMALL_BUFFER_FILES=test/crlf-line-ending test/mixed-line-endings stack2-2 test/crlf_quoted_cells
test-fast-count-row-ends: ${BUILD_DIR}/bin/zsv_count${EXE}
	@${TEST_INIT}
	@(for f in ${FAST_CRLF_SMALL_BUFFER_FILES} test/select-merge test/rows_64_bytes; do \
	  case " ${FAST_CRLF_SMALL_BUFFER_FILES} " in *" $$f "*) b="-r 1024 -B 4096";; *) b="";; esac; \
	  ${PREFIX} $< ${TEST_DATA_DIR}/$$f.csv --parser fast $$b > ${TMP_DIR}/$@.fast 2>&1 && \
	  ${PREFIX} $< ${TEST_DATA_DIR}/$$f.csv --parser compat $$b > ${TMP_DIR}/$@.compat 2>&1 && \
	  ${CMP} ${TMP_DIR}/$@.fast ${TMP_DIR}/$@.compat || exit 1; \
	done) && ${TEST_PASS} || ${TEST_FAIL}

# An overwrite value on a header cell is a value: select keeps its quotes under either parser
test-select-overwrite-header: ${BUILD_DIR}/bin/zsv_select${EXE}
ifneq ($(ZSV_EXTRAS),)
	@${TEST_INIT}
	@rm -rf ${TMP_DIR}/$@ && mkdir -p ${TMP_DIR}/$@/.zsv/data/t.csv && printf 'a,b\n1,2\n' > ${TMP_DIR}/$@/t.csv
	@sqlite3 ${TMP_DIR}/$@/.zsv/data/t.csv/overwrite.sqlite3 "create table overwrites(row integer, column integer, value string, timestamp varchar(25), author varchar(25)); insert into overwrites values(0, 0, '\"x\"', null, null);"
	@(for p in fast compat; do ${PREFIX} $< --parser $$p --apply-overwrites ${TMP_DIR}/$@/t.csv | head -1 | tr -d '\r' | grep -qx '"""x""",b' || exit 1; done) && \
	${TEST_PASS} || ${TEST_FAIL}
endif

# a file over select's 2 MB parallel minimum whose cells -w, -e and --unescape change. Shared by
# test-select-clean-once, test-select-pull-clean-once, test-select-chunk-alloc and test-select-jobs-serial
${TMP_DIR}/select-clean-once.csv:
	@mkdir -p ${TMP_DIR}
	@awk 'BEGIN{print "id,v,w"; for(i=0;i<120000;i++) printf "%d,x%st%d%sny,\"  p \r\n  q  %d\"\n", i, "\\", i, "\\", i}' > $@

# A cleaner that rewrites a cell (--unescape, -w, -e) cleans it once per row: a repeated column, a search and --merge
# read the cleaned value, and -j 4 gives the serial output (where select has -j: not with ZSV_NO_PARALLEL or emcc)
CLEAN_ONCE_ARGS="--unescape -- b a a b" "--unescape -n -- 1 2000 1 2000" "--unescape -s y" "-w -- b b" "-w -s q" \
  "-e @ -- b b" "-e @ -s q" "-W --unescape -- a a" "--unescape --sample-size 5 --seed 1 -- a a"
CLEAN_ONCE_JOBS=$(if $(filter 1,${ZSV_NO_PARALLEL}),,$(if $(filter emcc,${CCBN}),,1))
# STRIP_CR as well as CMP: Windows text mode writes the \r\n in a cell as \r\r\n
test-select-clean-once: ${BUILD_DIR}/bin/zsv_select${EXE} ${TMP_DIR}/select-clean-once.csv
	@${TEST_INIT}
	@rm -f ${TMP_DIR}/$@.out ${TMP_DIR}/$@.j*
	@printf 'a,b\nx\\ty," p\r\n  q  r"\nfoo\\nbar,z\n' > ${TMP_DIR}/$@.csv
	@printf 'a,b,a\n,p\\tq,x\\ty\nm\\nn,,z\n' > ${TMP_DIR}/$@.merge.csv
	@printf 'a,b\n\000x\\ty,1\n' > ${TMP_DIR}/$@.nul.csv
	@(for a in ${CLEAN_ONCE_ARGS}; do echo "== $$a" >> ${TMP_DIR}/$@.out; \
	  ${PREFIX} $< ${TMP_DIR}/$@.csv $$a >> ${TMP_DIR}/$@.out 2>&1 || exit 1; done; \
	  for a in "" "-s y"; do echo "== --unescape --merge $$a" >> ${TMP_DIR}/$@.out; \
	  ${PREFIX} $< ${TMP_DIR}/$@.merge.csv --unescape --merge $$a >> ${TMP_DIR}/$@.out 2>&1 || exit 1; \
	  echo "== -W --unescape (NUL first byte) $$a" >> ${TMP_DIR}/$@.out; \
	  ${PREFIX} $< ${TMP_DIR}/$@.nul.csv -W --unescape $$a >> ${TMP_DIR}/$@.out 2>&1 || exit 1; done) || ${TEST_FAIL}
	@${STRIP_CR} ${TMP_DIR}/$@.out | ${CMP} - expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}
ifneq (${CLEAN_ONCE_JOBS},)
	@(for a in "--unescape" "-w" "-e @"; do for j in 1 4; do \
	  ${PREFIX} $< ${TMP_DIR}/select-clean-once.csv $$a -j $$j -n -- 2 3 2 3 > ${TMP_DIR}/$@.j$$j || exit 1; done; \
	  ${CMP} ${TMP_DIR}/$@.j1 ${TMP_DIR}/$@.j4 || exit 1; done) && ${TEST_PASS} || ${TEST_FAIL}
endif

# select-pull with -w or -e, which rewrite a cell in place, cleans a cell once per row: a repeated column, a search
# and --merge read the cleaned value. On the large file, select (the second prerequisite) gives the expected output
SELECT_PULL_CLEAN_ONCE_ARGS="-w -- b b" "-w -s q" "-e @ -- b a b" "-e @ -s q" "-w -e @ --merge" "-w -e @ --merge -s q"
test-select-pull-clean-once: ${BUILD_DIR}/bin/zsv_select-pull${EXE} ${BUILD_DIR}/bin/zsv_select${EXE} \
  ${TMP_DIR}/select-clean-once.csv
	@${TEST_INIT}
	@rm -f ${TMP_DIR}/$@.out
	@printf 'a,b,a\n"x  y"," p\r\n  q  r",\n,"m  n","s \n t"\n' > ${TMP_DIR}/$@.csv
	@(for a in ${SELECT_PULL_CLEAN_ONCE_ARGS}; do echo "== $$a" >> ${TMP_DIR}/$@.out; \
	  ${PREFIX} $< ${TMP_DIR}/$@.csv $$a >> ${TMP_DIR}/$@.out 2>&1 || exit 1; done) || ${TEST_FAIL}
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}
	@(for a in "-w" "-e @"; do \
	  ${PREFIX} $< ${TMP_DIR}/select-clean-once.csv $$a -n -- 3 2 3 > ${TMP_DIR}/$@.pull && \
	  ${PREFIX} $(word 2,$^) ${TMP_DIR}/select-clean-once.csv $$a -n -- 3 2 3 > ${TMP_DIR}/$@.select && \
	  ${CMP} ${TMP_DIR}/$@.pull ${TMP_DIR}/$@.select || exit 1; done) && ${TEST_PASS} || ${TEST_FAIL}
	@(${PREFIX} $< ${TMP_DIR}/$@.csv -w -s q -- b b ${REDIRECT1} ${TMP_DIR}/$@.leakchk.out) || true

ifneq ($(ZSV_NO_PARALLEL),1)
# select built with ZSV_SELECT_TEST_CHUNK_ALLOC: ZSV_SELECT_TEST_FAIL=<site><chunk> fails that chunk's allocation
SELECT_CHUNK_ALLOC_DIR=${TMP_DIR}/chunk-alloc/${BUILD_SUBDIR}/${CCBN}
SELECT_CHUNK_ALLOC_EXE=${SELECT_CHUNK_ALLOC_DIR}/zsv_select${EXE}
SELECT_CHUNK_ALLOC_BUILD_DIR=${THIS_LIB_BASE}/tmp/chunk-alloc/${BUILD_SUBDIR}/${CCBN}
SELECT_CHUNK_ALLOC_BUILD_EXE=${SELECT_CHUNK_ALLOC_BUILD_DIR}/zsv_select${EXE}
${SELECT_CHUNK_ALLOC_EXE}: ${BUILD_DIR}/bin/zsv_select${EXE}
	${PARENT_MAKE_ECHO}${MAKE} $(if $(filter 1,$(QUIET)),-s --no-print-directory) -C .. ${SELECT_CHUNK_ALLOC_BUILD_EXE} CONFIGFILE=${CONFIGFILEPATH} \
	  DEBUG=${DEBUG} STANDALONE_PFX=${SELECT_CHUNK_ALLOC_BUILD_DIR}/zsv_ \
	  CFLAGS_O="$(if $(filter 1,${DEBUG}),-O0,-O3) -DZSV_SELECT_TEST_CHUNK_ALLOC ${LIBZSV_BUILD_RPATH}"
	@test -f "${SELECT_CHUNK_ALLOC_EXE}" || { echo "Failed to build $@"; exit 1; }

# SELECT_CHUNK_ALLOC_LEAKCHK(site and chunk, args): leak-check one failing chunk allocation. A recipe line of its own
# for each, because REDIRECT1 under LEAKS=1 ends the line
define SELECT_CHUNK_ALLOC_LEAKCHK
	@(ZSV_SELECT_TEST_FAIL=$1 ${PREFIX} $< ${TMP_DIR}/select-clean-once.csv $2 2>/dev/null \
	  ${REDIRECT1} ${TMP_DIR}/$@.leakchk.out) || true

endef

# A parallel chunk whose writer (w), parser (p), cleaned-cell cache (c) or search regex (r) allocation fails: select
# prints an error and exits nonzero
test-select-chunk-alloc: ${SELECT_CHUNK_ALLOC_EXE} ${TMP_DIR}/select-clean-once.csv
	@${TEST_INIT}
ifeq ($(WIN),1)
ifeq ($(ZSV_LIB_LINK_MODE),shared)
	mkdir -p ${SELECT_CHUNK_ALLOC_DIR}
	cp -p ${LIBZSV_BUILD_DIR}/libzsv.dll ${SELECT_CHUNK_ALLOC_DIR}/
endif
endif
	@(for f in w1 p2 c3; do \
	  ZSV_SELECT_TEST_FAIL=$$f ${RC_PREFIX} $< ${TMP_DIR}/select-clean-once.csv --unescape -j 4 -n -- 2 2 \
	    > /dev/null 2> ${TMP_DIR}/$@.err; rc=$$?; \
	  ${EXIT_GRACEFUL_FAIL} && ${STRIP_CR} ${TMP_DIR}/$@.err | grep -qx "Chunk `echo $$f | cut -c2-`: out of memory" \
	    || exit 1; \
	done) && ${TEST_PASS} || ${TEST_FAIL}
	$(foreach f,w1 p2 c3,$(call SELECT_CHUNK_ALLOC_LEAKCHK,$f,--unescape -j 4 -n -- 2 2))
ifeq ($(HAVE_PCRE2_8),1)
	@(ZSV_SELECT_TEST_FAIL=r2 ${RC_PREFIX} $< ${TMP_DIR}/select-clean-once.csv --regex-search 'q +1' -j 4 \
	    > /dev/null 2> ${TMP_DIR}/$@.err; rc=$$?; \
	  ${EXIT_GRACEFUL_FAIL} && ${STRIP_CR} ${TMP_DIR}/$@.err | grep -qx "Chunk 2: out of memory") \
	  && ${TEST_PASS} || ${TEST_FAIL}
	$(call SELECT_CHUNK_ALLOC_LEAKCHK,r2,--regex-search 'q +1' -j 4)
endif
endif

ifneq ($(ZSV_NO_PARALLEL),1)
# -N, -D, -H, --sample-every and --sample-pct with -j: the same output on every run, the serial output
SELECT_JOBS_SERIAL_ARGS="-N" "-D 5" "-H 1000" "--sample-every 7" "--sample-pct 10 --seed 3"
test-select-jobs-serial: ${BUILD_DIR}/bin/zsv_select${EXE} ${TMP_DIR}/select-clean-once.csv
	@${TEST_INIT}
	@(for a in ${SELECT_JOBS_SERIAL_ARGS}; do \
	  ${PREFIX} $< ${TMP_DIR}/select-clean-once.csv $$a > ${TMP_DIR}/$@.serial || exit 1; \
	  for k in 1 2 3; do ${PREFIX} $< ${TMP_DIR}/select-clean-once.csv $$a -j 4 > ${TMP_DIR}/$@.j4 && \
	    ${CMP} ${TMP_DIR}/$@.serial ${TMP_DIR}/$@.j4 || exit 1; done; \
	done) && ${TEST_PASS} || ${TEST_FAIL}
endif

# A NUL byte at a cell's end (-W keeps it): a search matches it, as without a cell cache, and the --sample-size
# count and output passes select the same rows. The leak check outputs column a, which holds no NUL byte: leaks.txt
# must stay text for grep
test-select-search-nul: ${BUILD_DIR}/bin/zsv_select${EXE}
	@${TEST_INIT}
ifeq ($(HAVE_PCRE2_8),1)
	@printf 'a,b\nx,y\000\np,q\nr\000,s\n\000\000t ,u\000 \n' > ${TMP_DIR}/$@.csv
	@${PREFIX} $< ${TMP_DIR}/$@.csv -W -w --regex-search '\x00$$' > ${TMP_DIR}/$@.out && \
	  ${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}
	@${RC_PREFIX} $< ${TMP_DIR}/$@.csv -W -w --regex-search '\x00$$' --sample-size 10 --seed 1 \
	  > ${TMP_DIR}/$@.sample 2> ${TMP_DIR}/$@.err && [ ! -s ${TMP_DIR}/$@.err ] && \
	  ${PLAIN_CMP} ${TMP_DIR}/$@.sample expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}
	@(${PREFIX} $< ${TMP_DIR}/$@.csv -W -w --regex-search '\x00$$' -- a ${REDIRECT1} ${TMP_DIR}/$@.leakchk.out) || true
else
	@echo "  regex not available in this build"
endif

# Cell bytes that are not text reach the output unchanged: a NUL inside a cell that needs quotes, and
# bytes that are not UTF-8 after a space at the end of a cell. The input is its own expected output
# $(call select_raw_bytes,program-and-options)
select_raw_bytes=${PREFIX} ${BUILD_DIR}/bin/$(1) ${TMP_DIR}/$@.csv ${REDIRECT} ${TMP_DIR}/$@.out && \
  ${CMP} ${TMP_DIR}/$@.out ${TMP_DIR}/$@.csv && ${TEST_PASS} || ${TEST_FAIL}
test-select-raw-bytes: ${BUILD_DIR}/bin/zsv_select${EXE} ${BUILD_DIR}/bin/zsv_select-pull${EXE}
	@${TEST_INIT}
	@printf 'a,b\n"x,\000y""z",2\nprice \200,20 \260\n"p, \200\200",\303\251 \251\n' > ${TMP_DIR}/$@.csv
	@$(call select_raw_bytes,zsv_select${EXE} --parser compat)
	@$(call select_raw_bytes,zsv_select${EXE} --parser fast)
	@$(call select_raw_bytes,zsv_select-pull${EXE})

# A quoted header cell: select --parser fast writes and matches it unquoted, as compat does, also
# when header rows are merged (-d)
test-fast-header-quoted: HQ_BUFFS=default 4096
test-fast-header-quoted: ${BUILD_DIR}/bin/zsv_select${EXE} ${THIS_MAKEFILE_DIR}/../../data/quoted5.csv
	@${TEST_INIT}
	@(for b in ${HQ_BUFFS}; do o=; [ $$b = default ] || o="-r 1024 -B $$b"; for p in fast compat; do \
	  ${PREFIX} $< ${THIS_MAKEFILE_DIR}/../../data/quoted5.csv --parser $$p $$o 2>/dev/null | head -1 > ${TMP_DIR}/$@.$$b.$$p && \
	  ${PREFIX} $< ${THIS_MAKEFILE_DIR}/../../data/quoted5.csv --parser $$p $$o -- 'Total saldo' 2>/dev/null | head -1 >> ${TMP_DIR}/$@.$$b.$$p || exit 1; \
	done; done) || ${TEST_FAIL}
	@(for p in fast compat; do printf '"A b",c\n"x",y\n1,2\n' | ${PREFIX} $< --parser $$p -d 2 > ${TMP_DIR}/$@.d.$$p || exit 1; done) || ${TEST_FAIL}
	@$(foreach b,${HQ_BUFFS},${CMP} ${TMP_DIR}/$@.$b.fast ${TMP_DIR}/$@.$b.compat && ${CMP} ${TMP_DIR}/$@.$b.fast expected/$@.out &&) \
	  ${CMP} ${TMP_DIR}/$@.d.fast ${TMP_DIR}/$@.d.compat && ${TEST_PASS} || ${TEST_FAIL}
	@(${PREFIX} $< ${THIS_MAKEFILE_DIR}/../../data/quoted5.csv --parser fast -r 1024 -B 4096 -- 'Total saldo' 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.leakchk.out) || true

# --fixed-auto where a later line starts a word under a space in the first: one column per word
# start of all lines merged
test-fixed-auto-merged: ${BUILD_DIR}/bin/zsv_select${EXE}
	@${TEST_INIT}
	@${PREFIX} $< --fixed-auto ${TEST_DATA_DIR}/test/fixed_auto_merge.txt > ${TMP_DIR}/$@.out 2>&1 && \
	${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}

# Invalid UTF-8 (Latin-1 bytes) counts one column per byte; head caps the output if padding runs away
test-pretty-invalid-utf8: ${BUILD_DIR}/bin/zsv_pretty${EXE}
	@${TEST_INIT}
	@(for p in fast compat; do \
	  ${PREFIX} $< --parser $$p ${TEST_DATA_DIR}/test/latin1.csv | head -c 65536 > ${TMP_DIR}/$@.$$p && \
	  ${CMP} ${TMP_DIR}/$@.$$p expected/$@.out || exit 1; \
	done) && ${TEST_PASS} || ${TEST_FAIL}

# Rows of only "" fields are blank in both engines: skipped as empty header rows
test-blank-quoted-rows: BQR_CMDS=count select
test-blank-quoted-rows: ${BUILD_DIR}/bin/zsv_count${EXE} ${BUILD_DIR}/bin/zsv_select${EXE}
	@${TEST_INIT}
	@(for c in ${BQR_CMDS}; do for p in fast compat; do \
	  ${PREFIX} ${BUILD_DIR}/bin/zsv_$$c${EXE} ${TEST_DATA_DIR}/test/blank_quoted_rows.csv --parser $$p > ${TMP_DIR}/$@.$$c.$$p 2>&1 || exit 1; \
	done; done) || ${TEST_FAIL}
	@$(foreach c,${BQR_CMDS},${CMP} ${TMP_DIR}/$@.$c.fast ${TMP_DIR}/$@.$c.compat &&) \
	  ${CMP} ${TMP_DIR}/$@.count.fast expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}
	@(${PREFIX} ${BUILD_DIR}/bin/zsv_count${EXE} ${TEST_DATA_DIR}/test/blank_quoted_rows.csv --parser fast 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.leakchk.out) || true

# A row longer than the default row limit (64K), cut after count has switched to its row-only scan:
# both parsers give the same count, with the default and a small buffer (parser-state test cut-skip
# checks the scan mode)
test-count-cut-row: ${BUILD_DIR}/bin/zsv_count${EXE}
	@${TEST_INIT}
	@rm -f ${TMP_DIR}/$@.fast ${TMP_DIR}/$@.compat
	@(printf 'a,b\n'; i=0; while [ $$i -lt 10 ]; do echo "$$i,x"; i=$$((i+1)); done; \
	  awk 'BEGIN { while (n++ < 100000) printf "c"; print "" }'; \
	  i=0; while [ $$i -lt 3000 ]; do echo "$$i,\"y\""; i=$$((i+1)); done) > ${TMP_DIR}/$@.csv
	@(for b in "" "-r 1024 -B 4096"; do for p in fast compat; do \
	  ${PREFIX} $< --parser $$p $$b ${TMP_DIR}/$@.csv 2>/dev/null >> ${TMP_DIR}/$@.$$p || exit 1; \
	done; done)
	@printf '3011\n3011\n' > ${TMP_DIR}/$@.expected
	@${CMP} ${TMP_DIR}/$@.fast ${TMP_DIR}/$@.expected && ${TEST_PASS} || ${TEST_FAIL}
	@${CMP} ${TMP_DIR}/$@.compat ${TMP_DIR}/$@.expected && ${TEST_PASS} || ${TEST_FAIL}

# --parser fast stores quoted cells raw (quotes kept). Commands that print cell values give
# compat's output byte for byte (they parse with compat), standalone and through the cli; so do
# select and echo with an option that reads values or a delimiter other than a comma, and 2tsv,
# which unquotes raw cells itself. select and echo otherwise keep the raw cells, and they, count,
# check and 2tsv print no fallback note
PARSER_FAST_ARGS=2json 2tsv pretty desc serialize "stack X X" "flatten X --row-id id --col-name v -V 'col a'" \
  "select X -e '|'" "select X -w" "select X --unescape" "select X --merge" "select X -s x" \
  "select X --regex-search '^x'" "echo X --trim" "echo X --trim-columns" "echo X --skip-until 3" \
  "2tsv X --convert-to-space" "2tsv X -0 h1,h2,h3,h4" "cli 2toon X" "cli 2tsv X"
test-parser-fast: ${BUILD_DIR}/bin/zsv_select${EXE} ${BUILD_DIR}/bin/zsv_echo${EXE} ${BUILD_DIR}/bin/zsv_2json${EXE} \
  ${BUILD_DIR}/bin/zsv_count${EXE} ${BUILD_DIR}/bin/zsv_check${EXE} \
  ${BUILD_DIR}/bin/zsv_2tsv${EXE} ${BUILD_DIR}/bin/zsv_pretty${EXE} ${BUILD_DIR}/bin/zsv_desc${EXE} \
  ${BUILD_DIR}/bin/zsv_serialize${EXE} ${BUILD_DIR}/bin/zsv_stack${EXE} ${BUILD_DIR}/bin/zsv_flatten${EXE} \
  ${BUILD_DIR}/bin/cli${EXE}
	@${TEST_INIT}
	@rm -f ${TMP_DIR}/$@.fast ${TMP_DIR}/$@.compat ${TMP_DIR}/$@.err ${TMP_DIR}/$@.raw
	@(f=${TEST_DATA_DIR}/test/quoted_cells.csv; for a in ${PARSER_FAST_ARGS}; do \
	  set -- $$a; c=$$1; shift; case $$c in cli) bin=${BUILD_DIR}/bin/cli${EXE};; *) bin=${BUILD_DIR}/bin/zsv_$$c${EXE};; esac; \
	  [ $$# -gt 0 ] || set -- X; args=`echo "$$*" | sed "s|X|$$f|g"`; \
	  for p in fast compat; do echo "== $$a" >> ${TMP_DIR}/$@.$$p; \
	    eval "${PREFIX} $$bin $$args --parser $$p" >> ${TMP_DIR}/$@.$$p 2>&1 || exit 1; done; \
	done)
	@(printf 'h1\th2\n'; i=0; while [ $$i -lt 12 ]; do printf 'a,b\tc\n'; i=$$((i+1)); done) > ${TMP_DIR}/$@.tsv
	@(for c in select echo 2tsv; do for p in fast compat; do \
	  ${PREFIX} ${BUILD_DIR}/bin/zsv_$$c${EXE} -t ${TMP_DIR}/$@.tsv --parser $$p >> ${TMP_DIR}/$@.$$p 2>&1 || exit 1; \
	done; done)
	@(printf '"h,1",h2\n'; i=0; while [ $$i -lt 12 ]; do printf '"a ""b"" %d",c\n' $$i; printf '"a\tb ""q""",x"y"z\n'; i=$$((i+1)); done) > ${TMP_DIR}/$@.q1.csv
	@(for p in fast compat; do \
	  ${PREFIX} ${BUILD_DIR}/bin/zsv_2tsv${EXE} ${TMP_DIR}/$@.q1.csv --parser $$p >> ${TMP_DIR}/$@.$$p 2>&1 || exit 1; \
	  ${PREFIX} ${BUILD_DIR}/bin/zsv_2tsv${EXE} -u '"' ${TEST_DATA_DIR}/test/latin1.csv --parser $$p >> ${TMP_DIR}/$@.$$p 2>&1 || exit 1; \
	done)
	@# -u '"' with a malformed byte inside a quoted cell
	@(printf 'h,g\n'; i=0; while [ $$i -lt 8 ]; do printf '"a\377b %d",x\n' $$i; i=$$((i+1)); done) > ${TMP_DIR}/$@.u.csv
	@(for p in fast compat; do for c in select echo; do \
	  ${PREFIX} ${BUILD_DIR}/bin/zsv_$$c${EXE} -u '"' ${TMP_DIR}/$@.u.csv --parser $$p >> ${TMP_DIR}/$@.$$p 2>&1 || exit 1; \
	done; done)
	@# an unterminated quoted last cell holding "" (end of input)
	@(for s in 'h\n"a""b' 'x,y\n1,"a""b""' 'h\n"a""b\n'; do printf "$$s" > ${TMP_DIR}/$@.eof.csv; \
	  for p in fast compat; do for c in 2tsv echo; do \
	    ${PREFIX} ${BUILD_DIR}/bin/zsv_$$c${EXE} ${TMP_DIR}/$@.eof.csv --parser $$p >> ${TMP_DIR}/$@.$$p 2>&1 || exit 1; \
	done; done; done)
	@${CMP} ${TMP_DIR}/$@.fast ${TMP_DIR}/$@.compat && ${TEST_PASS} || ${TEST_FAIL}
	@(for c in "select -W" echo; do set -- $$c; \
	  ${PREFIX} ${BUILD_DIR}/bin/zsv_$$1${EXE} $$2 ${TEST_DATA_DIR}/test/quoted_cells.csv --parser fast -v 2>>${TMP_DIR}/$@.err | \
	    sed -n 2p >> ${TMP_DIR}/$@.raw || exit 1; \
	done; for c in count check 2tsv; do \
	  ${PREFIX} ${BUILD_DIR}/bin/zsv_$$c${EXE} ${TEST_DATA_DIR}/test/quoted_cells.csv --parser fast -v >/dev/null 2>>${TMP_DIR}/$@.err || exit 1; \
	done; printf 'a,b\n"x ""y"" 0123456789012345678901234567890123456789012345678901234567890",2,3\n' > ${TMP_DIR}/$@.check.csv; \
	${PREFIX} ${BUILD_DIR}/bin/zsv_check${EXE} --display-row --parser fast ${TMP_DIR}/$@.check.csv >> ${TMP_DIR}/$@.raw; \
	${PREFIX} ${BUILD_DIR}/bin/zsv_2json${EXE} ${TEST_DATA_DIR}/test/quoted_cells.csv --parser fast -v 2>&1 >/dev/null | \
	  grep Note >> ${TMP_DIR}/$@.raw; true)
	@! grep -q Note ${TMP_DIR}/$@.err && ${TEST_PASS} || ${TEST_FAIL}
	@${CMP} ${TMP_DIR}/$@.raw expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}

# Rows 3, 6 and 9 are cut at the buffer size: each warning names its own row
test-cut-row-numbers: ${BUILD_DIR}/bin/zsv_select${EXE}
	@${TEST_INIT}
	@(for p in fast compat; do \
	  ${PREFIX} $< ${TEST_DATA_DIR}/test/cut_rows.csv --parser $$p -r 1024 -B 4096 2>${TMP_DIR}/$@.$$p >/dev/null && \
	  ${CMP} ${TMP_DIR}/$@.$$p expected/$@.out || exit 1; \
	done) && ${TEST_PASS} || ${TEST_FAIL}

# --header-row-span counts a header row cut at the buffer size (its head joins the header, its rest is dropped)
# and keeps the cells of a header row longer than the first; select and select-pull, both parsers
test-header-span-cut: ${BUILD_DIR}/bin/zsv_select${EXE} ${BUILD_DIR}/bin/zsv_select-pull${EXE}
	@${TEST_INIT}
	@(printf 'a,b\n'; awk 'BEGIN { while (n++ < 5000) printf "x"; print ",y" }'; printf 'e,f\n1,2\n3,4\n') > ${TMP_DIR}/$@.csv
	@printf 'a\nc,d\ne,f\n1,2\n' > ${TMP_DIR}/$@.grow.csv
	@(printf 'a '; awk 'BEGIN { while (n++ < 4096) printf "x"; print " e,b f" }'; printf '1,2\n3,4\na c e,d f\n1,2\n') \
	  > ${TMP_DIR}/$@.expected
	@(for c in select select-pull; do for p in fast compat; do \
	  ${PREFIX} ${BUILD_DIR}/bin/zsv_$$c${EXE} --parser $$p -d 3 -r 1024 -B 4096 ${TMP_DIR}/$@.csv 2>/dev/null \
	    > ${TMP_DIR}/$@.out && \
	  ${PREFIX} ${BUILD_DIR}/bin/zsv_$$c${EXE} --parser $$p -d 3 ${TMP_DIR}/$@.grow.csv >> ${TMP_DIR}/$@.out && \
	  ${CMP} ${TMP_DIR}/$@.out ${TMP_DIR}/$@.expected || exit 1; \
	done; done) && ${TEST_PASS} || ${TEST_FAIL}

# The standalone select help lists only options select accepts (-C and -L,--max-row-size are not)
test-select-help-options: ${BUILD_DIR}/bin/zsv_select${EXE} ${BUILD_DIR}/bin/zsv_select-pull${EXE}
	@${TEST_INIT}
	@(for c in select select-pull; do \
	  ${PREFIX} ${BUILD_DIR}/bin/zsv_$$c${EXE} --help > ${TMP_DIR}/$@.out 2>&1 && \
	  ! grep -q -e '-L,--max-row-size' -e '-C <' ${TMP_DIR}/$@.out || exit 1; \
	done) && ${TEST_PASS} || ${TEST_FAIL}

test-select test-select-pull: test-% : test-onlycrlf-% test-trim-% test-n-% test-6-% test-7-% test-8-% test-9-% test-10-% test-11-% test-12-% test-13-% test-search-% test-regex-% test-quotebuff-% test-fixed-1-% test-fixed-2-% test-fixed-3-% test-fixed-4-% test-fixed-5-% test-longcell-fixed-% test-merge-% test-lineend-% test-distinct-names-% test-scaling-% ${STDIN_FILENAME_SELECT_TESTS} test-corrupt-props-%

# --stdin-filename: apply file properties saved under the given path to stdin input;
# the path need not exist (only its .zsv/data cache does), an explicit
# command-line option still overrides the saved property, and an input read
# from an actual file keeps its own property lookup
test-stdin-filename-select test-stdin-filename-select-pull: test-stdin-filename-% : ${BUILD_DIR}/bin/zsv_%${EXE} ${BUILD_DIR}/bin/zsv_prop${EXE}
	@${TEST_INIT}
	@mkdir -p ${TMP_DIR}/$@
	@printf 'Col,Type\nA,B\n1,x\n2,y\n' > ${TMP_DIR}/$@/data.csv
	@${PREFIX} ${BUILD_DIR}/bin/zsv_prop${EXE} ${TMP_DIR}/$@/file.csv -d 2 >/dev/null
	@h=`${PREFIX} $< --stdin-filename ${TMP_DIR}/$@/file.csv < ${TMP_DIR}/$@/data.csv | head -1 | ${STRIP_CR}`; [ "$$h" = "Col A,Type B" ] && ${TEST_PASS} || ${TEST_FAIL}
	@h=`${PREFIX} $< --stdin-filename ${TMP_DIR}/$@/file.csv - < ${TMP_DIR}/$@/data.csv | head -1 | ${STRIP_CR}`; [ "$$h" = "Col A,Type B" ] && ${TEST_PASS} || ${TEST_FAIL}
	@h=`${PREFIX} $< --stdin-filename ${TMP_DIR}/$@/file.csv -d 1 < ${TMP_DIR}/$@/data.csv 2>/dev/null | head -1 | ${STRIP_CR}`; [ "$$h" = "Col,Type" ] && ${TEST_PASS} || ${TEST_FAIL}
	@h=`${PREFIX} $< --stdin-filename ${TMP_DIR}/$@/file.csv ${TMP_DIR}/$@/data.csv | head -1 | ${STRIP_CR}`; [ "$$h" = "Col,Type" ] && ${TEST_PASS} || ${TEST_FAIL}
	@${RC_PREFIX} $< --stdin-filename >/dev/null 2>&1; rc=$$?; [ "$$rc" -ne 0 ] && [ "$$rc" -lt 128 ] && ${TEST_PASS} || ${TEST_FAIL}
	@${RC_PREFIX} $< --stdin-filename - >/dev/null 2>&1; rc=$$?; [ "$$rc" -ne 0 ] && [ "$$rc" -lt 128 ] && ${TEST_PASS} || ${TEST_FAIL}

# a corrupt .zsv/data property cache must fail loudly (nonzero exit + message
# naming the props file), not silently exit 0 with no output
test-corrupt-props-select test-corrupt-props-select-pull: test-corrupt-props-% : ${BUILD_DIR}/bin/zsv_%${EXE} ${BUILD_DIR}/bin/zsv_prop${EXE}
	@${TEST_INIT}
	@rm -rf ${TMP_DIR}/$@ && mkdir -p ${TMP_DIR}/$@
	@printf 'Col,Type\nA,B\n1,x\n' > ${TMP_DIR}/$@/file.csv
	@${PREFIX} ${BUILD_DIR}/bin/zsv_prop${EXE} ${TMP_DIR}/$@/file.csv -d 2 >/dev/null
	@echo 'not json' > ${TMP_DIR}/$@/.zsv/data/file.csv/props.json
	@${RC_PREFIX} $< ${TMP_DIR}/$@/file.csv > ${TMP_DIR}/$@/out.txt 2> ${TMP_DIR}/$@/err.txt; rc=$$?; \
	  grep -q 'unable to parse properties file' ${TMP_DIR}/$@/err.txt \
	    && [ "$$rc" -ne 0 ] && [ "$$rc" -lt 128 ] && ! [ -s ${TMP_DIR}/$@/out.txt ] && ${TEST_PASS} || ${TEST_FAIL}
# under LEAKS=1 the line above runs unwrapped, so leak-gate the error path here
	@(${PREFIX} $< ${TMP_DIR}/$@/file.csv 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@/leakchk.out) || true

# sql buffers stdin to a temp file; --stdin-filename must still apply saved props
test-stdin-filename-sql: ${BUILD_DIR}/bin/zsv_sql${EXE} ${BUILD_DIR}/bin/zsv_prop${EXE}
	@${TEST_INIT}
	@mkdir -p ${TMP_DIR}/$@
	@printf 'Col,Type\nA,B\n1,x\n2,y\n' > ${TMP_DIR}/$@/data.csv
	@${PREFIX} ${BUILD_DIR}/bin/zsv_prop${EXE} ${TMP_DIR}/$@/file.csv -d 2 >/dev/null
	@h=`${PREFIX} $< --stdin-filename ${TMP_DIR}/$@/file.csv - 'select * from data' < ${TMP_DIR}/$@/data.csv | head -1 | ${STRIP_CR}`; [ "$$h" = "Col A,Type B" ] && ${TEST_PASS} || ${TEST_FAIL}

# the saved props of --stdin-filename apply to stdin and not to another input
test-stdin-filename-sql-second-input: ${BUILD_DIR}/bin/zsv_sql${EXE} ${BUILD_DIR}/bin/zsv_prop${EXE}
	@${TEST_INIT}
	@mkdir -p ${TMP_DIR}/$@
	@printf 'Col,Type\nA,B\n1,x\n2,y\n' > ${TMP_DIR}/$@/data.csv
	@printf 'id,b\n1,p\n2,q\n' > ${TMP_DIR}/$@/second.csv
	@printf 'Col A,Type B,id,b\n1,x,1,p\n2,y,2,q\n' > ${TMP_DIR}/$@/expected
	@${PREFIX} ${BUILD_DIR}/bin/zsv_prop${EXE} ${TMP_DIR}/$@/file.csv -d 2 >/dev/null
	@${RC_PREFIX} $< --stdin-filename ${TMP_DIR}/$@/file.csv - ${TMP_DIR}/$@/second.csv \
	  'select * from data join data2 on data2.id = data."Col A"' < ${TMP_DIR}/$@/data.csv > ${TMP_DIR}/$@/out && \
	  ${PLAIN_CMP} ${TMP_DIR}/$@/out ${TMP_DIR}/$@/expected && ${TEST_PASS} || ${TEST_FAIL}

# default trim strips every Unicode White_Space char at cell edges (incl. TAB..CR and NEL);
# -w then has nothing left to turn into a leading space; -W keeps edges; -e re-trims only when trimming
test-trim-select test-trim-select-pull: test-trim-% : ${BUILD_DIR}/bin/zsv_%${EXE}
	@${TEST_INIT}
	@printf '\ta\t,\tb\t, c \n\tax\t,"\v\fbx\f\v",\302\205cx\302\205\n' > ${TMP_DIR}/$@.csv
	@printf 'a,"x\n"\n' > ${TMP_DIR}/$@-nl.csv
	@(for opt in '' -w -W; do ${PREFIX} $< $$opt ${TMP_DIR}/$@.csv; done; \
	  ${PREFIX} $< -e ' ' ${TMP_DIR}/$@-nl.csv; ${PREFIX} $< -W -e ' ' ${TMP_DIR}/$@-nl.csv) ${REDIRECT} ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/test-trim-select.out && ${TEST_PASS} || ${TEST_FAIL}
test-merge-select test-merge-select-pull: test-merge-% : ${BUILD_DIR}/bin/zsv_%${EXE}
	@${TEST_INIT}
	@${PREFIX} $< --merge ${TEST_DATA_DIR}/test/select-merge.csv ${REDIRECT} ${TMP_DIR}/test-merge-%.out
	@${CMP} ${TMP_DIR}/test-merge-%.out expected/test-merge-select.out && ${TEST_PASS} || ${TEST_FAIL}

# -e: CRLF, a lone CR and a lone LF each become one replacement byte, also at either end of a cell (-W keeps those)
# and when the replacement is itself a line end. The watchdog stops a replacement that finds the byte it has just written
test-lineend-select test-lineend-select-pull: test-lineend-% : ${BUILD_DIR}/bin/zsv_%${EXE}
	@${TEST_INIT}
	@printf 'h\n"a\rb\nc\r\nd\r\r\ne\n\rf"\n"\r\nx\r"\n"\n"\n' > ${TMP_DIR}/$@.csv
	@printf 'h\naXbXcXdXXeXXf\nXxX\nX\n' > ${TMP_DIR}/$@-X.exp
	@$(call run_watched,$< -W -e X ${TMP_DIR}/$@.csv,${TMP_DIR}/$@-X.out)
	@${CMP} ${TMP_DIR}/$@-X.out ${TMP_DIR}/$@-X.exp && ${TEST_PASS} || ${TEST_FAIL}
	@printf 'h\n"a\nb\nc\nd\n\ne\n\nf"\nx\n\n' > ${TMP_DIR}/$@-lf.exp
	@lf=`printf '\n.'`; $(call run_watched,$< -e "$${lf%.}" ${TMP_DIR}/$@.csv,${TMP_DIR}/$@-lf.out)
	@${CMP} ${TMP_DIR}/$@-lf.out ${TMP_DIR}/$@-lf.exp && ${TEST_PASS} || ${TEST_FAIL}
	@printf 'h\n"a\rb\rc\rd\r\re\r\rf"\nx\n\n' > ${TMP_DIR}/$@-cr.exp
	@cr=`printf '\r'`; $(call run_watched,$< -e "$$cr" ${TMP_DIR}/$@.csv,${TMP_DIR}/$@-cr.out)
	@${CMP} ${TMP_DIR}/$@-cr.out ${TMP_DIR}/$@-cr.exp && ${TEST_PASS} || ${TEST_FAIL}

# --distinct and --merge: names that differ only in case, ASCII or not, are the same; the first one is kept.
# Columns given by name: the first match is used, and a blank name matches only a blank name
test-distinct-names-select test-distinct-names-select-pull: test-distinct-names-% : ${BUILD_DIR}/bin/zsv_%${EXE}
	@${TEST_INIT}
	@printf 'id,\303\211t\303\251,ID,b,,\303\251T\303\211,B\n,1,2,3,4,5,6\n' > ${TMP_DIR}/$@.csv
	@printf 'id,\303\211t\303\251,b,\n,1,3,4\n' > ${TMP_DIR}/$@.exp
	@${PREFIX} $< --distinct ${TMP_DIR}/$@.csv ${REDIRECT} ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out ${TMP_DIR}/$@.exp && ${TEST_PASS} || ${TEST_FAIL}
	@printf 'id,\303\211t\303\251,b,\n2,1,3,4\n' > ${TMP_DIR}/$@-merge.exp
	@${PREFIX} $< --merge ${TMP_DIR}/$@.csv ${REDIRECT} ${TMP_DIR}/$@-merge.out
	@${CMP} ${TMP_DIR}/$@-merge.out ${TMP_DIR}/$@-merge.exp && ${TEST_PASS} || ${TEST_FAIL}
	@printf 'b,,id,b\n3,4,,3\n' > ${TMP_DIR}/$@-args.exp
	@${PREFIX} $< ${TMP_DIR}/$@.csv -- B '' ID b ${REDIRECT} ${TMP_DIR}/$@-args.out
	@${CMP} ${TMP_DIR}/$@-args.out ${TMP_DIR}/$@-args.exp && ${TEST_PASS} || ${TEST_FAIL}

# Commands on input with many line ends in a cell, or many columns. Each run takes well under a second if its cost is
# linear, and longer than LONGCELL_TIMEOUT if it is quadratic (cubic for the duplicate names of sql and 2db)
LINEENDS=400000
WIDE_COLS=20000
NAMED_COLS=4000
DUP_COLS=1950
WIDE_CSV=${TMP_DIR}/wide-${WIDE_COLS}.csv
${WIDE_CSV}:
	@mkdir -p ${TMP_DIR}
	@awk 'BEGIN { for (i = 1; i <= ${WIDE_COLS}; i++) printf "%sc%d", (i > 1 ? "," : ""), i; print "" }' > $@.tmp && mv $@.tmp $@

test-scaling-select test-scaling-select-pull: test-scaling-% : ${BUILD_DIR}/bin/zsv_%${EXE} ${WIDE_CSV}
	@${TEST_INIT}
	@awk 'BEGIN { printf "h\n\""; for (i = 0; i < ${LINEENDS}; i++) printf "a\r\n"; print "\"" }' > ${TMP_DIR}/$@.csv
	@$(call run_watched,$< -r 2000000 -B 4000000 -e X ${TMP_DIR}/$@.csv,${TMP_DIR}/$@.out)
	@[ `wc -c < ${TMP_DIR}/$@.out` -gt $$((2 * ${LINEENDS} - 1)) ] && ${TEST_PASS} || ${TEST_FAIL}
	@$(call run_watched,$< -r 200000 -B 400000 -c ${WIDE_COLS} ${WIDE_CSV},${TMP_DIR}/$@-wide.out)
	@${CMP} ${TMP_DIR}/$@-wide.out ${WIDE_CSV} && ${TEST_PASS} || ${TEST_FAIL}
	@$(call run_watched,$< --distinct -r 200000 -B 400000 -c ${WIDE_COLS} ${WIDE_CSV},${TMP_DIR}/$@-distinct.out)
	@${CMP} ${TMP_DIR}/$@-distinct.out ${WIDE_CSV} && ${TEST_PASS} || ${TEST_FAIL}
	@args=`awk 'BEGIN { for (i = 0; i < ${NAMED_COLS}; i++) printf "c${WIDE_COLS} " }'`; \
	  $(call run_watched,$< -r 200000 -B 400000 -c ${WIDE_COLS} ${WIDE_CSV} -- $$args,${TMP_DIR}/$@-args.out)
	@[ `tr , '\n' < ${TMP_DIR}/$@-args.out | grep -c c${WIDE_COLS}` -eq ${NAMED_COLS} ] && ${TEST_PASS} || ${TEST_FAIL}

# all names equal, and long, so that each comparison reads the whole name
DUP_CSV=${TMP_DIR}/dup-${DUP_COLS}.csv
${DUP_CSV}:
	@mkdir -p ${TMP_DIR}
	@awk 'BEGIN { name = sprintf("%500s", ""); gsub(/ /, "x", name); for (i = 1; i <= ${DUP_COLS}; i++) printf "%s%s", (i > 1 ? "," : ""), name; print "" }' > $@.tmp && \
	  mv $@.tmp $@

test-scaling-sql: ${BUILD_DIR}/bin/zsv_sql${EXE} ${DUP_CSV}
	@${TEST_INIT}
	@$(call run_watched,$< -r 2000000 -B 4000000 -c ${DUP_COLS} ${DUP_CSV} 'select 1' 2>${TMP_DIR}/$@.err,${TMP_DIR}/$@.out)
	@grep -q "auto-renamed $$((${DUP_COLS} - 1)) " ${TMP_DIR}/$@.err && ${TEST_PASS} || ${TEST_FAIL}

test-scaling-2db: ${BUILD_DIR}/bin/zsv_2db${EXE} ${DUP_CSV}
	@${TEST_INIT}
	@$(call run_watched,$< -r 2000000 -B 4000000 -c ${DUP_COLS} --overwrite -o ${TMP_DIR}/$@.db ${DUP_CSV} 2>/dev/null,${TMP_DIR}/$@.out)
	@[ "`sqlite3 ${TMP_DIR}/$@.db "select max(cid) + 1 from pragma_table_info('mytable')"`" = ${DUP_COLS} ] && ${TEST_PASS} || ${TEST_FAIL}

# a name that is the same as the row id up to a NUL
test-flatten-dupcol-nul: ${BUILD_DIR}/bin/zsv_flatten${EXE}
	@${TEST_INIT}
	@printf 'a,n,v\n1,a\0b,1\n' > ${TMP_DIR}/$@.csv
	@printf 'a,a_2\0b\n1,1\n' > ${TMP_DIR}/$@.exp
	@$(call run_watched,$< --row-id a --col-name n -V v ${TMP_DIR}/$@.csv,${TMP_DIR}/$@.out)
	@${CMP} ${TMP_DIR}/$@.out ${TMP_DIR}/$@.exp && ${TEST_PASS} || ${TEST_FAIL}

FLATTEN_COLS=150000
test-scaling-flatten: ${BUILD_DIR}/bin/zsv_flatten${EXE}
	@${TEST_INIT}
	@awk 'BEGIN { print "id,name,v"; for (i = 1; i <= ${FLATTEN_COLS}; i++) print "1,n" i ",x" }' > ${TMP_DIR}/$@.csv
	@$(call run_watched,$< -C ${FLATTEN_COLS} -m ${FLATTEN_COLS} --row-id id --col-name name -V v ${TMP_DIR}/$@.csv,${TMP_DIR}/$@.out)
	@[ `head -1 ${TMP_DIR}/$@.out | tr , '\n' | grep -c n` -eq ${FLATTEN_COLS} ] && ${TEST_PASS} || ${TEST_FAIL}

# --rename: targeted column rename by name (renames every match) or #N (1-based input index; the only
# way to target a blank-named or one of several duplicate-named columns). Header-only and streaming:
# data rows are byte-identical, and a selector matching no column / an out-of-range index is a hard
# error with non-zero exit. See SPEC-zsv-select-rename.md and the f1-rename-tests.make AC harness.
test-rename-select: ${BUILD_DIR}/bin/zsv_select${EXE}
	@${TEST_INIT}
	@printf 'id,name,amount\n1,a,10\n2,b,20\n' > ${TMP_DIR}/$@-r.csv
	@printf 'id,,amount\n1,x,10\n2,y,20\n' > ${TMP_DIR}/$@-blank.csv
	@printf 'id,name,name,amount\n1,a,b,10\n2,c,d,20\n' > ${TMP_DIR}/$@-dup.csv
	@h=`${PREFIX} $< --rename 'name=full_name' ${TMP_DIR}/$@-r.csv | head -1 | ${STRIP_CR}`; [ "$$h" = "id,full_name,amount" ] && ${TEST_PASS} || ${TEST_FAIL}
	@h=`${PREFIX} $< --rename '#3=amt' ${TMP_DIR}/$@-r.csv | head -1 | ${STRIP_CR}`; [ "$$h" = "id,name,amt" ] && ${TEST_PASS} || ${TEST_FAIL}
	@h=`${PREFIX} $< --rename '#2=subtype' ${TMP_DIR}/$@-blank.csv | head -1 | ${STRIP_CR}`; [ "$$h" = "id,subtype,amount" ] && ${TEST_PASS} || ${TEST_FAIL}
	@h=`${PREFIX} $< --rename 'name=n' ${TMP_DIR}/$@-dup.csv | head -1 | ${STRIP_CR}`; [ "$$h" = "id,n,n,amount" ] && ${TEST_PASS} || ${TEST_FAIL}
	@h=`${PREFIX} $< --rename '#2=first_name' ${TMP_DIR}/$@-dup.csv | head -1 | ${STRIP_CR}`; [ "$$h" = "id,first_name,name,amount" ] && ${TEST_PASS} || ${TEST_FAIL}
	@h=`${PREFIX} $< -n --rename '#2=subtype' ${TMP_DIR}/$@-blank.csv -- 1 2 | head -1 | ${STRIP_CR}`; [ "$$h" = "id,subtype" ] && ${TEST_PASS} || ${TEST_FAIL}
	@${PREFIX} $< --rename 'name=full_name' ${TMP_DIR}/$@-r.csv | tail -n +2 > ${TMP_DIR}/$@-data.out; tail -n +2 ${TMP_DIR}/$@-r.csv > ${TMP_DIR}/$@-data.exp; ${CMP} ${TMP_DIR}/$@-data.out ${TMP_DIR}/$@-data.exp && ${TEST_PASS} || ${TEST_FAIL}
	@${RC_PREFIX} $< --rename 'nope=x' ${TMP_DIR}/$@-r.csv >/dev/null 2>${TMP_DIR}/$@-err.txt; rc=$$?; grep -q nope ${TMP_DIR}/$@-err.txt && [ "$$rc" -ne 0 ] && [ "$$rc" -lt 128 ] && ${TEST_PASS} || ${TEST_FAIL}
	@${RC_PREFIX} $< --rename '#9=x' ${TMP_DIR}/$@-r.csv >/dev/null 2>&1; rc=$$?; [ "$$rc" -ne 0 ] && [ "$$rc" -lt 128 ] && ${TEST_PASS} || ${TEST_FAIL}
# hash-escape addendum (AC14-AC18): address columns whose name begins with '#'
	@printf 'id,#foo,amt\n1,a,10\n' > ${TMP_DIR}/$@-hf.csv
	@printf 'id,#5,amt\n1,a,10\n' > ${TMP_DIR}/$@-h5.csv
	@h=`${PREFIX} $< --rename '\#foo=x' ${TMP_DIR}/$@-hf.csv | head -1 | ${STRIP_CR}`; [ "$$h" = "id,x,amt" ] && ${TEST_PASS} || ${TEST_FAIL}
	@h=`${PREFIX} $< --rename '#foo=x' ${TMP_DIR}/$@-hf.csv | head -1 | ${STRIP_CR}`; [ "$$h" = "id,x,amt" ] && ${TEST_PASS} || ${TEST_FAIL}
	@h=`${PREFIX} $< --rename '\#5=NEW' ${TMP_DIR}/$@-h5.csv | head -1 | ${STRIP_CR}`; [ "$$h" = "id,NEW,amt" ] && ${TEST_PASS} || ${TEST_FAIL}
	@h=`${PREFIX} $< --rename '#2=b' ${TMP_DIR}/$@-r.csv | head -1 | ${STRIP_CR}`; [ "$$h" = "id,b,amount" ] && ${TEST_PASS} || ${TEST_FAIL}
	@${RC_PREFIX} $< --rename '#5=oops' ${TMP_DIR}/$@-h5.csv >/dev/null 2>&1; rc=$$?; [ "$$rc" -ne 0 ] && [ "$$rc" -lt 128 ] && ${TEST_PASS} || ${TEST_FAIL}
# unmatched escaped selector reports the RESOLVED literal name (#9), not the raw arg (\#9)
	@${RC_PREFIX} $< --rename '\#9=x' ${TMP_DIR}/$@-hf.csv >/dev/null 2>${TMP_DIR}/$@-err2.txt; rc=$$?; grep -q '"#9"' ${TMP_DIR}/$@-err2.txt && [ "$$rc" -ne 0 ] && [ "$$rc" -lt 128 ] && ${TEST_PASS} || ${TEST_FAIL}
# F1b: a header-phase --rename error must NOT leave a 0-byte -o output file behind
	@rm -f ${TMP_DIR}/$@-oerr.csv; ${RC_PREFIX} $< --rename '#9=x' ${TMP_DIR}/$@-r.csv -o ${TMP_DIR}/$@-oerr.csv >/dev/null 2>&1; rc=$$?; [ "$$rc" -ne 0 ] && [ "$$rc" -lt 128 ] && [ ! -f ${TMP_DIR}/$@-oerr.csv ] && ${TEST_PASS} || ${TEST_FAIL}
# F1b: same for a bad column selector (the deferred-open fix covers all header-phase errors)
	@rm -f ${TMP_DIR}/$@-oselerr.csv; ${RC_PREFIX} $< ${TMP_DIR}/$@-r.csv -o ${TMP_DIR}/$@-oselerr.csv -- nope >/dev/null 2>&1; rc=$$?; [ "$$rc" -ne 0 ] && [ "$$rc" -lt 128 ] && [ ! -f ${TMP_DIR}/$@-oselerr.csv ] && ${TEST_PASS} || ${TEST_FAIL}
# F1b: a pre-existing -o target is preserved (not truncated) on a header-phase error
	@printf 'KEEP\n' > ${TMP_DIR}/$@-okeep.csv; ${PREFIX} $< --rename '#9=x' ${TMP_DIR}/$@-r.csv -o ${TMP_DIR}/$@-okeep.csv >/dev/null 2>&1; g=`cat ${TMP_DIR}/$@-okeep.csv 2>/dev/null`; [ "$$g" = "KEEP" ] && ${TEST_PASS} || ${TEST_FAIL}
# F1b: a successful --rename with -o still writes the file with the renamed header
	@rm -f ${TMP_DIR}/$@-ook.csv; ${PREFIX} $< --rename 'name=full_name' ${TMP_DIR}/$@-r.csv -o ${TMP_DIR}/$@-ook.csv >/dev/null 2>&1; h=`head -1 ${TMP_DIR}/$@-ook.csv 2>/dev/null | ${STRIP_CR}`; [ "$$h" = "id,full_name,amount" ] && ${TEST_PASS} || ${TEST_FAIL}

# Under WSL a Windows executable receives stdin redirected from a file as a pipe, so the
# test-sample-select checks that redirect a file into stdin also accept the pipe result there;
# the comparison with the file result, which is expected to fail, is silenced
SAMPLE_OR_PIPE=$(if $(filter 1,${WIN}),>/dev/null || ${CMP} $(1) $(2),)

# --sample-size: n rows chosen uniformly at random, in input order, from the rows passing -D/-H/-s.
# A regular file (or stdin redirected from one) is counted then sampled (Algorithm S); a pipe is
# reservoir-sampled (Algorithm R), so the two yield different samples for the same --seed and have
# separate fixtures. Input rows are `id,x` with id == data row number, so order/subset checks are shell
test-sample-select: ${BUILD_DIR}/bin/zsv_select${EXE}
	@${TEST_INIT}
	@(echo id,val; seq 1 100 | sed 's/$$/,x/') > ${TMP_DIR}/$@.csv
	@${PREFIX} $< --sample-size 5 --seed 42 ${TMP_DIR}/$@.csv ${REDIRECT} ${TMP_DIR}/$@-file.out
	@${CMP} ${TMP_DIR}/$@-file.out expected/$@-file.out && ${TEST_PASS} || ${TEST_FAIL}
	@${PREFIX} $< --sample-size 5 --seed 42 < ${TMP_DIR}/$@.csv ${REDIRECT} ${TMP_DIR}/$@-redirect.out
	@${CMP} ${TMP_DIR}/$@-redirect.out expected/$@-file.out $(call SAMPLE_OR_PIPE,${TMP_DIR}/$@-redirect.out,expected/$@-pipe.out) && ${TEST_PASS} || ${TEST_FAIL}
	@cat ${TMP_DIR}/$@.csv | ${PREFIX} $< --sample-size 5 --seed 42 ${REDIRECT} ${TMP_DIR}/$@-pipe.out
	@${CMP} ${TMP_DIR}/$@-pipe.out expected/$@-pipe.out && ${TEST_PASS} || ${TEST_FAIL}
	@${PREFIX} $< -s 7 --sample-size 3 --seed 1 ${TMP_DIR}/$@.csv ${REDIRECT} ${TMP_DIR}/$@-search-file.out
	@${CMP} ${TMP_DIR}/$@-search-file.out expected/$@-search-file.out && ${TEST_PASS} || ${TEST_FAIL}
	@cat ${TMP_DIR}/$@.csv | ${PREFIX} $< -s 7 --sample-size 3 --seed 1 ${REDIRECT} ${TMP_DIR}/$@-search-pipe.out
	@${CMP} ${TMP_DIR}/$@-search-pipe.out expected/$@-search-pipe.out && ${TEST_PASS} || ${TEST_FAIL}
# -N reports the original row number on both paths: every data line is "<id>,<id>,x"
	@c=`${RC_PREFIX} $< -N --sample-size 7 ${TMP_DIR}/$@.csv | tail -n +2 | awk -F, '$$1==$$2' | wc -l`; [ "$$c" -eq 7 ] && ${TEST_PASS} || ${TEST_FAIL}
	@c=`cat ${TMP_DIR}/$@.csv | ${RC_PREFIX} $< -N --sample-size 7 | tail -n +2 | awk -F, '$$1==$$2' | wc -l`; [ "$$c" -eq 7 ] && ${TEST_PASS} || ${TEST_FAIL}
# properties (unseeded): exact count, header, strictly increasing ids, every line present in the input
	@f=0; for in in "${TMP_DIR}/$@.csv" "-"; do \
	  if [ "$$in" = "-" ]; then cat ${TMP_DIR}/$@.csv | ${RC_PREFIX} $< --sample-size 7 > ${TMP_DIR}/$@-prop.out; \
	  else ${RC_PREFIX} $< --sample-size 7 $$in > ${TMP_DIR}/$@-prop.out; fi; \
	  [ `wc -l < ${TMP_DIR}/$@-prop.out` -eq 8 ] && ${TEST_PASS} || { ${TEST_FAIL}; f=1; }; \
	  [ "`head -1 ${TMP_DIR}/$@-prop.out | ${STRIP_CR}`" = "id,val" ] && ${TEST_PASS} || { ${TEST_FAIL}; f=1; }; \
	  tail -n +2 ${TMP_DIR}/$@-prop.out | cut -d, -f1 | awk 'NR>1 && $$1<=p {exit 1} {p=$$1}' && ${TEST_PASS} || { ${TEST_FAIL}; f=1; }; \
	  ${STRIP_CR} < ${TMP_DIR}/$@-prop.out | grep -vFxf ${TMP_DIR}/$@.csv | grep -q . && { ${TEST_FAIL}; f=1; } || ${TEST_PASS}; \
	done; [ $$f -eq 0 ]
# n >= N: identical to the input, on both paths; header-only input: header only
	@${RC_PREFIX} $< --sample-size 1000 ${TMP_DIR}/$@.csv > ${TMP_DIR}/$@-all-file.out; ${CMP} ${TMP_DIR}/$@-all-file.out ${TMP_DIR}/$@.csv && ${TEST_PASS} || ${TEST_FAIL}
	@cat ${TMP_DIR}/$@.csv | ${RC_PREFIX} $< --sample-size 1000 > ${TMP_DIR}/$@-all-pipe.out; ${CMP} ${TMP_DIR}/$@-all-pipe.out ${TMP_DIR}/$@.csv && ${TEST_PASS} || ${TEST_FAIL}
	@h=`printf 'a,b\n' | ${RC_PREFIX} $< --sample-size 3 | ${STRIP_CR}`; [ "$$h" = "a,b" ] && ${TEST_PASS} || ${TEST_FAIL}
# a stream handed over already positioned past byte 0 is counted from that position, not rewound to 0
# (seeded, n < N: a count pass that rewound to byte 0 would count a different population and pick different rows)
	@tail -c +13 ${TMP_DIR}/$@.csv > ${TMP_DIR}/$@-pos.csv; ${RC_PREFIX} $< --sample-size 5 --seed 3 ${TMP_DIR}/$@-pos.csv > ${TMP_DIR}/$@-pos.exp; $(if $(filter 1,${WIN}),cat ${TMP_DIR}/$@-pos.csv | ${RC_PREFIX} $< --sample-size 5 --seed 3 > ${TMP_DIR}/$@-pos-pipe.exp;) { dd bs=1 count=12 >/dev/null 2>&1; ${RC_PREFIX} $< --sample-size 5 --seed 3; } < ${TMP_DIR}/$@.csv > ${TMP_DIR}/$@-pos.out; ${CMP} ${TMP_DIR}/$@-pos.out ${TMP_DIR}/$@-pos.exp $(call SAMPLE_OR_PIPE,${TMP_DIR}/$@-pos.out,${TMP_DIR}/$@-pos-pipe.exp) && [ `wc -l < ${TMP_DIR}/$@-pos.out` -eq 6 ] && ${TEST_PASS} || ${TEST_FAIL}
# -D and -H bound the population on both paths (-H 5 with -D 3 leaves rows 4 and 5)
	@c=`${RC_PREFIX} $< -D 90 --sample-size 20 ${TMP_DIR}/$@.csv | tail -n +2 | awk -F, '$$1>90' | wc -l`; [ "$$c" -eq 10 ] && ${TEST_PASS} || ${TEST_FAIL}
	@c=`cat ${TMP_DIR}/$@.csv | ${RC_PREFIX} $< -D 90 --sample-size 20 | tail -n +2 | awk -F, '$$1>90' | wc -l`; [ "$$c" -eq 10 ] && ${TEST_PASS} || ${TEST_FAIL}
	@c=`${RC_PREFIX} $< -H 10 --sample-size 20 ${TMP_DIR}/$@.csv | tail -n +2 | awk -F, '$$1<=10' | wc -l`; [ "$$c" -eq 10 ] && ${TEST_PASS} || ${TEST_FAIL}
	@c=`cat ${TMP_DIR}/$@.csv | ${RC_PREFIX} $< -H 10 --sample-size 20 | tail -n +2 | awk -F, '$$1<=10' | wc -l`; [ "$$c" -eq 10 ] && ${TEST_PASS} || ${TEST_FAIL}
	@r=`cat ${TMP_DIR}/$@.csv | ${RC_PREFIX} $< -D 3 -H 5 --sample-size 5 | tail -n +2 | cut -d, -f1 | tr '\n' ' '`; [ "$$r" = "4 5 " ] && ${TEST_PASS} || ${TEST_FAIL}
# -H counts rows read, so -D past the -H limit leaves nothing (applies to plain select too)
	@r=`${RC_PREFIX} $< -D 5 -H 3 ${TMP_DIR}/$@.csv | wc -l`; [ "$$r" -eq 1 ] && ${TEST_PASS} || ${TEST_FAIL}
	@r=`cat ${TMP_DIR}/$@.csv | ${RC_PREFIX} $< -D 5 -H 3 --sample-size 5 | wc -l`; [ "$$r" -eq 1 ] && ${TEST_PASS} || ${TEST_FAIL}
# parses that stop early without error (-L, --parser fast on non-standard input) must behave as plain select: same rows, exit 0
	@${RC_PREFIX} $< -L 4 ${TMP_DIR}/$@.csv > ${TMP_DIR}/$@-L.exp; ${RC_PREFIX} $< -L 4 --sample-size 100 ${TMP_DIR}/$@.csv > ${TMP_DIR}/$@-L-file.out; ${CMP} ${TMP_DIR}/$@-L-file.out ${TMP_DIR}/$@-L.exp && ${TEST_PASS} || ${TEST_FAIL}
	@cat ${TMP_DIR}/$@.csv | ${RC_PREFIX} $< -L 4 --sample-size 100 > ${TMP_DIR}/$@-L-pipe.out; ${CMP} ${TMP_DIR}/$@-L-pipe.out ${TMP_DIR}/$@-L.exp && ${TEST_PASS} || ${TEST_FAIL}
	@printf 'a,b\n1,2\n3,4\nx"y,5\n6,7\n' > ${TMP_DIR}/$@-ns.csv
	@${RC_PREFIX} $< --parser fast ${TMP_DIR}/$@-ns.csv > ${TMP_DIR}/$@-ns.exp 2>/dev/null; ${RC_PREFIX} $< --parser fast --sample-size 10 ${TMP_DIR}/$@-ns.csv > ${TMP_DIR}/$@-ns-file.out 2>/dev/null; rc=$$?; [ "$$rc" -eq 0 ] && ${CMP} ${TMP_DIR}/$@-ns-file.out ${TMP_DIR}/$@-ns.exp && ${TEST_PASS} || ${TEST_FAIL}
	@cat ${TMP_DIR}/$@-ns.csv | ${RC_PREFIX} $< --parser fast --sample-size 10 > ${TMP_DIR}/$@-ns-pipe.out 2>/dev/null; ${CMP} ${TMP_DIR}/$@-ns-pipe.out ${TMP_DIR}/$@-ns.exp && ${TEST_PASS} || ${TEST_FAIL}
# -H now bounds rows read for the other samplers too (previously -H 5 --sample-every 3 emitted row 7)
	@r=`${RC_PREFIX} $< -H 5 --sample-every 3 ${TMP_DIR}/$@.csv | tail -n +2 | cut -d, -f1 | tr '\n' ' '`; [ "$$r" = "1 4 " ] && ${TEST_PASS} || ${TEST_FAIL}
# reservoir replay is byte-identical to a plain pass for quoted, multi-line and whitespace-cleaned cells
	@printf 'a,b,c\n" x ","line1\nline2",z\n"q""uote", y \n,\n1\n' > ${TMP_DIR}/$@-q.csv
	@${RC_PREFIX} $< ${TMP_DIR}/$@-q.csv > ${TMP_DIR}/$@-q.exp; cat ${TMP_DIR}/$@-q.csv | ${RC_PREFIX} $< --sample-size 10 > ${TMP_DIR}/$@-q.out; ${CMP} ${TMP_DIR}/$@-q.out ${TMP_DIR}/$@-q.exp && ${TEST_PASS} || ${TEST_FAIL}
	@${RC_PREFIX} $< -w ${TMP_DIR}/$@-q.csv > ${TMP_DIR}/$@-qw.exp; cat ${TMP_DIR}/$@-q.csv | ${RC_PREFIX} $< -w --sample-size 10 > ${TMP_DIR}/$@-qw.out; ${CMP} ${TMP_DIR}/$@-qw.out ${TMP_DIR}/$@-qw.exp && ${TEST_PASS} || ${TEST_FAIL}
# column selection and --no-header compose with sampling
	@c=`cat ${TMP_DIR}/$@.csv | ${RC_PREFIX} $< --no-header -n --sample-size 5 -- 2 | ${STRIP_CR} | grep -cx x`; [ "$$c" -eq 5 ] && ${TEST_PASS} || ${TEST_FAIL}
# --seed is reproducible, for --sample-pct too
	@${RC_PREFIX} $< --sample-pct 30 --seed 7 ${TMP_DIR}/$@.csv > ${TMP_DIR}/$@-pct1.out; ${RC_PREFIX} $< --sample-pct 30 --seed 7 ${TMP_DIR}/$@.csv > ${TMP_DIR}/$@-pct2.out; ${CMP} ${TMP_DIR}/$@-pct1.out ${TMP_DIR}/$@-pct2.out && [ `wc -l < ${TMP_DIR}/$@-pct1.out` -gt 1 ] && ${TEST_PASS} || ${TEST_FAIL}
	@${RC_PREFIX} $< --sample-pct 30 --seed 8 ${TMP_DIR}/$@.csv > ${TMP_DIR}/$@-pct3.out; cmp -s ${TMP_DIR}/$@-pct1.out ${TMP_DIR}/$@-pct3.out && ${TEST_FAIL} || ${TEST_PASS}
	@cat ${TMP_DIR}/$@.csv | ${RC_PREFIX} $< --sample-size 5 --seed 8 > ${TMP_DIR}/$@-seed8.out; ${PLAIN_CMP} ${TMP_DIR}/$@-seed8.out expected/$@-pipe.out >/dev/null 2>&1 && ${TEST_FAIL} || ${TEST_PASS}
# a FIFO has a path but is not rewindable: must take the reservoir path rather than draining it in a count pass.
# Not on Windows, where a Linux FIFO reached through WSL's file share can block the executable
	@if [ "${WIN}" = 1 ]; then ${TEST_SKIP}; elif command -v mkfifo >/dev/null 2>&1; then rm -f ${TMP_DIR}/$@.fifo; mkfifo ${TMP_DIR}/$@.fifo; (cat ${TMP_DIR}/$@.csv > ${TMP_DIR}/$@.fifo &); c=`${RC_PREFIX} $< --sample-size 5 ${TMP_DIR}/$@.fifo | wc -l`; rm -f ${TMP_DIR}/$@.fifo; [ "$$c" -eq 6 ] && ${TEST_PASS} || ${TEST_FAIL}; fi
# a --sample-size far beyond the input must not reserve memory for it up front
	@c=`cat ${TMP_DIR}/$@.csv | ${RC_PREFIX} $< --sample-size 1000000000000 | wc -l`; [ "$$c" -eq 101 ] && ${TEST_PASS} || ${TEST_FAIL}
# leak-check the early stop, fast-parser fallback and reservoir replay paths
	@(${PREFIX} $< -L 4 --sample-size 100 ${TMP_DIR}/$@.csv 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.leakchk1.out) || true
	@(${PREFIX} $< --parser fast --sample-size 10 ${TMP_DIR}/$@-ns.csv 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.leakchk2.out) || true
	@(cat ${TMP_DIR}/$@-q.csv | ${PREFIX} $< -w --sample-size 10 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.leakchk3.out) || true
# errors: non-zero exit (< 128), nothing on stdout
	@f=0; for a in "--sample-size 0" "--sample-size x" "--sample-size 5 -j 2" "--seed 1" "--sample-size 3 --sample-every 2" "--sample-size 3 --sample-pct 5" "--seed 1x --sample-size 3"; do \
	  ${RC_PREFIX} $< $$a ${TMP_DIR}/$@.csv > ${TMP_DIR}/$@-err.out 2>/dev/null; rc=$$?; \
	  [ "$$rc" -ne 0 ] && [ "$$rc" -lt 128 ] && [ ! -s ${TMP_DIR}/$@-err.out ] && ${TEST_PASS} || { ${TEST_FAIL}; f=1; }; \
	done; [ $$f -eq 0 ]
# the raw-row fast path must not truncate rows wider than 256 columns
	@awk 'BEGIN{for(r=0;r<2;r++){for(i=1;i<=300;i++)printf "%s%d", (i>1?",":""), r*1000+i; print ""}}' > ${TMP_DIR}/$@-wide.csv
	@c=`${RC_PREFIX} $< -W ${TMP_DIR}/$@-wide.csv | tail -1 | tr ',' '\n' | wc -l`; [ "$$c" -eq 300 ] && ${TEST_PASS} || ${TEST_FAIL}

test-rng: ${TMP_DIR}/test_rng${HOST_EXE}
	@${TEST_INIT}
	@$< && ${TEST_PASS} || ${TEST_FAIL}

${TMP_DIR}/test_rng${HOST_EXE}: test_rng.c ../utils/rng.c
	@mkdir -p ${TMP_DIR}
	@${CC} ${CFLAGS} ${CFLAGS_AUTO} -I../../include test_rng.c ../utils/rng.c -o $@

test-sheet-edits: ${TMP_DIR}/test_sheet_edits${HOST_EXE}
	@${TEST_INIT}
	@$< && ${TEST_PASS} || ${TEST_FAIL}

${TMP_DIR}/test_sheet_edits${HOST_EXE}: test_sheet_edits.c ../sheet/edits.c ../sheet/edits.h
	@mkdir -p ${TMP_DIR}
	@${CC} ${CFLAGS} ${CFLAGS_AUTO} test_sheet_edits.c ../sheet/edits.c -o $@

test-sheet-lexer: ${TMP_DIR}/test_sheet_lexer${HOST_EXE}
	@${TEST_INIT}
	@$< && ${TEST_PASS} || ${TEST_FAIL}

# lexer.c has no header: the test includes it, so it is a prerequisite, not a source argument
${TMP_DIR}/test_sheet_lexer${HOST_EXE}: test_sheet_lexer.c ../sheet/lexer.c
	@mkdir -p ${TMP_DIR}
	@${CC} ${CFLAGS} ${CFLAGS_AUTO} test_sheet_lexer.c -o $@

test-sheet-hidden-columns: ${TMP_DIR}/test_sheet_hidden_columns${HOST_EXE}
	@${TEST_INIT}
	@$< && ${TEST_PASS} || ${TEST_FAIL}

${TMP_DIR}/test_sheet_hidden_columns${HOST_EXE}: test_sheet_hidden_columns.c ../sheet/hidden-columns.c ../sheet/hidden-columns.h
	@mkdir -p ${TMP_DIR}
	@${CC} ${CFLAGS} ${CFLAGS_AUTO} test_sheet_hidden_columns.c ../sheet/hidden-columns.c -o $@

test-index: ${TMP_DIR}/test_index${HOST_EXE}
	@${TEST_INIT}
	@$< && ${TEST_PASS} || ${TEST_FAIL}

TEST_INDEX_OS_SRC=../utils/os.c
ifeq ($(WIN),1)
  TEST_INDEX_OS_SRC+=../utils/win/io.c
endif
${TMP_DIR}/test_index${HOST_EXE}: test_index.c ../utils/index.c ../utils/index.h ${TEST_INDEX_OS_SRC} ../utils/writer.c ${LIBZSV_BUILD}
	@mkdir -p ${TMP_DIR}
	@${CC} ${CFLAGS} ${CFLAGS_AUTO} -D_GNU_SOURCE -I../../include test_index.c ../utils/index.c ${TEST_INDEX_OS_SRC} ../utils/writer.c ${LIBZSV_LINK} ${LIBZSV_RUNTIME_FLAGS} -o $@

test-args: ${TMP_DIR}/test_args${HOST_EXE}
	@${TEST_INIT}
	@$< 2>${TMP_DIR}/$@.err && ${TEST_PASS} || (cat ${TMP_DIR}/$@.err; ${TEST_FAIL})

# under ASan and UBSan where SAN_CC can link them, so a read past an arg is a failure
TEST_ARGS_SAN=-fsanitize=address,undefined -fno-sanitize-recover=all
SAN_CC_OK:=$(shell printf 'int main(void){return 0;}\n' | ${SAN_CC} ${TEST_ARGS_SAN} -x c - -o /dev/null 2>/dev/null && echo yes)
ifeq ($(SAN_CC_OK),yes)
TEST_ARGS_CC=${SAN_CC} ${TEST_ARGS_SAN} -g -std=gnu11 -fsigned-char
else
TEST_ARGS_CC=${CC} ${CFLAGS} ${CFLAGS_AUTO}
endif

${TMP_DIR}/test_args${HOST_EXE}: test_args.c ../utils/arg.c ../../include/zsv/utils/arg.h
	@mkdir -p ${TMP_DIR}
	@${TEST_ARGS_CC} -DZSV_EXTRAS -I../../include test_args.c ../utils/arg.c -o $@

test-mkdirs: ${TMP_DIR}/test_mkdirs${HOST_EXE}
	@${TEST_INIT}
	@rm -rf ${TMP_DIR}/$@ && mkdir -p ${TMP_DIR}/$@
	@$< ${TMP_DIR}/$@ && ${TEST_PASS} || ${TEST_FAIL}

# dirs.c is built standalone (no jq/yajl); its headers need the generated zsv.h,
# which src/Makefile produces, so delegate on a clean tree
../../include/zsv.h: ../../include/zsv.h.in
	${MAKE} -C ../../src ../include/zsv.h CONFIGFILE=${CONFIGFILEPATH}

${TMP_DIR}/test_mkdirs${HOST_EXE}: test_mkdirs.c ../utils/dirs.c ../../include/zsv/utils/dirs.h ../../include/zsv.h
	@mkdir -p ${TMP_DIR}
	@${CC} ${CFLAGS} ${CFLAGS_AUTO} -DZSV_NO_JQ -I../../include test_mkdirs.c ../utils/dirs.c -o $@

# ZSV_SYSTEM_TMPDIR is relative so each case controls it from its own working directory
test-temp-filename: ${TMP_DIR}/test_temp_filename${HOST_EXE}
	@${TEST_INIT}
	@chmod -R u+w ${TMP_DIR}/$@ 2>/dev/null; rm -rf ${TMP_DIR}/$@ && mkdir -p ${TMP_DIR}/$@
	@$< ${TMP_DIR}/$@ && ${TEST_PASS} || ${TEST_FAIL}

${TMP_DIR}/test_temp_filename${HOST_EXE}: test_temp_filename.c ../utils/file.c ../utils/file-mem.c ../utils/os.c ../utils/dirs.c ../../include/zsv/utils/file.h ../../include/zsv.h
	@mkdir -p ${TMP_DIR}
	@${CC} ${CFLAGS} ${CFLAGS_AUTO} -DZSV_NO_JQ -DZSV_SYSTEM_TMPDIR='"systmp"' -I../../include test_temp_filename.c ../utils/file.c ../utils/os.c ../utils/dirs.c -o $@

test-replace-file: ${TMP_DIR}/test_replace_file${HOST_EXE}
	@${TEST_INIT}
	@$< ${TMP_DIR} 2>${TMP_DIR}/$@.err && ${TEST_PASS} || (cat ${TMP_DIR}/$@.err; ${TEST_FAIL})

# on Windows os.c's long-path helpers call functions in win/io.c, which dirs.c #includes
# along with the other win/ helpers; os.c #includes the rest, so they are prerequisites only
TEST_REPLACE_FILE_SRC=test_replace_file.c ../utils/os.c
TEST_REPLACE_FILE_DEP=../../include/zsv/utils/os.h
ifeq ($(WIN),1)
  # dirs.c, standalone as for test-mkdirs, #includes win/io.c and the long-path helpers
  TEST_REPLACE_FILE_SRC+=../utils/dirs.c
  TEST_REPLACE_FILE_DEP+=../utils/win/io.h ../utils/win/io.c ../utils/win/fopen_longpath.c \
    ../utils/win/remove_longpath.c ../utils/win/dir_exists_longpath.c ../utils/win/mkdir_longpath.c \
    ../../include/zsv/utils/dirs.h ../../include/zsv.h
endif

${TMP_DIR}/test_replace_file${HOST_EXE}: ${TEST_REPLACE_FILE_SRC} ${TEST_REPLACE_FILE_DEP}
	@mkdir -p ${TMP_DIR}
	@${CC} ${CFLAGS} ${CFLAGS_AUTO} -DZSV_NO_JQ -I../../include ${TEST_REPLACE_FILE_SRC} -o $@

test-strcasestr: ${TMP_DIR}/test_strcasestr${HOST_EXE}
	@${TEST_INIT}
	@$< && ${TEST_PASS} || ${TEST_FAIL}

# string.c is built standalone (no libzsv) with the utf8proc the app links; the parent
# Makefile extracts it, so delegate on a clean tree as the zsv_% rule does
UTF8PROC_SRC=$(realpath ..)/external/utf8proc-2.11.3
${UTF8PROC_SRC}/utf8proc.c:
	${MAKE} -C .. $@ CONFIGFILE=${CONFIGFILEPATH} DEBUG=${DEBUG}

${TMP_DIR}/test_strcasestr${HOST_EXE}: test_strcasestr.c ../utils/string.c ${UTF8PROC_SRC}/utf8proc.c
	@mkdir -p ${TMP_DIR}
	@${CC} ${CFLAGS} ${CFLAGS_AUTO} -I../../include -I${UTF8PROC_SRC} -I../external/sglib -DUTF8PROC_STATIC \
	  -DZSV_UTILS_STRING_STANDALONE -DZSV_STRING_LIB_ONLY \
	  test_strcasestr.c ../utils/string.c ${UTF8PROC_SRC}/utf8proc.c -o $@

test-sheet-cell-overlay: ${TMP_DIR}/test_sheet_cell_overlay${HOST_EXE}
	@${TEST_INIT}
	@$< && ${TEST_PASS} || ${TEST_FAIL}

# cell-overlay.c is plain C plus the utf8proc the app links, but it reaches curses through
# sheet/terminal.h, so the curses flags and library build and link it
CELL_OVERLAY_SRC=test_sheet_cell_overlay.c ../sheet/cell-overlay.c ${UTF8PROC_SRC}/utf8proc.c
CELL_OVERLAY_CFLAGS=${CFLAGS} ${CFLAGS_AUTO} ${CFLAGS_NCURSES} -I${UTF8PROC_SRC} -DUTF8PROC_STATIC
ifeq ($(SAN_CC_OK),yes)
CELL_OVERLAY_CC=${SAN_CC} ${TEST_ARGS_SAN} -g -std=gnu11 -fsigned-char
else
CELL_OVERLAY_CC=${CC}
endif

${TMP_DIR}/test_sheet_cell_overlay${HOST_EXE}: ${CELL_OVERLAY_SRC} ../sheet/cell-overlay.h \
		../sheet/sheet_internal.h ../sheet/terminal.h ../sheet/curses.h
	@mkdir -p ${TMP_DIR}
	@${CELL_OVERLAY_CC} ${CELL_OVERLAY_CFLAGS} ${CELL_OVERLAY_SRC} -o $@ ${LDFLAGS_NCURSES}

test-sheet-status-message: ${TMP_DIR}/test_sheet_status_message${HOST_EXE}
	@${TEST_INIT}
	@env -u ZSVSHEET_STATUS_TIMEOUT_MS $< 4000 && \
	env ZSVSHEET_STATUS_TIMEOUT_MS=1234 $< 1234 && \
	env ZSVSHEET_STATUS_TIMEOUT_MS=abc $< 4000 && \
	env ZSVSHEET_STATUS_TIMEOUT_MS=4294967297 $< 4294967295 && ${TEST_PASS} || ${TEST_FAIL}

# status-message.c is plain C (no curses, no other sheet source), so it links on its own
STATUS_MESSAGE_SRC=test_sheet_status_message.c ../sheet/status-message.c
ifeq ($(SAN_CC_OK),yes)
STATUS_MESSAGE_CC=${SAN_CC} ${TEST_ARGS_SAN} -g -std=gnu11 -fsigned-char
else
STATUS_MESSAGE_CC=${CC}
endif

${TMP_DIR}/test_sheet_status_message${HOST_EXE}: ${STATUS_MESSAGE_SRC} ../sheet/status-message.h
	@mkdir -p ${TMP_DIR}
	@${STATUS_MESSAGE_CC} ${CFLAGS} ${CFLAGS_AUTO} ${STATUS_MESSAGE_SRC} -o $@

test-sheet-stats: ${TMP_DIR}/test_sheet_stats${HOST_EXE}
	@${TEST_INIT}
	@$< && ${TEST_PASS} || ${TEST_FAIL}

# number.c converts through string.c, which is built here as test-strcasestr builds it
SHEET_STATS_SRC=test_sheet_stats.c ../sheet/number.c ../sheet/stats.c ../utils/string.c ${UTF8PROC_SRC}/utf8proc.c
${TMP_DIR}/test_sheet_stats${HOST_EXE}: ${SHEET_STATS_SRC} ../sheet/number.h ../sheet/stats.h
	@mkdir -p ${TMP_DIR}
	@${STATUS_MESSAGE_CC} ${CFLAGS} ${CFLAGS_AUTO} -I../../include -I${UTF8PROC_SRC} -I../external/sglib \
	  -DUTF8PROC_STATIC -DZSV_UTILS_STRING_STANDALONE -DZSV_STRING_LIB_ONLY ${SHEET_STATS_SRC} -o $@ -lm

test-sheet-clipboard: ${TMP_DIR}/test_sheet_clipboard${HOST_EXE}
	@${TEST_INIT}
	@$< ${TMP_DIR}/$@ && ${TEST_PASS} || ${TEST_FAIL}

# clipboard.c hands the text to a tool with fork/exec, and needs no curses; the test puts fake
# tools on the module's own path. Its budget uses zsv_now_ms() from zsv/utils/os
CLIPBOARD_SRC=test_sheet_clipboard.c ../sheet/clipboard.c ../utils/os.c
CLIPBOARD_CFLAGS=${CFLAGS} ${CFLAGS_AUTO} -I${THIS_LIB_BASE}/include
ifeq ($(SAN_CC_OK),yes)
CLIPBOARD_CC=${SAN_CC} ${TEST_ARGS_SAN} -g -std=gnu11 -fsigned-char
else
CLIPBOARD_CC=${CC}
endif

${TMP_DIR}/test_sheet_clipboard${HOST_EXE}: ${CLIPBOARD_SRC} ../sheet/clipboard.h
	@mkdir -p ${TMP_DIR}
	@${CLIPBOARD_CC} ${CLIPBOARD_CFLAGS} ${CLIPBOARD_SRC} -o $@

test-quotebuff-select test-quotebuff-select-pull: test-quotebuff-% : ${BUILD_DIR}/bin/zsv_%${EXE}
	@${TEST_INIT}
	@${THIS_MAKEFILE_DIR}/select-quotebuff-gen.sh | ${PREFIX} $< -B 4096 ${REDIRECT} ${TMP_DIR}/$@.out
# use a dummy ${CMP} call so that it works with LEAKS=1
	@${CMP} /dev/null /dev/null && sed 's/"/Q/g' < ${TMP_DIR}/$@.out | grep QQ >/dev/null && ${TEST_FAIL} || ${TEST_PASS}

test-n-select test-n-select-pull: test-n-% : ${BUILD_DIR}/bin/zsv_%${EXE}
	@${TEST_INIT}

	@${PREFIX} $< ${TEST_DATA_DIR}/loans_1.csv -u "?" -R 4 -d 2 ${REDIRECT} ${TMP_DIR}/test-n-$*.out
	@${CMP} ${TMP_DIR}/test-n-$*.out expected/test-select.out && ${TEST_PASS} || ${TEST_FAIL}

	@${PREFIX} $< ${TEST_DATA_DIR}/loans_1.csv -u "?" -H 10 -R 4 -d 2 -x 'Cash Out Amount' ${REDIRECT} ${TMP_DIR}/test-n-$*-x.out
	@${CMP} ${TMP_DIR}/test-n-$*-x.out expected/test-select-x.out && ${TEST_PASS} || ${TEST_FAIL}

	@${PREFIX} $< ${TEST_DATA_DIR}/test/embedded.csv -e 'X' ${REDIRECT} ${TMP_DIR}/test-2-$*.out
	@${CMP} ${TMP_DIR}/test-2-$*.out expected/test-2-select.out && ${TEST_PASS} || ${TEST_FAIL}

	@${PREFIX} $< ${TEST_DATA_DIR}/test/embedded_dos.csv -e 'X' ${REDIRECT} ${TMP_DIR}/test-3-$*.out
	@${CMP} ${TMP_DIR}/test-3-$*.out expected/test-3-select.out && ${TEST_PASS} || ${TEST_FAIL}

	@${PREFIX} $< ${TEST_DATA_DIR}/loans_1.csv -u "?" -R 4 -d 2 -N ${REDIRECT} ${TMP_DIR}/test-4-$*.out
	@${CMP} ${TMP_DIR}/test-4-$*.out expected/test-4-select.out && ${TEST_PASS} || ${TEST_FAIL}

	@${PREFIX} $< ${TEST_DATA_DIR}/quoted.csv -e 'x' ${REDIRECT} ${TMP_DIR}/test-5-$*.out
	@${CMP} ${TMP_DIR}/test-5-$*.out expected/test-5-select.out && ${TEST_PASS} || ${TEST_FAIL}

	@${PREFIX} $< ${TEST_DATA_DIR}/stack1.csv --no-header -H 10 ${REDIRECT} ${TMP_DIR}/test-no-header-$*.out
	@${CMP} ${TMP_DIR}/test-no-header-$*.out expected/test-no-header-select.out && ${TEST_PASS} || ${TEST_FAIL}

	@${PREFIX} $< ${TEST_DATA_DIR}/stack1.csv --prepend-header 'my,Header.' -H 10 ${REDIRECT} ${TMP_DIR}/test-prepend-header-$*.out
	@${CMP} ${TMP_DIR}/test-prepend-header-$*.out expected/test-prepend-header-select.out && ${TEST_PASS} || ${TEST_FAIL}

test-6-select test-6-select-pull: test-6-% : ${BUILD_DIR}/bin/zsv_%${EXE}
	@${TEST_INIT}
	@${PREFIX} $< ${TEST_DATA_DIR}/test/tab.txt -t ${REDIRECT} ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/test-6-select.out && ${TEST_PASS} || ${TEST_FAIL}

test-7-select test-7-select-pull: test-7-% : ${BUILD_DIR}/bin/zsv_%${EXE}
	@${TEST_INIT}
	@${PREFIX} $< ${TEST_DATA_DIR}/test/white.csv ${REDIRECT} ${TMP_DIR}/$@.out1
	@${CMP} ${TMP_DIR}/$@.out1 expected/test-7-select.out1 && ${TEST_PASS} || ${TEST_FAIL}
	@${PREFIX} $< --whitespace-clean ${TEST_DATA_DIR}/test/white.csv ${REDIRECT} ${TMP_DIR}/$@.out2
	@${CMP} ${TMP_DIR}/$@.out2 expected/test-7-select.out2 && ${TEST_PASS} || ${TEST_FAIL}
	@${PREFIX} $< --whitespace-clean-no-newline ${TEST_DATA_DIR}/test/white.csv ${REDIRECT} ${TMP_DIR}/$@.out3
	@${CMP} ${TMP_DIR}/$@.out3 expected/test-7-select.out3 && ${TEST_PASS} || ${TEST_FAIL}

test-8-select test-8-select-pull: test-8-% : ${BUILD_DIR}/bin/zsv_%${EXE}
	@${TEST_INIT}
	@${PREFIX} $< ${TEST_DATA_DIR}/test/white_utf8.csv ${REDIRECT} ${TMP_DIR}/$@.out1
	@${CMP} ${TMP_DIR}/$@.out1 expected/test-8-select.out1 && ${TEST_PASS} || ${TEST_FAIL}
	@${PREFIX} $< --whitespace-clean ${TEST_DATA_DIR}/test/white_utf8.csv ${REDIRECT} ${TMP_DIR}/$@.out2
	@${CMP} ${TMP_DIR}/$@.out2 expected/test-8-select.out2 && ${TEST_PASS} || ${TEST_FAIL}
	@${PREFIX} $< --whitespace-clean-no-newline ${TEST_DATA_DIR}/test/white_utf8.csv ${REDIRECT} ${TMP_DIR}/$@.out3
	@${CMP} ${TMP_DIR}/$@.out3 expected/test-8-select.out3 && ${TEST_PASS} || ${TEST_FAIL}

test-9-select test-9-select-pull: test-9-% : ${BUILD_DIR}/bin/zsv_%${EXE}
	@${TEST_INIT}
	@${PREFIX} $< ${TEST_DATA_DIR}/test/quoted3.csv -q ${REDIRECT} ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/test-9-select.out && ${TEST_PASS} || ${TEST_FAIL}

test-10-select: test-10-% : ${BUILD_DIR}/bin/zsv_%${EXE}
	@${TEST_INIT}
	@${PREFIX} $< expected/test-2tsv-2.out -t --unescape ${REDIRECT} ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}

test-onlycrlf-select: ${BUILD_DIR}/bin/zsv_select${EXE}
	@${TEST_INIT}
ifneq ($(ZSV_NO_ONLY_CRLF),1)
	@${PREFIX} $< -O "|" --no-quote ../../data/test/crlf.txt > ${TMP_DIR}/$@.out1
	@${CMP} ${TMP_DIR}/$@.out1 expected/$@.out1 && ${TEST_PASS} || ${TEST_FAIL}
	@${PREFIX} $< -O "|" --only-crlf --no-quote ../../data/test/crlf.txt > ${TMP_DIR}/$@.out2
	@${CMP} ${TMP_DIR}/$@.out2 expected/$@.out2 && ${TEST_PASS} || ${TEST_FAIL}
	@${PREFIX} $< --only-crlf ../../data/test/crlf-2.csv > ${TMP_DIR}/$@.out3
	@${CMP} ${TMP_DIR}/$@.out3 expected/$@.out3 && ${TEST_PASS} || ${TEST_FAIL}
# -W keeps the cell-edge lone LF that the default trim removes
	@${PREFIX} $< --only-crlf -W ../../data/test/crlf-2.csv > ${TMP_DIR}/$@.out4
	@${CMP} ${TMP_DIR}/$@.out4 expected/$@.out4 && ${TEST_PASS} || ${TEST_FAIL}
endif

test-10-select-pull test-search-select-pull test-regex-select-pull test-onlycrlf-select-pull:
	@echo 'N/a ($@)'

test-11-select test-11-select-pull: test-11-% : ${BUILD_DIR}/bin/zsv_%${EXE}
	@${TEST_INIT}
	@echo "A1,B1" | ${PREFIX} $< --header-row "column1,column2" > ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/test-11-select.out && ${TEST_PASS} || ${TEST_FAIL}

test-12-select test-12-select-pull: test-12-% : ${BUILD_DIR}/bin/zsv_%${EXE}
	@${TEST_INIT}
	@${PREFIX} $< -n -x 1-2 -x 6 -x 8-10 -x 13- ${TEST_DATA_DIR}/test/desc.csv > ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/test-12-select.out && ${TEST_PASS} || ${TEST_FAIL}

test-13-select test-13-select-pull: test-13-% : ${BUILD_DIR}/bin/zsv_%${EXE}
	@${TEST_INIT}
	@(${PREFIX} $< --header-row-span 2 ${TEST_DATA_DIR}/test/select-13.csv | head -1 > ${TMP_DIR}/$@.out && \
	${CMP} ${TMP_DIR}/$@.out expected/test-13-select.out && ${TEST_PASS} || ${TEST_FAIL})

test-search-select: test-search-% : ${BUILD_DIR}/bin/zsv_%${EXE} worldcitiespop_mil.csv
	@${TEST_INIT}
	@${PREFIX} $< worldcitiespop_mil.csv --search escu > ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}
	@echo "TO DO: select --search with overwritten values"

test-regex-select: test-regex-% : ${BUILD_DIR}/bin/zsv_%${EXE}
	@${TEST_INIT}
ifeq ($(HAVE_PCRE2_8),1)
	@${PREFIX} $< worldcitiespop_mil.csv --regex-search '^esc[uo]' > ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}
else
	@echo "  regex not available in this build"
endif

test-fixed-1-select-pull test-fixed-2-select-pull test-fixed-3-select-pull test-fixed-4-select-pull test-fixed-5-select-pull test-longcell-fixed-select-pull:
	@echo "$@: n/a"

# rows whose row ends all fall after the input's last full SIMD vector (any width up to 64)
test-fixed-5-select: ${BUILD_DIR}/bin/zsv_select${EXE}
	@${TEST_INIT}
	@dd if=/dev/zero bs=128 count=1 2>/dev/null | tr '\0' a > ${TMP_DIR}/$@.txt && printf '\nbb\ncc\n' >> ${TMP_DIR}/$@.txt
	@${PREFIX} $< ${TMP_DIR}/$@.txt --fixed 1,3 ${REDIRECT} ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}

# LONGCELL_ROWS cells of LONGCELL_LEN bytes with no delimiter, quote or row end. Linear scanning
# takes well under a second. Rescanning each run from near its start costs about LEN^2/VECTOR_BYTES^2
# vector loads per cell (minutes even with 64-byte vectors), so the watchdog kills it.
LONGCELL_ROWS=2
LONGCELL_LEN=16000000
LONGCELL_TIMEOUT=10
LONGCELL_FIXED=--fixed 2,10
LONGCELL_CSV=${TMP_DIR}/longcell-${LONGCELL_LEN}.csv
# $(call make_long_cell,byte): write LONGCELL_LEN copies of the byte to $@.cell
make_long_cell=mkdir -p ${TMP_DIR} && dd if=/dev/zero bs=${LONGCELL_LEN} count=1 2>/dev/null | tr '\0' '$(1)' > $@.cell && \
	  [ `wc -c < $@.cell` -eq ${LONGCELL_LEN} ]
${LONGCELL_CSV}:
	@$(call make_long_cell,x) && \
	  (echo id,big; i=0; while [ $$i -lt ${LONGCELL_ROWS} ]; do i=$$((i + 1)); printf '%s,' $$i && cat $@.cell && echo || exit 1; done) > $@.tmp && \
	  mv $@.tmp $@; rc=$$?; rm -f $@.cell $@.tmp; exit $$rc

# $(call run_long_cells,command-without-output-redirect,input-file,output-file)
# The buffer holds one row plus a little, so every row is scanned whole once it is shifted to the
# buffer start. A buffer holding two rows would leave all rows but the first split across reads.
run_long_cells=$(call run_watched,$(1) -B $$((${LONGCELL_LEN} + 4096)) $(2),$(3))

# $(call run_watched,command-without-output-redirect,output-file)
# The watchdog polls once a second and kills the command after LONGCELL_TIMEOUT seconds.
run_watched=${PREFIX} $(1) ${REDIRECT} $(2) & pid=$$!; \
  n=0; while kill -0 $$pid 2>/dev/null && [ $$n -lt ${LONGCELL_TIMEOUT} ]; do sleep 1; n=$$((n + 1)); done; \
  if [ $$n -ge ${LONGCELL_TIMEOUT} ] && kill -0 $$pid 2>/dev/null; then echo "$@: timed out after ${LONGCELL_TIMEOUT} s"; kill $$pid; fi; \
  wait $$pid || ${TEST_FAIL}

# --parser compat: the fast engine does not use the scanner under test
test-longcell-count test-longcell-count-pull: test-longcell-% : ${BUILD_DIR}/bin/zsv_%${EXE} ${LONGCELL_CSV}
	@${TEST_INIT}
	@$(call run_long_cells,$< --parser compat,${LONGCELL_CSV},${TMP_DIR}/$@.out)
	@${CMP} ${TMP_DIR}/$@.out expected/test-longcell-count.out && ${TEST_PASS} || ${TEST_FAIL}

# Cells whose content is all escaped quotes. Moving the rest of the cell once per pair costs about
# LEN^2/4 bytes moved per cell (minutes), so the watchdog kills it. The text after the closing quote
# of the last row's cell sends that cell through the parser's other unquoting path.
LONGCELL_QUOTES_CSV=${TMP_DIR}/longcell-quotes-${LONGCELL_LEN}.csv
${LONGCELL_QUOTES_CSV}:
	@$(call make_long_cell,") && \
	  (printf 'id,big\n1,"' && cat $@.cell && printf '"\n2,"' && cat $@.cell && printf '"x\n') > $@.tmp && \
	  mv $@.tmp $@; rc=$$?; rm -f $@.cell $@.tmp; exit $$rc

# --parser compat: with the fast engine, zsv_count does not unquote cells
test-longcell-quotes-count test-longcell-quotes-count-pull: test-longcell-quotes-% : ${BUILD_DIR}/bin/zsv_%${EXE} ${LONGCELL_QUOTES_CSV}
	@${TEST_INIT}
	@$(call run_long_cells,$< --parser compat,${LONGCELL_QUOTES_CSV},${TMP_DIR}/$@.out)
	@${CMP} ${TMP_DIR}/$@.out expected/test-longcell-count.out && ${TEST_PASS} || ${TEST_FAIL}

# A row whose columns are all overwritten, by a source that gives them in descending order, then again in ascending
# order (the first value for a column is used, also when it is empty). Inserting each entry in its place costs COLS^2/2 steps
OVERWRITE_COLS=300000
test-echo-overwrite-order: ${BUILD_DIR}/bin/zsv_echo${EXE}
	@${TEST_INIT}
	@awk 'BEGIN { for (i = 1; i <= ${OVERWRITE_COLS}; i++) printf "%s", (i > 1 ? ",x" : "x"); print "" }' > ${TMP_DIR}/$@.csv
	@awk 'BEGIN { print "row,col,val"; for (i = ${OVERWRITE_COLS} - 1; i >= 0; i--) print "0," i "," (i > 64 ? i % 7 : ""); for (i = 0; i < ${OVERWRITE_COLS}; i++) print "0," i ",dup" }' \
	  > ${TMP_DIR}/$@-source.csv
	@awk 'BEGIN { for (i = 0; i < ${OVERWRITE_COLS}; i++) printf "%s%s", (i ? "," : ""), (i > 64 ? i % 7 : ""); print "" }' > ${TMP_DIR}/$@.exp
	@$(call run_long_cells,$< -c ${OVERWRITE_COLS} -r 4000000 --overwrite ${TMP_DIR}/$@-source.csv,${TMP_DIR}/$@.csv,${TMP_DIR}/$@.out)
	@${CMP} ${TMP_DIR}/$@.out ${TMP_DIR}/$@.exp && ${TEST_PASS} || ${TEST_FAIL}

test-longcell-fixed-select: ${BUILD_DIR}/bin/zsv_select${EXE} ${LONGCELL_CSV}
	@${TEST_INIT}
	@$(call run_long_cells,$< ${LONGCELL_FIXED},${LONGCELL_CSV},${TMP_DIR}/$@.out)
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}

test-fixed-1-select: ${BUILD_DIR}/bin/zsv_select${EXE}
	@${TEST_INIT}
	@${PREFIX} $< ${TEST_DATA_DIR}/fixed.csv --fixed 3,7,12,18,20,21,22 ${REDIRECT} ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/test-fixed-1-select.out && ${TEST_PASS} || ${TEST_FAIL}

test-fixed-2-select: ${BUILD_DIR}/bin/zsv_select${EXE}
	@${TEST_INIT}
	@${PREFIX} $< ${TEST_DATA_DIR}/fixed-auto.txt --fixed-auto ${REDIRECT} ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/test-fixed-2-select.out && ${TEST_PASS} || ${TEST_FAIL}

test-fixed-3-select: ${BUILD_DIR}/bin/zsv_select${EXE}
	@${TEST_INIT}
	@${PREFIX} $< ${TEST_DATA_DIR}/fixed-auto2.txt --fixed-auto ${REDIRECT} ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/test-fixed-3-select.out && ${TEST_PASS} || ${TEST_FAIL}

test-fixed-4-select: ${BUILD_DIR}/bin/zsv_select${EXE}
	@${TEST_INIT}
	@${PREFIX} $< ${TEST_DATA_DIR}/fixed-auto3.txt --fixed-auto ${REDIRECT} ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/test-fixed-4-select.out && ${TEST_PASS} || ${TEST_FAIL}
	@${PREFIX} $< ${TEST_DATA_DIR}/fixed-auto4a.txt --fixed-auto ${REDIRECT} ${TMP_DIR}/$@a.out
	@${CMP} ${TMP_DIR}/$@a.out expected/test-fixed-4a-select.out && ${TEST_PASS} || ${TEST_FAIL}

test-rm: ${BUILD_DIR}/bin/zsv_prop${EXE} ${BUILD_DIR}/bin/zsv_rm${EXE}
	@${TEST_INIT}
	@echo 'hi' > ${TMP_DIR}/$@.csv
	@${PREFIX} ${BUILD_DIR}/bin/zsv_prop${EXE} ${TMP_DIR}/$@.csv -R 1 -d 2 ${REDIRECT} /dev/null
	@find ${TMP_DIR}/.zsv/data/$@.csv/props.json -type f >/dev/null
	@${PREFIX} ${BUILD_DIR}/bin/zsv_rm${EXE} ${TMP_DIR}/$@.csv -f ${REDIRECT} /dev/null
	@find ${TMP_DIR}/.zsv/data/$@.csv/props.json -type f 2>/dev/null && ${TEST_FAIL} || ${TEST_PASS}
	@# -f forgives a missing file (exit 0); regression: unlink's -1 was once
	@# compared against ENOENT, making this exit 255
	@rm -f ${TMP_DIR}/$@-gone.csv
	@${PREFIX} ${BUILD_DIR}/bin/zsv_rm${EXE} ${TMP_DIR}/$@-gone.csv -f ${REDIRECT} /dev/null && ${TEST_PASS} || ${TEST_FAIL}

test-mv: ${BUILD_DIR}/bin/zsv_prop${EXE} ${BUILD_DIR}/bin/zsv_mv${EXE}
	@${TEST_INIT}
	@echo 'hi' > ${TMP_DIR}/$@.csv
	@rm -rf ${TMP_DIR}/.zsv/data/$@.csv ${TMP_DIR}/.zsv/data/$@-moved.csv ${TMP_DIR}/$@-moved.csv
	@${PREFIX} ${BUILD_DIR}/bin/zsv_prop${EXE} ${TMP_DIR}/$@.csv -R 1 -d 2 ${REDIRECT} /dev/null
	@find ${TMP_DIR}/.zsv/data/$@.csv/props.json -type f >/dev/null
	@${PREFIX} ${BUILD_DIR}/bin/zsv_mv${EXE} ${TMP_DIR}/$@.csv ${TMP_DIR}/$@-moved.csv ${REDIRECT} /dev/null
	@find ${TMP_DIR}/.zsv/data/$@-moved.csv/props.json -type f >/dev/null && ${TEST_PASS} || ${TEST_FAIL}

# non-ASCII names, one outside the Windows-1252 code page, reach zsv as UTF-8:
# on Windows this needs the manifest that sets the process code page to UTF-8
TEST_MV_UTF8_SRC=${TMP_DIR}/test-mv-utf8-é-日本.csv
TEST_MV_UTF8_DST=${TMP_DIR}/test-mv-utf8-moved-日本.csv
test-mv-utf8: ${BUILD_DIR}/bin/zsv_prop${EXE} ${BUILD_DIR}/bin/zsv_mv${EXE}
	@${TEST_INIT}
	@rm -rf "${TEST_MV_UTF8_SRC}" "${TEST_MV_UTF8_DST}" "${TMP_DIR}/.zsv/data/$(notdir ${TEST_MV_UTF8_SRC})" "${TMP_DIR}/.zsv/data/$(notdir ${TEST_MV_UTF8_DST})"
	@echo 'hi' > "${TEST_MV_UTF8_SRC}"
	@${PREFIX} ${BUILD_DIR}/bin/zsv_prop${EXE} "${TEST_MV_UTF8_SRC}" -R 1 -d 2 ${REDIRECT} /dev/null
	@test -f "${TMP_DIR}/.zsv/data/$(notdir ${TEST_MV_UTF8_SRC})/props.json"
	@${PREFIX} ${BUILD_DIR}/bin/zsv_mv${EXE} "${TEST_MV_UTF8_SRC}" "${TEST_MV_UTF8_DST}" ${REDIRECT} /dev/null
	@(test -f "${TEST_MV_UTF8_DST}" && ! test -e "${TEST_MV_UTF8_SRC}" && \
	  test -f "${TMP_DIR}/.zsv/data/$(notdir ${TEST_MV_UTF8_DST})/props.json") && ${TEST_PASS} || ${TEST_FAIL}

test-blank-leading-rows: test-blank-leading-rows-1 test-blank-leading-rows-2 test-blank-leading-rows-3 test-blank-leading-rows-4

test-blank-leading-rows-1: ${BUILD_DIR}/bin/zsv_select${EXE}
	@${TEST_INIT}
	@${PREFIX} $< ${TEST_DATA_DIR}/test/blank-leading-rows.csv ${REDIRECT} ${TMP_DIR}/$@.out 2> ${TMP_DIR}/$@.err
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out || ${TEST_FAIL}
	@${CMP} ${TMP_DIR}/$@.err expected/$@.err && ${TEST_PASS} || ${TEST_FAIL}

test-blank-leading-rows-2: ${BUILD_DIR}/bin/zsv_serialize${EXE}
	@${TEST_INIT}
	@${PREFIX} $< -S ${TEST_DATA_DIR}/test/blank-leading-rows.csv ${REDIRECT} ${TMP_DIR}/$@.out 2>&1
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}

test-blank-leading-rows-3: ${BUILD_DIR}/bin/zsv_select${EXE}
	@${TEST_INIT}
	@${PREFIX} $< -R 1 ${TEST_DATA_DIR}/test/blank-leading-rows.csv ${REDIRECT} ${TMP_DIR}/$@.out 2> ${TMP_DIR}/$@.err
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out || ${TEST_FAIL}
	@${CMP} ${TMP_DIR}/$@.err expected/$@.err && ${TEST_PASS} || ${TEST_FAIL}

test-blank-leading-rows-4: ${BUILD_DIR}/bin/zsv_select${EXE}
	@${TEST_INIT}
	@${PREFIX} $< -R 2 ${TEST_DATA_DIR}/test/blank-leading-rows.csv ${REDIRECT} ${TMP_DIR}/$@.out 2>&1
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}

test-stack: test-stack1 test-stack2 test-stack3 test-stack4 test-stack-filename

test-stack-filename: ${BUILD_DIR}/bin/zsv_stack${EXE}
	@${TEST_INIT}
	@cd ${TEST_DATA_DIR} && ${PREFIX} $< --prepend-filename stack[12].csv ${REDIRECT} $(abspath ${TMP_DIR})/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}

test-stack1: ${BUILD_DIR}/bin/zsv_stack${EXE}
	@${TEST_INIT}
	@${PREFIX} $< ${TEST_DATA_DIR}/stack[12].csv ${REDIRECT} ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}

test-stack2: ${BUILD_DIR}/bin/zsv_stack${EXE}
	@${TEST_INIT}
	@${PREFIX} $< ${TEST_DATA_DIR}/stack2-[12].csv ${REDIRECT} ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}

test-stack3: ${BUILD_DIR}/bin/zsv_stack${EXE}
	@${TEST_INIT}
	@echo 'a,b,c' > ${TMP_DIR}/1.csv
	@${PREFIX} $< ${TMP_DIR}/1.csv ${REDIRECT} ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}

test-stack4: ${BUILD_DIR}/bin/zsv_stack${EXE}
	@${TEST_INIT}
	@echo 'a,b,c,a,b' > ${TMP_DIR}/$@-1.csv
	@echo '1,2,3,4,5' >> ${TMP_DIR}/$@-1.csv
	@echo 'a,b,c,a,b' > ${TMP_DIR}/$@-2.csv
	@echo 'z1,z2,z3,z4,z5' >> ${TMP_DIR}/$@-2.csv
	@${PREFIX} $< ${TMP_DIR}/$@-1.csv ${TMP_DIR}/$@-2.csv ${REDIRECT} ${TMP_DIR}/$@.out
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}
	@${PREFIX} $< --unique ${TMP_DIR}/$@-1.csv ${TMP_DIR}/$@-2.csv ${REDIRECT} ${TMP_DIR}/$@-2.out
	@${CMP} ${TMP_DIR}/$@-2.out expected/$@-2.out && ${TEST_PASS} || ${TEST_FAIL}

test-sql test-flatten : test-%: ${BUILD_DIR}/bin/zsv_%${EXE}
	@${TEST_INIT}
	@( ( ! [ -s "${TEST_DATA_DIR}/test/$*.csv" ] ) && echo "No test input for $*") || \
	(${PREFIX} $< ${ARGS-$*} < ${TEST_DATA_DIR}/test/$*.csv ${REDIRECT1} ${TMP_DIR}/$@.out && \
	${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL})

test-flatten-2 : test-%-2: ${BUILD_DIR}/bin/zsv_%${EXE}
	@${TEST_INIT}
	@( ( ! [ -s "${TEST_DATA_DIR}/test/$*.csv" ] ) && echo "No test input for $*") || \
	(${PREFIX} $< --row-id 'Loan Number' -- 'Current Loan Amount'=array 'Current Interest Rate=json' < "${TEST_DATA_DIR}/test/$*-2.csv" ${REDIRECT1} ${TMP_DIR}/$@.out && \
	${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL})

# one pass (aggregates without --col-name) over a named file: every resource is closed
# once, so the exit code is 0 (glibc aborts on a second fclose; other platforms may not)
test-flatten-file: ${BUILD_DIR}/bin/zsv_flatten${EXE}
	@${TEST_INIT}
	@(${PREFIX} $< --row-id 'Loan Number' "${TEST_DATA_DIR}/test/flatten-2.csv" -- 'Current Loan Amount'=array 'Current Interest Rate=json' ${REDIRECT1} ${TMP_DIR}/$@.out && \
	${CMP} ${TMP_DIR}/$@.out expected/test-flatten-2.out && ${TEST_PASS} || ${TEST_FAIL})

# flatten is a producer: when the row-id column name also occurs as an output value
# it would otherwise emit a duplicate header (a,a,b). Ensure it disambiguates to
# a,a_2,b by default and notes the rename on stderr (renames are never silent).
test-flatten-dupcol: ${BUILD_DIR}/bin/zsv_flatten${EXE}
	@${TEST_INIT}
	@printf 'a,key,val\n1,a,x\n1,b,y\n' > ${TMP_DIR}/$@.csv
	@${PREFIX} $< ${TMP_DIR}/$@.csv --row-id a --col-name key -V val > ${TMP_DIR}/$@.out 2> ${TMP_DIR}/$@.err
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out \
	  && grep -q 'renamed duplicate column "a"' ${TMP_DIR}/$@.err && ${TEST_PASS} || ${TEST_FAIL}

test-pretty: test-pretty-1 test-pretty-escape-chars

test-pretty-1 : test-%-1: ${BUILD_DIR}/bin/zsv_%${EXE}
	@${TEST_INIT}
	@( ( ! [ -s "${TEST_DATA_DIR}/test/$*.csv" ] ) && echo "No test input for $*") || \
	(${PREFIX} $< ${ARGS-$*} < ${TEST_DATA_DIR}/test/$*.csv ${REDIRECT1} ${TMP_DIR}/$@.out && \
	${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL})

test-pretty-escape-chars: ${BUILD_DIR}/bin/zsv_pretty${EXE}
	@${TEST_INIT}
	@(${PREFIX} $< ${ARGS-$*} < ${TEST_DATA_DIR}/test/pretty-escape.csv -M ${REDIRECT1} ${TMP_DIR}/$@.out && \
	${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL})

# .tsv/.tab input files default to a tab delimiter (== -t); other extensions and
# an explicit delimiter are unaffected. Exercises the app/utils/prop.c seam that
# every delimited-input command routes through. Fails before the seam was added.
test-tab-auto-recognize: ${BUILD_DIR}/bin/zsv_select${EXE}
	@${TEST_INIT}
	@cp ${TEST_DATA_DIR}/Excel.tsv ${TMP_DIR}/$@.tsv && \
	cp ${TEST_DATA_DIR}/Excel.tsv ${TMP_DIR}/$@.tab && \
	cp ${TEST_DATA_DIR}/Excel.tsv ${TMP_DIR}/$@.csv && \
	${RC_PREFIX} $< -t ${TMP_DIR}/$@.tsv > ${TMP_DIR}/$@-t.out && \
	${RC_PREFIX} $< ${TMP_DIR}/$@.tsv > ${TMP_DIR}/$@-tsv.out && \
	${RC_PREFIX} $< ${TMP_DIR}/$@.tab > ${TMP_DIR}/$@-tab.out && \
	${RC_PREFIX} $< ${TMP_DIR}/$@.csv > ${TMP_DIR}/$@-csv.out && \
	cmp ${TMP_DIR}/$@-tsv.out ${TMP_DIR}/$@-t.out && \
	cmp ${TMP_DIR}/$@-tab.out ${TMP_DIR}/$@-t.out && \
	! cmp -s ${TMP_DIR}/$@-csv.out ${TMP_DIR}/$@-t.out && \
	${TEST_PASS} || ${TEST_FAIL}
	@(${PREFIX} $< -t ${TEST_DATA_DIR}/Excel.tsv 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.leakchk.out) || true

test-2tsv: test-2tsv-1 test-2tsv-2 test-2tsv-3

test-2tsv-1 test-2tsv-2: test-% : ${BUILD_DIR}/bin/zsv_2tsv${EXE}
	@${TEST_INIT}
	@( ( ! [ -s "${TEST_DATA_DIR}/test/$*.csv" ] ) && echo "No test input for 2tsv" && exit 1) || \
	(${PREFIX} $< ${ARGS-$*} < ${TEST_DATA_DIR}/test/$*.csv ${REDIRECT1} ${TMP_DIR}/$@.out && \
	${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL})

test-2tsv-3: ${BUILD_DIR}/bin/zsv_2tsv${EXE}
	@${TEST_INIT}
	@(${PREFIX} $< --convert-to-space < ${TEST_DATA_DIR}/test/2tsv-2.csv ${REDIRECT1} ${TMP_DIR}/$@.out && \
	${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL})

${THIS_MAKEFILE_DIR}/../../data/quoted5.csv: ${THIS_MAKEFILE_DIR}/../../data/quoted5.csv.bz2
	@bzip2 -d -c $< > $@

test-serialize-quoted: ${BUILD_DIR}/bin/zsv_serialize${EXE} ${THIS_MAKEFILE_DIR}/../../data/quoted5.csv
	@${TEST_INIT}
	@rm -f ${TMP_DIR}/$@.out
	@(${PREFIX} $< ./../../data/quoted5.csv ${REDIRECT1} ${TMP_DIR}/$@.out1 && \
	grep xxxxxx < ${TMP_DIR}/$@.out1 | grep Produktinfo > ${TMP_DIR}/$@.out && rm ${TMP_DIR}/$@.out1 && \
	${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL})

test-serialize-additional: ${BUILD_DIR}/bin/zsv_serialize${EXE} ${TEST_DATA_DIR}/test/serialize.csv
	@${TEST_INIT}
	@(${PREFIX} $< < ${TEST_DATA_DIR}/test/serialize.csv -a 'Interest Paid Through Date' -a 'original INTEREST Only Term' ${REDIRECT1} ${TMP_DIR}/$@.out && \
	${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL})

test-serialize-position-id: ${BUILD_DIR}/bin/zsv_serialize${EXE} ${TEST_DATA_DIR}/test/serialize.csv
	@${TEST_INIT}
	@(${PREFIX} $< --id-column 3 < ${TEST_DATA_DIR}/test/serialize.csv -a 'Interest Paid Through Date' -a 'original INTEREST Only Term' ${REDIRECT1} ${TMP_DIR}/$@.out && \
	${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL})

test-serialize : test-%: ${BUILD_DIR}/bin/zsv_%${EXE} test-serialize-quoted test-serialize-additional test-serialize-position-id
	@${TEST_INIT}
	@( ( ! [ -s "${TEST_DATA_DIR}/test/$*.csv" ] ) && echo "No test input for $*") || \
	(${PREFIX} $< < ${TEST_DATA_DIR}/test/$*.csv ${REDIRECT1} ${TMP_DIR}/$@.out && \
	${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL})

	@(${PREFIX} $< -p < ${TEST_DATA_DIR}/test/$*.csv ${REDIRECT1} ${TMP_DIR}/$@-2.out && \
	${CMP} ${TMP_DIR}/$@-2.out expected/$@-2.out && ${TEST_PASS} || ${TEST_FAIL})

	@(${PREFIX} $< -p < ${TEST_DATA_DIR}/test/$*.csv ${REDIRECT1} ${TMP_DIR}/$@-2.out && \
	${CMP} ${TMP_DIR}/$@-2.out expected/$@-2.out && ${TEST_PASS} || ${TEST_FAIL})

test-sql: test-sql2 test-sql3 test-sql4 test-sql5 ${STDIN_FILENAME_SQL_TESTS} ${STDIN_ERROR_SQL_TESTS} test-sql-dupcol test-sql-dupcol-rename test-sql-dupcol-msg \
          test-sql-dupcol-default test-sql-dupcol-3x test-sql-dupcol-collide test-sql-dupcol-order test-scaling-sql test-sql-dupcol-caseins \
          test-sql-dupcol-nodup test-sql-minmax-buffer test-sql-err-prepare test-sql-err-step test-sql-multi \
          test-sql-join-err test-sql-err-output test-sql-cut-row test-sql-cache test-sql-join-memory \
          test-sql-join-file test-sql-join-file-newline

# min()/max() keep their best value across rows, so a cell must outlive the
# parser buffer that held it. -r 2048 lets -B 4096 stand (the buffer must hold
# two max-size rows), so the 14 KB input refills it several times; column a has
# its extremes in the first rows, column b spreads them through the file.
test-sql-minmax-buffer: ${BUILD_DIR}/bin/zsv_sql${EXE}
	@${TEST_INIT}
	@awk 'BEGIN{print "a,b"; print "a00000,m00001"; print "z99999,m00002"; \
	  for(i=3;i<=1000;i++) printf "m%05d,%s%05d\n", i, substr("amz", i%3+1, 1), i}' > ${TMP_DIR}/$@.csv
	@printf 'min(a),max(a),min(b),max(b)\na00000,z99999,a00003,z00998\n' > ${TMP_DIR}/$@.expected
	@(${PREFIX} $< -r 2048 -B 4096 ${TMP_DIR}/$@.csv 'select min(a),max(a),min(b),max(b) from data' ${REDIRECT1} ${TMP_DIR}/$@.out)
	@${CMP} ${TMP_DIR}/$@.out ${TMP_DIR}/$@.expected && ${TEST_PASS} || ${TEST_FAIL}

# A row longer than the buffer: sql (pull parser) gives the row's head, as echo does, then the
# rows after it (parser-state test cut-pull checks the other shapes)
test-sql-cut-row: ${BUILD_DIR}/bin/zsv_sql${EXE}
	@${TEST_INIT}
	@awk 'BEGIN{print "a,b"; printf "1,"; while (n++ < 9000) printf "x"; print ""; print "2,y"; print "3,z"}' > ${TMP_DIR}/$@.csv
	@awk 'BEGIN{print "a,length(b),b"; printf "1,4094,"; while (n++ < 4094) printf "x"; print ""; print "2,1,y"; print "3,1,z"}' > ${TMP_DIR}/$@.expected
	@(${PREFIX} $< -r 1024 -B 4096 ${TMP_DIR}/$@.csv 'select a,length(b),b from data' 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.out)
	@${CMP} ${TMP_DIR}/$@.out ${TMP_DIR}/$@.expected && ${TEST_PASS} || ${TEST_FAIL}

test-sql2: ${BUILD_DIR}/bin/zsv_sql${EXE}
	@${TEST_INIT}
	@echo ${ARGS-sql} > ${TMP_DIR}/$@.sql
	@(${PREFIX} $< '@'${TMP_DIR}/$@.sql ${TEST_DATA_DIR}/test/sql.csv ${REDIRECT1} ${TMP_DIR}/$@.out) && \
	${CMP} ${TMP_DIR}/$@.out expected/test-sql.out && ${TEST_PASS} || ${TEST_FAIL}

test-sql3: ${BUILD_DIR}/bin/zsv_sql${EXE}
	@${TEST_INIT}
	@(${PREFIX} $< --join-indexes 8 ${TEST_DATA_DIR}/test/sql.csv ${TEST_DATA_DIR}/test/sql.csv ${REDIRECT1} ${TMP_DIR}/$@.out) && \
	${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}

# --join-indexes rebuilds a query read from a file; LEAKS=1 also checks that the file's buffer is freed
test-sql-join-file: ${BUILD_DIR}/bin/zsv_sql${EXE}
	@${TEST_INIT}
	@printf 'id,a\n1,x\n2,y\n' > ${TMP_DIR}/$@-1.csv
	@printf 'id,b\n1,p\n2,q\n' > ${TMP_DIR}/$@-2.csv
	@printf "select * from data where a <> 'x'" > ${TMP_DIR}/$@.sql
	@printf 'id,a,b\n2,y,q\n' > ${TMP_DIR}/$@.expected
	@${RC_PREFIX} $< ${TMP_DIR}/$@-1.csv ${TMP_DIR}/$@-2.csv @${TMP_DIR}/$@.sql --join-indexes 1 > ${TMP_DIR}/$@.out && \
	  ${PLAIN_CMP} ${TMP_DIR}/$@.out ${TMP_DIR}/$@.expected && ${TEST_PASS} || ${TEST_FAIL}
	$(if ${LEAKS},@${PREFIX} $< ${TMP_DIR}/$@-1.csv ${TMP_DIR}/$@-2.csv @${TMP_DIR}/$@.sql --join-indexes 1 >${TMP_DIR}/$@.leakchk.out 2>/dev/null && ${TEST_PASS} || ${TEST_FAIL})

# `-` before another file name is the first input: `data` is stdin and the files are data2, data3...
# A second `-` is an error
test-sql-stdin-first: ${BUILD_DIR}/bin/zsv_sql${EXE}
	@${TEST_INIT}
	@printf 'id,a\n1,x\n2,y\n' > ${TMP_DIR}/$@-1.csv
	@printf 'id,b\n1,p\n2,q\n' > ${TMP_DIR}/$@-2.csv
	@printf 'id,a\n1,x\n2,y\nid,a,id,b,id,b\n1,x,1,p,1,p\n2,y,2,q,2,q\nid,a,id,b\n1,x,1,p\n2,y,2,q\nid,a,b\n1,x,p\n2,y,q\n' \
	  > ${TMP_DIR}/$@.expected
	@(sql() { ${RC_PREFIX} $< - ${TMP_DIR}/$@-2.csv "$$@" < ${TMP_DIR}/$@-1.csv; }; \
	  sql 'select * from data' && sql ${TMP_DIR}/$@-2.csv --join-indexes 1 && sql --join-indexes 1 && \
	  sql 'select * from data join data2 using(id)' && ! sql - 'select * from data' 2>/dev/null) > ${TMP_DIR}/$@.out && \
	  ${PLAIN_CMP} ${TMP_DIR}/$@.out ${TMP_DIR}/$@.expected && ${TEST_PASS} || ${TEST_FAIL}

# with --join-indexes, `data` anywhere in the sql is the joined files, and the sql is otherwise unchanged. The sql stays read-only
test-sql-join-file-newline: ${BUILD_DIR}/bin/zsv_sql${EXE}
	@${TEST_INIT}
	@printf 'id,a\n1,x\n2,y\n' > ${TMP_DIR}/$@-1.csv
	@printf 'id,b\n1,p\n2,q\n' > ${TMP_DIR}/$@-2.csv
	@printf 'id,a,b\n1,x,p\n2,y,q\n' > ${TMP_DIR}/$@.expected
	@(for sql in '* from data\n' '* from data\r\n' '* from data\nwhere id>0' '*\nfrom data' '* FROM\tData;' \
	  "* from data where a <> ' from data '" 'd.id, d.a, d.b from data d' 'id, a, data.b from data2 join data using (id)' \
	  '* from data where id=1 union all select * from data where id=2' \
	  "id, a, b from data where 'q'=(select max(b) from data)"; do \
	  printf "select $$sql" > ${TMP_DIR}/$@.sql; \
	  ${RC_PREFIX} $< ${TMP_DIR}/$@-1.csv ${TMP_DIR}/$@-2.csv @${TMP_DIR}/$@.sql --join-indexes 1 > ${TMP_DIR}/$@.out && \
	  ${PLAIN_CMP} ${TMP_DIR}/$@.out ${TMP_DIR}/$@.expected || exit 1; \
	done) && ${TEST_PASS} || ${TEST_FAIL}
	@printf 'id,b,b:1,b:2,b:3,b:4,b:5,b:6\n2,q,q,q,q,q,q,q\n' > ${TMP_DIR}/$@.expected
	@${RC_PREFIX} $< $(foreach i,1 2 3 4 5 6 7,${TMP_DIR}/$@-2.csv) 'select * from data where "b:6"='"'q'" --join-indexes 1 > ${TMP_DIR}/$@.out && \
	  ${PLAIN_CMP} ${TMP_DIR}/$@.out ${TMP_DIR}/$@.expected && ${TEST_PASS} || ${TEST_FAIL}
	@printf 'id,b:1\n1,r\n' > ${TMP_DIR}/$@-3.csv
	@printf 'id,b,b:2,b:1\n1,p,p,r\n' > ${TMP_DIR}/$@.expected
	@${RC_PREFIX} $< $(foreach i,2 2 3,${TMP_DIR}/$@-$i.csv) 'select * from data where id=1' --join-indexes 1 > ${TMP_DIR}/$@.out && \
	  ${PLAIN_CMP} ${TMP_DIR}/$@.out ${TMP_DIR}/$@.expected && ${TEST_PASS} || ${TEST_FAIL}
	@printf 'rowid,_rowid_,oid,id,a,b\n2,2,2,2,y,q\n1,1,1,1,x,p\n' > ${TMP_DIR}/$@.expected
	@${RC_PREFIX} $< ${TMP_DIR}/$@-1.csv ${TMP_DIR}/$@-2.csv 'select rowid, data._rowid_, data.oid, * from data order by data.rowid desc' --join-indexes 1 > ${TMP_DIR}/$@.out && \
	  ${PLAIN_CMP} ${TMP_DIR}/$@.out ${TMP_DIR}/$@.expected && ${TEST_PASS} || ${TEST_FAIL}
	@printf 'id,rowid\n1,r\n' > ${TMP_DIR}/$@-4.csv
	@printf 'rowid,_rowid_,id,b,rowid\nr,2,1,p,r\n' > ${TMP_DIR}/$@.expected
	@${RC_PREFIX} $< $(foreach i,2 4,${TMP_DIR}/$@-$i.csv) 'select data.rowid, 1 + data._rowid_ _rowid_, * from data where id=1' --join-indexes 1 > ${TMP_DIR}/$@.out && \
	  ${PLAIN_CMP} ${TMP_DIR}/$@.out ${TMP_DIR}/$@.expected && ${TEST_PASS} || ${TEST_FAIL}
	@${RC_PREFIX} $< ${TMP_DIR}/$@-1.csv ${TMP_DIR}/$@-2.csv "select name from pragma_table_info('data2')" --join-indexes 1 > ${TMP_DIR}/$@.out 2> ${TMP_DIR}/$@.err; rc=$$?; \
	  grep -q "no such table: pragma_table_info" ${TMP_DIR}/$@.err && ${EXIT_GRACEFUL_FAIL} && ${TEST_PASS} || ${TEST_FAIL}
	@${RC_PREFIX} $< ${TMP_DIR}/$@-1.csv ${TMP_DIR}/$@-2.csv 'select * from data' --join-indexes 2 > ${TMP_DIR}/$@.out 2> ${TMP_DIR}/$@.err; rc=$$?; \
	  grep -q "column not present in both tables" ${TMP_DIR}/$@.err && ${EXIT_GRACEFUL_FAIL} && ${TEST_PASS} || ${TEST_FAIL}

test-sql4: ${BUILD_DIR}/bin/zsv_sql${EXE}
	@${TEST_INIT}
	@(${PREFIX} $< ${TEST_DATA_DIR}/test/blank-leading-rows.csv -d 2 'select * from data' ${REDIRECT1} ${TMP_DIR}/$@.out)
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}

test-sql5: ${BUILD_DIR}/bin/zsv_sql${EXE} # test blank rows
	@${TEST_INIT}
	@echo 'a,b,c' > ${TMP_DIR}/1.csv
	@(${PREFIX} $< ${TMP_DIR}/1.csv 'select * from data' ${REDIRECT1} ${TMP_DIR}/$@.out)
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}

# Regression for the duplicate-column-name abort under the opt-out flag: input whose
# header has the same name twice makes SQLite reject the CREATE TABLE. With
# --error-on-duplicate-columns, zsv sql must report the error and exit *gracefully*
# (normal nonzero code), not die by signal (SIGABRT -> 128+6=134), which is what the
# pre-fix double-free in zsv_sqlite3_add_csv() caused. We assert the exit code is a
# graceful failure (nonzero and < 128) rather than a signal death.
test-sql-dupcol: ${BUILD_DIR}/bin/zsv_sql${EXE}
	@${TEST_INIT}
	@printf 'a,b,a\n1,2,3\n' > ${TMP_DIR}/$@.csv
	@${RC_PREFIX} $< --error-on-duplicate-columns ${TMP_DIR}/$@.csv 'select 1 from data limit 1' > ${TMP_DIR}/$@.out 2>&1; \
	  rc=$$?; \
	  printf '  exit=%s\n' "$$rc"; \
	  [ "$$rc" -ne 0 ] && [ "$$rc" -lt 128 ] && ${TEST_PASS} || ${TEST_FAIL}

# Back-compat: --rename-duplicate-columns still makes repeated header names unique
# (a,b,a -> a,b,a_2). The renamed data goes to stdout; the rename is noted on stderr
# as a single summary line containing the token 'auto-renamed' (never silent). (F7 G7)
test-sql-dupcol-rename: ${BUILD_DIR}/bin/zsv_sql${EXE}
	@${TEST_INIT}
	@printf 'a,b,a\n1,2,3\n' > ${TMP_DIR}/$@.csv
	@${PREFIX} $< --rename-duplicate-columns ${TMP_DIR}/$@.csv 'select * from data' > ${TMP_DIR}/$@.out 2> ${TMP_DIR}/$@.err
	@n=$$(grep -c -i 'auto-renamed' ${TMP_DIR}/$@.err); ${CMP} ${TMP_DIR}/$@.out expected/$@.out \
	  && [ "$$n" = "1" ] && ${TEST_PASS} || ${TEST_FAIL}

# Opt-out: with --error-on-duplicate-columns a duplicate header is detected at parse
# time and reported with a single actionable message naming the column and its 1-based
# positions (rather than SQLite's generic "bad schema"), while exiting gracefully. (F7 G5)
test-sql-dupcol-msg: ${BUILD_DIR}/bin/zsv_sql${EXE}
	@${TEST_INIT}
	@printf 'a,b,a\n1,2,3\n' > ${TMP_DIR}/$@.csv
	@${RC_PREFIX} $< --error-on-duplicate-columns ${TMP_DIR}/$@.csv 'select * from data' > ${TMP_DIR}/$@.out 2>&1; \
	  rc=$$?; \
	  printf '  exit=%s\n' "$$rc"; \
	  grep -q 'duplicate column name "a" at columns 1 and 3' ${TMP_DIR}/$@.out \
	    && [ "$$rc" -ne 0 ] && [ "$$rc" -lt 128 ] && ${TEST_PASS} || ${TEST_FAIL}

# --join-memory takes a size, and takes precedence over ZSV_JOIN_MEMORY; an invalid size of either is an error.
# A program that runs under ${RC_PREFIX} (wasm) does not see the variable
test-sql-join-memory: ${BUILD_DIR}/bin/zsv_sql${EXE}
	@${TEST_INIT}
	@printf 'a\n1\n' > ${TMP_DIR}/$@.csv
	@rm -f ${TMP_DIR}/$@.out; ok=1; \
	  limit() { ${RC_PREFIX} $< -v "$$@" ${TMP_DIR}/$@.csv 'select * from data' 2>&1 | grep 'join memory limit' >> ${TMP_DIR}/$@.out; }; \
	  limit; limit --memory; limit --join-memory 0; limit --join-memory 1000; limit --memory --join-memory 3k; \
	  limit --join-memory 2G; \
	  if [ -z "${RC_PREFIX}" ]; then \
	    (ZSV_JOIN_MEMORY=5M; export ZSV_JOIN_MEMORY; limit; limit --join-memory 7); \
	    ZSV_JOIN_MEMORY=5X $< ${TMP_DIR}/$@.csv 'select * from data' > ${TMP_DIR}/$@.err 2>&1 && ok=0; \
	    grep -q 'Invalid ZSV_JOIN_MEMORY value (5X)' ${TMP_DIR}/$@.err || ok=0; \
	  else \
	    printf 'join memory limit: %s bytes\n' 5242880 7 >> ${TMP_DIR}/$@.out; \
	  fi; \
	  for bad in x -1 K 1KB 1T 99999999999999999999; do \
	    ${RC_PREFIX} $< --join-memory $$bad ${TMP_DIR}/$@.csv 'select * from data' > ${TMP_DIR}/$@.err 2>&1 && ok=0; \
	    grep -q 'Invalid --join-memory value' ${TMP_DIR}/$@.err || ok=0; \
	  done; \
	  [ $$ok = 1 ] && ${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}

# F7 G1/G2: duplicate input columns are auto-disambiguated by DEFAULT (no flag) ->
# exit 0, header BV_NUM,name,amount,BV_NUM_2, and exactly ONE 'auto-renamed' stderr line.
test-sql-dupcol-default: ${BUILD_DIR}/bin/zsv_sql${EXE}
	@${TEST_INIT}
	@printf 'BV_NUM,name,amount,BV_NUM\n1,a,10,100\n' > ${TMP_DIR}/$@.csv
	@${PREFIX} $< ${TMP_DIR}/$@.csv 'select * from data' > ${TMP_DIR}/$@.out 2> ${TMP_DIR}/$@.err; \
	  rc=$$?; h=$$(sed -n '1p' ${TMP_DIR}/$@.out | ${STRIP_CR}); n=$$(grep -c -i 'auto-renamed' ${TMP_DIR}/$@.err); \
	  [ "$$rc" = "0" ] && [ "$$h" = "BV_NUM,name,amount,BV_NUM_2" ] && [ "$$n" = "1" ] && ${TEST_PASS} || ${TEST_FAIL}

# F7 G3/G4: three 'a' columns -> a,a_2,a_3,b, and the two renames COLLAPSE to one line.
test-sql-dupcol-3x: ${BUILD_DIR}/bin/zsv_sql${EXE}
	@${TEST_INIT}
	@printf 'a,a,a,b\n1,2,3,4\n' > ${TMP_DIR}/$@.csv
	@${PREFIX} $< ${TMP_DIR}/$@.csv 'select * from data' > ${TMP_DIR}/$@.out 2> ${TMP_DIR}/$@.err; \
	  rc=$$?; h=$$(sed -n '1p' ${TMP_DIR}/$@.out | ${STRIP_CR}); n=$$(grep -c -i 'auto-renamed' ${TMP_DIR}/$@.err); \
	  [ "$$rc" = "0" ] && [ "$$h" = "a,a_2,a_3,b" ] && [ "$$n" = "1" ] && ${TEST_PASS} || ${TEST_FAIL}

# F7 G8 + decision D1 (collision-stability): a,a,a_2 -> a,a_3,a_2. The synthesized name
# skips past the user's explicit a_2 (left intact); all three output headers are unique.
test-sql-dupcol-collide: ${BUILD_DIR}/bin/zsv_sql${EXE}
	@${TEST_INIT}
	@printf 'a,a,a_2\n1,2,3\n' > ${TMP_DIR}/$@.csv
	@${PREFIX} $< ${TMP_DIR}/$@.csv 'select * from data' > ${TMP_DIR}/$@.out 2> ${TMP_DIR}/$@.err; \
	  rc=$$?; h=$$(sed -n '1p' ${TMP_DIR}/$@.out | ${STRIP_CR}); \
	  uq=$$(printf '%s' "$$h" | tr ',' '\n' | sort -u | grep -c .); \
	  [ "$$rc" = "0" ] && [ "$$h" = "a,a_3,a_2" ] && [ "$$uq" = "3" ] && ${TEST_PASS} || ${TEST_FAIL}

# A name in the file is kept wherever it comes, and suffixes skip it
test-sql-dupcol-order: ${BUILD_DIR}/bin/zsv_sql${EXE}
	@${TEST_INIT}
	@printf 'a,a,a_2,a,A,a_2\n1,2,3,4,5,6\n' > ${TMP_DIR}/$@.csv
	@h=$$(${PREFIX} $< ${TMP_DIR}/$@.csv 'select * from data' 2>/dev/null | sed -n '1p' | ${STRIP_CR}); \
	  [ "$$h" = "a,a_3,a_2,a_4,A_5,a_2_2" ] && ${TEST_PASS} || ${TEST_FAIL}

# F7 G9: case-insensitive duplicate (BV_NUM/bv_num) is auto-fixed -> exit 0, 2 columns.
test-sql-dupcol-caseins: ${BUILD_DIR}/bin/zsv_sql${EXE}
	@${TEST_INIT}
	@printf 'BV_NUM,bv_num\n1,2\n' > ${TMP_DIR}/$@.csv
	@${PREFIX} $< ${TMP_DIR}/$@.csv 'select * from data' > ${TMP_DIR}/$@.out 2> ${TMP_DIR}/$@.err; \
	  rc=$$?; h=$$(sed -n '1p' ${TMP_DIR}/$@.out | ${STRIP_CR}); \
	  tot=$$(printf '%s' "$$h" | tr ',' '\n' | grep -c .); \
	  [ "$$rc" = "0" ] && [ "$$tot" = "2" ] && ${TEST_PASS} || ${TEST_FAIL}

# F7 G6 (guard, no false positive): a file with no duplicates exits 0 with NO summary line.
test-sql-dupcol-nodup: ${BUILD_DIR}/bin/zsv_sql${EXE}
	@${TEST_INIT}
	@printf 'a,b,c\n1,2,3\n' > ${TMP_DIR}/$@.csv
	@${PREFIX} $< ${TMP_DIR}/$@.csv 'select * from data' > ${TMP_DIR}/$@.out 2> ${TMP_DIR}/$@.err; \
	  rc=$$?; n=$$(grep -c -i 'auto-renamed' ${TMP_DIR}/$@.err); \
	  [ "$$rc" = "0" ] && [ "$$n" = "0" ] && ${TEST_PASS} || ${TEST_FAIL}

# A failed query exits nonzero (not by signal) and reports why on stderr.
# Each error case reruns under ${PREFIX}, so LEAKS=1 leak-checks the error path.

# a prepare failure reports SQLite's specific message
test-sql-err-prepare: ${BUILD_DIR}/bin/zsv_sql${EXE}
	@${TEST_INIT}
	@printf 'a,b\n1,x\n' > ${TMP_DIR}/$@.csv
	@${RC_PREFIX} $< ${TMP_DIR}/$@.csv 'select nosuchcol from data' > ${TMP_DIR}/$@.out 2> ${TMP_DIR}/$@.err; rc=$$?; \
	  grep -q 'no such column: nosuchcol' ${TMP_DIR}/$@.err && ${EXIT_GRACEFUL_FAIL} && ! [ -s ${TMP_DIR}/$@.out ] \
	  && ${TEST_PASS} || ${TEST_FAIL}
	@(${PREFIX} $< ${TMP_DIR}/$@.csv 'select nosuchcol from data' 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.leakchk.out) || true

# A join, or a correlated subquery, that scans a csv table once per outer row copies the columns it uses to a
# temporary SQLite table once those scans have parsed 8 times the file, and looks the rows up there from then on.

SQL_CACHE_FIXTURES=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv ${TMP_DIR}/sql-cache-d3.csv \
  ${TMP_DIR}/sql-cache-t1.csv ${TMP_DIR}/sql-cache-t2.csv ${TMP_DIR}/sql-cache-numl.csv \
  ${TMP_DIR}/sql-cache-num.csv ${TMP_DIR}/sql-cache-numo.csv ${TMP_DIR}/sql-cache-ea.csv \
  ${TMP_DIR}/sql-cache-eb.csv ${TMP_DIR}/sql-cache-short.csv ${TMP_DIR}/sql-cache-short2.csv \
  ${TMP_DIR}/sql-cache-case.csv ${TMP_DIR}/sql-cache-case2.csv ${TMP_DIR}/sql-cache-wide.csv \
  ${TMP_DIR}/sql-cache-quarter.csv ${TMP_DIR}/sql-cache-longp.csv ${TMP_DIR}/sql-cache-like-long.sql \
  ${TMP_DIR}/sql-cache-lim.csv ${TMP_DIR}/sql-cache-hash.csv ${TMP_DIR}/sql-cache-big.csv \
  ${TMP_DIR}/sql-cache-limit.csv ${TMP_DIR}/sql-cache-pad190.csv ${TMP_DIR}/sql-cache-pad290.csv

# k repeats 3 times in 30 rows; n is the row number
${TMP_DIR}/sql-cache-d1.csv:
	@mkdir -p ${TMP_DIR}
	@awk 'BEGIN{print "k,n,v"; for(i=0;i<30;i++) printf "k%02d,%d,a%d\n", i%10, i, i%7}' > $@

# k, j and cat repeat; id is the row number
${TMP_DIR}/sql-cache-d2.csv:
	@mkdir -p ${TMP_DIR}
	@awk 'BEGIN{print "k,m,w,j,cat,id"; for(i=0;i<40;i++) printf "k%02d,%d,w%d,j%d,c%d,%d\n", i%13, i%5, i, i%6, i%3, i}' > $@

${TMP_DIR}/sql-cache-d3.csv:
	@mkdir -p ${TMP_DIR}
	@awk 'BEGIN{print "id,j,z"; for(i=0;i<25;i++) printf "%d,j%d,z%d\n", i*2, i%8, i}' > $@

# id is unique in t1 and repeats in t2
${TMP_DIR}/sql-cache-t1.csv:
	@mkdir -p ${TMP_DIR}
	@awk 'BEGIN{print "id,g,h,x"; split("a b c a d e", G, " "); for(i=1;i<=24;i++) printf "%d,%s,%s,x%d\n", i, G[i%6+1], (i%5==0 ? "zz" : "h" i%4), i}' > $@

${TMP_DIR}/sql-cache-t2.csv:
	@mkdir -p ${TMP_DIR}
	@awk 'BEGIN{print "id,g,y"; split("a b c f", G, " "); for(i=1;i<=18;i++) printf "%d,%s,y%d\n", (i%12)+1, G[i%4+1], i}' > $@

# text that is equal only as numbers
${TMP_DIR}/sql-cache-numl.csv:
	@mkdir -p ${TMP_DIR}
	@printf 'k\n05\n5\nabc\n2.0\n' > $@

${TMP_DIR}/sql-cache-num.csv:
	@mkdir -p ${TMP_DIR}
	@printf 'k,w\n5,w1\n05,w2\n5.0,w3\n" 5",w4\n5e0,w5\n0x5,w6\n+5,w7\nabc,w8\n2,w9\n2.0,w10\n' > $@

${TMP_DIR}/sql-cache-numo.csv:
	@mkdir -p ${TMP_DIR}
	@awk 'BEGIN{print "k,n"; split("5 05 5.0 7 abc 2 2.0 1e20 -0.0 0 10 11 12 13 14 15", K, " "); for(i=1;i<=16;i++) printf "%s,%d\n", K[i], i}' > $@

# abs() of row 11's n raises "integer overflow"
${TMP_DIR}/sql-cache-ea.csv:
	@mkdir -p ${TMP_DIR}
	@awk 'BEGIN{print "k,n"; for(i=1;i<=12;i++) printf "%d,%s\n", i, (i==11 ? "-9223372036854775808" : "0")}' > $@

${TMP_DIR}/sql-cache-eb.csv:
	@mkdir -p ${TMP_DIR}
	@awk 'BEGIN{print "k,m,z"; for(i=1;i<=12;i++) printf "%d,%d,0\n", (i%4)*3+1, i}' > $@

# rows that end early (their missing cells are NULL), and empty cells
${TMP_DIR}/sql-cache-short.csv:
	@mkdir -p ${TMP_DIR}
	@printf 'k,v,u\na,1,p\nb\n,3,q\nc,4\n"",5,r\na,6,\n"b",7,s\nd,"8,8",t\na\n,10,u\ne,11,v\nb,12,w\n' > $@

${TMP_DIR}/sql-cache-short2.csv:
	@mkdir -p ${TMP_DIR}
	@printf 'k,w\na,p\n,q\nb,\nx\nc,C\na,\n"",r\nd,t\nb,w\ne,v\nf,p\ng,q\nh,x\n' > $@

${TMP_DIR}/sql-cache-case.csv:
	@mkdir -p ${TMP_DIR}
	@printf 'k,v\nabc,1\nABC,2\nAbc,3\n"abc ",4\nxyz,5\nXYZ,6\n"xyz  ",7\nq,8\nQ,9\nabc,10\nr,11\ns,12\n' > $@

${TMP_DIR}/sql-cache-case2.csv:
	@mkdir -p ${TMP_DIR}
	@printf 'k,w\nabc,x1\nABC,x2\n"abc ",x3\nXYZ,x4\nq,x5\nt,x6\nu,x7\nv,x8\nw,x9\n' > $@

# 70 columns: sqlite3_index_info.colUsed has one bit for every column from 63 up
${TMP_DIR}/sql-cache-wide.csv:
	@mkdir -p ${TMP_DIR}
	@awk 'BEGIN{for(c=0;c<70;c++) printf "%sc%d", (c ? "," : ""), c; print ""; for(i=0;i<20;i++){ for(c=0;c<70;c++) printf "%s%s", (c ? "," : ""), (c==0 ? "k" i%5 : (c==65 ? "w" i%10 : "r" i "c" c)); print ""}}' > $@

# each k is in a quarter of the rows
${TMP_DIR}/sql-cache-quarter.csv:
	@mkdir -p ${TMP_DIR}
	@awk 'BEGIN{print "k,n"; for(i=0;i<16;i++) printf "k%d,%d\n", i%4, i}' > $@

# a pattern longer than SQLite's limit of 50000 bytes, in a cell and in a statement
${TMP_DIR}/sql-cache-longp.csv:
	@mkdir -p ${TMP_DIR}
	@awk 'BEGIN{print "k,p"; printf "1,"; for(i=0;i<50001;i++) printf "x"; print ""; print "2,y"}' > $@

${TMP_DIR}/sql-cache-like-long.sql:
	@mkdir -p ${TMP_DIR}
	@awk 'BEGIN{printf "select a.k, b.k from data a join data2 b on b.m like \047"; for(i=0;i<50001;i++) printf "x"; print "\047 and b.k = a.k || \047x\047"}' > $@

# the copy and the index of b fit the limit, and the index of c does not: c reads the file, and b keeps its lookups
${TMP_DIR}/sql-cache-lim.csv:
	@mkdir -p ${TMP_DIR}
	@awk 'BEGIN{print "k,g,i"; for(i=0;i<600;i++) printf "k%d,g%d,%d\n", i%200, i%150, i}' > $@

# two values with the same length and the same hash (FNV-1a, 32 bits)
${TMP_DIR}/sql-cache-hash.csv:
	@mkdir -p ${TMP_DIR}
	@awk 'BEGIN{print "k,v"; for(i=1;i<=12;i++) printf "%s,%d\n", (i%6==1 ? "declinate" : (i%6==2 ? "macallums" : "k" i)), i}' > $@

# 40000 rows, over 1 MiB
${TMP_DIR}/sql-cache-big.csv:
	@mkdir -p ${TMP_DIR}
	@awk 'BEGIN{print "id,m,pad"; for(i=0;i<40000;i++) printf "%d,%d,padding text %07d\n", i, i%5, i}' > $@

# 100000 rows: a copy of them outgrows SQLite's page cache of 2000 KiB, and is written to a file while it is built
${TMP_DIR}/sql-cache-limit.csv:
	@mkdir -p ${TMP_DIR}
	@awk 'BEGIN{print "id,pad"; for(i=0;i<100000;i++) printf "%d,padding text %07d\n", i, i}' > $@

# 1.2 MB each, in rows of under and over 256 bytes: a copy fits the page cache, and so does a copy with an index
# of its key, but not a copy with an index of every column
${TMP_DIR}/sql-cache-pad190.csv:
	@mkdir -p ${TMP_DIR}
	@awk 'BEGIN{print "id,pad"; p = sprintf("%190s", ""); gsub(/ /, "x", p); for(i=0;i<6000;i++) printf "%d,%s%05d\n", i, p, i}' > $@

${TMP_DIR}/sql-cache-pad290.csv:
	@mkdir -p ${TMP_DIR}
	@awk 'BEGIN{print "id,pad"; p = sprintf("%290s", ""); gsub(/ /, "x", p); for(i=0;i<4000;i++) printf "%d,%s%05d\n", i, p, i}' > $@

SQL_CACHE_TESTS=test-sql-cache-join test-sql-cache-schema-name test-sql-cache-self-limit \
  test-sql-cache-chain-limit test-sql-cache-chain-order test-sql-cache-left-join \
  test-sql-cache-third-table-inner test-sql-cache-third-table-middle test-sql-cache-same-alias \
  test-sql-cache-numeric-cast test-sql-cache-integer-key test-sql-cache-error-skipped-row \
  test-sql-cache-error-in-value test-sql-cache-error-in-subquery test-sql-cache-error-outer-term \
  test-sql-cache-in-list test-sql-cache-in-column test-sql-cache-same-column-or test-sql-cache-nocase \
  test-sql-cache-rtrim test-sql-cache-null-keys test-sql-cache-null-keys-is test-sql-cache-missing-cells \
  test-sql-cache-two-keys test-sql-cache-correlated test-sql-cache-not-exists test-sql-cache-short-limit \
  test-sql-cache-exists-early-exit test-sql-cache-low-selectivity test-sql-cache-quarter-of-rows \
  test-sql-cache-recursive test-sql-cache-plan-guard test-sql-cache-plan-guard-same-alias test-sql-cache-memory \
  test-sql-cache-join-memory-0 test-sql-cache-wide test-sql-cache-warn-fast test-sql-cache-warn-rows test-sql-cache-warn-bytes
SQL_CACHE_POINT_TESTS=test-sql-cache-numeric-subquery test-sql-cache-blob-value test-sql-cache-null-value \
  test-sql-cache-like-escape test-sql-cache-like-pattern-column test-sql-cache-like-pattern-long \
  test-sql-cache-like test-sql-cache-number-with-text test-sql-cache-memory-limit-index test-sql-cache-repeat \
  test-sql-cache-repeat-two-keys test-sql-cache-repeat-full test-sql-cache-repeat-restart \
  test-sql-cache-repeat-hash test-sql-cache-repeat-incomplete test-sql-cache-number-no-conversion \
  test-sql-cache-build-fails test-sql-cache-index-fails test-sql-cache-read-fails \
  test-sql-cache-read-fails-mid-scan test-sql-cache-read-fails-later test-sql-cache-stale-columns \
  test-sql-cache-memory-limit test-sql-cache-warn test-sql-cache-warn-join test-sql-cache-warn-short-loop \
  test-sql-cache-warn-once test-sql-cache-warn-not-constrained test-sql-cache-warn-separate-scans
SQL_CACHE_LIMIT_TESTS=test-sql-cache-file-size-limit test-sql-cache-file-size-limit-index \
  test-sql-cache-file-size-limit-long-rows test-sql-cache-file-size-limit-output \
  test-sql-cache-file-size-limit-memory

# the inner table of a join is copied after 8 scans of its file, and the rest are lookups
test-sql-cache-join: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv
test-sql-cache-join: SQL_CACHE_SQL=select a.k, a.n, b.w from data a join data2 b on a.k = b.k
test-sql-cache-join: SQL_CACHE_REPORT=data2: file scans 9, rows cached 40, lookups 22, repeated 12;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# a table named with its schema
test-sql-cache-schema-name: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv
test-sql-cache-schema-name: SQL_CACHE_SQL=select a.k, main.data2.w from data a join main.data2 on a.k = main.data2.k
test-sql-cache-schema-name: SQL_CACHE_REPORT=data2: file scans 9, rows cached 40, lookups 22, repeated 12;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# LIMIT without ORDER BY returns the rows that a scan of the file returns first
test-sql-cache-self-limit: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv
test-sql-cache-self-limit: SQL_CACHE_SQL=select a.n, b.n from data a join data b on a.k = b.k limit 20 offset 13
test-sql-cache-self-limit: SQL_CACHE_REPORT=data: file scans 10, rows cached 30, lookups 3, repeated 0;

test-sql-cache-chain-limit: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv ${TMP_DIR}/sql-cache-d3.csv
test-sql-cache-chain-limit: SQL_CACHE_SQL=select a.v, b.w, c.z from data a, data2 b, data3 c where a.k = b.k and b.j = c.j limit 170
test-sql-cache-chain-limit: SQL_CACHE_REPORT=data3: file scans 9, rows cached 25, lookups 46, repeated 40;data2: file scans 9, rows cached 40, lookups 10, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# the FROM clause lists the tables in another order than the join runs them
test-sql-cache-chain-order: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv ${TMP_DIR}/sql-cache-d3.csv
test-sql-cache-chain-order: SQL_CACHE_SQL=select a.v, b.w, c.z from data3 c, data2 b, data a where a.k = b.k and b.j = c.j limit 170
test-sql-cache-chain-order: SQL_CACHE_REPORT=data3: file scans 1, rows cached 0, lookups 0, repeated 0;data2: file scans 9, rows cached 40, lookups 5, repeated 0;data: file scans 9, rows cached 30, lookups 65, repeated 52;

test-sql-cache-left-join: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv
test-sql-cache-left-join: SQL_CACHE_SQL=select a.k, b.w from data a left join data2 b on a.k = b.k and b.cat = 'c2' limit 25
test-sql-cache-left-join: SQL_CACHE_REPORT=data2: file scans 9, rows cached 40, lookups 17, repeated 7;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# a third table that the join scans in full: SQLite keeps the order of the FROM clause, with the lookup in the
# middle loop or in the inner one
test-sql-cache-third-table-inner: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv ${TMP_DIR}/sql-cache-d3.csv
test-sql-cache-third-table-inner: SQL_CACHE_SQL=select count(*), max(b.w), min(c.z) from data a, data2 b, data3 c where b.k = a.k
test-sql-cache-third-table-inner: SQL_CACHE_REPORT=data3: file scans 93, rows cached 0, lookups 0, repeated 0;data2: file scans 9, rows cached 40, lookups 22, repeated 12;data: file scans 1, rows cached 0, lookups 0, repeated 0;

test-sql-cache-third-table-middle: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv ${TMP_DIR}/sql-cache-d3.csv
test-sql-cache-third-table-middle: SQL_CACHE_SQL=select count(*), max(b.w), min(c.z) from data a, data3 c, data2 b where b.k = a.k
test-sql-cache-third-table-middle: SQL_CACHE_REPORT=data3: file scans 30, rows cached 0, lookups 0, repeated 0;data2: file scans 9, rows cached 40, lookups 742, repeated 732;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# two tables of the plan have the same alias
test-sql-cache-same-alias: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-t1.csv ${TMP_DIR}/sql-cache-t2.csv
test-sql-cache-same-alias: SQL_CACHE_SQL=select a.x, b.x, c.y from data a, (select * from data a where a.h <> 'zz') b, data2 c where a.id = b.id and b.g = c.g limit 30
test-sql-cache-same-alias: SQL_CACHE_REPORT=data2: file scans 8, rows cached 0, lookups 0, repeated 0;data: file scans 10, rows cached 24, lookups 1, repeated 0;

# a subquery column with INTEGER affinity: '05' equals '5', which a lookup by text would miss
test-sql-cache-numeric-subquery: SQL_CACHE_POINTS=--test-csv-cache e
test-sql-cache-numeric-subquery: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-numl.csv ${TMP_DIR}/sql-cache-num.csv
test-sql-cache-numeric-subquery: SQL_CACHE_SQL=select s.n, typeof(s.n), b.k, b.w from (select cast(k as integer) as n from data where 0 union all select k from data) s left join data2 b on b.k = s.n
test-sql-cache-numeric-subquery: SQL_CACHE_REPORT=data2: file scans 4, rows cached 0, lookups 0, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

test-sql-cache-numeric-cast: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-numo.csv ${TMP_DIR}/sql-cache-num.csv
test-sql-cache-numeric-cast: SQL_CACHE_SQL=select a.k, a.n, b.k, b.w from data a left join data2 b on b.k = cast(a.k as integer)
test-sql-cache-numeric-cast: SQL_CACHE_REPORT=data2: file scans 16, rows cached 0, lookups 0, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# an integer compared as text is looked up by its text
test-sql-cache-integer-key: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv
test-sql-cache-integer-key: SQL_CACHE_SQL=select a.n, b.id, b.w from data a join data2 b on b.id = length(a.k) + 7 * (a.n % 4)
test-sql-cache-integer-key: SQL_CACHE_REPORT=data2: file scans 9, rows cached 40, lookups 22, repeated 18;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# a blob equals no cell, though cells have its bytes
test-sql-cache-blob-value: SQL_CACHE_POINTS=--test-csv-cache e
test-sql-cache-blob-value: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-numo.csv ${TMP_DIR}/sql-cache-num.csv
test-sql-cache-blob-value: SQL_CACHE_SQL=select a.k, a.n, b.k, b.w from data a left join data2 b on b.k = cast(a.k as blob)
test-sql-cache-blob-value: SQL_CACHE_REPORT=data2: file scans 1, rows cached 10, lookups 16, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

test-sql-cache-null-value: SQL_CACHE_POINTS=--test-csv-cache e
test-sql-cache-null-value: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-numo.csv ${TMP_DIR}/sql-cache-num.csv
test-sql-cache-null-value: SQL_CACHE_SQL=select a.k, a.n, b.k, b.w from data a left join data2 b on b.k = nullif(a.k, '5')
test-sql-cache-null-value: SQL_CACHE_REPORT=data2: file scans 1, rows cached 10, lookups 16, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# abs() raises an error on a row that a lookup would skip, and in a value that a lookup would take
test-sql-cache-error-skipped-row: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-ea.csv ${TMP_DIR}/sql-cache-eb.csv
test-sql-cache-error-skipped-row: SQL_CACHE_SQL=select a.k, b.k from data a join data2 b on abs(cast(a.n as integer) + cast(b.z as integer)) >= 0 and b.k = a.k
test-sql-cache-error-skipped-row: SQL_CACHE_RC=1
test-sql-cache-error-skipped-row: SQL_CACHE_REPORT=data2: file scans 11, rows cached 0, lookups 0, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

test-sql-cache-error-in-value: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-ea.csv ${TMP_DIR}/sql-cache-eb.csv
test-sql-cache-error-in-value: SQL_CACHE_SQL=select a.k, b.k from data a left join data2 b on b.m = 'zzz' and b.k = abs(cast(a.n as integer))
test-sql-cache-error-in-value: SQL_CACHE_REPORT=data2: file scans 12, rows cached 0, lookups 0, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

test-sql-cache-error-in-subquery: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-ea.csv ${TMP_DIR}/sql-cache-eb.csv
test-sql-cache-error-in-subquery: SQL_CACHE_SQL=select a.k, b.k from data a left join data2 b on b.m = 'zzz' and b.k = (select abs(cast(a.n as integer)))
test-sql-cache-error-in-subquery: SQL_CACHE_REPORT=data2: file scans 12, rows cached 0, lookups 0, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

test-sql-cache-error-outer-term: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-ea.csv ${TMP_DIR}/sql-cache-eb.csv
test-sql-cache-error-outer-term: SQL_CACHE_SQL=select a.k, (select count(*) from data2 b where b.k = a.k and abs(cast(a.n as integer)) >= 0) c from data a
test-sql-cache-error-outer-term: SQL_CACHE_RC=1
test-sql-cache-error-outer-term: SQL_CACHE_REPORT=data2: file scans 10, rows cached 0, lookups 0, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# LIKE raises an error for an ESCAPE that is not one character and for a pattern over 50000 bytes, so only
# one with a literal pattern within that length, and no ESCAPE, lets its table use lookups
test-sql-cache-like-escape: SQL_CACHE_POINTS=--test-csv-cache e
test-sql-cache-like-escape: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-ea.csv ${TMP_DIR}/sql-cache-eb.csv
test-sql-cache-like-escape: SQL_CACHE_SQL=select a.k, b.k, b.m from data a join data2 b on b.k = a.k and b.m like '1%' escape '!'
test-sql-cache-like-escape: SQL_CACHE_REPORT=data2: file scans 12, rows cached 0, lookups 0, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

test-sql-cache-like-pattern-column: SQL_CACHE_POINTS=--test-csv-cache e
test-sql-cache-like-pattern-column: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-longp.csv ${TMP_DIR}/sql-cache-eb.csv
test-sql-cache-like-pattern-column: SQL_CACHE_SQL=select a.k, b.k from data a join data2 b on b.m like a.p and b.k = a.k || 'x'
test-sql-cache-like-pattern-column: SQL_CACHE_RC=1
test-sql-cache-like-pattern-column: SQL_CACHE_REPORT=data2: file scans 1, rows cached 0, lookups 0, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

test-sql-cache-like-pattern-long: SQL_CACHE_POINTS=--test-csv-cache e
test-sql-cache-like-pattern-long: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-ea.csv ${TMP_DIR}/sql-cache-eb.csv
test-sql-cache-like-pattern-long: SQL_CACHE_SQL=@${TMP_DIR}/sql-cache-like-long.sql
test-sql-cache-like-pattern-long: SQL_CACHE_RC=1
test-sql-cache-like-pattern-long: SQL_CACHE_REPORT=data2: file scans 1, rows cached 0, lookups 0, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

test-sql-cache-like: SQL_CACHE_POINTS=--test-csv-cache e
test-sql-cache-like: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-ea.csv ${TMP_DIR}/sql-cache-eb.csv
test-sql-cache-like: SQL_CACHE_SQL=select a.k, b.k, b.m from data a join data2 b on b.k = a.k and b.m like '1%'
test-sql-cache-like: SQL_CACHE_REPORT=data2: file scans 1, rows cached 12, lookups 12, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# SQLite runs one scan per value of an IN list, in the order of the list
test-sql-cache-in-list: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-numo.csv ${TMP_DIR}/sql-cache-num.csv
test-sql-cache-in-list: SQL_CACHE_SQL=select a.k, b.k, b.w from data a left join data2 b on b.k in ('abc', a.k, '5.0', '2')
test-sql-cache-in-list: SQL_CACHE_REPORT=data2: file scans 16, rows cached 0, lookups 0, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

test-sql-cache-in-column: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-numo.csv ${TMP_DIR}/sql-cache-num.csv
test-sql-cache-in-column: SQL_CACHE_SQL=select a.k, b.k, b.w from data a left join data2 b on b.k in (a.k)
test-sql-cache-in-column: SQL_CACHE_REPORT=data2: file scans 16, rows cached 0, lookups 0, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

test-sql-cache-same-column-or: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-numo.csv ${TMP_DIR}/sql-cache-num.csv
test-sql-cache-same-column-or: SQL_CACHE_SQL=select a.k, b.k, b.w from data a left join data2 b on b.k = a.k or b.k = '2'
test-sql-cache-same-column-or: SQL_CACHE_REPORT=data2: file scans 16, rows cached 0, lookups 0, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

test-sql-cache-nocase: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-case.csv ${TMP_DIR}/sql-cache-case2.csv
test-sql-cache-nocase: SQL_CACHE_SQL=select a.k, a.v, b.k, b.w from data a join data2 b on b.k = a.k collate nocase
test-sql-cache-nocase: SQL_CACHE_REPORT=data2: file scans 12, rows cached 0, lookups 0, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

test-sql-cache-rtrim: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-case.csv ${TMP_DIR}/sql-cache-case2.csv
test-sql-cache-rtrim: SQL_CACHE_SQL=select a.k, a.v, b.k, b.w from data a join data2 b on b.k collate rtrim = a.k
test-sql-cache-rtrim: SQL_CACHE_REPORT=data2: file scans 12, rows cached 0, lookups 0, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# a NULL key matches no row, an empty one matches the empty cells
test-sql-cache-null-keys: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-short.csv ${TMP_DIR}/sql-cache-short2.csv
test-sql-cache-null-keys: SQL_CACHE_SQL=select a.k, a.v, a.u, b.k, b.w from data a left join data2 b on b.w = a.u
test-sql-cache-null-keys: SQL_CACHE_REPORT=data2: file scans 9, rows cached 13, lookups 4, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

test-sql-cache-null-keys-is: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-short.csv ${TMP_DIR}/sql-cache-short2.csv
test-sql-cache-null-keys-is: SQL_CACHE_SQL=select a.k, a.v, a.u, b.k, b.w from data a left join data2 b on b.w is a.u
test-sql-cache-null-keys-is: SQL_CACHE_REPORT=data2: file scans 12, rows cached 0, lookups 0, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

test-sql-cache-missing-cells: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-short.csv
test-sql-cache-missing-cells: SQL_CACHE_SQL=select a.rowid, b.rowid, b.v, typeof(b.v), typeof(b.u) from data a join data b on a.k = b.k
test-sql-cache-missing-cells: SQL_CACHE_REPORT=data: file scans 10, rows cached 12, lookups 4, repeated 0;

test-sql-cache-two-keys: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-short.csv
test-sql-cache-two-keys: SQL_CACHE_SQL=select a.rowid, b.rowid, a.k, b.v from data a left join data b on a.k = b.k and a.u = b.u
test-sql-cache-two-keys: SQL_CACHE_REPORT=data: file scans 10, rows cached 12, lookups 4, repeated 0;

test-sql-cache-correlated: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv
test-sql-cache-correlated: SQL_CACHE_SQL=select a.k, (select count(*) from data2 b where b.k = a.k) c, (select max(b.w) from data2 b where b.k = a.k and b.cat = 'c1') m from data a
test-sql-cache-correlated: SQL_CACHE_REPORT=data2: file scans 17, rows cached 40, lookups 44, repeated 24;data: file scans 1, rows cached 0, lookups 0, repeated 0;

test-sql-cache-not-exists: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv
test-sql-cache-not-exists: SQL_CACHE_SQL=select a.k from data a where not exists (select 1 from data2 b where b.k = a.k and b.m = '2')
test-sql-cache-not-exists: SQL_CACHE_REPORT=data2: file scans 13, rows cached 40, lookups 18, repeated 3;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# scans that stop early count only what they read: nothing is copied
test-sql-cache-short-limit: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv
test-sql-cache-short-limit: SQL_CACHE_SQL=select a.n, b.n from data a join data b on a.k = b.k limit 5
test-sql-cache-short-limit: SQL_CACHE_REPORT=data: file scans 3, rows cached 0, lookups 0, repeated 0;

test-sql-cache-exists-early-exit: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv
test-sql-cache-exists-early-exit: SQL_CACHE_SQL=select a.k from data a where exists (select 1 from data2 b where b.cat = 'c' || (a.n % 3))
test-sql-cache-exists-early-exit: SQL_CACHE_REPORT=data2: file scans 30, rows cached 0, lookups 0, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# after 4 lookups that return over a quarter of the rows, the scans read the file again
test-sql-cache-low-selectivity: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv
test-sql-cache-low-selectivity: SQL_CACHE_SQL=select a.k, a.v, b.w from data a join data2 b on b.cat = 'c' || (a.n % 3)
test-sql-cache-low-selectivity: SQL_CACHE_REPORT=data2: file scans 27, rows cached 40, lookups 4, repeated 1;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# lookups that return exactly a quarter of the rows continue
test-sql-cache-quarter-of-rows: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-quarter.csv
test-sql-cache-quarter-of-rows: SQL_CACHE_SQL=select a.n, b.n from data a join data b on a.k = b.k
test-sql-cache-quarter-of-rows: SQL_CACHE_REPORT=data: file scans 10, rows cached 16, lookups 8, repeated 4;

# a recursive step scans the table once per row of the queue
test-sql-cache-recursive: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv
test-sql-cache-recursive: SQL_CACHE_SQL=select * from (with recursive r(i, w) as (select 0, '' union all select i + 1, b.w from r, data2 b where b.id = r.i and r.i < 20) select * from r)
test-sql-cache-recursive: SQL_CACHE_REPORT=data2: file scans 21, rows cached 0, lookups 0, repeated 0;data: file scans 0, rows cached 0, lookups 0, repeated 0;

# with lookups the planner would run this join in another order, so it runs without them. In the second
# statement the two orders have the same EXPLAIN QUERY PLAN rows, and differ in which data2 scan is innermost
test-sql-cache-plan-guard: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv
test-sql-cache-plan-guard: SQL_CACHE_SQL=select a.k, a.cnt, b.n, c.w from (select k, count(*) cnt from data group by k) a cross join data b, data2 c where a.cnt = c.m limit 30
test-sql-cache-plan-guard: SQL_CACHE_REPORT=csv lookups off: the query plan differs with them;data2: file scans 1, rows cached 0, lookups 0, repeated 0;data: file scans 5, rows cached 0, lookups 0, repeated 0;

test-sql-cache-plan-guard-same-alias: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv
test-sql-cache-plan-guard-same-alias: SQL_CACHE_SQL=select a.cnt, b.w, c.w, d.w, e.w, f.w from (select k, count(*) cnt from data group by k) a, (select * from data2 x) b, (select * from data2 x) c, (select * from data2 x) d, (select * from data2 x) e, (select * from data2 x) f where c.k = b.k limit 30
test-sql-cache-plan-guard-same-alias: SQL_CACHE_REPORT=csv lookups off: the query plan differs with them;data2: file scans 5, rows cached 0, lookups 0, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# --memory keeps the copy in memory
test-sql-cache-memory: SQL_CACHE_ARGS=--memory ${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv
test-sql-cache-memory: SQL_CACHE_SQL=select a.k, a.n, b.w from data a join data2 b on a.k = b.k
test-sql-cache-memory: SQL_CACHE_REPORT=data2: file scans 9, rows cached 40, lookups 22, repeated 12;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# a number that has a text form as well, from replace(): it compares as a number, and none equals a cell
test-sql-cache-number-with-text: SQL_CACHE_POINTS=--test-csv-cache e
test-sql-cache-number-with-text: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-num.csv ${TMP_DIR}/sql-cache-num.csv
test-sql-cache-number-with-text: SQL_CACHE_SQL=select s.n, typeof(s.n), b.k, b.w from (select replace(cast(k as integer), '', '') as n from data limit 100) s left join data2 b on b.k = s.n
test-sql-cache-number-with-text: SQL_CACHE_REPORT=data2: file scans 1, rows cached 10, lookups 10, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# --join-memory 0 keeps no rows, and the copy, in a file, is still used
test-sql-cache-join-memory-0: SQL_CACHE_ARGS=--join-memory 0 ${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv
test-sql-cache-join-memory-0: SQL_CACHE_SQL=select a.k, a.n, b.w from data a join data2 b on a.k = b.k
test-sql-cache-join-memory-0: SQL_CACHE_REPORT=data2: file scans 9, rows cached 40, lookups 22, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

test-sql-cache-memory-limit-index: SQL_CACHE_POINTS=--test-csv-cache e
test-sql-cache-memory-limit-index: SQL_CACHE_ARGS=--join-memory 92K --memory ${TMP_DIR}/sql-cache-lim.csv
test-sql-cache-memory-limit-index: SQL_CACHE_SQL=select count(*), max(c.i) from data a join data b on b.k = a.k join data c on c.g = b.g
test-sql-cache-memory-limit-index: SQL_CACHE_REPORT=data: file scans 1802, rows cached 600, lookups 600, repeated 400;

# the rows of a lookup are kept for later scans with the same values: a value with no row, NULL cells, two keys
test-sql-cache-repeat: SQL_CACHE_POINTS=--test-csv-cache e
test-sql-cache-repeat: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-short.csv ${TMP_DIR}/sql-cache-short2.csv
test-sql-cache-repeat: SQL_CACHE_SQL=select a.rowid, b.rowid, b.k, b.v, typeof(b.v), typeof(b.u) from data a, data2 c left join data b on b.k = a.k
test-sql-cache-repeat: SQL_CACHE_REPORT=data2: file scans 12, rows cached 0, lookups 0, repeated 0;data: file scans 2, rows cached 12, lookups 156, repeated 150;

test-sql-cache-repeat-two-keys: SQL_CACHE_POINTS=--test-csv-cache e
test-sql-cache-repeat-two-keys: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv
test-sql-cache-repeat-two-keys: SQL_CACHE_SQL=select a.n, b.id, b.w from data a, data c join data2 b on b.k = a.k and b.cat = 'c' || (a.n % 3) where c.n < 3
test-sql-cache-repeat-two-keys: SQL_CACHE_REPORT=data2: file scans 1, rows cached 40, lookups 690, repeated 660;data: file scans 31, rows cached 0, lookups 0, repeated 0;

# rows that do not fit are not kept: the store is given up if few values have repeated, and starts again otherwise
test-sql-cache-repeat-full: SQL_CACHE_POINTS=--test-csv-cache e
test-sql-cache-repeat-full: SQL_CACHE_ARGS=--join-memory 1000 ${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv
test-sql-cache-repeat-full: SQL_CACHE_SQL=select a.n, b.id, b.w from data a join data2 b on b.j = 'j' || (case when cast(a.n as integer) < 6 then a.n % 6 else 0 end)
test-sql-cache-repeat-full: SQL_CACHE_REPORT=data2: file scans 1, rows cached 40, lookups 30, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

test-sql-cache-repeat-restart: SQL_CACHE_POINTS=--test-csv-cache e
test-sql-cache-repeat-restart: SQL_CACHE_ARGS=--join-memory 1000 ${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv
test-sql-cache-repeat-restart: SQL_CACHE_SQL=select a.n, b.id, b.w from data a join data2 b on b.j = 'j' || (case when cast(a.n as integer) < 15 then 0 when cast(a.n as integer) < 21 then a.n % 6 else 1 end)
test-sql-cache-repeat-restart: SQL_CACHE_REPORT=data2: file scans 1, rows cached 40, lookups 30, repeated 23;data: file scans 1, rows cached 0, lookups 0, repeated 0;

test-sql-cache-repeat-hash: SQL_CACHE_POINTS=--test-csv-cache e
test-sql-cache-repeat-hash: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-hash.csv
test-sql-cache-repeat-hash: SQL_CACHE_SQL=select a.v, b.k, b.v from data a join data b on b.k = a.k
test-sql-cache-repeat-hash: SQL_CACHE_REPORT=data: file scans 2, rows cached 12, lookups 12, repeated 2;

# the limit ends the scan before the lookup has returned every row, so its rows are not kept
test-sql-cache-repeat-incomplete: SQL_CACHE_POINTS=--test-csv-cache e
test-sql-cache-repeat-incomplete: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv
test-sql-cache-repeat-incomplete: SQL_CACHE_SQL=select a.n, (select b.w from data2 b where b.k = a.k) w from data a
test-sql-cache-repeat-incomplete: SQL_CACHE_REPORT=data2: file scans 1, rows cached 40, lookups 30, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# a subquery column with TEXT affinity that holds numbers: no conversion, so none equals a cell
test-sql-cache-number-no-conversion: SQL_CACHE_POINTS=--test-csv-cache e
test-sql-cache-number-no-conversion: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-num.csv ${TMP_DIR}/sql-cache-num.csv
test-sql-cache-number-no-conversion: SQL_CACHE_SQL=select s.n, typeof(s.n), b.k, b.w from (select k as n from data where 0 union all select cast(k as integer) from data) s left join data2 b on b.k = s.n
test-sql-cache-number-no-conversion: SQL_CACHE_REPORT=data2: file scans 1, rows cached 10, lookups 10, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# columns from 63 up are copied together
test-sql-cache-wide: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-wide.csv ${TMP_DIR}/sql-cache-wide.csv
test-sql-cache-wide: SQL_CACHE_SQL=select a.c0, b.c1, b.c64, b.c69 from data a join data2 b on a.c65 = b.c65 and a.c0 = b.c0
test-sql-cache-wide: SQL_CACHE_REPORT=data2: file scans 9, rows cached 20, lookups 12, repeated 2;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# after the copy, an index or the read of a lookup row fails, the scans read the file
test-sql-cache-build-fails: SQL_CACHE_POINTS=--test-csv-cache eb
test-sql-cache-build-fails: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv
test-sql-cache-build-fails: SQL_CACHE_SQL=select a.k, a.n, b.w from data a join data2 b on a.k = b.k
test-sql-cache-build-fails: SQL_CACHE_REPORT=data2: file scans 30, cache failed (disk I/O error), lookups 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

test-sql-cache-index-fails: SQL_CACHE_POINTS=--test-csv-cache ei
test-sql-cache-index-fails: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv
test-sql-cache-index-fails: SQL_CACHE_SQL=select a.k, a.n, b.w from data a join data2 b on a.k = b.k
test-sql-cache-index-fails: SQL_CACHE_REPORT=data2: file scans 31, cache failed (disk I/O error), lookups 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

test-sql-cache-read-fails: SQL_CACHE_POINTS=--test-csv-cache er1
test-sql-cache-read-fails: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv
test-sql-cache-read-fails: SQL_CACHE_SQL=select a.k, a.n, b.w from data a join data2 b on a.k = b.k
test-sql-cache-read-fails: SQL_CACHE_REPORT=data2: file scans 31, cache failed (disk I/O error), lookups 1;data: file scans 1, rows cached 0, lookups 0, repeated 0;

test-sql-cache-read-fails-mid-scan: SQL_CACHE_POINTS=--test-csv-cache er3
test-sql-cache-read-fails-mid-scan: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv
test-sql-cache-read-fails-mid-scan: SQL_CACHE_SQL=select a.k, a.n, b.w from data a join data2 b on a.k = b.k
test-sql-cache-read-fails-mid-scan: SQL_CACHE_REPORT=data2: file scans 31, cache failed (disk I/O error), lookups 1;data: file scans 1, rows cached 0, lookups 0, repeated 0;

test-sql-cache-read-fails-later: SQL_CACHE_POINTS=--test-csv-cache er30
test-sql-cache-read-fails-later: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv
test-sql-cache-read-fails-later: SQL_CACHE_SQL=select a.k, a.n, b.w from data a join data2 b on a.k = b.k
test-sql-cache-read-fails-later: SQL_CACHE_REPORT=data2: file scans 24, cache failed (disk I/O error), lookups 8;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# the copy lacks a column that a statement prepared after it was built uses
test-sql-cache-stale-columns: SQL_CACHE_POINTS=--test-csv-cache ec
test-sql-cache-stale-columns: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv
test-sql-cache-stale-columns: SQL_CACHE_SQL=select a.k, a.n, b.w from data a join data2 b on a.k = b.k
test-sql-cache-stale-columns: SQL_CACHE_REPORT=data2: file scans 31, rows cached 40, lookups 0, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# a copy that passes the memory limit fails, and the scans read the file
test-sql-cache-memory-limit: SQL_CACHE_POINTS=--test-csv-cache e
test-sql-cache-memory-limit: SQL_CACHE_ARGS=--join-memory 64K --memory ${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-big.csv
test-sql-cache-memory-limit: SQL_CACHE_SQL=select a.n, b.pad from data a join data2 b on b.id = a.n
test-sql-cache-memory-limit: SQL_CACHE_REPORT=data2: file scans 31, cache failed (database or disk is full), lookups 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# a scan that no column = value condition constrains reads the file once per outer row. Once such scans have
# read the file 8 times, and 1 GiB or 10 million rows again after the first, a warning names the table and the
# faster forms. The w test point drops the 1 GiB and the 10 million rows. The subquery runs on a new cursor each time, the join on one cursor
test-sql-cache-warn: SQL_CACHE_POINTS=--test-csv-cache w
test-sql-cache-warn: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv
test-sql-cache-warn: SQL_CACHE_SQL=select a.k, (select count(*) from data2 b where b.m < a.n) c from data a
test-sql-cache-warn: SQL_CACHE_REPORT=Warning: table data2 has been read 8 times, once for each row of an outer query or join.;A join on column = column is faster, and so is a window function such as;  lag(x) over (partition by k order by cast(n as integer));data2: file scans 30, rows cached 0, lookups 0, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

test-sql-cache-warn-join: SQL_CACHE_POINTS=--test-csv-cache w
test-sql-cache-warn-join: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv
test-sql-cache-warn-join: SQL_CACHE_SQL=select count(*), max(b.w) from data a join data2 b on b.m < a.n
test-sql-cache-warn-join: SQL_CACHE_REPORT=Warning: table data2 has been read 8 times, once for each row of an outer query or join.;A join on column = column is faster, and so is a window function such as;  lag(x) over (partition by k order by cast(n as integer));data2: file scans 30, rows cached 0, lookups 0, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# 8 outer rows: a scan with a constraint would not be looking its rows up yet either
test-sql-cache-warn-short-loop: SQL_CACHE_POINTS=--test-csv-cache w
test-sql-cache-warn-short-loop: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv
test-sql-cache-warn-short-loop: SQL_CACHE_SQL=select a.k, (select count(*) from data2 b where b.m < a.n) c from data a where cast(a.n as integer) < 8
test-sql-cache-warn-short-loop: SQL_CACHE_REPORT=data2: file scans 8, rows cached 0, lookups 0, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# the same statement on a file of over 1 MiB, without the test point: 30 scans read far less than 1 GiB and 10 million rows
test-sql-cache-warn-fast: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-big.csv
test-sql-cache-warn-fast: SQL_CACHE_SQL=select a.k, (select count(*) from data2 b where b.m < a.n) c from data a
test-sql-cache-warn-fast: SQL_CACHE_REPORT=data2: file scans 30, rows cached 0, lookups 0, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# 252 scans of it: those after the first read 10 million rows, and still under 1 GiB, before the last one starts
test-sql-cache-warn-rows: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-big.csv ${TMP_DIR}/sql-cache-big.csv
test-sql-cache-warn-rows: SQL_CACHE_SQL=select count(*) from (select 1 from data limit 252) a cross join data2 b
test-sql-cache-warn-rows: SQL_CACHE_REPORT=Warning: table data2 has been read 251 times, once for each row of an outer query or join.;A join on column = column is faster, and so is a window function such as;  lag(x) over (partition by k order by cast(n as integer));data2: file scans 252, rows cached 0, lookups 0, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# longer rows: 1 GiB is read again, in 3.6 million rows
test-sql-cache-warn-bytes: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-pad290.csv ${TMP_DIR}/sql-cache-pad290.csv
test-sql-cache-warn-bytes: SQL_CACHE_SQL=select count(*) from (select 1 from data limit 900) a cross join data2 b
test-sql-cache-warn-bytes: SQL_CACHE_REPORT=Warning: table data2 has been read 894 times, once for each row of an outer query or join.;A join on column = column is faster, and so is a window function such as;  lag(x) over (partition by k order by cast(n as integer));data2: file scans 900, rows cached 0, lookups 0, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# one warning for the statement, though it reads two tables again
test-sql-cache-warn-once: SQL_CACHE_POINTS=--test-csv-cache w
test-sql-cache-warn-once: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv ${TMP_DIR}/sql-cache-d3.csv
test-sql-cache-warn-once: SQL_CACHE_SQL=select a.k, (select count(*) from data2 b where b.m < a.n) c, (select count(*) from data3 c where c.id < a.n) d from data a
test-sql-cache-warn-once: SQL_CACHE_REPORT=Warning: table data2 has been read 8 times, once for each row of an outer query or join.;A join on column = column is faster, and so is a window function such as;  lag(x) over (partition by k order by cast(n as integer));data3: file scans 30, rows cached 0, lookups 0, repeated 0;data2: file scans 30, rows cached 0, lookups 0, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# a scan with a constraint that reads the file, because its lookups return too many rows, does not warn
test-sql-cache-warn-not-constrained: SQL_CACHE_POINTS=--test-csv-cache w
test-sql-cache-warn-not-constrained: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv
test-sql-cache-warn-not-constrained: SQL_CACHE_SQL=select a.k, a.v, b.w from data a join data2 b on b.cat = 'c' || (a.n % 3)
test-sql-cache-warn-not-constrained: SQL_CACHE_REPORT=data2: file scans 27, rows cached 40, lookups 4, repeated 1;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# two scans at two places of a statement, each run 5 times, are not one scan that runs 10 times. Neither has a
# term that compares a column of its table
test-sql-cache-warn-separate-scans: SQL_CACHE_POINTS=--test-csv-cache w
test-sql-cache-warn-separate-scans: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv
test-sql-cache-warn-separate-scans: SQL_CACHE_SQL=select a.n, (select count(*) from data2 b where b.m + 0 < a.n) c, (select count(*) from data2 b where b.m + 0 > a.n) d from data a where cast(a.n as integer) < 5
test-sql-cache-warn-separate-scans: SQL_CACHE_REPORT=data2: file scans 10, rows cached 0, lookups 0, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# under a file size limit (ulimit -f, in blocks of 512 or 1024 bytes) a write of the copy past the limit fails, and
# the scans read the file
test-sql-cache-file-size-limit: SQL_CACHE_ULIMIT=ulimit -f 512 &&
test-sql-cache-file-size-limit: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-limit.csv
test-sql-cache-file-size-limit: SQL_CACHE_SQL=select count(*), max(b.pad) from data a join data2 b on b.id = a.n
test-sql-cache-file-size-limit: SQL_CACHE_REPORT=data2: file scans 31, cache failed (disk I/O error), lookups 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# the index of rows under 256 bytes holds every column: the copy outgrows the page cache when the index is built
test-sql-cache-file-size-limit-index: SQL_CACHE_ULIMIT=ulimit -f 512 &&
test-sql-cache-file-size-limit-index: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-pad190.csv
test-sql-cache-file-size-limit-index: SQL_CACHE_SQL=select count(*), sum(length(b.pad)) from data a join data2 b on b.id = a.n
test-sql-cache-file-size-limit-index: SQL_CACHE_REPORT=data2: file scans 31, cache failed (disk I/O error), lookups 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# the index of longer rows holds their key: nothing is written to a file
test-sql-cache-file-size-limit-long-rows: SQL_CACHE_ULIMIT=ulimit -f 512 &&
test-sql-cache-file-size-limit-long-rows: SQL_CACHE_ARGS=${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-pad290.csv
test-sql-cache-file-size-limit-long-rows: SQL_CACHE_SQL=select count(*), sum(length(b.pad)) from data a join data2 b on b.id = a.n
test-sql-cache-file-size-limit-long-rows: SQL_CACHE_REPORT=data2: file scans 9, rows cached 4000, lookups 22, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# the copy is built within the limit, and then the -o file passes it: SIGXFSZ ends the command (exit status 153),
# as it ends the sql command without lookups
test-sql-cache-file-size-limit-output: SQL_CACHE_ULIMIT=ulimit -f 128 &&
test-sql-cache-file-size-limit-output: SQL_CACHE_ARGS=-o ${TMP_DIR}/$@.o ${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-d2.csv
test-sql-cache-file-size-limit-output: SQL_CACHE_SQL=select a.*, b.*, c.* from data a join data2 b on a.k = b.k, data2 c
test-sql-cache-file-size-limit-output: SQL_CACHE_RC=153
test-sql-cache-file-size-limit-output: SQL_CACHE_REPORT=data2: file scans 102, rows cached 40, lookups 22, repeated 12;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# with --memory no file is written: the same statement as file-size-limit gets its copy
test-sql-cache-file-size-limit-memory: SQL_CACHE_ULIMIT=ulimit -f 512 &&
test-sql-cache-file-size-limit-memory: SQL_CACHE_ARGS=--memory ${TMP_DIR}/sql-cache-d1.csv ${TMP_DIR}/sql-cache-limit.csv
test-sql-cache-file-size-limit-memory: SQL_CACHE_SQL=select count(*), max(b.pad) from data a join data2 b on b.id = a.n
test-sql-cache-file-size-limit-memory: SQL_CACHE_REPORT=data2: file scans 9, rows cached 100000, lookups 22, repeated 0;data: file scans 1, rows cached 0, lookups 0, repeated 0;

# sql built with ZSV_SQL_TEST_CSV_CACHE: --test-csv-cache <points> copies a csv table at its first lookup (e), fails
# the copy (b), an index (i) or the read of the n-th lookup row (r<n>), has a later statement use other columns (c),
# and warns of a table read again and again without waiting for 1 GiB or 10 million rows of it (w)
SQL_CACHE_POINT_DIR=$(abspath ${TMP_DIR})/sql-cache-points/${BUILD_SUBDIR}/${CCBN}
SQL_CACHE_POINT_EXE=${SQL_CACHE_POINT_DIR}/zsv_sql${EXE}
${SQL_CACHE_POINT_EXE}: ${BUILD_DIR}/bin/zsv_sql${EXE}
	${PARENT_MAKE_ECHO}${MAKE} $(if $(filter 1,$(QUIET)),-s --no-print-directory) -C .. $@ CONFIGFILE=${CONFIGFILEPATH} \
	  DEBUG=${DEBUG} STANDALONE_PFX=${SQL_CACHE_POINT_DIR}/zsv_ \
	  CFLAGS_O="$(if $(filter 1,${DEBUG}),-O0,-O3) -DZSV_SQL_TEST_CSV_CACHE"

# Each test-sql-cache-* target runs one statement: stdout and the exit code are those of the sql command before it
# had lookups (expected/$@.out), and the -v lines say how often each table's file was scanned, how many rows were
# copied, and how many scans were lookups, after the warning about a table read again and again, if there is
# one. A target that sets SQL_CACHE_ULIMIT runs the statement under that file size limit. The second run, under
# ${PREFIX}, is the leak check of LEAKS=1
SQL_CACHE_STDERR=-e ': file scans ' -e '^csv lookups ' -e '^Warning: table ' -e '^A join on column ' -e '^  lag(x) '
define SQL_CACHE_TEST
	@${TEST_INIT}
	@(${SQL_CACHE_ULIMIT} ${RC_PREFIX} $< -v ${SQL_CACHE_POINTS} ${SQL_CACHE_ARGS} "${SQL_CACHE_SQL}" \
	  > ${TMP_DIR}/$@.out 2> ${TMP_DIR}/$@.err) 2>/dev/null; \
	  rc=$$?; ${CMP} ${TMP_DIR}/$@.out expected/$@.out && [ "$$rc" = "${SQL_CACHE_RC}" ] \
	  && [ "`${STRIP_CR} ${TMP_DIR}/$@.err | grep ${SQL_CACHE_STDERR} | tr '\n' ';'`" = "${SQL_CACHE_REPORT}" ] \
	  && ${TEST_PASS} || ${TEST_FAIL}
	@(${PREFIX} $< ${SQL_CACHE_POINTS} ${SQL_CACHE_ARGS} "${SQL_CACHE_SQL}" 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.leakchk.out) || true
endef

# a file size limit takes effect in a native POSIX build only
ifeq ($(WIN),0)
  ifneq ($(CCBN),emcc)
    SQL_CACHE_TESTS+=${SQL_CACHE_LIMIT_TESTS}
  endif
endif

test-sql-cache: ${SQL_CACHE_TESTS} ${SQL_CACHE_POINT_TESTS}

SQL_CACHE_POINTS=
SQL_CACHE_ULIMIT=
SQL_CACHE_RC=0
${SQL_CACHE_TESTS}: ${BUILD_DIR}/bin/zsv_sql${EXE} ${SQL_CACHE_FIXTURES}
	${SQL_CACHE_TEST}

${SQL_CACHE_POINT_TESTS}: ${SQL_CACHE_POINT_EXE} ${SQL_CACHE_FIXTURES}
	${SQL_CACHE_TEST}

# a runtime error on the second row: the first row stays on stdout, the error goes to stderr
test-sql-err-step: ${BUILD_DIR}/bin/zsv_sql${EXE}
	@${TEST_INIT}
	@printf 'a\n1\n-9223372036854775808\n' > ${TMP_DIR}/$@.csv
	@printf 'abs(cast(a as integer))\n1\n' > ${TMP_DIR}/$@.expected
	@${RC_PREFIX} $< ${TMP_DIR}/$@.csv 'select abs(cast(a as integer)) from data' > ${TMP_DIR}/$@.out 2> ${TMP_DIR}/$@.err; \
	  rc=$$?; grep -q 'integer overflow' ${TMP_DIR}/$@.err && ${EXIT_GRACEFUL_FAIL} || ${TEST_FAIL}
	@${CMP} ${TMP_DIR}/$@.out ${TMP_DIR}/$@.expected && ${TEST_PASS} || ${TEST_FAIL}
	@(${PREFIX} $< ${TMP_DIR}/$@.csv 'select abs(cast(a as integer)) from data' 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.leakchk.out) || true

# only one statement runs: a second statement (also after ';;', or one the authorizer denies)
# is an error with no output, while a trailing ';', newline and comment are accepted
test-sql-multi: ${BUILD_DIR}/bin/zsv_sql${EXE}
	@${TEST_INIT}
	@printf 'a\n1\n' > ${TMP_DIR}/$@.csv
	@printf 'select a from data;\n-- note\n' > ${TMP_DIR}/$@.sql
	@printf 'a\n1\n' > ${TMP_DIR}/$@.expected
	@${RC_PREFIX} $< ${TMP_DIR}/$@.csv 'select a from data; select 2 from data' > ${TMP_DIR}/$@.out 2> ${TMP_DIR}/$@.err; \
	  rc=$$?; grep -q 'single statement' ${TMP_DIR}/$@.err && ${EXIT_GRACEFUL_FAIL} && ! [ -s ${TMP_DIR}/$@.out ] || ${TEST_FAIL}
	@${RC_PREFIX} $< ${TMP_DIR}/$@.csv 'select a from data;; select 2 from data' > ${TMP_DIR}/$@.out 2> ${TMP_DIR}/$@.err; \
	  rc=$$?; grep -q 'single statement' ${TMP_DIR}/$@.err && ${EXIT_GRACEFUL_FAIL} && ! [ -s ${TMP_DIR}/$@.out ] || ${TEST_FAIL}
	@${RC_PREFIX} $< ${TMP_DIR}/$@.csv 'select a from data; drop table data' > ${TMP_DIR}/$@.out 2> ${TMP_DIR}/$@.err; \
	  rc=$$?; grep -q 'single statement' ${TMP_DIR}/$@.err && ${EXIT_GRACEFUL_FAIL} && ! [ -s ${TMP_DIR}/$@.out ] || ${TEST_FAIL}
	@(${PREFIX} $< ${TMP_DIR}/$@.csv '@'${TMP_DIR}/$@.sql ${REDIRECT1} ${TMP_DIR}/$@.out)
	@${CMP} ${TMP_DIR}/$@.out ${TMP_DIR}/$@.expected && ${TEST_PASS} || ${TEST_FAIL}
	@(${PREFIX} $< ${TMP_DIR}/$@.csv 'select a from data; select 2 from data' 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.leakchk.out) || true

# --join-indexes errors: index out of range, and a single input
test-sql-join-err: ${BUILD_DIR}/bin/zsv_sql${EXE}
	@${TEST_INIT}
	@printf 'a,b\n1,2\n' > ${TMP_DIR}/$@.csv
	@${RC_PREFIX} $< --join-indexes 9 ${TMP_DIR}/$@.csv ${TMP_DIR}/$@.csv > /dev/null 2> ${TMP_DIR}/$@.err; rc=$$?; \
	  grep -q 'Column 9 out of range' ${TMP_DIR}/$@.err && ${EXIT_GRACEFUL_FAIL} || ${TEST_FAIL}
	@${RC_PREFIX} $< --join-indexes 1 ${TMP_DIR}/$@.csv > /dev/null 2> ${TMP_DIR}/$@.err; rc=$$?; \
	  grep -q 'requires more than one input' ${TMP_DIR}/$@.err && ${EXIT_GRACEFUL_FAIL} && ${TEST_PASS} || ${TEST_FAIL}
	@(${PREFIX} $< --join-indexes 9 ${TMP_DIR}/$@.csv ${TMP_DIR}/$@.csv 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.leakchk.out) || true

# an output path that cannot be opened is an error
test-sql-err-output: ${BUILD_DIR}/bin/zsv_sql${EXE}
	@${TEST_INIT}
	@printf 'a\n1\n' > ${TMP_DIR}/$@.csv
	@rm -rf ${TMP_DIR}/$@-nodir
	@${RC_PREFIX} $< ${TMP_DIR}/$@.csv 'select a from data' -o ${TMP_DIR}/$@-nodir/out.csv > /dev/null 2> ${TMP_DIR}/$@.err; \
	  rc=$$?; grep -q "$@-nodir/out.csv" ${TMP_DIR}/$@.err && ${EXIT_GRACEFUL_FAIL} && ${TEST_PASS} || ${TEST_FAIL}
	@(${PREFIX} $< ${TMP_DIR}/$@.csv 'select a from data' -o ${TMP_DIR}/$@-nodir/out.csv 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.leakchk.out) || true

# a stdin read error is reported against stdin
test-sql-err-stdin: ${BUILD_DIR}/bin/zsv_sql${EXE}
	@${TEST_INIT}
	@mkdir -p ${TMP_DIR}/$@-dir
	@${RC_PREFIX} $< 'select * from data' < ${TMP_DIR}/$@-dir > ${TMP_DIR}/$@.out 2> ${TMP_DIR}/$@.err; rc=$$?; \
	  grep -q '^stdin: ' ${TMP_DIR}/$@.err && ${EXIT_GRACEFUL_FAIL} && ! [ -s ${TMP_DIR}/$@.out ] && ${TEST_PASS} || ${TEST_FAIL}
	@(${PREFIX} $< 'select * from data' < ${TMP_DIR}/$@-dir 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.leakchk.out) || true

# The parent app/Makefile owns the binaries' dependencies, so every run asks it whether a
# binary is current: FORCE makes these rules recurse even when the binary exists, and an edit
# the parent tracks (a tool's .c file, a utils object's sources, or any file a unity build's
# -MMD depfile lists) rebuilds the binary before a test runs it. Other headers a non-unity tool
# includes, such as include/zsv.h, are untracked, and the parent does not rebuild an existing
# libzsv for a src/ edit. Make re-checks the binary's time after the recipe, so it remakes a
# target built from the binary (e.g. worldcitiespop_mil.tsv) only when the binary changed. Each
# binary's check runs its own parent make, so run the suite serially: under -j, two of them can
# rebuild the same object file at once
FORCE:

# QUIET=1 keeps the per-binary check to the parent's one config line. ${MAKE} stays literal in
# each recipe so make treats the line as recursive (runs it under -n, passes the jobserver)
PARENT_MAKE_ECHO=$(if $(filter 1,$(QUIET)),@)
PARENT_MAKE_FLAGS=$(if $(filter 1,$(QUIET)),-s --no-print-directory) -C .. $@ CONFIGFILE=${CONFIGFILEPATH} DEBUG=${DEBUG}

${BUILD_DIR}/bin/zsv_%${EXE}: FORCE
	${PARENT_MAKE_ECHO}${MAKE} ${PARENT_MAKE_FLAGS}
ifeq ($(WIN),1)
ifeq ($(ZSV_LIB_LINK_MODE),shared)
	@mkdir -p ${BUILD_DIR}/bin
	@cp -p ${LIBZSV_BUILD_DIR}/libzsv.dll ${BUILD_DIR}/bin/
endif
endif

# The unified `cli` (zsv) multitool is built by the parent app/Makefile, not by the
# zsv_% pattern rule above. test-compare-redline-v2 exercises `cli help compare <topic>`
# routing, so the standalone suite must be able to build it on a clean tree (CI) the same
# way it builds the zsv_* binaries -- by delegating to the parent.
${BUILD_DIR}/bin/cli${EXE}: FORCE
	${PARENT_MAKE_ECHO}${MAKE} ${PARENT_MAKE_FLAGS}

test-2db: test-%: ${BUILD_DIR}/bin/zsv_%${EXE} worldcitiespop_mil.csv ${BUILD_DIR}/bin/zsv_2json${EXE} ${BUILD_DIR}/bin/zsv_select${EXE}
	@${TEST_INIT}
	@${RC_PREFIX} ${BUILD_DIR}/bin/zsv_select${EXE} -H 24999 -N worldcitiespop_mil.csv > ${TMP_DIR}/$@.csv
	@${RC_PREFIX} ${BUILD_DIR}/bin/zsv_2json${EXE} --database --index "country_ix on country" --unique-index "ux on [#]" ${TMP_DIR}/$@.csv > ${TMP_DIR}/$@.json
	@(${PREFIX} $< ${ARGS-$*} -o ${TMP_DIR}/$@.db --table data --overwrite < ${TMP_DIR}/test-2db.json ${REDIRECT1} ${TMP_DIR}/$@.out)
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}
	@sqlite3 ${TMP_DIR}/$@.db .schema | sed 's/ IF NOT EXISTS//' | sed 's/"data"/data/g' > ${TMP_DIR}/$@.out2
	@${CMP} ${TMP_DIR}/$@.out2 expected/$@.out2 && ${TEST_PASS} || ${TEST_FAIL}
	@sqlite3 ${TMP_DIR}/$@.db "select count(*) from data" > ${TMP_DIR}/$@.out3
	@${CMP} ${TMP_DIR}/$@.out3 expected/$@.out3 && ${TEST_PASS} || ${TEST_FAIL}

# test-2db-csv: build a SQLite3 DB directly from CSV input (no JSON round-trip).
# Covers basic conversion, legacy-pipeline agreement, --table, extension
# detection / overrides, .tsv TAB, edge cases (header-only, ragged, empty &
# duplicate headers, quoted fields) and error cases.
DB2=${BUILD_DIR}/bin/zsv_2db${EXE}
test-2db-csv: ${BUILD_DIR}/bin/zsv_2db${EXE} ${BUILD_DIR}/bin/zsv_2json${EXE}
	@${TEST_INIT}
	@# --- fixtures ---
	@printf 'name,age,city\nAlice,30,NYC\nBob,25,LA\nCarol,40,SF\n' > ${TMP_DIR}/$@-basic.csv
	@# 1a. basic CSV -> DB: schema
	@(${PREFIX} ${DB2} ${TMP_DIR}/$@-basic.csv -o ${TMP_DIR}/$@-basic.db --overwrite ${REDIRECT1} ${TMP_DIR}/$@.run.out)
	@sqlite3 ${TMP_DIR}/$@-basic.db .schema | sed 's/ IF NOT EXISTS//' > ${TMP_DIR}/$@.schema.out
	@${CMP} ${TMP_DIR}/$@.schema.out expected/$@.schema.out && ${TEST_PASS} || ${TEST_FAIL}
	@# 1b. row count
	@sqlite3 ${TMP_DIR}/$@-basic.db 'select count(*) from mytable' > ${TMP_DIR}/$@.count.out
	@${CMP} ${TMP_DIR}/$@.count.out expected/$@.count.out && ${TEST_PASS} || ${TEST_FAIL}
	@# 1c. data
	@sqlite3 ${TMP_DIR}/$@-basic.db 'select * from mytable' > ${TMP_DIR}/$@.data.out
	@${CMP} ${TMP_DIR}/$@.data.out expected/$@.data.out && ${TEST_PASS} || ${TEST_FAIL}
	@# 1d. agreement with the legacy 2json | 2db pipeline (same bytes in, same rows out)
	@(${RC_PREFIX} ${BUILD_DIR}/bin/zsv_2json${EXE} --database ${TMP_DIR}/$@-basic.csv | ${PREFIX} ${DB2} -o ${TMP_DIR}/$@-legacy.db --overwrite 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.run.out)
	@sqlite3 ${TMP_DIR}/$@-legacy.db 'select * from mytable' > ${TMP_DIR}/$@.legacy.out
	@${CMP} ${TMP_DIR}/$@.legacy.out ${TMP_DIR}/$@.data.out && ${TEST_PASS} || ${TEST_FAIL}
	@# 2. --table honored for CSV input
	@(${PREFIX} ${DB2} ${TMP_DIR}/$@-basic.csv -o ${TMP_DIR}/$@-tbl.db --table people --overwrite 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.run.out)
	@sqlite3 ${TMP_DIR}/$@-tbl.db 'select count(*) from people' > ${TMP_DIR}/$@.tbl.out
	@${CMP} ${TMP_DIR}/$@.tbl.out expected/$@.count.out && ${TEST_PASS} || ${TEST_FAIL}
	@# 3a. extension override: --from-csv forces CSV on a .json-named file
	@cp ${TMP_DIR}/$@-basic.csv ${TMP_DIR}/$@-asjson.json
	@(${PREFIX} ${DB2} --from-csv ${TMP_DIR}/$@-asjson.json -o ${TMP_DIR}/$@-csvjson.db --overwrite 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.run.out)
	@sqlite3 ${TMP_DIR}/$@-csvjson.db 'select count(*) from mytable' > ${TMP_DIR}/$@.csvjson.out
	@${CMP} ${TMP_DIR}/$@.csvjson.out expected/$@.count.out && ${TEST_PASS} || ${TEST_FAIL}
	@# 3b. .tsv auto-detects CSV and sets TAB delimiter
	@printf 'a\tb\tc\n1\t2\t3\n' > ${TMP_DIR}/$@-x.tsv
	@(${PREFIX} ${DB2} ${TMP_DIR}/$@-x.tsv -o ${TMP_DIR}/$@-tsv.db --overwrite 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.run.out)
	@sqlite3 ${TMP_DIR}/$@-tsv.db 'select * from mytable' > ${TMP_DIR}/$@.tsv.out
	@${CMP} ${TMP_DIR}/$@.tsv.out expected/$@.tsv.out && ${TEST_PASS} || ${TEST_FAIL}
	@# 4a. header-only input -> empty table, exit 0
	@printf 'h1,h2,h3\n' > ${TMP_DIR}/$@-honly.csv
	@${RC_PREFIX} ${DB2} ${TMP_DIR}/$@-honly.csv -o ${TMP_DIR}/$@-honly.db --overwrite >/dev/null 2>&1 && echo "rows=0 exit=$$?" > ${TMP_DIR}/$@.honly.out
	@(${PREFIX} ${DB2} ${TMP_DIR}/$@-honly.csv -o ${TMP_DIR}/$@-honly.db --overwrite 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.run.out)
	@printf 'rows=0 exit=0\n' > ${TMP_DIR}/$@.honly.out.expected
	@${CMP} ${TMP_DIR}/$@.honly.out.expected ${TMP_DIR}/$@.honly.out && ${TEST_PASS} || ${TEST_FAIL}
	@sqlite3 ${TMP_DIR}/$@-honly.db 'select count(*) from mytable' > ${TMP_DIR}/$@.honlycount.out
	@printf '0\n' > ${TMP_DIR}/$@.honlycount.out.expected
	@${CMP} ${TMP_DIR}/$@.honlycount.out.expected ${TMP_DIR}/$@.honlycount.out && ${TEST_PASS} || ${TEST_FAIL}
	@# 4b. empty header cell -> synthesized column_<n>; duplicate headers -> de-duped
	@printf 'a,,c,c\n1,2,3,4\n' > ${TMP_DIR}/$@-edge.csv
	@(${PREFIX} ${DB2} ${TMP_DIR}/$@-edge.csv -o ${TMP_DIR}/$@-edge.db --overwrite 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.run.out)
	@sqlite3 ${TMP_DIR}/$@-edge.db .schema | sed 's/ IF NOT EXISTS//' > ${TMP_DIR}/$@.edge.out
	@${CMP} ${TMP_DIR}/$@.edge.out expected/$@.edge.out && ${TEST_PASS} || ${TEST_FAIL}
	@# a suffixed name takes the name of a later column, which then gets a suffix itself
	@printf 'a,a,a_2,a\n1,2,3,4\n' > ${TMP_DIR}/$@-suffix.csv
	@(${PREFIX} ${DB2} ${TMP_DIR}/$@-suffix.csv -o ${TMP_DIR}/$@-suffix.db --overwrite 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.run.out)
	@[ "`sqlite3 ${TMP_DIR}/$@-suffix.db "select group_concat(name) from pragma_table_info('mytable')"`" = a,a_2,a_2_2,a_3 ] && ${TEST_PASS} || ${TEST_FAIL}
	@# names that differ only in the case of A-Z are duplicates, as they are to SQLite; \303\211 and \303\251 are not
	@printf 'a,A,b_2,b,B,\303\211,\303\251,COLUMN_9,\n1,2,3,4,5,6,7,8,9\n' > ${TMP_DIR}/$@-case.csv
	@printf 'a,A_2,b_2,b,B_3,\303\211,\303\251,COLUMN_9,column_9_2\n' > ${TMP_DIR}/$@-case.exp
	@(${PREFIX} ${DB2} ${TMP_DIR}/$@-case.csv -o ${TMP_DIR}/$@-case.db --overwrite 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.run.out)
	@sqlite3 ${TMP_DIR}/$@-case.db "select group_concat(name) from pragma_table_info('mytable')" > ${TMP_DIR}/$@-case.out
	@${CMP} ${TMP_DIR}/$@-case.out ${TMP_DIR}/$@-case.exp && ${TEST_PASS} || ${TEST_FAIL}
	@# 4c. ragged rows (short pads with empty, long truncates to header width)
	@printf 'a,b,c\n1,2\n3,4,5,6\n' > ${TMP_DIR}/$@-rag.csv
	@(${PREFIX} ${DB2} ${TMP_DIR}/$@-rag.csv -o ${TMP_DIR}/$@-rag.db --overwrite 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.run.out)
	@sqlite3 ${TMP_DIR}/$@-rag.db 'select * from mytable' > ${TMP_DIR}/$@.rag.out
	@${CMP} ${TMP_DIR}/$@.rag.out expected/$@.rag.out && ${TEST_PASS} || ${TEST_FAIL}
	@# 4d. quoted fields with embedded comma and newline (round-trip via the parser)
	@printf 'a,b\n"x,y","l1\nl2"\n' > ${TMP_DIR}/$@-q.csv
	@(${PREFIX} ${DB2} ${TMP_DIR}/$@-q.csv -o ${TMP_DIR}/$@-q.db --overwrite 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.run.out)
	@sqlite3 ${TMP_DIR}/$@-q.db "select a || '|' || b from mytable" > ${TMP_DIR}/$@.q.out
	@printf 'x,y|l1\nl2\n' > ${TMP_DIR}/$@.q.out.expected
	@${CMP} ${TMP_DIR}/$@.q.out.expected ${TMP_DIR}/$@.q.out && ${TEST_PASS} || ${TEST_FAIL}
	@# 5. error cases (each must exit non-zero)
	@(! ${RC_PREFIX} ${DB2} ${TMP_DIR}/$@-basic.csv >/dev/null 2>&1) && ${TEST_PASS} || ${TEST_FAIL}
	@(! ${RC_PREFIX} ${DB2} ${TMP_DIR}/$@-basic.csv -o ${TMP_DIR}/$@-basic.db >/dev/null 2>&1) && ${TEST_PASS} || ${TEST_FAIL}
	@(! ${RC_PREFIX} ${DB2} --from-csv --from-json ${TMP_DIR}/$@-basic.csv -o ${TMP_DIR}/$@-z.db --overwrite >/dev/null 2>&1) && ${TEST_PASS} || ${TEST_FAIL}
	@(${PREFIX} ${DB2} ${TMP_DIR}/$@-basic.csv 2>/dev/null ${REDIRECT1} ${TMP_DIR}/$@.leakchk.out) || true

test-jq: test-%: ${BUILD_DIR}/bin/zsv_%${EXE}
	@${TEST_INIT}
	@(${PREFIX} $< keys ./../../docs/db.schema.json ${REDIRECT1} ${TMP_DIR}/$@.out)
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}
	@(${PREFIX} $< 'keys|.[]' ./../../docs/db.schema.json --raw-output ${REDIRECT1} ${TMP_DIR}/$@.raw.out)
	@${CMP} ${TMP_DIR}/$@.raw.out expected/$@.raw.out && ${TEST_PASS} || ${TEST_FAIL}
	@(${PREFIX} $< 'keys|.[]' ./../../docs/db.schema.json -r ${REDIRECT1} ${TMP_DIR}/$@.r.out)
	@${CMP} ${TMP_DIR}/$@.r.out expected/$@.raw.out && ${TEST_PASS} || ${TEST_FAIL}
	@# UTF-16 input (BOM) must fail with an encoding error, from a file and from stdin
	@printf '\377\376{\000}\000' > ${TMP_DIR}/$@-utf16le.json
	@printf '\376\377\000{\000}' > ${TMP_DIR}/$@-utf16be.json
	@${RC_PREFIX} $< . ${TMP_DIR}/$@-utf16le.json >/dev/null 2>${TMP_DIR}/$@-err1.txt; rc=$$?; grep -q 'UTF-16 byte-order mark' ${TMP_DIR}/$@-err1.txt && [ "$$rc" -ne 0 ] && [ "$$rc" -lt 128 ] && ${TEST_PASS} || ${TEST_FAIL}
	@${RC_PREFIX} $< . < ${TMP_DIR}/$@-utf16be.json >/dev/null 2>${TMP_DIR}/$@-err2.txt; rc=$$?; grep -q 'UTF-16 byte-order mark' ${TMP_DIR}/$@-err2.txt && [ "$$rc" -ne 0 ] && [ "$$rc" -lt 128 ] && ${TEST_PASS} || ${TEST_FAIL}
	@# malformed JSON fails with a parse error; LEAKS=1 also checks that the message is freed
	@printf '{"a":1,} {"b":2}' > ${TMP_DIR}/$@-bad.json
	@${RC_PREFIX} $< . ${TMP_DIR}/$@-bad.json >${TMP_DIR}/$@-bad.out 2>${TMP_DIR}/$@-err3.txt; rc=$$?; grep -q 'jq: parse error: ' ${TMP_DIR}/$@-err3.txt && ${EXIT_GRACEFUL_FAIL} && ! [ -s ${TMP_DIR}/$@-bad.out ] && ${TEST_PASS} || ${TEST_FAIL}
	$(if ${LEAKS},@${PREFIX} $< . ${TMP_DIR}/$@-bad.json >${TMP_DIR}/$@.leakchk.out 2>/dev/null && ${TEST_PASS} || ${TEST_FAIL})

test-2json: test-%: ${BUILD_DIR}/bin/zsv_%${EXE} ${BUILD_DIR}/bin/zsv_2db${EXE} ${BUILD_DIR}/bin/zsv_select${EXE} worldcitiespop_mil.csv
	@${TEST_INIT}
	@( ( ! [ -s "${TEST_DATA_DIR}/test/$*.csv" ] ) && echo "No test input for $*") || \
	(${PREFIX} $< ${ARGS-$*} < ${TEST_DATA_DIR}/test/$*.csv ${REDIRECT1} ${TMP_DIR}/$@.out && \
	${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL})

#	ajv validate --strict-tuples=false -s ${THIS_MAKEFILE_DIR}/../../docs/csv.schema.json -d expected/$@.out.json [suffix must be json]
	@(${PREFIX} $< ${ARGS-$*} < ${TEST_DATA_DIR}/test/$*.csv --compact ${REDIRECT1} ${TMP_DIR}/$@.compact.out && \
	${CMP} ${TMP_DIR}/$@.compact.out expected/$@.compact.out && ${TEST_PASS} || ${TEST_FAIL})

	@(${PREFIX} $< --object < ${TEST_DATA_DIR}/quoted2.csv ${REDIRECT1} ${TMP_DIR}/$@.out2 && \
	${CMP} ${TMP_DIR}/$@.out2 expected/$@.out2 && ${TEST_PASS} || ${TEST_FAIL})

	@(${PREFIX} $< --no-header < ${TEST_DATA_DIR}/quoted2.csv ${REDIRECT1} ${TMP_DIR}/$@.out3 && \
	${CMP} ${TMP_DIR}/$@.out3 expected/$@.out3 && ${TEST_PASS} || ${TEST_FAIL})

	@(${PREFIX} $< --database < ${TEST_DATA_DIR}/test/$*.csv ${REDIRECT1} ${TMP_DIR}/$@.out4 && \
	${CMP} ${TMP_DIR}/$@.out4 expected/$@.out4 && ${TEST_PASS} || ${TEST_FAIL})

#	ajv validate --strict-tuples=false -s ${THIS_MAKEFILE_DIR}/../../docs/db.schema.json -d expected/$@.out4.json [suffix must be json]

	@(${PREFIX} $< --object --no-empty < ${TEST_DATA_DIR}/test/$*.csv ${REDIRECT1} ${TMP_DIR}/$@.out5 && \
	${CMP} ${TMP_DIR}/$@.out5 expected/$@.out5 && ${TEST_PASS} || ${TEST_FAIL})

	@(${PREFIX} $< --object --no-empty < ${TEST_DATA_DIR}/quoted4.csv ${REDIRECT1} ${TMP_DIR}/$@.out6 && \
	${CMP} ${TMP_DIR}/$@.out6 expected/$@.out6 && ${TEST_PASS} || ${TEST_FAIL})

	@# the producers run without the leaks wrapper so that its report stays out of the pipe
	@${RC_PREFIX} ${BUILD_DIR}/bin/zsv_select${EXE} -H 1999 -N worldcitiespop_mil.csv | \
	${RC_PREFIX} ${BUILD_DIR}/bin/zsv_2json${EXE} --database --index "country_ix on country" --unique-index "ux on [#]" | \
	${PREFIX} ${BUILD_DIR}/bin/zsv_2db${EXE} -o ${TMP_DIR}/$@.db --table data --overwrite
	@(${PREFIX} $< --from-db ${TMP_DIR}/$@.db ${REDIRECT1} ${TMP_DIR}/$@.out7 && \
	${CMP} ${TMP_DIR}/$@.out7 expected/$@.out7 && ${TEST_PASS} || ${TEST_FAIL})

	@# a row that cannot be read (table page 10 zeroed) ends the output early with a non-zero exit
	@cp ${TMP_DIR}/$@.db ${TMP_DIR}/$@.damaged.db && \
	dd if=/dev/zero of=${TMP_DIR}/$@.damaged.db bs=4096 seek=9 count=1 conv=notrunc 2>/dev/null
	@($< --from-db ${TMP_DIR}/$@.damaged.db >/dev/null 2>&1 && ${TEST_FAIL} || ${TEST_PASS})
#	ajv validate --strict-tuples=false -s ${THIS_MAKEFILE_DIR}/../../docs/db.schema.json -d expected/$@.out7.json [suffix must be json]

ifneq ($(ZSV_NO_TOON),1)
	@# --from-toon: convert a TOON document to JSON
	@(printf '[2]{a,b}:\n  1,x\n  2,"y,z"\n' | ${PREFIX} $< --from-toon ${REDIRECT1} ${TMP_DIR}/$@.from-toon && \
	${CMP} ${TMP_DIR}/$@.from-toon expected/$@.from-toon && ${TEST_PASS} || ${TEST_FAIL})

	@# --from-toon is mutually exclusive with --from-db
	@(printf '[0]:\n' | $< --from-toon --from-db /dev/null >/dev/null 2>&1 && ${TEST_FAIL} || ${TEST_PASS})
endif

# 2toon mirrors 2json but emits TOON. Same inputs/options; the db input for
# --from-db is built the same way (2json | 2db) and read back with 2toon.
test-2toon: test-%: ${BUILD_DIR}/bin/zsv_%${EXE} ${BUILD_DIR}/bin/zsv_2db${EXE} ${BUILD_DIR}/bin/zsv_2json${EXE} ${BUILD_DIR}/bin/zsv_select${EXE} worldcitiespop_mil.csv
	@${TEST_INIT}
	@( ( ! [ -s "${TEST_DATA_DIR}/test/2json.csv" ] ) && echo "No test input for $*") || \
	(${PREFIX} $< ${ARGS-$*} < ${TEST_DATA_DIR}/test/2json.csv ${REDIRECT1} ${TMP_DIR}/$@.out && \
	${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL})

	@(${PREFIX} $< ${ARGS-$*} < ${TEST_DATA_DIR}/test/2json.csv --compact ${REDIRECT1} ${TMP_DIR}/$@.compact.out && \
	${CMP} ${TMP_DIR}/$@.compact.out expected/$@.compact.out && ${TEST_PASS} || ${TEST_FAIL})

	@(${PREFIX} $< --object < ${TEST_DATA_DIR}/quoted2.csv ${REDIRECT1} ${TMP_DIR}/$@.out2 && \
	${CMP} ${TMP_DIR}/$@.out2 expected/$@.out2 && ${TEST_PASS} || ${TEST_FAIL})

	@(${PREFIX} $< --no-header < ${TEST_DATA_DIR}/quoted2.csv ${REDIRECT1} ${TMP_DIR}/$@.out3 && \
	${CMP} ${TMP_DIR}/$@.out3 expected/$@.out3 && ${TEST_PASS} || ${TEST_FAIL})

	@(${PREFIX} $< --database < ${TEST_DATA_DIR}/test/2json.csv ${REDIRECT1} ${TMP_DIR}/$@.out4 && \
	${CMP} ${TMP_DIR}/$@.out4 expected/$@.out4 && ${TEST_PASS} || ${TEST_FAIL})

	@(${PREFIX} $< --object --no-empty < ${TEST_DATA_DIR}/test/2json.csv ${REDIRECT1} ${TMP_DIR}/$@.out5 && \
	${CMP} ${TMP_DIR}/$@.out5 expected/$@.out5 && ${TEST_PASS} || ${TEST_FAIL})

	@(${PREFIX} $< --object --no-empty < ${TEST_DATA_DIR}/quoted4.csv ${REDIRECT1} ${TMP_DIR}/$@.out6 && \
	${CMP} ${TMP_DIR}/$@.out6 expected/$@.out6 && ${TEST_PASS} || ${TEST_FAIL})

	@# the producers run without the leaks wrapper so that its report stays out of the pipe
	@${RC_PREFIX} ${BUILD_DIR}/bin/zsv_select${EXE} -H 1999 -N worldcitiespop_mil.csv | \
	${RC_PREFIX} ${BUILD_DIR}/bin/zsv_2json${EXE} --database --index "country_ix on country" --unique-index "ux on [#]" | \
	${PREFIX} ${BUILD_DIR}/bin/zsv_2db${EXE} -o ${TMP_DIR}/$@.db --table data --overwrite
	@(${PREFIX} $< --from-db ${TMP_DIR}/$@.db ${REDIRECT1} ${TMP_DIR}/$@.out7 && \
	${CMP} ${TMP_DIR}/$@.out7 expected/$@.out7 && ${TEST_PASS} || ${TEST_FAIL})

	@# a row that cannot be read (table page 10 zeroed) ends the output early with a non-zero exit
	@cp ${TMP_DIR}/$@.db ${TMP_DIR}/$@.damaged.db && \
	dd if=/dev/zero of=${TMP_DIR}/$@.damaged.db bs=4096 seek=9 count=1 conv=notrunc 2>/dev/null
	@($< --from-db ${TMP_DIR}/$@.damaged.db >/dev/null 2>&1 && ${TEST_FAIL} || ${TEST_PASS})

	@# --from-json: convert a JSON document to TOON
	@(printf '[{"a":1,"b":"x"},{"a":2,"b":"y,z"}]' | ${PREFIX} $< --from-json ${REDIRECT1} ${TMP_DIR}/$@.from-json && \
	${CMP} ${TMP_DIR}/$@.from-json expected/$@.from-json && ${TEST_PASS} || ${TEST_FAIL})

	@# round-trip JSON -> TOON (2toon --from-json) -> JSON (2json --from-toon) is the identity
	@(printf '[{"a":1,"b":"x"},{"a":2,"b":"y,z"}]' | ${PREFIX} $< --from-json | \
	${PREFIX} ${BUILD_DIR}/bin/zsv_2json${EXE} --from-toon ${REDIRECT1} ${TMP_DIR}/$@.roundtrip && \
	${CMP} ${TMP_DIR}/$@.roundtrip expected/$@.roundtrip && ${TEST_PASS} || ${TEST_FAIL})

test-2json-help test-2toon-help: test-%-help: ${BUILD_DIR}/bin/zsv_%${EXE}
	@${TEST_INIT}
	@[ "`${PREFIX} $< -h | wc -l`" -gt 15 ] && ${TEST_PASS} || ${TEST_FAIL} # check output nonempty
	@${PREFIX} $< -h >/dev/null && ${TEST_PASS} || ${TEST_FAIL} # check exit code

test-desc: test-%: ${BUILD_DIR}/bin/zsv_%${EXE}
	@${TEST_INIT}
	@( ( ! [ -s "${TEST_DATA_DIR}/test/$*.csv" ] ) && echo "No test input for $*") || \
	(${PREFIX} $< -q ${TEST_DATA_DIR}/test/$*.csv ${REDIRECT1} ${TMP_DIR}/$@.out && \
	${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL})
	@(${PREFIX} $< ${TEST_DATA_DIR}/test/$*.csv ${REDIRECT1} ${TMP_DIR}/$@.out2 && \
	${CMP} ${TMP_DIR}/$@.out2 expected/$@.out2 && ${TEST_PASS} || ${TEST_FAIL})
	@(${PREFIX} $< -H ${TEST_DATA_DIR}/test/$*.csv ${REDIRECT1} ${TMP_DIR}/$@.out3 && \
	${CMP} ${TMP_DIR}/$@.out3 expected/$@.out3 && ${TEST_PASS} || ${TEST_FAIL})
	@(${PREFIX} $< ${TEST_DATA_DIR}/test/$*-trim.csv ${REDIRECT1} ${TMP_DIR}/$@.trim && \
	${CMP} ${TMP_DIR}/$@.trim expected/$@.trim && ${TEST_PASS} || ${TEST_FAIL})

test-compare-tolerance: ${BUILD_DIR}/bin/zsv_compare${EXE}
	@(${PREFIX} $< ../../data/compare/tolerance1.csv ../../data/compare/tolerance2.csv ${REDIRECT1} ${TMP_DIR}/$@.out1 && \
	${CMP} ${TMP_DIR}/$@.out1 expected/$@.out1 && ${TEST_PASS} || ${TEST_FAIL})

	@(${PREFIX} $< --tolerance 0.001 ../../data/compare/tolerance1.csv ../../data/compare/tolerance2.csv ${REDIRECT1} ${TMP_DIR}/$@.out2 && \
	${CMP} ${TMP_DIR}/$@.out2 expected/$@.out2 && ${TEST_PASS} || ${TEST_FAIL})

	@(${PREFIX} $< --tolerance 0.0001 ../../data/compare/tolerance1.csv ../../data/compare/tolerance2.csv ${REDIRECT1} ${TMP_DIR}/$@.out3 && \
	${CMP} ${TMP_DIR}/$@.out3 expected/$@.out3 && ${TEST_PASS} || ${TEST_FAIL})

	@(${PREFIX} $< --tolerance 0.00001 ../../data/compare/tolerance1.csv ../../data/compare/tolerance2.csv ${REDIRECT1} ${TMP_DIR}/$@.out4 && \
	${CMP} ${TMP_DIR}/$@.out4 expected/$@.out4 && ${TEST_PASS} || ${TEST_FAIL})

test-compare: test-%: ${BUILD_DIR}/bin/zsv_%${EXE} ${COMPARE_TOON_DEP}
	@${TEST_INIT}
	@(${PREFIX} $< compare/t1.csv compare/t2.csv compare/t3.csv ${REDIRECT1} ${TMP_DIR}/$@.out && \
	${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL})

	@(${PREFIX} $< compare/t1.csv compare/t4.csv ${REDIRECT1} ${TMP_DIR}/$@.out2 && \
	${CMP} ${TMP_DIR}/$@.out2 expected/$@.out2 && ${TEST_PASS} || ${TEST_FAIL})

	@(${PREFIX} $< -k C compare/t1.csv compare/t5.csv compare/t6.csv ${REDIRECT1} ${TMP_DIR}/$@.out3 && \
	${CMP} ${TMP_DIR}/$@.out3 expected/$@.out3 && ${TEST_PASS} || ${TEST_FAIL})

	@(${PREFIX} $< -k C --sort compare/t1.csv compare/t5.csv compare/t6-unsorted.csv ${REDIRECT1} ${TMP_DIR}/$@.out4 && \
	${CMP} ${TMP_DIR}/$@.out4 expected/$@.out4 && ${TEST_PASS} || ${TEST_FAIL})

	@(${PREFIX} $< -k C compare/t1.csv compare/t5.csv compare/t6-unsorted.csv ${REDIRECT1} ${TMP_DIR}/$@.out5 && \
	${CMP} ${TMP_DIR}/$@.out5 expected/$@.out5 && ${TEST_PASS} || ${TEST_FAIL})

	@(${PREFIX} $< compare/t1.csv compare/t2.csv compare/t3.csv --json ${REDIRECT1} ${TMP_DIR}/$@.out6 && \
	${CMP} ${TMP_DIR}/$@.out6 expected/$@.out6 && ${TEST_PASS} || ${TEST_FAIL})

	@(${PREFIX} $< compare/t1.csv compare/t2.csv compare/t3.csv --json-object ${REDIRECT1} ${TMP_DIR}/$@.out7 && \
	${CMP} ${TMP_DIR}/$@.out7 expected/$@.out7 && ${TEST_PASS} || ${TEST_FAIL})

	@(${PREFIX} $< compare/t1.csv compare/t7.csv compare/t3.csv --json-object -k c ${REDIRECT1} ${TMP_DIR}/$@.out8 && \
	${CMP} ${TMP_DIR}/$@.out8 expected/$@.out8 && ${TEST_PASS} || ${TEST_FAIL})

	@(${PREFIX} $< compare/t1.csv compare/t7.csv compare/t3.csv --print-key-colname -k c ${REDIRECT1} ${TMP_DIR}/$@.out9 && \
	${CMP} ${TMP_DIR}/$@.out9 expected/$@.out9 && ${TEST_PASS} || ${TEST_FAIL})

	@(${PREFIX} $< compare/t1.csv compare/t7.csv compare/t3.csv --print-key-colname -k c ${REDIRECT1} ${TMP_DIR}/$@.out9 && \
	${CMP} ${TMP_DIR}/$@.out9 expected/$@.out9 && ${TEST_PASS} || ${TEST_FAIL})

	@(${PREFIX} $< ../../data/compare/t1.csv ../../data/compare/t2.csv --add AccentCity --sort -k country -k city ${REDIRECT1} ${TMP_DIR}/$@.out10 && \
	${CMP} ${TMP_DIR}/$@.out10 expected/$@.out10 && ${TEST_PASS} || ${TEST_FAIL})

	@# --require-all-inputs: ignore rows whose key is missing from any input (inner join);
	@# keys 3 (only in a) and 4 (only in b) are dropped, the key-2 value diff is retained
	@(${PREFIX} $< -k id --require-all-inputs compare/reqall_a.csv compare/reqall_b.csv ${REDIRECT1} ${TMP_DIR}/$@.out11 && \
	${CMP} ${TMP_DIR}/$@.out11 expected/$@.out11 && ${TEST_PASS} || ${TEST_FAIL})

	@# --intersect is an alias for --require-all-inputs (byte-identical output)
	@(${PREFIX} $< -k id --intersect compare/reqall_a.csv compare/reqall_b.csv ${REDIRECT1} ${TMP_DIR}/$@.out11b && \
	${CMP} ${TMP_DIR}/$@.out11b expected/$@.out11 && ${TEST_PASS} || ${TEST_FAIL})

	@# --require-all-inputs in JSON mode
	@(${PREFIX} $< -k id --require-all-inputs --json compare/reqall_a.csv compare/reqall_b.csv ${REDIRECT1} ${TMP_DIR}/$@.out12 && \
	${CMP} ${TMP_DIR}/$@.out12 expected/$@.out12 && ${TEST_PASS} || ${TEST_FAIL})

	@# --columns: explicit ranges
	@(${PREFIX} $< --columns 1-3v4-6 compare/colrange1.csv ${REDIRECT1} ${TMP_DIR}/$@-colrange.out1 && \
	${CMP} ${TMP_DIR}/$@-colrange.out1 expected/$@-colrange.out1 && ${TEST_PASS} || ${TEST_FAIL})

	@# --columns: shorthand single-column spec
	@(${PREFIX} $< --columns 1v4 compare/colrange1.csv ${REDIRECT1} ${TMP_DIR}/$@-colrange.out2 && \
	${CMP} ${TMP_DIR}/$@-colrange.out2 expected/$@-colrange.out2 && ${TEST_PASS} || ${TEST_FAIL})

	@# --columns: column name lookup
	@(${PREFIX} $< --columns "Old_A vs New_A" compare/colrange2.csv ${REDIRECT1} ${TMP_DIR}/$@-colrange.out3 && \
	${CMP} ${TMP_DIR}/$@-colrange.out3 expected/$@-colrange.out3 && ${TEST_PASS} || ${TEST_FAIL})

	@# --columns: duplicate column names (second match used for right side)
	@(${PREFIX} $< --columns "ABC vs ABC" compare/colrange3.csv ${REDIRECT1} ${TMP_DIR}/$@-colrange.out4 && \
	${CMP} ${TMP_DIR}/$@-colrange.out4 expected/$@-colrange.out4 && ${TEST_PASS} || ${TEST_FAIL})

	@# --columns: single column name with duplicate (equivalent to "ABC vs ABC")
	@(${PREFIX} $< --columns "ABC" compare/colrange3.csv ${REDIRECT1} ${TMP_DIR}/$@-colrange.out5 && \
	${CMP} ${TMP_DIR}/$@-colrange.out5 expected/$@-colrange.out5 && ${TEST_PASS} || ${TEST_FAIL})

	@# --columns: error - single column with no duplicate
	@($< --columns "B" compare/colrange3.csv >/dev/null 2>&1 && ${TEST_FAIL} || ${TEST_PASS})

	@# --columns: error - requires exactly one file
	@($< --columns 1v4 compare/colrange1.csv compare/colrange1.csv >/dev/null 2>&1 && ${TEST_FAIL} || ${TEST_PASS})

	@# --columns: error - invalid spec
	@($< --columns bad compare/colrange1.csv >/dev/null 2>&1 && ${TEST_FAIL} || ${TEST_PASS})

ifneq ($(ZSV_NO_TOON),1)
	@# --toon: TOON output (same comparison as --json-object out7, rendered as TOON)
	@(${PREFIX} $< compare/t1.csv compare/t2.csv compare/t3.csv --toon ${REDIRECT1} ${TMP_DIR}/$@.toon && \
	${CMP} ${TMP_DIR}/$@.toon expected/$@.toon && ${TEST_PASS} || ${TEST_FAIL})

	@# --toon is equivalent to --json-object piped through `2toon --from-json`
	@(${PREFIX} $< compare/t1.csv compare/t2.csv compare/t3.csv --json-object | \
	${PREFIX} ${BUILD_DIR}/bin/zsv_2toon${EXE} --from-json ${REDIRECT1} ${TMP_DIR}/$@.toon-equiv && \
	${CMP} ${TMP_DIR}/$@.toon-equiv expected/$@.toon && ${TEST_PASS} || ${TEST_FAIL})

	@# get_default_output_format() does NOT affect the (non-redline) comparison output: with
	@# AI_AGENT set and no format flag, output stays the default CSV (byte-identical to out).
	@# The AI_AGENT default only selects TOON under --redline (see test-compare-redline-v2).
	@(AI_AGENT=1 ${PREFIX} $< compare/t1.csv compare/t2.csv compare/t3.csv ${REDIRECT1} ${TMP_DIR}/$@.ai-default && \
	${CMP} ${TMP_DIR}/$@.ai-default expected/$@.out && ${TEST_PASS} || ${TEST_FAIL})

	@# an explicit --toon still yields TOON even when AI_AGENT is unset (blank env)
	@(AI_AGENT= ${PREFIX} $< compare/t1.csv compare/t2.csv compare/t3.csv --toon ${REDIRECT1} ${TMP_DIR}/$@.toon-noenv && \
	${CMP} ${TMP_DIR}/$@.toon-noenv expected/$@.toon && ${TEST_PASS} || ${TEST_FAIL})

	@# an explicit --json yields JSON regardless of AI_AGENT (byte-identical to plain --json)
	@(AI_AGENT=1 ${PREFIX} $< compare/t1.csv compare/t2.csv compare/t3.csv --json ${REDIRECT1} ${TMP_DIR}/$@.json-override && \
	${CMP} ${TMP_DIR}/$@.json-override expected/$@.out6 && ${TEST_PASS} || ${TEST_FAIL})

	@# --json and --toon together is an error
	@($< compare/t1.csv compare/t2.csv compare/t3.csv --json --toon >/dev/null 2>&1 && ${TEST_FAIL} || ${TEST_PASS})
endif

include test-compare-redline.mk

test-sheet: test-%: ${BUILD_DIR}/bin/zsv_%${EXE} worldcitiespop_mil.csv test-sheet-cleanup test-sheet-all

test-sheet-cleanup:
	@rm -f tmux-*.log

# The '/'-prefixed regex syntax needs pcre2; without it a spec is reported as
# unsupported, so gate these the same way test-sheet-filter-this-regex is gated
ifeq ($(HAVE_PCRE2_8),1)
  SHEET_REGEX_TESTS=test-sheet-regex-find test-sheet-regex-delim test-sheet-regex-find-help test-sheet-regex-filter \
	test-sheet-caseless-regex
else
  SHEET_REGEX_TESTS=
endif

# overwrites (and zsv_overwrite) exist only with ZSV_EXTRAS
ifneq ($(ZSV_EXTRAS),)
  SHEET_OVERWRITE_TESTS=test-sheet-overwrite test-sheet-overwrite-filter-1 test-sheet-overwrite-filter-2
else
  SHEET_OVERWRITE_TESTS=
endif

# --only-crlf is compiled out by configure --disable-only-crlf
ifneq ($(ZSV_NO_ONLY_CRLF),1)
  SHEET_ONLY_CRLF_TESTS=test-sheet-edit-only-crlf
else
  SHEET_ONLY_CRLF_TESTS=
endif

# a host may lack the locale that the test switches to
SHEET_TEST_LOCALE:=$(shell locale -a 2>/dev/null | grep -i '^de_DE\.utf-*8$$' | head -1)
ifneq ($(SHEET_TEST_LOCALE),)
  SHEET_LOCALE_TESTS=test-sheet-select-locale
else
  SHEET_LOCALE_TESTS=
endif

test-sheet-all: \
	test-sheet-1 test-sheet-2 test-sheet-3 test-sheet-4 test-sheet-5 test-sheet-6 test-sheet-7 test-sheet-8 test-sheet-9 \
	test-sheet-10 test-sheet-11 test-sheet-12 test-sheet-13 test-sheet-14 test-sheet-15 test-sheet-16 test-sheet-17 \
	test-sheet-18 test-sheet-19 test-sheet-20 ${SHEET_OVERWRITE_TESTS} \
	test-sheet-hide-1 test-sheet-hide-2 test-sheet-hide-3 test-sheet-hide-4 test-sheet-hide-5 test-sheet-hide-6 \
	test-sheet-hide-7 test-sheet-hide-8 test-sheet-hide-9 test-sheet-hide-10 test-sheet-hide-11 \
	test-sheet-hide-12 test-sheet-hide-13 test-sheet-sortexpr-quoted test-sheet-status-persists \
	test-sheet-esc-last test-sheet-find-after-filter \
	test-sheet-subcommand \
	test-sheet-caseless-find test-sheet-caseless-filter test-sheet-caseless-find-file \
	test-sheet-prop-cmd-opt \
	test-sheet-pivot-1 \
	test-sheet-pivot-V \
	test-sheet-pivot-command \
	test-sheet-pivot-rownum \
	test-sheet-pivot-example \
	test-sheet-tab-nav \
	test-sheet-select \
	test-sheet-select-edit \
	test-sheet-select-large \
	${SHEET_LOCALE_TESTS} \
	test-sheet-pivot-rowid \
	test-sheet-sqlfilter-1 \
	test-sheet-sqlfilter-dupcol \
	test-sheet-sqlfilter-rowid \
	test-sheet-sort-1 \
	test-sheet-sort-2 \
	test-sheet-sort-3 \
	test-sheet-sort-4 \
	test-sheet-sort-expr-invalid \
	test-sheet-sort-blank \
	test-sheet-sort-rownum \
	test-sheet-sort-err \
	test-sheet-sort-bang \
	test-sheet-sort-f \
	test-sheet-sort-n \
	test-sheet-sort-ambig \
	test-sheet-sort-rowidshadow \
	test-sheet-sort-tripleshadow \
	test-sheet-sort-chain \
	test-sheet-errors-1 \
	test-sheet-filter-this \
	test-sheet-quit \
	test-sheet-quit-alias \
	test-sheet-tab-complete \
	test-sheet-pivot-exact \
	test-sheet-find-blank-rows \
	test-sheet-find-prev \
	test-sheet-find-prev-header \
	test-sheet-find-prev-chunks \
	test-sheet-reload-blank-rows \
	test-sheet-edit-save \
	test-sheet-edit-inplace-big \
	test-sheet-edit-filter \
	test-sheet-edit-find \
	test-sheet-edit-refuse \
	test-sheet-edit-read-only \
	test-sheet-edit-refuse-opts \
	test-sheet-edit-symlink \
	test-sheet-edit-utf8 \
	test-sheet-edit-recommit \
	test-sheet-edit-hardlink \
	test-sheet-edit-mode \
	test-sheet-edit-mode-saveas \
	test-sheet-edit-mode-long \
	test-sheet-rows \
	test-sheet-columns \
	test-sheet-columns-ragged \
	test-sheet-rows-refused \
	test-sheet-rows-derived \
	test-sheet-rows-blank-header \
	test-sheet-rows-large \
	test-sheet-rows-keys \
	test-sheet-rows-more \
	test-sheet-columns-more \
	test-sheet-rows-shrink \
	test-sheet-columns-far \
	test-sheet-columns-limit \
	test-sheet-compare-grow \
	test-sheet-overlay \
	test-sheet-overlay-more \
	test-sheet-edit-mode-no-boundary \
	test-sheet-edit-mode-no-boundary-clear \
	test-sheet-edit-cut-refused \
	test-sheet-footer-long \
	test-sheet-edit-mode-clipboard \
	test-sheet-quit-confirm \
	test-sheet-ctrl-c \
	test-sheet-copy-no-tool \
	test-sheet-copy-too-long \
	test-sheet-status-timeout \
	test-sheet-suspend \
	test-sheet-quit-signal \
	test-sheet-quit-signal-ignored \
	${SHEET_ONLY_CRLF_TESTS} \
	test-sheet-edit-help \
	test-sheet-undo-cell \
	test-sheet-undo-struct \
	test-sheet-undo-large \
	test-sheet-undo-save \
	test-sheet-undo-other-view \
	test-sheet-undo-commit \
	test-sheet-undo-limit \
	test-sheet-undo-mode \
	test-sheet-undo-cut \
	test-sheet-undo-columns \
	${SHEET_REGEX_TESTS}
	@rm -f tmux-*.log zSE*
	@(for SESSION in $^; do ! tmux -L "$$SESSION" kill-server 2>/dev/null || true; done && ${TEST_PASS} || ${TEST_FAIL})

TMUX_TERM=xterm-256color
test-sheet-1: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ -v new-session -x 80 -y 5 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ Down Up && \
	${EXPECT} $@ && ${TEST_PASS} || (for x in `ls tmux-*.log 2>/dev/null`; do echo "Log $$x:" && cat $$x; done && ${TEST_FAIL}))

# -1 (apply overwrites): the screen shows the overwritten values, also after a jump past the first screen buffer,
# which (once the index is ready) a mid-file parser with its own overwrite source reads
test-sheet-overwrite: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${BUILD_DIR}/bin/zsv_overwrite${EXE}
	@${TEST_INIT}
	@mkdir -p ${TMP_DIR}/$@ && \
	  awk 'BEGIN { print "a,b,c"; for (i = 1; i <= 3000; i++) print i "," i * 2 "," i * 3 }' > ${TMP_DIR}/$@/t.csv && \
	  ${PREFIX} ${BUILD_DIR}/bin/zsv_overwrite${EXE} ${TMP_DIR}/$@/t.csv clear >/dev/null 2>&1; \
	  for c in A2:X C2:Z B3:Y A3000:OWA B3001:OWB; do \
	    ${PREFIX} ${BUILD_DIR}/bin/zsv_overwrite${EXE} ${TMP_DIR}/$@/t.csv add $${c%%:*} $${c#*:} >/dev/null || exit 1; \
	  done
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 60 -y 6 -d -s $@ "${PREFIX} $< -1 ${TMP_DIR}/$@/t.csv" && \
	${EXPECT} $@ open && sleep 1 && tmux -L $@ send-keys -t $@ G && \
	${EXPECT} $@ && ${TEST_PASS} || (for x in `ls tmux-*.log 2>/dev/null`; do echo "Log $$x:" && cat $$x; done && ${TEST_FAIL}))

# -1 with a whole-row filter: a row passes when any cell matches, also when the row has an overwritten cell.
# filter-1 matches an overwritten value (X), filter-2 a raw value (r2) in a row with an overwrite elsewhere (B3=Y)
test-sheet-overwrite-filter-1: SHEET_OW_FILTER=X
test-sheet-overwrite-filter-2: SHEET_OW_FILTER=r2
test-sheet-overwrite-filter-1 test-sheet-overwrite-filter-2: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${BUILD_DIR}/bin/zsv_overwrite${EXE}
	@${TEST_INIT}
	@mkdir -p ${TMP_DIR}/$@ && \
	  printf 'a,b,c\np1,q1,r1\np2,q2,r2\np3,q3,r3\n' > ${TMP_DIR}/$@/t.csv && \
	  ${PREFIX} ${BUILD_DIR}/bin/zsv_overwrite${EXE} ${TMP_DIR}/$@/t.csv clear >/dev/null 2>&1; \
	  for c in A2:X C2:Z B3:Y; do \
	    ${PREFIX} ${BUILD_DIR}/bin/zsv_overwrite${EXE} ${TMP_DIR}/$@/t.csv add $${c%%:*} $${c#*:} >/dev/null || exit 1; \
	  done
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 60 -y 6 -d -s $@ "${PREFIX} $< -1 ${TMP_DIR}/$@/t.csv" && \
	${EXPECT} $@ open && tmux -L $@ send-keys -t $@ "f" "${SHEET_OW_FILTER}" ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || (for x in `ls tmux-*.log 2>/dev/null`; do echo "Log $$x:" && cat $$x; done && ${TEST_FAIL}))

test-sheet-2: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ "C-d" && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

test-sheet-3: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ "f" "sarmaj" ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

test-sheet-4: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ "C-d" "C-d" "C-u" && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

test-sheet-5: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 160 -y 5 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

test-sheet-6: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 50 -d -s $@ "${PREFIX} $< -d 3 ${TEST_DATA_DIR}/test/mixed-line-endings.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ "G" "C-u" "C-u" "C-u" && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

test-sheet-7: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "${PREFIX} $< -d 3 ${TEST_DATA_DIR}/test/mixed-line-endings.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ "G" "g" "g" "C-u" "/" "1234" ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

test-sheet-8: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 160 -y 5 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	export EXPECT_TIMEOUT=10 && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ "f" "e" ENTER && \
	${EXPECT} $@ filtered && \
	tmux -L $@ send-keys -t $@ "G" "C-u" "k" && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

test-sheet-9: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "${PREFIX} $< -d 3 ${TEST_DATA_DIR}/test/mixed-line-endings.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ "G" && \
	${EXPECT} $@ bottom && \
	tmux -L $@ send-keys -t $@ -N 4096 "k" && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# The filter reports "(N filtered rows) " from its on_done callback, and the worker commits the
# last index row after that, when it deletes the writer. <G> goes to the last committed row, so
# a <G> sent on the message alone can stop one row short: repeat it until the last row shows
test-sheet-10: ${BUILD_DIR}/bin/zsv_sheet${EXE} worldcitiespop_mil.tsv ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "${PREFIX} $< -t worldcitiespop_mil.tsv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ "f" "e" ENTER && \
	${EXPECT} $@ filtered && \
	for i in $$(seq 100); do tmux -L $@ send-keys -t $@ "G"; \
	  tmux -L $@ capture-pane -p -t $@ | grep -q '^999999 ' && break; sleep 0.05; done && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

test-sheet-11: ${BUILD_DIR}/bin/zsv_sheet${EXE} worldcitiespop_mil.csv ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 50 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ -N 11 "C-d" && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

test-sheet-12: ${BUILD_DIR}/bin/zsv_sheet${EXE} worldcitiespop_mil.csv ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ "f" "el" ENTER && \
	${EXPECT} $@ filtered-el && \
	tmux -L $@ send-keys -t $@ "f" "al" ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

test-sheet-13: ${BUILD_DIR}/bin/zsv_sheet${EXE} worldcitiespop_mil.csv ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 40 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	tmux -L $@ send-keys -t $@ "?" && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

test-sheet-14: ${BUILD_DIR}/bin/zsv_sheet${EXE} worldcitiespop_mil.csv ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 40 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	tmux -L $@ send-keys -t $@ "?" && \
	${EXPECT} $@ help && \
	tmux -L $@ send-keys -t $@ ESCAPE && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# <esc> never closes the last buffer the user opened (that would leave the blank
# base view); it still closes a transient view such as help
test-sheet-esc-last: ${BUILD_DIR}/bin/zsv_sheet${EXE} worldcitiespop_mil.csv ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 40 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	tmux -L $@ send-keys -t $@ ESCAPE && \
	${EXPECT} $@ esc && \
	tmux -L $@ send-keys -t $@ "?" && \
	${EXPECT} $@ help && \
	tmux -L $@ send-keys -t $@ ESCAPE ESCAPE && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# find in a filtered buffer: its data file already carries "Row #", so the found
# column must not be shifted right by one. The footer shows the cursor cell, so
# each stage asserts the column: bar (C, not the last column so an off-by-one
# cannot be masked by clamping), then n -> baz (B, not bar again), then qux (C).
# Finally, from the top, /2 must NOT match the "Row #" cell of row 2 (no data
# cell contains a digit), so the cursor stays on bar rather than jumping to 2
test-sheet-find-after-filter: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B,C,D\nq,foo,bar,x\nw,baz,qux,y\ne,zzz,yyy,z\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 8 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "f" "ba" ENTER && \
	${EXPECT} $@ filtered && \
	tmux -L $@ send-keys -t $@ "/" "ba" ENTER && \
	${EXPECT} $@ bar && \
	tmux -L $@ send-keys -t $@ "n" && \
	${EXPECT} $@ baz && \
	tmux -L $@ send-keys -t $@ "/" "qux" ENTER && \
	${EXPECT} $@ qux && \
	tmux -L $@ send-keys -t $@ "g" "g" "/" "2" ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

test-sheet-15: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "${PREFIX} $< -d 3 ${TEST_DATA_DIR}/test/crlf-line-ending.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ "G" && \
	${EXPECT} $@ bottom && \
	tmux -L $@ send-keys -t $@ -N 4096 "k" && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

test-sheet-16: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "${PREFIX} $< ${TEST_DATA_DIR}/test/header-only.csv" && \
	${EXPECT} $@ indexed && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

test-sheet-17: ${BUILD_DIR}/bin/zsv_sheet${EXE} worldcitiespop_mil.csv ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 50 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ "500G" && \
	${EXPECT} $@ 500g && \
	tmux -L $@ send-keys -t $@ "0G" && \
	${EXPECT} $@ 0g && \
	tmux -L $@ send-keys -t $@ "1G" && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# Find column ("|") then find-next-column ("\") cycles through every header that
# matches the search term. "it" matches City, AccentCity and Latitude; the footer
# shows the selected cell value, confirming the cursor lands on each in turn.
test-sheet-18: ${BUILD_DIR}/bin/zsv_sheet${EXE} worldcitiespop_mil.csv ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ "|" "it" ENTER && \
	${EXPECT} $@ find-col && \
	tmux -L $@ send-keys -t $@ "\\" && \
	${EXPECT} $@ next-1 && \
	tmux -L $@ send-keys -t $@ "\\" && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# find works in the help screen just like in a regular sheet
# The last stage parks the cursor on a Description cell: the footer must show the whole
# 60-char find description after the 19-char help status, i.e. within 80 columns
test-sheet-19: ${BUILD_DIR}/bin/zsv_sheet${EXE} worldcitiespop_mil.csv ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ "?" && \
	${EXPECT} $@ help && \
	tmux -L $@ send-keys -t $@ "/" "find" ENTER && \
	${EXPECT} $@ found && \
	tmux -L $@ send-keys -t $@ "l" && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# filter works in the help screen (in-memory buffer materialized to a temp CSV)
test-sheet-20: ${BUILD_DIR}/bin/zsv_sheet${EXE} worldcitiespop_mil.csv ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ "?" && \
	${EXPECT} $@ help && \
	tmux -L $@ send-keys -t $@ "f" "Filter" ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# :hide-column <name> (double-quoted): the column goes, the remaining cells widen, and the
# footer marks the state with [1 hidden] at its right-hand end. The cursor steps over the
# hidden column with <l> (two presses land on AccentCity, not on the hidden City) and back
# with <h>; <G> reloads from the bottom of the file and the column stays hidden
test-sheet-hide-1: ${BUILD_DIR}/bin/zsv_sheet${EXE} worldcitiespop_mil.csv ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ ':hide-column "City"' ENTER && \
	${EXPECT} $@ hidden && \
	tmux -L $@ send-keys -t $@ "l" "l" && \
	${EXPECT} $@ across && \
	tmux -L $@ send-keys -t $@ "h" "h" && \
	tmux -L $@ send-keys -t $@ "G" && \
	${EXPECT} $@ bottom && ${TEST_PASS} || ${TEST_FAIL})

# no argument: the row-number column under the cursor is refused, the same name in quotes is
# refused too (quoting keeps its space), and the column under the cursor ($ = the last one,
# Longitude) is hidden
test-sheet-hide-2: ${BUILD_DIR}/bin/zsv_sheet${EXE} worldcitiespop_mil.csv ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ ":hide-column" ENTER && \
	${EXPECT} $@ rownum && \
	tmux -L $@ send-keys -t $@ ':hide-column "Row #"' ENTER && \
	${EXPECT} $@ rownum-name && \
	tmux -L $@ send-keys -t $@ '$$' ":hide-column" ENTER && \
	${EXPECT} $@ lastcol && ${TEST_PASS} || ${TEST_FAIL})

# several arguments, '*' (any run) and double quotes, then six names in one command (past
# the five the procedure system used to cap arguments at)
test-sheet-hide-3: ${BUILD_DIR}/bin/zsv_sheet${EXE} worldcitiespop_mil.csv ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ ':hide-column "AccentCity" Pop* Region' ENTER && \
	${EXPECT} $@ three && \
	tmux -L $@ send-keys -t $@ ":hide-column Country City AccentCity Region Population Latitude" ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# :unhide-column <name> brings one column back, and the bare command brings all of them back
test-sheet-hide-4: ${BUILD_DIR}/bin/zsv_sheet${EXE} worldcitiespop_mil.csv ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ ":hide-column City Region" ENTER && \
	${EXPECT} $@ hid-two && \
	tmux -L $@ send-keys -t $@ ":unhide-column City" ENTER && \
	${EXPECT} $@ one-back && \
	tmux -L $@ send-keys -t $@ ":unhide-column" ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# column search and find skip a hidden column: with City hidden, | "ity" and / "hoseynkhani"
# both land on AccentCity (the visible match; City's own value is sarmaj-e hoseynkhani), and
# N stays there, so the backward scan skips the hidden match too
test-sheet-hide-5: ${BUILD_DIR}/bin/zsv_sheet${EXE} worldcitiespop_mil.csv ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ ":hide-column City" ENTER && \
	tmux -L $@ send-keys -t $@ "|" "ity" ENTER && \
	${EXPECT} $@ goto && \
	tmux -L $@ send-keys -t $@ "g" "g" "^" "/" "hoseynkhani" ENTER && \
	${EXPECT} $@ find && \
	tmux -L $@ send-keys -t $@ "N" && \
	${EXPECT} $@ find-prev && ${TEST_PASS} || ${TEST_FAIL})

# hiding is a view setting: :w saves every column, byte for byte as before
test-sheet-hide-6: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,City,C\n1,x,y\n2,z,w\n' > ${TMP_DIR}/$@.csv
	@rm -f ${TMP_DIR}/$@-copy.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ ":hide-column City" ENTER && \
	${EXPECT} $@ hidden && \
	tmux -L $@ send-keys -t $@ ":w $@-copy.csv" ENTER && \
	${EXPECT} $@ saved && \
	tmux -L $@ send-keys -t $@ ":q" ENTER && \
	${WAIT_FOR_EXIT} $@ && \
	cmp ${TMP_DIR}/$@.csv ${TMP_DIR}/$@-copy.csv && ${TEST_PASS} || ${TEST_FAIL})

# a narrower window still shows the cursor: the settle after the resize scrolls the window,
# with no key press needed
test-sheet-hide-7: ${BUILD_DIR}/bin/zsv_sheet${EXE} worldcitiespop_mil.csv ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ '$$' && \
	tmux -L $@ send-keys -t $@ ":hide-column" ENTER && \
	tmux -L $@ resize-window -t $@ -x 40 -y 5 && \
	${EXPECT} $@ narrow && ${TEST_PASS} || ${TEST_FAIL})

# the help screen lists both commands (they have no keys, like :w and :editmode)
test-sheet-hide-8: ${BUILD_DIR}/bin/zsv_sheet${EXE} worldcitiespop_mil.csv ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 14 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ "?" && \
	${EXPECT} $@ help && \
	tmux -L $@ send-keys -t $@ "G" && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# a filter result opens as a new buffer with every column visible, and hiding there stops
# short of the last visible column: the filter result's file carries its own "Row #", so
# every one of its columns is data
test-sheet-hide-9: ${BUILD_DIR}/bin/zsv_sheet${EXE} worldcitiespop_mil.csv ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ ":hide-column City" ENTER && \
	tmux -L $@ send-keys -t $@ ":filter ir" ENTER && \
	export EXPECT_TIMEOUT=20 && \
	${EXPECT} $@ filtered && \
	tmux -L $@ send-keys -t $@ ":hide-column City" ENTER && \
	tmux -L $@ send-keys -t $@ ":hide-column *" ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# the marker takes its columns out of the footer: a value that reaches into them is cut
# there, and the overlay that had judged it already shown appears with the whole value
test-sheet-hide-10: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@awk 'BEGIN{s=""; for(i=0;i<60;i++) s=s "X"; printf "A,B,C\n1,%sTAILXX,x\n", s}' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 12 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "l" "l" && \
	tmux -L $@ send-keys -t $@ ":hide-column C" ENTER && \
	${EXPECT} $@ hidden && \
	export EXPECT_TIMEOUT=10 && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# on a terminal too narrow for the long marker and a value beside it, the compact marker
# keeps both readable
# The value does not fit the footer, so the last stage is the settled screen with the whole-cell
# overlay; the wait lets the overlay appear on any runner.
test-sheet-hide-11: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@awk 'BEGIN{s=""; for(i=0;i<40;i++) s=s "X"; printf "A,B,C\n1,%sTAILXX,x\n", s}' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 20 -y 5 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "l" "l" && \
	tmux -L $@ send-keys -t $@ ":hide-column C" ENTER && sleep 2 && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# the last data column cannot be hidden, though sheet's row-number column would remain: refused
# when one command names every column, when a second command names the last, and when the
# cursor is on the last
test-sheet-hide-12: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'a,b\n1,x\n2,y\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 60 -y 5 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ ":hide-column a b" ENTER && \
	${EXPECT} $@ both && \
	tmux -L $@ send-keys -t $@ ":hide-column a" ENTER ":hide-column b" ENTER && \
	${EXPECT} $@ last && \
	tmux -L $@ send-keys -t $@ "l" ":hide-column" ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# a data file that starts with its own "Row #" column shows it as the row-number column: it
# cannot be hidden by name or from the cursor, and does not count as the column that remains
test-sheet-hide-13: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'Row #,a,b\n1,x,p\n2,y,q\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 60 -y 5 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ ':hide-column "Row #"' ENTER && \
	${EXPECT} $@ name && \
	tmux -L $@ send-keys -t $@ ":hide-column *" ENTER && \
	${EXPECT} $@ star && \
	tmux -L $@ send-keys -t $@ ":hide-column" ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# :sortexpr arguments keep SQL string literals: single quotes are not lexer quoting, so
# 'Boston' and 'New York|Austin' (its space included) reach SQL as typed, sorting
# New York (1), Boston (9), Austin (10)
test-sheet-sortexpr-quoted: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'name,city\na,Boston\nb,New York\nc,Austin\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 100 -y 6 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ ":sortexpr case when city = 'Boston' then 9 else instr('New York|Austin', city) end" ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# a handler's error message outlasts the input timeout ticks: each stage waits a second
# (five ticks) before comparing, so a message the next tick erased would fail it
test-sheet-status-persists: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'name,city\na,Boston\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ ":nosuchcommand" ENTER && sleep 1 && \
	${EXPECT} $@ invalid && \
	tmux -L $@ send-keys -t $@ "/" "zzzz" ENTER && sleep 1 && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

test-sheet-subcommand: \
	test-sheet-subcommand-open-file-prompt test-sheet-subcommand-open-file-argument \
	test-sheet-subcommand-filter-file-prompt test-sheet-subcommand-filter-file-argument

test-sheet-subcommand-open-file-prompt: ${BUILD_DIR}/bin/zsv_sheet${EXE}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 25 -d -s "$@" "${PREFIX} $<" && \
	${EXPECT} $@ blank && \
	tmux -L $@ send-keys -t $@ ":open" ENTER && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "worldcitiespop_mil.csv" ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

test-sheet-subcommand-open-file-argument: ${BUILD_DIR}/bin/zsv_sheet${EXE} worldcitiespop_mil.csv
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 25 -d -s "$@" "${PREFIX} $<" && \
	export EXPECT_TIMEOUT=20 && \
	${EXPECT} $@ blank && \
	tmux -L $@ send-keys -t $@ ":open worldcitiespop_mil.csv" ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

test-sheet-subcommand-filter-file-prompt: ${BUILD_DIR}/bin/zsv_sheet${EXE}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 25 -d -s "$@" "${PREFIX} $< worldcitiespop_mil.csv" && \
	${EXPECT} $@ blank && \
	tmux -L $@ send-keys -t $@ ":filter" ENTER && \
	${EXPECT} $@ filter && \
	tmux -L $@ send-keys -t $@ "ireland" ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

test-sheet-subcommand-filter-file-argument: ${BUILD_DIR}/bin/zsv_sheet${EXE}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 25 -d -s "$@" "${PREFIX} $< worldcitiespop_mil.csv" && \
	${EXPECT} $@ blank && \
	tmux -L $@ send-keys -t $@ ":filter \"ireland\"" ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

test-sheet-prop-cmd-opt: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${BUILD_DIR}/bin/zsv_prop${EXE}
	@echo "TO DO: test-sheet-prop-cmd-opt"
#	@${TEST_INIT}
#	@${PREFIX} ${BUILD_DIR}/bin/zsv_prop${EXE} ${TEST_DATA_DIR}/echo-prop.csv --header-row-span 2 > /dev/null
#	@tmux kill-session 2>/dev/null >/dev/null || printf ''
#	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
#	@tmux -v new-session -x 80 -y 5 -d -s $@
#	@sleep 0.5
#	@tmux send-keys -t $@ "${PREFIX} $< ${TEST_DATA_DIR}/echo-prop.csv" ENTER
#	@sleep 0.1
#	@tmux send-keys -t $@ "f" "A" ENTER
#	@sleep 0.5
#	@tmux -v capture-pane -t $@ -p ${REDIRECT1} ${TMP_DIR}/$@.out
#	@tmux send-keys -t $@ "q"
#	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || (echo 'Incorrect output:' && cat ${TMP_DIR}/$@.out && ${TEST_FAIL})

# an aggregate sheet test ends the tmux sessions of its sub-tests; test-sheet-all ends only
# its own prerequisites' sessions. A failed sub-test stops make first, so its session stays up
# for inspection
KILL_SUBTEST_SESSIONS=for s in $^; do tmux -L "$$s" kill-server 2>/dev/null; done; true

test-sheet-pivot: test-sheet-pivot-1 test-sheet-pivot-V test-sheet-pivot-rowid
	@${KILL_SUBTEST_SESSIONS}

test-sheet-pivot-1: ${BUILD_DIR}/bin/zsv_sheet${EXE}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 25 -d -s "$@" "${PREFIX} $< worldcitiespop_mil.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ l v && \
	${EXPECT} $@ groups && \
	tmux -L $@ send-keys -t $@ j j Enter && \
	${EXPECT} $@ drilldown && \
	tmux -L $@ send-keys -t $@ G && \
	${EXPECT} $@ \
	&& ${TEST_PASS} || ${TEST_FAIL})

test-sheet-pivot-V: ${BUILD_DIR}/bin/zsv_sheet${EXE}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 25 -d -s "$@" "${PREFIX} $< worldcitiespop_mil.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ "V" "Country||'hi'" ENTER && \
	${EXPECT} $@ groups && \
	tmux -L $@ send-keys -t $@ j j j j j j j j j j j j j j j j j j j j j j j ENTER && \
	${EXPECT} $@ drilldown && \
	${TEST_PASS} || ${TEST_FAIL})

# :pivot and :pivotexpr typed as commands do what the v and V keys do. :pivot is refused on the row
# numbers, as is an argument it would otherwise ignore. The :pivotexpr prompt gives an example that
# uses the column under the cursor (from the row numbers, the first visible data column); an example
# that names a column with a space in it works as shown
test-sheet-pivot-command: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'City,Home City\nNY,Oslo\nLA,Rome\nNY,Oban\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 8 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ ":pivot" Enter && \
	${EXPECT} $@ refused && \
	tmux -L $@ send-keys -t $@ ":pivotexpr" Enter && \
	${EXPECT} $@ prompt-first && \
	tmux -L $@ send-keys -t $@ Escape && \
	${EXPECT} $@ refused && \
	tmux -L $@ send-keys -t $@ Right ":pivot" Enter && \
	${EXPECT} $@ groups && \
	tmux -L $@ send-keys -t $@ Escape && \
	${EXPECT} $@ back && \
	tmux -L $@ send-keys -t $@ ":pivot City" Enter && \
	${EXPECT} $@ argument && \
	tmux -L $@ send-keys -t $@ Right ":pivotexpr" Enter && \
	${EXPECT} $@ prompt && \
	tmux -L $@ send-keys -t $@ "substr([Home City],1,1)" Enter && \
	${EXPECT} $@ expr && \
	tmux -L $@ send-keys -t $@ Enter && \
	${EXPECT} $@ drilldown && \
	tmux -L $@ send-keys -t $@ Escape && \
	${EXPECT} $@ expr && \
	tmux -L $@ send-keys -t $@ Escape && \
	${EXPECT} $@ back-2 && \
	tmux -L $@ send-keys -t $@ ":pivotexpr substr(City, 1, 1)" Enter && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# In a filter result, the :pivotexpr example skips the added row numbers and a hidden column. A
# "Row #" column that the opened file has itself is data, so v on it is not refused
test-sheet-pivot-rownum: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'City,Home City\nNY,Oslo\nLA,Rome\nNY,Oban\n' > ${TMP_DIR}/$@.csv
	@printf 'Row #,City\n7,NY\n7,LA\n8,NY\n' > ${TMP_DIR}/$@-own.csv
	@(tmux -L $@ kill-server 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 8 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "f" "NY" Enter && \
	${EXPECT} $@ filtered && \
	tmux -L $@ send-keys -t $@ ":hide-column City" Enter && \
	${EXPECT} $@ hidden && \
	tmux -L $@ send-keys -t $@ "V" && \
	${EXPECT} $@ prompt && \
	tmux -L $@ send-keys -t $@ Escape && \
	${EXPECT} $@ hidden && \
	tmux -L $@ send-keys -t $@ "e" "${TMP_DIR}/$@-own.csv" Enter && \
	${EXPECT} $@ own && \
	tmux -L $@ send-keys -t $@ "v" && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# The :pivotexpr example for a name with surrounding spaces (which the SQL table trims), for a UTF-8
# name, and none for a name that brackets cannot quote; :pivotexpr "" says what it takes
test-sheet-pivot-example: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf ' City ,\303\200,a]b\nNY,1,2\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "V" && \
	${EXPECT} $@ padded && \
	tmux -L $@ send-keys -t $@ Escape Right Right "V" && \
	${EXPECT} $@ utf8 && \
	tmux -L $@ send-keys -t $@ Escape Right "V" && \
	${EXPECT} $@ bracket && \
	tmux -L $@ send-keys -t $@ Escape ':pivotexpr ""' Enter && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# <tab> and <shift><tab> move right and left outside edit mode, stopping at the last and first column
test-sheet-tab-nav: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B\np,x\nq,y\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 8 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ Tab && \
	${EXPECT} $@ right && \
	tmux -L $@ send-keys -t $@ Tab Tab && \
	${EXPECT} $@ last && \
	tmux -L $@ send-keys -t $@ BTab && \
	${EXPECT} $@ right && \
	tmux -L $@ send-keys -t $@ BTab BTab && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# shift with an arrow selects cells and the footer shows their statistics: blank cells, text,
# the header, hidden columns and the row numbers are left out of what they do not belong to. Any other
# key ends the selection, and <esc> does only that. A resize keeps it
test-sheet-select: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B,C\np,"1,234.56",12%%\nq,,1e-5\nr,$$10,x\ns,(4),7\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 8 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ S-Down && \
	${EXPECT} $@ rownum && \
	tmux -L $@ send-keys -t $@ S-Right S-Right && \
	${EXPECT} $@ from-rownum && \
	tmux -L $@ send-keys -t $@ Down S-Down S-Right S-Right S-Right && \
	${EXPECT} $@ corner && \
	tmux -L $@ send-keys -t $@ S-Left S-Up S-Up && \
	${EXPECT} $@ past-anchor && \
	tmux -L $@ resize-window -t $@ -x 90 -y 9 && \
	${EXPECT} $@ resized && \
	tmux -L $@ send-keys -t $@ S-Up S-Up S-Up && \
	${EXPECT} $@ header && \
	tmux -L $@ send-keys -t $@ Escape && \
	${EXPECT} $@ ended && \
	tmux -L $@ send-keys -t $@ S-Right S-Left && \
	${EXPECT} $@ ended && \
	tmux -L $@ send-keys -t $@ S-Down S-Right BTab && \
	${EXPECT} $@ shift-tab && \
	tmux -L $@ send-keys -t $@ S-Left Tab Up && \
	${EXPECT} $@ ended && \
	tmux -L $@ send-keys -t $@ ":hide-column B" Enter ":select-left" Enter ":select-down" Enter && \
	${EXPECT} $@ command && \
	tmux -L $@ send-keys -t $@ "^" "l" S-Down S-Right S-Right && \
	${EXPECT} $@ hidden && \
	tmux -L $@ send-keys -t $@ "?" && \
	${EXPECT} $@ help && \
	tmux -L $@ send-keys -t $@ S-Down S-Right && \
	${EXPECT} $@ help-select && \
	tmux -L $@ send-keys -t $@ Escape && \
	${EXPECT} $@ help-ended && \
	tmux -L $@ send-keys -t $@ Escape && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# in edit mode shift with an arrow selects, also as the key that ends typing, from the cell typed
# into; <shift><tab> moves left. Typing ends a selection and changes one cell. The statistics
# include values not yet saved
test-sheet-select-edit: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B\n1,2\n3,4\n5,6\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 8 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ ":editmode" Enter Right S-Down S-Right && \
	${EXPECT} $@ selected && \
	tmux -L $@ send-keys -t $@ "7" "0" && \
	${EXPECT} $@ typing && \
	tmux -L $@ send-keys -t $@ S-Down && \
	${EXPECT} $@ typed && \
	tmux -L $@ send-keys -t $@ Escape && \
	${EXPECT} $@ ended && \
	tmux -L $@ send-keys -t $@ S-Up BTab && \
	${EXPECT} $@ shift-tab && \
	tmux -L $@ send-keys -t $@ Escape ":q!" Enter && \
	${TEST_PASS} || ${TEST_FAIL})

# a selection longer than the screen buffer is read from the file, with the edits pending on it
# (row 5 is 5000, row 7's missing cell is 1) and without its hidden column
test-sheet-select-large: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@awk 'BEGIN{print "A,B,C"; for(i=1;i<=3000;i++) print i (i==7 ? "" : ",9,.5")}' > ${TMP_DIR}/$@.csv
	@(export EXPECT_TIMEOUT=20 && \
	tmux -L $@ kill-server 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 8 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ ":hide-column B" Enter "5G" Right ":cell 5000" Enter Down Down Right ":cell 1" Enter && \
	${EXPECT} $@ edited && \
	tmux -L $@ send-keys -t $@ "gg" S-Left && \
	tmux -L $@ send-keys -t $@ -N 1200 S-Down && \
	${EXPECT} $@ down && \
	tmux -L $@ send-keys -t $@ S-Up && \
	${EXPECT} $@ up && \
	tmux -L $@ send-keys -t $@ Escape && \
	tmux -L $@ send-keys -t $@ -N 1200 S-Up && \
	${EXPECT} $@ header && \
	tmux -L $@ send-keys -t $@ Escape ":q!" Enter && \
	${TEST_PASS} || ${TEST_FAIL})

# numbers are read and shown as the user's locale writes them
test-sheet-select-locale: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A\n"1.234,56"\n"0,5"\n"1,234.56"\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 8 -d -s $@ "env LC_ALL=${SHEET_TEST_LOCALE} ${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ Right S-Down S-Down && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

test-sheet-sqlfilter: test-sheet-sqlfilter-1 test-sheet-sqlfilter-dupcol test-sheet-sqlfilter-rowid
	@${KILL_SUBTEST_SESSIONS}

# `where` on a file whose data column is literally named rowid: the synthesized
# Row # must be positional (1,2,3), not the shadowing column's values (7,3,5) --
# an unshadowed rowid spelling is chosen by zsvsheet_sql_rowid_ref()
test-sheet-sqlfilter-rowid: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'rowid,v\n7,a\n3,b\n5,c\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 25 -d -s "$@" "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ ":where" ENTER "v like '%'" ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# pivot drill-down on the same shadowed file: Row # positional likewise
test-sheet-pivot-rowid: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'rowid,v\n7,a\n3,b\n5,c\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 25 -d -s "$@" "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "l" "l" "v" && \
	${EXPECT} $@ groups && \
	tmux -L $@ send-keys -t $@ ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# Exercises the capability sqlfilter's dedupe-on enables: a file whose header
# repeats a column name can still be filtered in sheet. The initial view shows the
# raw duplicate header (Country, City, Country); after :where, sqlfilter builds the
# underlying table -- disambiguating the repeat to Country_2 -- and returns the
# filtered rows. Pre-change this filter could not build its table at all.
test-sheet-sqlfilter-dupcol: ${BUILD_DIR}/bin/zsv_sheet${EXE}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'Country,City,Country\nus,new york,USA\nfr,paris,France\nde,berlin,Germany\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 25 -d -s "$@" "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ ":where" ENTER "City like 'b%'" ENTER && \
	${EXPECT} $@ filter && \
	${TEST_PASS} || ${TEST_FAIL})

test-sheet-sqlfilter-1: ${BUILD_DIR}/bin/zsv_sheet${EXE}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 25 -d -s "$@" "${PREFIX} $< worldcitiespop_mil.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ ":where" ENTER "city like 'ber%'" ENTER && \
	${EXPECT} $@ filter && \
	tmux -L $@ send-keys -t $@ ":where" ENTER "this is invalid" ENTER && \
	${EXPECT} $@ invalid && \
	tmux -L $@ send-keys -t $@ ":where" ENTER "City = -1" ENTER && \
	${EXPECT} $@ noresults && \
	${TEST_PASS} || ${TEST_FAIL})

test-sheet-sort: test-sheet-sort-1 test-sheet-sort-2 test-sheet-sort-3 test-sheet-sort-4 \
	test-sheet-sort-expr-invalid test-sheet-sort-blank test-sheet-sort-rownum test-sheet-sort-err \
	test-sheet-sort-bang test-sheet-sort-f test-sheet-sort-n test-sheet-sort-ambig \
	test-sheet-sort-rowidshadow test-sheet-sort-tripleshadow test-sheet-sort-chain
	@${KILL_SUBTEST_SESSIONS}

# :sort! is an alias for sortdesc; the in-recipe cmp asserts its screen is
# byte-identical to the sortdesc-by-key fixture (test-sheet-sort-2.out)
test-sheet-sort-bang: ${BUILD_DIR}/bin/zsv_sheet${EXE} worldcitiespop_mil.csv ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	export EXPECT_TIMEOUT=20 && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ ":sort! Country" ENTER && \
	${EXPECT} $@ && \
	cmp expected/$@.out expected/test-sheet-sort-2.out && ${TEST_PASS} || ${TEST_FAIL})

# :sort <col> f -- float semantics: cast-only, no grouping; cells without a
# leading decimal float cast to 0.0 and sort inline at 0.0, ties (the 0.0
# group) in original order via the ROWID tiebreak
test-sheet-sort-f: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'name,val\na,-5\nb,.5\nc,+2\nd,3.7\ne,10\nf,1e3\ng,apple\nh,zebra\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 25 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ ":sort val f" ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# :sort n with the cursor on a column (no column named n exists): leading-
# integer semantics -- no-leading-number cells first in original order, then
# by leading integer value ('12abc' reads 12, '3.7' reads 3, '1e3' reads 1;
# 'item12' and '.5' have no leading number)
test-sheet-sort-n: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'name,val\na,12abc\nb,3.7\nc,1e3\nd,-5\ne,+2\nf,item12\ng,.5\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 25 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "l" "l" ":sort n" ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# flag-vs-column ambiguity: with a real column named n, ':sort n' sorts that
# column (leftmost flag-shaped token that resolves takes the column slot);
# ':sort v n' sorts column v with integer semantics (the doc-taught form: a
# flag-shaped token must NOT steal a slot already taken by an earlier column
# token, even one not yet resolved); ':sort n f' sorts column n with float
# semantics
test-sheet-sort-ambig: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'n,v\n5,x\nzz,y\n.5,z\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 25 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ ":sort n" ENTER && \
	${EXPECT} $@ coln && \
	tmux -L $@ send-keys -t $@ ESCAPE ":sort v n" ENTER && \
	${EXPECT} $@ vn && \
	tmux -L $@ send-keys -t $@ ESCAPE ":sort n f" ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# regression test for the rowid-shadow fix: with a data column literally named
# `rowid`, sort's Row # projection and stability tiebreak use an unshadowed
# rowid spelling, so both stay positional -- within the v='b' tie the rows
# keep original order (Row # 1 then 2) and Row # shows positions (3,1,2), not
# the shadowing column's values
test-sheet-sort-rowidshadow: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'rowid,v\n9,b\n2,b\n7,a\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 25 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ ":sort v" ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# fallback branch of zsvsheet_sql_rowid_ref(): with columns rowid AND _rowid_
# AND oid, every spelling is shadowed and the helper falls back to "ROWID", so
# the tiebreak binds to the data column: within the v='b' tie the rows order
# 2-before-9 (by that column), NOT the positional/stable 9-before-2, and Row #
# shows the column's values. This is also the suite's discriminating test for
# the `, <rid> asc` tiebreak clause itself (see SELF-CERT T7): drop the clause
# and the b-tie reverts to stable original order
test-sheet-sort-tripleshadow: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'rowid,_rowid_,oid,v\n9,9,9,b\n2,2,2,b\n7,7,7,a\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 25 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ ":sort v" ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# chained sorts are true secondary sorts: sort by a, then by b -- within the
# b='x' tie the a-order (2 before 3) is preserved. This PINS the behavior but
# does not isolate the rowid tiebreak clause: the sorter is observed-stable in
# every reachable configuration, so the same output appears without it (see
# SELF-CERT for the recorded skip); the tiebreak's presence is instead
# discriminated by test-sheet-sort-tripleshadow's shadowed-column tie order
test-sheet-sort-chain: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'a,b\n3,x\n1,y\n2,x\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 25 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ ":sort a" ENTER && \
	${EXPECT} $@ sorta && \
	tmux -L $@ send-keys -t $@ ":sort b" ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# a data column named `row #` (not detected as the row-number column: the match
# is exact, so lowercase differs) must not capture a default-position sort: 'O'
# on the synthesized Row # orders by ROWID, not by the same-named data column
test-sheet-sort-rownum: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'row #,v\n7,a\n3,b\n5,c\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 25 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "O" && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# 'l' moves the cursor to Country; 'o' sorts ascending by it. The Row # column
# shows original row numbers, confirming rows were reordered, not renumbered.
test-sheet-sort-1: ${BUILD_DIR}/bin/zsv_sheet${EXE} worldcitiespop_mil.csv ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	export EXPECT_TIMEOUT=20 && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ "l" "o" && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# same column, 'O': descending
test-sheet-sort-2: ${BUILD_DIR}/bin/zsv_sheet${EXE} worldcitiespop_mil.csv ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	export EXPECT_TIMEOUT=20 && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ "l" "O" && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# 'O' with the cursor at the default position (column 0, Row #) yields descending
# row-number order (ascending would just reproduce the unsorted screen and assert
# nothing); :sort "Row #" desc must behave identically (same key resolution)
test-sheet-sort-3: ${BUILD_DIR}/bin/zsv_sheet${EXE} worldcitiespop_mil.csv ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	export EXPECT_TIMEOUT=20 && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ "O" && \
	${EXPECT} $@ keydesc && \
	tmux -L $@ send-keys -t $@ ESCAPE ':sort "Row #" desc' ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# :sort <col> desc params path; the name is matched case-insensitively and the
# status bar shows the canonical column name (Country, not COUNTRY)
test-sheet-sort-4: ${BUILD_DIR}/bin/zsv_sheet${EXE} worldcitiespop_mil.csv ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	export EXPECT_TIMEOUT=20 && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ ":sort COUNTRY desc" ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# invalid SQL via :sortexpr: error in the status bar, buffer unchanged
test-sheet-sort-expr-invalid: ${BUILD_DIR}/bin/zsv_sheet${EXE} worldcitiespop_mil.csv ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ ":sortexpr" ENTER "this is invalid" ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# numeric-aware ordering and blanks-last in both directions, on a column mixing
# numbers, scientific notation, negatives, an empty cell and a whitespace-only
# cell; a text value in a numeric column ('pear') grouping after the numbers;
# a text sort where '1,234' (numeric prefix) and 'ee' (numeric charset,
# no digit) must sort as text; a valid :sortexpr with arguments (params-join +
# direction split); a sort of an already-sorted buffer (has_row_num path) by
# its Row # column, restoring the original order; and finally a sort of that
# buffer by a data column (has_row_num with cursor ordinal > 0)
test-sheet-sort-blank: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'name,val\nbanana,10\nApple,\nzebra,-3\ncherry,9.5\ndate, \nfig,1e2\n"1,234",4\nee,7\ngrape,pear\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 25 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "l" "l" "o" && \
	${EXPECT} $@ asc && \
	tmux -L $@ send-keys -t $@ ESCAPE "l" "l" "O" && \
	${EXPECT} $@ desc && \
	tmux -L $@ send-keys -t $@ ESCAPE "^" "l" "o" && \
	${EXPECT} $@ name-asc && \
	tmux -L $@ send-keys -t $@ ESCAPE ":sortexpr length(name) desc" ENTER && \
	${EXPECT} $@ expr && \
	tmux -L $@ send-keys -t $@ "o" && \
	${EXPECT} $@ rownum && \
	tmux -L $@ send-keys -t $@ "l" "l" "O" && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# error paths: unknown column; a second bare token when the column slot is
# already taken (both ':sort Country up' and ':sort Country City' -- these
# usage errors now occur AFTER db creation, so they exercise the goto-cleanup
# ladder and are part of the leaks run); too many params; empty after-strip
# expression; a trailing `desc` not preceded by whitespace (must NOT be split
# off: the expression is passed through and rejected as SQL); and sort on a
# buffer with no backing data file (the help screen -- scrolled to its end
# first, which also asserts the sortdesc/sortexpr help rows that fall below
# the 40-row capture of test-sheet-14)
test-sheet-sort-err: ${BUILD_DIR}/bin/zsv_sheet${EXE} worldcitiespop_mil.csv ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ ":sort nosuchcol" ENTER && \
	${EXPECT} $@ badcol && \
	tmux -L $@ send-keys -t $@ ":sort Country up" ENTER && \
	${EXPECT} $@ baddir && \
	tmux -L $@ send-keys -t $@ ":sortdesc Country up" ENTER && \
	${EXPECT} $@ baddir2 && \
	tmux -L $@ send-keys -t $@ ":sort Country asc extra" ENTER && \
	${EXPECT} $@ toomany && \
	tmux -L $@ send-keys -t $@ ":sort Country City" ENTER && \
	${EXPECT} $@ twocol && \
	tmux -L $@ send-keys -t $@ ":sort n f n asc" ENTER && \
	${EXPECT} $@ fourparam && \
	tmux -L $@ send-keys -t $@ ":sortexpr asc" ENTER && \
	${EXPECT} $@ usage && \
	tmux -L $@ send-keys -t $@ ":sortexpr Latitude+0desc" ENTER && \
	${EXPECT} $@ nosplit && \
	tmux -L $@ send-keys -t $@ "?" && \
	${EXPECT} $@ help && \
	tmux -L $@ send-keys -t $@ "G" && \
	${EXPECT} $@ helpend && \
	tmux -L $@ send-keys -t $@ "o" && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

test-sheet-errors: test-sheet-errors-1
	@${KILL_SUBTEST_SESSIONS}

${TMP_DIR}/test-sheet-errors-1.txt: worldcitiespop_mil.csv
	@head -1000 worldcitiespop_mil.csv | tr '\n' '|' > $@.tmp
	@echo 'x' >> $@.tmp
	@echo 'x' >> $@.tmp
	@echo 'x' >> $@.tmp
	@mv $@.tmp $@

test-sheet-errors-1: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TMP_DIR}/test-sheet-errors-1.txt
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 25 -d -s "$@" "${PREFIX} $< ${TMP_DIR}/test-sheet-errors-1.txt" && \
	${EXPECT} $@ indexed-errors && \
	tmux -L $@ send-keys -t $@ ":errors" ENTER && \
	${EXPECT} $@ errors && \
	tmux -L $@ send-keys -t $@ ESCAPE && \
	${EXPECT} $@ indexed-errors && \
	tmux -L $@ send-keys -t $@ ":errors-clear" ENTER && \
	${EXPECT} $@ indexed && \
	${TEST_PASS} || ${TEST_FAIL})

ifeq ($(HAVE_PCRE2_8),1)
test-sheet-filter-this: test-sheet-filter-this-1 test-sheet-filter-this-regex test-sheet-filter-this-regex-blank
else
test-sheet-filter-this: test-sheet-filter-this-1
endif
test-sheet-filter-this:
	@${KILL_SUBTEST_SESSIONS}

test-sheet-filter-this-1: ${BUILD_DIR}/bin/zsv_sheet${EXE}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 25 -d -s "$@" "${PREFIX} $< worldcitiespop_mil.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ "l" "F" "casas" ENTER && \
	${EXPECT} $@ nodata && \
	tmux -L $@ send-keys -t $@ ESCAPE "l" "F" "mx" ENTER && \
	${EXPECT} $@ filter && \
	tmux -L $@ send-keys -t $@ ESCAPE ":filtercol" ENTER "mx" ENTER && \
	${EXPECT} $@ filter && \
	${TEST_PASS} || ${TEST_FAIL})

test-sheet-filter-this-regex: ${BUILD_DIR}/bin/zsv_sheet${EXE}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 25 -d -s "$@" "${PREFIX} $< worldcitiespop_mil.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ "l" "F" "/casas" ENTER && \
	${EXPECT} $@ nodata && \
	tmux -L $@ send-keys -t $@ ESCAPE "l" "F" "/^mx" ENTER && \
	${EXPECT} $@ filterregex && \
	tmux -L $@ send-keys -t $@ ESCAPE ":filtercol" ENTER "/^mx" ENTER && \
	${EXPECT} $@ filterregex && \
	${TEST_PASS} || ${TEST_FAIL})

# A blank cell in the filtered column must fail a regex that can't match an empty
# string (e.g. /[a-zA-Z]/), not be auto-included: h0 mixes non-blank alpha, blank,
# and non-blank non-alpha values so all three outcomes are exercised at once.
test-sheet-filter-this-regex-blank: ${BUILD_DIR}/bin/zsv_sheet${EXE}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'h0,h1\na,1\n,2\nb,3\n,4\n1,5\nc,6\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 12 -d -s "$@" "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "l" "F" "/[a-zA-Z]/" ENTER && \
	${EXPECT} $@ filtered && \
	${TEST_PASS} || ${TEST_FAIL})

WAIT_FOR_EXIT=../../scripts/test-wait-for-exit.sh
TYPE_COMMAND=../../scripts/test-type-command.sh


# After building a pivot table, sheet moves the cursor to the group matching the
# cell it was on, matching the whole cell rather than a substring. 'us' is a strict
# substring of the earlier group 'aus', so a substring match would stop on 'aus'.
test-sheet-pivot-exact: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'Country,City\naus,sydney\nus,boston\naus,perth\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 8 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "l" "j" && \
	${EXPECT} $@ on-us && \
	tmux -L $@ send-keys -t $@ "v" && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# Fixture for the regex find/filter tests. Its first column is deliberately NOT
# named "Row #", so sheet injects its own row-number column; that offset is what
# makes find-next resume at the cell after the cursor instead of re-matching it.
SHEET_REGEX_CSV=printf 'Row,Value\n1,xabc\n2,abc\n3,ABC\n4,/abc\n'

# 'q' no longer quits -- only the :quit command does. Sending "q" "G" together
# proves it: if 'q' still quit, there would be no session left to process the G.
# Ctrl-Space is checked the same way: getch() reports it as 0, which is also the
# "no key" marker on every command-only binding, quit's included. Note this stage is
# only a strong check while quit is the first ch==0 entry in the vim table -- it
# detects Ctrl-Space firing *quit*, not Ctrl-Space firing some other keyless command.
test-sheet-quit: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@${SHEET_REGEX_CSV} > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 8 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "q" "G" && \
	${EXPECT} $@ after-q && \
	tmux -L $@ send-keys -t $@ C-Space "g" "g" && \
	${EXPECT} $@ after-ctrl-space && \
	tmux -L $@ send-keys -t $@ ":quit" ENTER && \
	${WAIT_FOR_EXIT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# ':q' is an alias for ':quit'
test-sheet-quit-alias: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@${SHEET_REGEX_CSV} > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 8 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ ":q" ENTER && \
	${WAIT_FOR_EXIT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# Tab cycles alphabetically through the command names matching what has been typed.
# The expected order assumes no extension has registered a 'p...' command.
test-sheet-tab-complete: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@${SHEET_REGEX_CSV} > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 8 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ ":" "p" Tab && \
	${EXPECT} $@ pagedown && \
	tmux -L $@ send-keys -t $@ Tab && \
	${EXPECT} $@ pageup && \
	tmux -L $@ send-keys -t $@ ESCAPE && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# find: '/'-prefixed values are regexes; '\/' escapes a leading literal slash.
# Each stage is chosen so the literal reading gives a different answer: '^abc'
# skips xabc, '/^abc$/i' can only reach ABC because of the flag, and '\/abc'
# reaches a cell no regex stage did.
# The last three stages check that a pattern that fails to compile is reported and
# then *ignored*: the previous pattern must survive, so the following 'n' advances
# from xabc to abc rather than doing nothing. The error fills the footer, so the last
# stage shows the cursor cell in the whole-cell overlay.
test-sheet-regex-find: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@${SHEET_REGEX_CSV} > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 8 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "/" '/^abc' ENTER && \
	${EXPECT} $@ anchored && \
	tmux -L $@ send-keys -t $@ "/" '/^abc$$/i' ENTER && \
	${EXPECT} $@ caseless && \
	tmux -L $@ send-keys -t $@ "/" '\/abc' ENTER && \
	${EXPECT} $@ literal-slash && \
	tmux -L $@ send-keys -t $@ "g" "g" "/" 'abc' ENTER && \
	${EXPECT} $@ caseless-1 && \
	tmux -L $@ send-keys -t $@ "n" && \
	${EXPECT} $@ caseless-2 && \
	tmux -L $@ send-keys -t $@ "n" && \
	${EXPECT} $@ caseless-3 && \
	tmux -L $@ send-keys -t $@ "g" "g" "/" '/abc' ENTER && \
	${EXPECT} $@ unanchored && \
	tmux -L $@ send-keys -t $@ "/" '/[' ENTER "n" && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# The closing '/' is only a delimiter when every byte after it is a flag letter.
# In '/x/y' it is not, so the pattern is 'x/y' and the cursor lands on row 2; were
# the trailing bytes not checked it would be 'x' and land on row 1.
# '/a\/i' is the converse: the slash IS followed by a flag letter but is escaped,
# so the pattern is 'a\/i' and matches 'a/i'. Ignoring the escape would truncate it
# to the uncompilable 'a\' and the cursor would not move at all.
test-sheet-regex-delim: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'Row,Value\n1,x\n2,x/y\n3,a/i\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 8 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "/" '/x/y' ENTER && \
	${EXPECT} $@ unterminated && \
	tmux -L $@ send-keys -t $@ "/" '/a\/i' ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# find over a static (in-memory) buffer takes a different code path than find over
# a file, so exercise the regex there too
test-sheet-regex-find-help: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@${SHEET_REGEX_CSV} > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "?" && \
	${EXPECT} $@ help && \
	tmux -L $@ send-keys -t $@ "/" '/^next$$' ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# filter takes the same syntax as find. The last stage rejects an empty regex: were
# it compiled it would match every cell, so the view would become a 4-row filtered
# buffer instead of staying on the unfiltered one. The trailing G orders the check
# after the filter attempt rather than racing it.
test-sheet-regex-filter: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@${SHEET_REGEX_CSV} > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 8 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "f" '/^abc$$/i' ENTER && \
	${EXPECT} $@ caseless && \
	tmux -L $@ send-keys -t $@ ESCAPE "f" '\/abc' ENTER && \
	${EXPECT} $@ literal && \
	tmux -L $@ send-keys -t $@ ESCAPE "f" "/" ENTER "G" && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# Literal find/filter ignore case (Unicode simple case mapping); the prompt accepts
# UTF-8 and Backspace erases a whole code point. Rows 4-6 hold the only non-ASCII
# code points whose lowercase is ASCII (U+0130, U+212A), which the ASCII fast path
# must still match. `tmux -u` sends the keys as UTF-8 regardless of the host locale.
SHEET_CASE_CSV=printf 'Row,Value\n1,D\303\266mitz\n2,D\303\226MITZ\n3,d\303\266mitz\n4,\304\260stanbul\n5,istanbul\n6,\342\204\252elvin\n'

test-sheet-caseless-find: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@${SHEET_CASE_CSV} > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -u -L $@ new-session -x 80 -y 8 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "/" 'dömitzö' BSpace ENTER && \
	${EXPECT} $@ 1 && \
	tmux -L $@ send-keys -t $@ "n" && \
	${EXPECT} $@ 2 && \
	tmux -L $@ send-keys -t $@ "n" && \
	${EXPECT} $@ 3 && \
	tmux -L $@ send-keys -t $@ "g" "g" "/" 'İSTANBUL' ENTER && \
	${EXPECT} $@ 4 && \
	tmux -L $@ send-keys -t $@ "n" && \
	${EXPECT} $@ 5 && \
	tmux -L $@ send-keys -t $@ "/" 'kelvin' ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# Regexes stay case-sensitive, non-ASCII included: /DÖMITZ skips row 1 and lands on row 2;
# /dömitz/i then finds row 3
test-sheet-caseless-regex: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@${SHEET_CASE_CSV} > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -u -L $@ new-session -x 80 -y 8 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "/" '/DÖMITZ' ENTER && \
	${EXPECT} $@ exact && \
	tmux -L $@ send-keys -t $@ "/" '/dömitz/i' ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

test-sheet-caseless-filter: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@${SHEET_CASE_CSV} > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -u -L $@ new-session -x 80 -y 8 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "f" 'DÖMITZ' ENTER && \
	${EXPECT} $@ all && \
	tmux -L $@ send-keys -t $@ ESCAPE "l" "l" "F" 'KELVIN' ENTER && \
	${EXPECT} $@ col && \
	tmux -L $@ send-keys -t $@ ESCAPE ":filter" ENTER 'istanbul' ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# The same through the data-file path (index + row-span pre-filter), not the static buffer
test-sheet-caseless-find-file: ${BUILD_DIR}/bin/zsv_sheet${EXE} worldcitiespop_mil.csv ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -u -L $@ new-session -x 80 -y 6 -d -s $@ "${PREFIX} $< worldcitiespop_mil.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ "/" 'DÖNENÇAY' ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# N finds the previous match. Both directions wrap at the end of the data with vim's message,
# and the wrap pass includes the cursor cell, so a sole match is reported with the wrap
# message and the cursor stays (vim 9.1 does the same). Every target has its own value: a
# capture shows no cursor attributes, so the footer's cell value is the only witness of where
# the cursor landed. Statuses do not expire in tests, so a successful search without a wrap
# keeps the previous stage's message; the value is the assertion. The later stages search the
# in-memory help buffer, a different path from the file scans, and pin the not-found message
# for both directions. A status from another command separates the two stages, so the later
# EXPECT cannot match the earlier screen before its key is processed. The last stages remove
# the data file: n and N report "Find failed" rather than claiming the pattern is absent,
# separated by the column search's "Column not found" for the same reason.
test-sheet-find-prev: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B,C\nr1,alpha-one,z\nr2,alpha-two,alpha-two-b\nr3,beta,gamma\nr4,alpha-four,z\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 10 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "/" "gamma" ENTER && \
	${EXPECT} $@ found-gamma && \
	tmux -L $@ send-keys -t $@ "n" && \
	${EXPECT} $@ wrap-next-gamma && \
	tmux -L $@ send-keys -t $@ "N" && \
	${EXPECT} $@ wrap-prev-gamma && \
	tmux -L $@ send-keys -t $@ "/" "alpha" ENTER && \
	${EXPECT} $@ found-alpha && \
	tmux -L $@ send-keys -t $@ "n" && \
	${EXPECT} $@ wrap-next && \
	tmux -L $@ send-keys -t $@ "n" && \
	${EXPECT} $@ next-1 && \
	tmux -L $@ send-keys -t $@ "n" && \
	${EXPECT} $@ next-2 && \
	tmux -L $@ send-keys -t $@ "N" && \
	${EXPECT} $@ prev-1 && \
	tmux -L $@ send-keys -t $@ "N" && \
	${EXPECT} $@ prev-2 && \
	tmux -L $@ send-keys -t $@ "N" && \
	${EXPECT} $@ wrap-prev && \
	tmux -L $@ send-keys -t $@ "^" "N" && \
	${EXPECT} $@ prev-rownum && \
	tmux -L $@ send-keys -t $@ "?" && \
	${EXPECT} $@ help && \
	tmux -L $@ send-keys -t $@ "/" "Find the" ENTER && \
	${EXPECT} $@ help-found && \
	tmux -L $@ send-keys -t $@ "n" && \
	${EXPECT} $@ help-next && \
	tmux -L $@ send-keys -t $@ "N" && \
	${EXPECT} $@ help-back && \
	tmux -L $@ send-keys -t $@ "/" "zzzz" ENTER && \
	${EXPECT} $@ not-found && \
	tmux -L $@ send-keys -t $@ ":quithint" ENTER && \
	${EXPECT} $@ quit-hint && \
	tmux -L $@ send-keys -t $@ "N" && \
	${EXPECT} $@ not-found-prev && \
	tmux -L $@ send-keys -t $@ ESCAPE && \
	${EXPECT} $@ back-to-data && \
	rm -f ${TMP_DIR}/$@.csv && \
	tmux -L $@ send-keys -t $@ "n" && \
	${EXPECT} $@ find-failed && \
	tmux -L $@ send-keys -t $@ "|" "nosuch" ENTER && \
	${EXPECT} $@ column-not-found && \
	tmux -L $@ send-keys -t $@ "N" && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# A search from the header row starts at the top of the data: the header column under the
# cursor must not offset the first data row ('l' twice lands on header column B, so a header
# case that kept that column would start past alpha-one and land on alpha-three instead).
# This file heads its first column "Row #", so parser column 0 is not data:
# the wrapped /1 must find x1, not the "1" Row# cell, and N must not walk back through the
# Row # column either. The last N searches from the header and must still wrap to the
# file's last match.
test-sheet-find-prev-header: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'Row #,A,B\n1,x1,alpha-one\n2,x2,beta\n3,x3,alpha-three\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 10 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "k" "l" "l" && \
	${EXPECT} $@ header && \
	tmux -L $@ send-keys -t $@ "/" "alpha" ENTER && \
	${EXPECT} $@ found-header && \
	tmux -L $@ send-keys -t $@ "N" && \
	${EXPECT} $@ wrap-prev && \
	tmux -L $@ send-keys -t $@ "/" "1" ENTER && \
	${EXPECT} $@ wrap-next && \
	tmux -L $@ send-keys -t $@ "N" && \
	${EXPECT} $@ prev && \
	tmux -L $@ send-keys -t $@ "/" "alpha" ENTER "k" && \
	${EXPECT} $@ header-back && \
	tmux -L $@ send-keys -t $@ "N" && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# N through a file larger than one screen buffer: with the index ready, find previous walks
# backwards an index block (1024 rows) at a time, so the rows on a block edge are the ones a
# gap in the walk would skip. The needle stages pin the row order across the walk. The last
# N starts at row 1876, whose first block (1025..1876) holds no pin: the walk must step into
# the next block and reach its last row, 1024, or a gap at the seam would report "Not found".
# The stages pin seam results; a single top scan would produce the same values. G waits for
# the index: EXPECT retries until it lands on the true last row.
test-sheet-find-prev-chunks: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@awk 'BEGIN{print "A,B"; for(i=1;i<=3000;i++){ if(i==5) print "5,needle-a"; \
	  else if(i==1024) print "1024,pin-c"; else if(i==1876) print "1876,needle-d"; \
	  else if(i==1877) print "1877,needle-c"; else if(i==2900) print "2900,needle-b"; \
	  else printf "%d,r%d\n", i, i }}' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 8 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ "G" && \
	${EXPECT} $@ bottom && \
	tmux -L $@ send-keys -t $@ "/" "needle" ENTER && \
	${EXPECT} $@ wrap-next && \
	tmux -L $@ send-keys -t $@ "N" && \
	${EXPECT} $@ wrap-prev && \
	tmux -L $@ send-keys -t $@ "N" && \
	${EXPECT} $@ prev-chunk-start && \
	tmux -L $@ send-keys -t $@ "N" && \
	${EXPECT} $@ prev-chunk-end && \
	tmux -L $@ send-keys -t $@ "N" && \
	${EXPECT} $@ prev-top && \
	tmux -L $@ send-keys -t $@ "n" && \
	${EXPECT} $@ next-1 && \
	tmux -L $@ send-keys -t $@ "n" && \
	${EXPECT} $@ next-2 && \
	tmux -L $@ send-keys -t $@ "n" && \
	${EXPECT} $@ next-3 && \
	tmux -L $@ send-keys -t $@ "n" && \
	${EXPECT} $@ wrap-next-again && \
	tmux -L $@ send-keys -t $@ "/" "pin" ENTER && \
	${EXPECT} $@ pin-found && \
	tmux -L $@ send-keys -t $@ "1876G" && \
	${EXPECT} $@ pin-jump && \
	tmux -L $@ send-keys -t $@ "N" && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# A blank row is data, not an "empty header row". find seeks via the row index and
# resumes parsing mid-file, where zsv would otherwise drop leading blank rows -- which
# used to make every reported row number short by the number dropped, landing the cursor
# that many rows above the match. Two blank rows here, so the pre-fix offset is two.
test-sheet-find-blank-rows: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(printf 'h0,h1,h2\n,,\n,,\n'; printf 'r%s,s%s,t%s\n' 1 1 1; printf 'x,y,166UNIQ\n'; \
	  for i in 2 3 4 5 6 7 8 9 10; do printf 'r%s,s%s,t%s\n' $$i $$i $$i; done) > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 100 -y 10 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "/" "166UNIQ" ENTER && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# Reloading the buffer mid-file must not lose blank rows, and must not leave the
# previous occupant's cells behind. Needs a file larger than the 1024-row screen
# buffer so that G then gg actually forces a reload through the row index.
test-sheet-reload-blank-rows: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@awk 'BEGIN{print "id,val"; print ","; print ","; for(i=3;i<=4000;i++) printf "%d,R%d\n", i, i}' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 60 -y 8 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "G" && \
	${EXPECT} $@ bottom && \
	tmux -L $@ send-keys -t $@ "g" "g" && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# edit cells (key and command), rename a header, refuse :q while modified, save in place
test-sheet-edit-save: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B,C\n1,x,y\n2,"a,b",z\n3,p,q\n' > ${TMP_DIR}/$@.csv && chmod 640 ${TMP_DIR}/$@.csv
	@rm -f ${TMP_DIR}/$@-copy.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 8 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "l" "i" Enter && \
	${EXPECT} $@ unchanged && \
	tmux -L $@ send-keys -t $@ "i" C-a "X" Enter && \
	${EXPECT} $@ edited && \
	tmux -L $@ send-keys -t $@ "j" "j" ':cell "new, \"v\""' Enter && \
	tmux -L $@ send-keys -t $@ "j" "l" "i" C-a Enter && \
	tmux -L $@ send-keys -t $@ "g" "g" "k" "i" C-a "HDR" Enter && \
	tmux -L $@ send-keys -t $@ "i" Escape && \
	${EXPECT} $@ header && \
	tmux -L $@ send-keys -t $@ ":w $@-copy.csv" Enter ":q" Enter && \
	${EXPECT} $@ unsaved && \
	tmux -L $@ send-keys -t $@ Escape ":w" Enter && \
	${EXPECT} $@ saved && \
	tmux -L $@ send-keys -t $@ ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	cmp ${TMP_DIR}/$@.csv expected/$@.csv && cmp ${TMP_DIR}/$@-copy.csv expected/$@.csv && \
	[ -n "$$(find ${TMP_DIR}/$@.csv -perm 640)" ] && ${TEST_PASS} || ${TEST_FAIL})

# edits on the index path (last row, row 500), in-place save, then navigate the rewritten file
test-sheet-edit-inplace-big: ${BUILD_DIR}/bin/zsv_sheet${EXE} worldcitiespop_mil.csv ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@cp worldcitiespop_mil.csv ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	export EXPECT_TIMEOUT=20 && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ "G" "l" "i" C-a "LAST" Enter && \
	tmux -L $@ send-keys -t $@ "500G" "l" "l" "i" C-a "ROW500" Enter "G" && \
	${EXPECT} $@ reloaded && \
	tmux -L $@ send-keys -t $@ "500G" ":w" Enter && \
	${EXPECT} $@ saved && \
	tmux -L $@ send-keys -t $@ "g" "g" "G" && \
	${EXPECT} $@ bottom && \
	tmux -L $@ send-keys -t $@ ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	sed -e '501s/,Qiu Quldi,/,ROW500,/' -e '1000001s/^ru,/LAST,/' worldcitiespop_mil.csv | cmp - ${TMP_DIR}/$@.csv && \
	${TEST_PASS} || ${TEST_FAIL})

# a modified view refuses the first <esc> and discards on the second; a saved one closes.
# A view saved as an existing file is named as typed; a file saved as new gets the
# permissions the umask gives a new file
test-sheet-edit-filter: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B\n1,foo\n2,bar\n3,food\n' > ${TMP_DIR}/$@.csv
	@printf 'old\n' > ${TMP_DIR}/$@-out.csv && rm -f ${TMP_DIR}/$@-other.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 132 -y 8 -d -s $@ "cd ${TMP_DIR} && umask 027 && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "f" "foo" Enter && \
	${EXPECT} $@ filtered && \
	tmux -L $@ send-keys -t $@ "l" "l" "i" C-a "EDITED" Enter Escape && \
	${EXPECT} $@ esc-refused && \
	tmux -L $@ send-keys -t $@ "j" "i" C-a "E2" Enter && \
	${EXPECT} $@ edited-again && \
	tmux -L $@ send-keys -t $@ Escape && \
	${EXPECT} $@ esc-refused-again && \
	tmux -L $@ send-keys -t $@ Escape && \
	${EXPECT} $@ discarded && \
	tmux -L $@ send-keys -t $@ "f" "foo" Enter && \
	${EXPECT} $@ filtered && \
	tmux -L $@ send-keys -t $@ "i" && \
	${EXPECT} $@ rownum-refused && \
	tmux -L $@ send-keys -t $@ "l" "l" "i" C-a "EDITED" Enter ":w $@.csv" Enter && \
	${EXPECT} $@ open-elsewhere && \
	tmux -L $@ send-keys -t $@ ":w" Enter "$@-out.csv" Enter && \
	${EXPECT} $@ saved-as && \
	tmux -L $@ send-keys -t $@ "j" "i" C-a "FOOD2" Enter ":w $@-other.csv" Enter && \
	${EXPECT} $@ saved-elsewhere && \
	tmux -L $@ send-keys -t $@ ":w" Enter && \
	${EXPECT} $@ saved-again && \
	tmux -L $@ send-keys -t $@ Escape ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	cmp ${TMP_DIR}/$@-out.csv expected/$@-out.csv && cmp ${TMP_DIR}/$@-other.csv expected/$@-out.csv && \
	[ -n "$$(find ${TMP_DIR}/$@-other.csv -perm 640)" ] && \
	printf 'A,B\n1,foo\n2,bar\n3,food\n' | cmp - ${TMP_DIR}/$@.csv && ${TEST_PASS} || ${TEST_FAIL})

# find reads the file, so it must see an unsaved edit
test-sheet-edit-find: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@awk 'BEGIN{print "id,val"; for(i=1;i<=3000;i++) printf "%d,R%d\n", i, i}' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 60 -y 8 -d -s $@ "${PREFIX} $< ${TMP_DIR}/$@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "2500G" "l" "l" "i" C-a "needle" Enter "g" "g" "/" "needle" Enter && \
	${EXPECT} $@ found && \
	tmux -L $@ send-keys -t $@ ":q!" Enter && \
	${WAIT_FOR_EXIT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# saves that would lose data are refused; a tab-delimited file saves to CSV with the
# quoting CSV needs
test-sheet-edit-refuse: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A\tB\n1\tx,y\n' > ${TMP_DIR}/$@.tsv
	@rm -f ${TMP_DIR}/$@-out.csv ${TMP_DIR}/$@-wide-out.csv
	@awk 'BEGIN{for(r=0;r<2;r++){for(i=0;i<1100;i++) printf "%s%s", (i?",":""), (r?i:"c" i); print ""}}' > ${TMP_DIR}/$@-wide.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 132 -y 5 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.tsv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "l" "i" C-a "Q" Enter ":w" Enter && \
	${EXPECT} $@ tsv-in-place && \
	tmux -L $@ send-keys -t $@ ":w $@-out.csv" Enter && \
	${EXPECT} $@ saved-csv && \
	tmux -L $@ send-keys -t $@ "g" "g" "/" "x,y" Enter && \
	${EXPECT} $@ found-after-commit && \
	tmux -L $@ send-keys -t $@ "e" "$@-wide.csv" Enter "l" "i" C-a "W" Enter ":w $@-wide-out.csv" Enter && \
	${EXPECT} $@ too-wide && \
	tmux -L $@ send-keys -t $@ Escape Escape && \
	${EXPECT} $@ reloaded-after-commit && \
	tmux -L $@ send-keys -t $@ ":q!" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	printf 'A\tB\n1\tx,y\n' | cmp - ${TMP_DIR}/$@.tsv && \
	printf 'A,B\nQ,"x,y"\n' | cmp - ${TMP_DIR}/$@-out.csv && \
	[ ! -e ${TMP_DIR}/$@-wide-out.csv ] && ${TEST_PASS} || ${TEST_FAIL})

# a save to a file without write permission is refused and leaves the file as it was. The
# superuser can write any file, so the test is skipped when run as root
test-sheet-edit-read-only: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@if [ "$$(id -u)" = 0 ]; then echo "$@: skipped: root can write a read-only file"; exit 0; fi; \
	echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf; \
	printf 'A,B\n1,x\n' > ${TMP_DIR}/$@.csv; \
	rm -f ${TMP_DIR}/$@-ro.csv; printf 'A,B\n1,x\n' > ${TMP_DIR}/$@-ro.csv && chmod 444 ${TMP_DIR}/$@-ro.csv; \
	(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "l" "i" C-a "Q" Enter ":w $@-ro.csv" Enter && \
	${EXPECT} $@ refused && \
	tmux -L $@ send-keys -t $@ ":q!" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	printf 'A,B\n1,x\n' | cmp - ${TMP_DIR}/$@-ro.csv && ${TEST_PASS} || ${TEST_FAIL})

# parser options that skip rows make an in-place rewrite lossy, so it is refused
test-sheet-edit-refuse-opts: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'junk\nA,B\n1,x\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 132 -y 5 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< -R 1 $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "l" "i" C-a "Q" Enter ":w" Enter && \
	${EXPECT} $@ refused && \
	tmux -L $@ send-keys -t $@ "g" "g" "/" "x" Enter ":w" Enter && \
	${EXPECT} $@ refused-after-commit && \
	tmux -L $@ send-keys -t $@ "f" "x" Enter && \
	${EXPECT} $@ filtered-after-commit && \
	tmux -L $@ send-keys -t $@ ":q!" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	printf 'junk\nA,B\n1,x\n' | cmp - ${TMP_DIR}/$@.csv && ${TEST_PASS} || ${TEST_FAIL})

# saving through a symbolic link replaces the file it names, and a link to nothing or a
# directory is refused; a leading blank line is not a reason to refuse (the parser only
# notes that it skipped it)
test-sheet-edit-symlink: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf '\nA,B\n1,x\n' > ${TMP_DIR}/$@-real.csv && rm -f ${TMP_DIR}/$@.csv && ln -s $@-real.csv ${TMP_DIR}/$@.csv
	@rm -rf ${TMP_DIR}/$@-dangling.csv ${TMP_DIR}/$@-missing.csv ${TMP_DIR}/$@-dir ${TMP_DIR}/$@-alias.tsv && ln -s $@-missing.csv ${TMP_DIR}/$@-dangling.csv && \
	  mkdir ${TMP_DIR}/$@-dir && ln -s $@-real.csv ${TMP_DIR}/$@-alias.tsv
	@printf 'A\tB\n' > ${TMP_DIR}/$@-real.tsv && rm -f ${TMP_DIR}/$@-to-tsv.csv && ln -s $@-real.tsv ${TMP_DIR}/$@-to-tsv.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 132 -y 5 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "l" "i" C-a "Q" Enter ":w" Enter && \
	${EXPECT} $@ saved && \
	tmux -L $@ send-keys -t $@ ":w $@-dangling.csv" Enter && \
	${EXPECT} $@ dangling && \
	tmux -L $@ send-keys -t $@ ":w $@-dir" Enter && \
	${EXPECT} $@ directory && \
	tmux -L $@ send-keys -t $@ ":w $@-alias.tsv" Enter && \
	${EXPECT} $@ tsv-name && \
	tmux -L $@ send-keys -t $@ ":w $@-to-tsv.csv" Enter && \
	${EXPECT} $@ tsv-file && \
	tmux -L $@ send-keys -t $@ ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	[ -L ${TMP_DIR}/$@.csv ] && [ ! -e ${TMP_DIR}/$@-missing.csv ] && printf 'A\tB\n' | cmp - ${TMP_DIR}/$@-real.tsv && printf 'A,B\nQ,x\n' | cmp - ${TMP_DIR}/$@-real.csv && ${TEST_PASS} || ${TEST_FAIL})

# the prompt starts with the current value, multibyte characters included
test-sheet-edit-utf8: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A\nD\303\244tt\346\227\245\346\234\254\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 60 -y 5 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "l" "i" BSpace && \
	${EXPECT} $@ prompt && \
	tmux -L $@ send-keys -t $@ Enter ":w" Enter ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	printf 'A\nD\303\244tt\346\227\245\n' | cmp - ${TMP_DIR}/$@.csv && ${TEST_PASS} || ${TEST_FAIL})

# CRLF-only row ends would be lost by a rewrite (saving writes LF), so it is refused
test-sheet-edit-only-crlf: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B\r\n1,x\r\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 132 -y 5 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< --only-crlf $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "l" "i" C-a "Q" Enter ":w" Enter && \
	${EXPECT} $@ refused && \
	tmux -L $@ send-keys -t $@ ":q!" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	printf 'A,B\r\n1,x\r\n' | cmp - ${TMP_DIR}/$@.csv && ${TEST_PASS} || ${TEST_FAIL})

# edits committed twice (each find writes them to a new data file), a further edit, then
# :w over the opened file: the view keeps reading its data file and still shows every edit
test-sheet-edit-recommit: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@awk 'BEGIN{print "id,val"; for(i=1;i<=3000;i++) printf "%d,R%d\n", i, i}' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 60 -y 8 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "10G" "l" "l" "i" C-a "E1" Enter "g" "g" "/" "E1" Enter && \
	tmux -L $@ send-keys -t $@ "2000G" "i" C-a "E2" Enter "g" "g" "/" "E2" Enter && \
	${EXPECT} $@ second-commit && \
	tmux -L $@ send-keys -t $@ "20G" "i" C-a "E3" Enter ":w" Enter && \
	${EXPECT} $@ saved && \
	tmux -L $@ send-keys -t $@ "G" "18G" && \
	${EXPECT} $@ after-save && \
	tmux -L $@ send-keys -t $@ ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	awk 'BEGIN{print "id,val"; for(i=1;i<=3000;i++) printf "%d,%s\n", i, (i==10 ? "E1" : (i==2000 ? "E2" : (i==20 ? "E3" : "R" i)))}' | \
	cmp - ${TMP_DIR}/$@.csv && ${TEST_PASS} || ${TEST_FAIL})

# saving to another name (a hard link) of the opened file: that name gets the new file,
# and the view, still reading the old one, keeps its edits and stays modified
test-sheet-edit-hardlink: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@awk 'BEGIN{print "id,val"; for(i=1;i<=3000;i++) printf "%d,R%d\n", i, i}' > ${TMP_DIR}/$@.csv
	@rm -f ${TMP_DIR}/$@-link.csv && ln ${TMP_DIR}/$@.csv ${TMP_DIR}/$@-link.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 132 -y 8 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "l" "l" "i" C-a "LONGER-VALUE" Enter ":w $@-link.csv" Enter && \
	${EXPECT} $@ saved && \
	tmux -L $@ send-keys -t $@ "G" && \
	${EXPECT} $@ bottom && \
	tmux -L $@ send-keys -t $@ "g" "g" ":q" Enter && \
	${EXPECT} $@ still-modified && \
	tmux -L $@ send-keys -t $@ Escape ":q!" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	awk 'BEGIN{print "id,val"; for(i=1;i<=3000;i++) printf "%d,R%d\n", i, i}' | cmp - ${TMP_DIR}/$@.csv && \
	awk 'BEGIN{print "id,val"; for(i=1;i<=3000;i++) printf "%d,%s\n", i, (i==1 ? "LONGER-VALUE" : "R" i)}' | \
	  cmp - ${TMP_DIR}/$@-link.csv && ${TEST_PASS} || ${TEST_FAIL})

# edit mode: printable keys (digits too) type into the cell under the cursor; Enter (keypad
# Enter too), Tab, Shift-Tab and arrows store and move; F2 edits the current value; Delete
# clears; <esc> cancels typing, and otherwise leaves the mode; <ctrl>s saves. The status
# names the key that saves in the current mode
test-sheet-edit-mode: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B,C\n1,x,y\n2,"a,b",z\n3,p,q\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 8 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ ":editmode" Enter && \
	${EXPECT} $@ on && \
	tmux -L $@ send-keys -t $@ "/" && \
	${EXPECT} $@ rownum && \
	tmux -L $@ send-keys -t $@ Right "1" "2" Enter Tab "x" "y" "z" Enter && \
	${EXPECT} $@ typed && \
	tmux -L $@ send-keys -t $@ Up F2 BSpace "Z" Enter && \
	${EXPECT} $@ f2 && \
	tmux -L $@ send-keys -t $@ "k" Up DC && \
	${EXPECT} $@ cleared && \
	tmux -L $@ send-keys -t $@ Down "m" && \
	${EXPECT} $@ typing && \
	tmux -L $@ send-keys -t $@ Escape && \
	${EXPECT} $@ cancelled && \
	tmux -L $@ send-keys -t $@ BTab "7" Up && \
	${EXPECT} $@ shift-tab && \
	tmux -L $@ send-keys -t $@ "q" Right "r" Left Right BSpace Left "s" Down "é" Up "t" BTab && \
	${EXPECT} $@ typed-nav && \
	tmux -L $@ send-keys -t $@ C-s && \
	${EXPECT} $@ saved && \
	tmux -L $@ send-keys -t $@ Escape && \
	${EXPECT} $@ left && \
	tmux -L $@ send-keys -t $@ "k" && \
	${EXPECT} $@ normal-keys && \
	tmux -L $@ send-keys -t $@ ":editmode" Enter Right "u" KPEnter Escape && \
	${EXPECT} $@ left-modified && \
	tmux -L $@ send-keys -t $@ ":editmode" Enter && \
	${EXPECT} $@ reentered && \
	tmux -L $@ send-keys -t $@ Escape ":q!" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	printf 'A,B,C\n12,x,y\nt,,z\n\303\251,k,q\n' | cmp - ${TMP_DIR}/$@.csv && ${TEST_PASS} || ${TEST_FAIL})

# F2 cannot start from a value longer than the prompt line (the hint names :cell, which works
# outside edit mode); a paste that would not fit the line is refused; a value the screen may
# have cut short cannot be copied (whatever the bytes at the cut)
test-sheet-edit-mode-long: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@awk 'BEGIN{printf "A\n"; for(i=0;i<100;i++) printf "x"; print ""; for(i=0;i<33000;i++) printf "y"; print ""; \
	  for(i=0;i<8200;i++) printf "\360\237\230\200"; print ""; \
	  for(i=0;i<32762;i++) printf "z"; for(i=0;i<8;i++) printf "\223"; for(i=0;i<100;i++) printf "z"; print ""}' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ ":editmode" Enter Right F2 && \
	${EXPECT} $@ refused && \
	tmux -L $@ send-keys -t $@ C-c Down C-c && \
	${EXPECT} $@ copy-too-long && \
	tmux -L $@ send-keys -t $@ "a" C-v Enter && \
	${EXPECT} $@ paste-too-long && \
	tmux -L $@ send-keys -t $@ C-c && \
	${EXPECT} $@ copy-utf8-cut && \
	tmux -L $@ send-keys -t $@ Down C-c && \
	${EXPECT} $@ copy-invalid-utf8-cut && \
	tmux -L $@ send-keys -t $@ Escape ":q!" Enter && \
	${WAIT_FOR_EXIT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# a value cut short with no character boundary to cut at (bytes that are not UTF-8) is still
# known to be cut, so <ctrl>c refuses it and the <ctrl>v that follows has nothing to paste:
# the buffer stays unmodified and :q quits without asking
test-sheet-edit-mode-no-boundary: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@awk 'BEGIN{print "A,B"; for(i=0;i<33000;i++) printf "\200"; print ",x"}' > ${TMP_DIR}/$@.csv
	@cp ${TMP_DIR}/$@.csv ${TMP_DIR}/$@-orig.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "exec sh -c 'cd ${TMP_DIR} && ${PREFIX} $< $@.csv 2>$@.err; echo exit=\$$? >> $@.err'" && \
	for i in $$(seq 50); do tmux -L $@ capture-pane -p -t $@ | grep -q 'Row #' && break; sleep 0.1; done && \
	tmux -L $@ send-keys -t $@ ":editmode" Enter Right C-c && \
	for i in $$(seq 50); do tmux -L $@ capture-pane -p -t $@ | grep -q 'Too long to copy' && break; sleep 0.1; done && \
	tmux -L $@ capture-pane -p -t $@ | grep -q 'Too long to copy' && \
	tmux -L $@ send-keys -t $@ Right C-v Escape ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	cmp ${TMP_DIR}/$@-orig.csv ${TMP_DIR}/$@.csv && ${TEST_PASS} || (head -c 2000 ${TMP_DIR}/$@.err; ${TEST_FAIL}))

# clearing a cut cell whose shown prefix is empty (no character boundary to cut at) still
# records the edit, so <ctrl>s writes the empty value
test-sheet-edit-mode-no-boundary-clear: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@awk 'BEGIN{print "A,B"; for(i=0;i<33000;i++) printf "\200"; print ",x"}' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "exec sh -c 'cd ${TMP_DIR} && ${PREFIX} $< $@.csv 2>$@.err; echo exit=\$$? >> $@.err'" && \
	for i in $$(seq 50); do tmux -L $@ capture-pane -p -t $@ | grep -q 'Row #' && break; sleep 0.1; done && \
	tmux -L $@ send-keys -t $@ ":editmode" Enter Right DC C-s && \
	for i in $$(seq 50); do tmux -L $@ capture-pane -p -t $@ | grep -q Saved && break; sleep 0.1; done && \
	tmux -L $@ capture-pane -p -t $@ | grep -q Saved && \
	tmux -L $@ send-keys -t $@ Escape ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	printf 'A,B\n,x\n' | cmp - ${TMP_DIR}/$@.csv && ${TEST_PASS} || (head -c 2000 ${TMP_DIR}/$@.err; ${TEST_FAIL}))

# a cut cell whose shown prefix fits the edit prompt is still refused by F2 and by i, since
# storing the prefix would drop the rest of the value
test-sheet-edit-cut-refused: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@awk 'BEGIN{print "A,B"; printf "ab"; for(i=0;i<33000;i++) printf "\200"; print ",x"}' > ${TMP_DIR}/$@.csv
	@cp ${TMP_DIR}/$@.csv ${TMP_DIR}/$@-orig.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "exec sh -c 'cd ${TMP_DIR} && ${PREFIX} $< $@.csv 2>$@.err; echo exit=\$$? >> $@.err'" && \
	for i in $$(seq 50); do tmux -L $@ capture-pane -p -t $@ | grep -q 'Row #' && break; sleep 0.1; done && \
	tmux -L $@ send-keys -t $@ "l" "i" && \
	for i in $$(seq 50); do tmux -L $@ capture-pane -p -t $@ | grep -q 'Too long to edit' && break; sleep 0.1; done && \
	tmux -L $@ capture-pane -p -t $@ | grep -q 'Too long to edit' && \
	tmux -L $@ send-keys -t $@ ":editmode" Enter Right C-c Left && \
	for i in $$(seq 50); do tmux -L $@ capture-pane -p -t $@ | grep -q 'Copied' && break; sleep 0.1; done && \
	tmux -L $@ capture-pane -p -t $@ | grep -q 'Copied' && \
	tmux -L $@ send-keys -t $@ F2 && \
	for i in $$(seq 50); do tmux -L $@ capture-pane -p -t $@ | grep -q 'EDIT.*Too long to edit' && break; sleep 0.1; done && \
	tmux -L $@ capture-pane -p -t $@ | grep -q 'EDIT.*Too long to edit' && \
	tmux -L $@ send-keys -t $@ Enter C-s && \
	for i in $$(seq 50); do tmux -L $@ capture-pane -p -t $@ | grep -q Saved && break; sleep 0.1; done && \
	tmux -L $@ send-keys -t $@ Escape ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	cmp ${TMP_DIR}/$@-orig.csv ${TMP_DIR}/$@.csv && ${TEST_PASS} || (head -c 2000 ${TMP_DIR}/$@.err; ${TEST_FAIL}))

# the footer shows a value longer than the screen holds, clipped at the screen edge
test-sheet-footer-long: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@awk 'BEGIN{print "A"; for(i=0;i<1000;i++) printf "y"; print ""}' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ Right && \
	${EXPECT} $@ footer && \
	tmux -L $@ send-keys -t $@ ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# a value too long for the status bar is shown whole, wrapped and centered, after the cursor has
# rested on it (two Rights: past the row-number column, then from the Name to the Description cell).
# The resting stage pins the delay: it compares the screen from 0.4 s after the key until the
# second of rest raises the overlay, so a box that came sooner fails here. The idle stage
# must show the box drawn in reverse, and the moved stage that the key which takes the box away
# still does its work (j moves to row 2)
test-sheet-overlay: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@awk 'BEGIN{s="The quick brown fox jumps over the lazy dog and then keeps running past the fence and into the deep dark woods where nobody ever goes at night"; printf "Name,Description\nalpha,%s\nbeta,short\n", s}' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 24 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	sleep 2 && \
	tmux -L $@ send-keys -t $@ Right Right && \
	sleep 0.4 && \
	export EXPECT_TIMEOUT=1 && \
	${EXPECT} $@ resting && \
	export EXPECT_TIMEOUT=2 && \
	${EXPECT} $@ idle && \
	tmux -L $@ capture-pane -t $@ -p -e | grep -q -E "$$(printf '\033')\[7m[^[:cntrl:]]*The quick brown fox jumps over the lazy dog" && \
	tmux -L $@ send-keys -t $@ ":" && \
	${EXPECT} $@ prompt && \
	tmux -L $@ send-keys -t $@ Escape && \
	tmux -L $@ send-keys -t $@ "j" && \
	${EXPECT} $@ moved && \
	tmux -L $@ send-keys -t $@ ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# a value with more lines than the screen holds: the last row of the overlay says how many are not
# shown, and shrinking the pane to 21 columns makes that note fall back to a bare mark
test-sheet-overlay-more: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@awk 'BEGIN{s="the quick brown fox jumps over the lazy dog and then keeps running past the fence"; printf "Name,Description\nalpha,"; for(i=0;i<6;i++) printf "%s%s", (i?" ":""), s; print ""}' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ Right Right && \
	export EXPECT_TIMEOUT=2 && \
	${EXPECT} $@ idle && \
	tmux -L $@ resize-window -t $@ -x 21 -y 5 && \
	tmux -L $@ send-keys -t $@ h l && \
	${EXPECT} $@ narrow && \
	tmux -L $@ send-keys -t $@ ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# <ctrl>s in edit mode on a view without a file of its own asks for a name
test-sheet-edit-mode-saveas: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B\n1,x\n2,y\n' > ${TMP_DIR}/$@.csv && rm -f ${TMP_DIR}/$@-out.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "f" "2" Enter && \
	${EXPECT} $@ filtered && \
	tmux -L $@ send-keys -t $@ ":editmode" Enter Right Right "W" Tab C-s && \
	${EXPECT} $@ save-as && \
	tmux -L $@ send-keys -t $@ "$@-out.csv" Enter && \
	${EXPECT} $@ saved && \
	tmux -L $@ send-keys -t $@ Escape Escape ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	printf 'A,B\n2,W\n' | cmp - ${TMP_DIR}/$@-out.csv && ${TEST_PASS} || ${TEST_FAIL})

# <ctrl>o row keys in edit mode: O inserts above the cursor and o below it, each an empty row
# as wide as the header, with the cursor on its first cell; d d and d r delete the row (the
# last row's delete leaves the cursor on the new last row and the old row off the screen);
# on the header, o inserts the first data row, O a new header and d d deletes it. A pending
# cell edit survives each rewrite, and goes with a deleted row; an unknown key cancels with a
# message, <esc> silently
test-sheet-rows: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B,C\n1,x,y\n2,"a,b",z\n3,p,q\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 10 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ ":editmode" Enter Right "X" Enter C-o && \
	${EXPECT} $@ prefix && \
	tmux -L $@ send-keys -t $@ "O" && \
	${EXPECT} $@ above && \
	tmux -L $@ send-keys -t $@ "n" Tab "m" Enter C-o "o" "o" Enter C-o "d" "d" && \
	${EXPECT} $@ deleted-last && \
	tmux -L $@ send-keys -t $@ Up Up Up Up C-o "o" "f" Enter C-o "x" && \
	${EXPECT} $@ cancelled && \
	tmux -L $@ send-keys -t $@ C-o Escape Down "w" Enter Up C-o "d" "r" && \
	${EXPECT} $@ deleted && \
	tmux -L $@ send-keys -t $@ Up Up Up C-o "O" "h" "1" Tab "h" "2" Tab "z" Enter Up C-o "O" && \
	${EXPECT} $@ header-above && \
	tmux -L $@ send-keys -t $@ C-o "d" "d" C-s && \
	${EXPECT} $@ saved && \
	tmux -L $@ send-keys -t $@ Escape ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	printf 'h1,h2,z\nA,B,C\nf,,\nX,x,y\n2,"a,b",z\no,,\n' | cmp - ${TMP_DIR}/$@.csv && ${TEST_PASS} || ${TEST_FAIL})

# <ctrl>o column keys and commands in normal mode: c on the last column appends an empty cell to
# every row, d c takes it away (and $ then stops at the last column), C inserts on the left;
# deleting a column moves a hidden column to its right along, and the cursor to a visible column;
# :insert-column left, :delete-column, and the usage message for a bad argument. A pending edit
# in a deleted column goes with it, and one to its right moves left with its column
test-sheet-columns: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B,C\n1,"x,y",2\n3,4,5\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "$$" C-o "c" && \
	${EXPECT} $@ appended && \
	tmux -L $@ send-keys -t $@ C-o "d" "c" "$$" && \
	${EXPECT} $@ deleted && \
	tmux -L $@ send-keys -t $@ "^" Right C-o "C" ":cell new" Enter "$$" ":hide-column" Enter C-o "d" "c" && \
	${EXPECT} $@ hidden-moved && \
	tmux -L $@ send-keys -t $@ ":unhide-column" Enter ":insert-column left" Enter ":delete-column" Enter && \
	${EXPECT} $@ commands && \
	tmux -L $@ send-keys -t $@ ":insert-column bad" Enter && \
	${EXPECT} $@ usage && \
	tmux -L $@ send-keys -t $@ "^" Right ":cell p" Enter Right ":cell q" Enter Left C-o "d" "c" ":w" Enter ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	printf 'A,C\nq,2\n3,5\n' | cmp - ${TMP_DIR}/$@.csv && ${TEST_PASS} || ${TEST_FAIL})

# ragged rows: a column op changes only rows that have a cell at the cursor's column; c on the
# last column of a file whose widest row is a data row reaches the new column at once; an
# inserted row is as wide as the header, whatever the width of the rows around it
test-sheet-columns-ragged: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B\n1\n2,3,4\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ Right C-o "C" Down "$$" C-o "c" ":cell z" Enter && \
	${EXPECT} $@ appended && \
	tmux -L $@ send-keys -t $@ "^" Right Right Right C-o "C" Up C-o "o" ":w" Enter ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	printf ',A,,B\n,1\n,,,\n,2,,3,4,z\n' | cmp - ${TMP_DIR}/$@.csv && ${TEST_PASS} || ${TEST_FAIL})

# row and column ops are refused, with the reason, on the row-number column (column ops), in a
# pivot result (also once saved under a name, which gives it a file), in help, while
# :compare is on (column ops), and for the only row or the only column
test-sheet-rows-refused: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B\n1,x\n2,y\n' > ${TMP_DIR}/$@.csv
	@printf 'A\n' > ${TMP_DIR}/$@-1.csv
	@rm -f ${TMP_DIR}/$@-p.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ Left C-o "c" && \
	${EXPECT} $@ rownum && \
	tmux -L $@ send-keys -t $@ Right "v" C-o "o" && \
	${EXPECT} $@ pivot && \
	tmux -L $@ send-keys -t $@ ":w $@-p.csv" Enter C-o "o" && \
	${EXPECT} $@ pivot-saved && \
	tmux -L $@ send-keys -t $@ Escape "?" C-o "o" && \
	${EXPECT} $@ help && \
	tmux -L $@ send-keys -t $@ Escape ":compare 1v2" Enter C-o "c" && \
	${EXPECT} $@ compare && \
	tmux -L $@ send-keys -t $@ ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@-1.csv" && \
	${EXPECT} $@ open-1 && \
	tmux -L $@ send-keys -t $@ Up C-o "d" "d" && \
	${EXPECT} $@ only-row && \
	tmux -L $@ send-keys -t $@ Right ":cell z" Enter C-o "d" "c" && \
	${EXPECT} $@ only-column && \
	tmux -L $@ send-keys -t $@ ":w" Enter ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	printf 'A,B\n1,x\n2,y\n' | cmp - ${TMP_DIR}/$@.csv && printf 'z\n' | cmp - ${TMP_DIR}/$@-1.csv && \
	${TEST_PASS} || ${TEST_FAIL})

# a filter or sort result takes row and column inserts and deletes as an opened file does. Its
# Row # header row cannot move, and its last data column cannot be deleted. :w and :save leave
# out the Row # column the result added; :save-rownum keeps it; :save writes nothing when
# nothing changed. A file's own Row # column is saved. The opened file is unchanged. A sort of
# a filter result saves without the filter's Row #, also with one data column and a blank header.
# A :where result takes row deletes too. A first save with :save-rownum leaves the result unnamed.
# :save-rownum refuses the view's own file. A pivot keeps its key column named Row #; a drill-down
# drops the Row # that it or the filter beneath the pivot added, and keeps a file's own. A filter
# of a file whose own Row # became its first column after an edit keeps that column on :w
test-sheet-rows-derived: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B\n1,x\n2,y\n12,z\n' > ${TMP_DIR}/$@.csv
	@printf 'Row #,A\n7,a\n8,b\n' > ${TMP_DIR}/$@-r.csv
	@printf 'A\n1\n2\n11\n' > ${TMP_DIR}/$@-1.csv
	@printf 'A,Row #,B\n1,7,x\n2,8,y\n' > ${TMP_DIR}/$@-m.csv
	@rm -f ${TMP_DIR}/$@-f.csv ${TMP_DIR}/$@-fr.csv ${TMP_DIR}/$@-s.csv ${TMP_DIR}/$@-fs.csv \
	  ${TMP_DIR}/$@-fr1.csv ${TMP_DIR}/$@-pv.csv ${TMP_DIR}/$@-pvd.csv ${TMP_DIR}/$@-dd.csv ${TMP_DIR}/$@-fdd.csv \
	  ${TMP_DIR}/$@-rdd.csv ${TMP_DIR}/$@-mf.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ Right "f" "2" Enter Right C-o "c" && \
	${EXPECT} $@ filter-insert && \
	tmux -L $@ send-keys -t $@ ":cell q" Enter Up C-o "O" && \
	${EXPECT} $@ header-refused && \
	tmux -L $@ send-keys -t $@ Escape && \
	${EXPECT} $@ discard-offer && \
	tmux -L $@ send-keys -t $@ ":save" Enter && \
	${EXPECT} $@ save-as && \
	tmux -L $@ send-keys -t $@ "$@-f.csv" Enter && \
	${EXPECT} $@ saved && \
	tmux -L $@ send-keys -t $@ ":save" Enter && \
	${EXPECT} $@ unchanged && \
	tmux -L $@ send-keys -t $@ ":save-rownum" Enter && \
	${EXPECT} $@ rownum-own-refused && \
	tmux -L $@ send-keys -t $@ ":save-rownum $@-fr.csv" Enter Escape "O" Down C-o "d" "d" && \
	${EXPECT} $@ sort-delete && \
	tmux -L $@ send-keys -t $@ ":w $@-s.csv" Enter Escape ":save" Enter && \
	${EXPECT} $@ file-unchanged && \
	tmux -L $@ send-keys -t $@ ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@-r.csv" && \
	${EXPECT} $@ open-r && \
	tmux -L $@ send-keys -t $@ Right C-o "d" "c" && \
	${EXPECT} $@ last-column && \
	tmux -L $@ send-keys -t $@ Up C-o "d" "d" && \
	${EXPECT} $@ header-delete-refused && \
	tmux -L $@ send-keys -t $@ C-o "c" ":save" Enter Left "v" && \
	${EXPECT} $@ own-pivot && \
	tmux -L $@ send-keys -t $@ Enter ":w $@-rdd.csv" Enter && \
	${EXPECT} $@ own-drill-saved && \
	tmux -L $@ send-keys -t $@ Escape Escape ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@-1.csv" && \
	${EXPECT} $@ open-1 && \
	tmux -L $@ send-keys -t $@ "f" "1" Enter ":save-rownum $@-fr1.csv" Enter ":w" Enter && \
	${EXPECT} $@ rownum-first && \
	tmux -L $@ send-keys -t $@ Escape "O" && \
	${EXPECT} $@ filter-sort && \
	tmux -L $@ send-keys -t $@ ":save" Enter && \
	${EXPECT} $@ filter-sort-save-as && \
	tmux -L $@ send-keys -t $@ "$@-fs.csv" Enter Right Up ':cell ""' Enter ":w" Enter && \
	${EXPECT} $@ filter-sort-saved && \
	tmux -L $@ send-keys -t $@ Escape Escape "f" "1" Enter "v" ":w $@-pv.csv" Enter Enter ":w $@-pvd.csv" Enter && \
	${EXPECT} $@ pivot-drill-saved && \
	tmux -L $@ send-keys -t $@ Escape Escape Right "v" Enter ":w $@-fdd.csv" Enter && \
	${EXPECT} $@ filter-drill-saved && \
	tmux -L $@ send-keys -t $@ Escape Escape Escape Right "v" Enter ":w $@-dd.csv" Enter && \
	${EXPECT} $@ drill-saved && \
	tmux -L $@ send-keys -t $@ Escape Escape ":where" Enter "A > 1" Enter Down C-o "d" "d" && \
	${EXPECT} $@ where-delete && \
	tmux -L $@ send-keys -t $@ ":q!" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@-m.csv" && \
	${EXPECT} $@ open-m && \
	tmux -L $@ send-keys -t $@ Right C-o "d" "c" "f" "x" Enter ":w $@-mf.csv" Enter && \
	${EXPECT} $@ moved-rownum-saved && \
	tmux -L $@ send-keys -t $@ Escape ":q!" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	printf 'A,B\n1,x\n2,y\n12,z\n' | cmp - ${TMP_DIR}/$@.csv && \
	printf '\n11\n1\n' | cmp - ${TMP_DIR}/$@-fs.csv && \
	printf 'Row #,A\n1,1\n3,11\n' | cmp - ${TMP_DIR}/$@-fr1.csv && \
	printf 'Row #,Count\n1,1\n3,1\n' | cmp - ${TMP_DIR}/$@-pv.csv && \
	printf 'A\n1\n' | cmp - ${TMP_DIR}/$@-pvd.csv && \
	printf 'A\n1\n' | cmp - ${TMP_DIR}/$@-fdd.csv && \
	printf 'A\n1\n' | cmp - ${TMP_DIR}/$@-dd.csv && \
	printf 'A\n1\n2\n11\n' | cmp - ${TMP_DIR}/$@-1.csv && \
	printf 'Row #,B\n7,x\n' | cmp - ${TMP_DIR}/$@-mf.csv && \
	printf 'A,,B\n2,q,y\n12,,z\n' | cmp - ${TMP_DIR}/$@-f.csv && \
	printf 'Row #,A,,B\n2,2,q,y\n3,12,,z\n' | cmp - ${TMP_DIR}/$@-fr.csv && \
	printf 'A,B\n12,z\n1,x\n' | cmp - ${TMP_DIR}/$@-s.csv && \
	printf 'Row #,A,\n7,a,\n8,b,\n' | cmp - ${TMP_DIR}/$@-r.csv && \
	printf 'Row #,A,Blank_Column_1\n7,a,\n' | cmp - ${TMP_DIR}/$@-rdd.csv && \
	${TEST_PASS} || ${TEST_FAIL})

# a blank first row, which a single-column file writes as an empty line, stays a row: after
# O on the header, G reaches the last row and an edit lands on it; saving, to another file or to
# its own, warns that opening the file again skips that row. d d on a header followed by a blank
# row makes the blank row the header
test-sheet-rows-blank-header: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A\n1\n2\n' > ${TMP_DIR}/$@.csv
	@printf 'A\n\nx\n' > ${TMP_DIR}/$@-2.csv
	@rm -f ${TMP_DIR}/$@-c.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 160 -y 7 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ Up C-o "O" && \
	${EXPECT} $@ inserted && \
	tmux -L $@ send-keys -t $@ ":w $@-c.csv" Enter && \
	${EXPECT} $@ saved-copy && \
	printf '\nA\n1\n2\n' | cmp - ${TMP_DIR}/$@-c.csv && \
	tmux -L $@ send-keys -t $@ "G" ":cell z" Enter ":w" Enter && \
	${EXPECT} $@ saved && \
	tmux -L $@ send-keys -t $@ ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	printf '\nA\n1\nz\n' | cmp - ${TMP_DIR}/$@.csv && \
	tmux -L $@ new-session -x 160 -y 7 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@-2.csv" && \
	${EXPECT} $@ open-2 && \
	tmux -L $@ send-keys -t $@ Up Right C-o "d" "d" "G" ":cell q" Enter ":w" Enter && \
	${EXPECT} $@ saved-2 && \
	tmux -L $@ send-keys -t $@ ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	printf '\nq\n' | cmp - ${TMP_DIR}/$@-2.csv && ${TEST_PASS} || ${TEST_FAIL})

# a file taller than the screen buffer: row ops at the end and mid-file use the raw row the
# cursor is on; after deleting the last rows, gg G at once lands on the new last row, and o
# there appends a row after it
test-sheet-rows-large: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(echo n,v; seq 1 3000 | sed 's/.*/&,&/') > ${TMP_DIR}/$@.csv
	@(echo n,v; seq 1 1499 | sed 's/.*/&,&/'; echo new,; seq 1500 2997 | sed 's/.*/&,&/'; echo end,) > ${TMP_DIR}/$@-expected.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "G" C-o "d" "d" C-o "d" "d" C-o "d" "d" "g" "g" "G" && \
	${EXPECT} $@ bottom && \
	tmux -L $@ send-keys -t $@ C-o "o" ":cell end" Enter && \
	${EXPECT} $@ appended && \
	tmux -L $@ send-keys -t $@ "1500G" C-o "O" ":cell new" Enter && \
	${EXPECT} $@ inserted && \
	tmux -L $@ send-keys -t $@ ":w" Enter ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	cmp ${TMP_DIR}/$@-expected.csv ${TMP_DIR}/$@.csv && ${TEST_PASS} || ${TEST_FAIL})

# deleting the only data row leaves the cursor on the header, where the next op works; an op
# after :w rewrites the saved file again; a terminal resize while <ctrl>o waits leaves it
# waiting; <ctrl>o <esc> in normal mode cancels only the sequence, with no offer to discard
test-sheet-rows-more: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B\n1,2\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ C-o "d" "d" && \
	${EXPECT} $@ only-header && \
	tmux -L $@ send-keys -t $@ C-o "o" ":cell n" Enter ":w" Enter C-o && \
	tmux -L $@ resize-window -t $@ -x 70 && \
	tmux -L $@ send-keys -t $@ "o" ":cell m" Enter && \
	${EXPECT} $@ resized && \
	tmux -L $@ send-keys -t $@ C-o Escape && \
	${EXPECT} $@ cancelled && \
	tmux -L $@ send-keys -t $@ ":w" Enter ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	printf 'A,B\nn,\nm,\n' | cmp - ${TMP_DIR}/$@.csv && ${TEST_PASS} || ${TEST_FAIL})

# a row delete that takes away the widest row, and with it the cursor's column (or the columns
# the window was scrolled to), leaves the cursor on the last column left, where an edit works;
# a delete that leaves only hidden columns, of the last visible column or of the rows that had
# the visible ones, shows them; a row delete drops a hidden column that no row has any more
test-sheet-rows-shrink: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A\n1\n2,3,4\n' > ${TMP_DIR}/$@.csv
	@(echo A; echo 1; seq 1 30 | paste -sd, -) > ${TMP_DIR}/$@-2.csv
	@printf 'A,B\n1,2\n' > ${TMP_DIR}/$@-3.csv
	@printf 'A\n1,2,3\n' > ${TMP_DIR}/$@-4.csv
	@printf 'A\n1,2,3\n' > ${TMP_DIR}/$@-5.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ Down Right Right C-o "d" "d" && \
	${EXPECT} $@ shrunk && \
	tmux -L $@ send-keys -t $@ ":cell z" Enter ":w" Enter ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	printf 'A\nz\n' | cmp - ${TMP_DIR}/$@.csv && \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@-2.csv" && \
	${EXPECT} $@ open-2 && \
	tmux -L $@ send-keys -t $@ Down "$$" C-o "d" "d" && \
	${EXPECT} $@ scrolled && \
	tmux -L $@ send-keys -t $@ ":q!" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@-3.csv" && \
	${EXPECT} $@ open-3 && \
	tmux -L $@ send-keys -t $@ Right ":hide-column" Enter C-o "d" "c" && \
	${EXPECT} $@ last-visible && \
	tmux -L $@ send-keys -t $@ ":w" Enter ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@-4.csv" && \
	${EXPECT} $@ open-4 && \
	tmux -L $@ send-keys -t $@ Right ":hide-column" Enter C-o "d" "d" && \
	${EXPECT} $@ all-hidden && \
	tmux -L $@ send-keys -t $@ ":w" Enter ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@-5.csv" && \
	${EXPECT} $@ open-5 && \
	tmux -L $@ send-keys -t $@ Right Right Right ":hide-column" Enter C-o "d" "d" && \
	${EXPECT} $@ hidden-dropped && \
	tmux -L $@ send-keys -t $@ ":w" Enter ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	printf 'A\n' | cmp - ${TMP_DIR}/$@-4.csv && printf 'A\n1\n' | cmp - ${TMP_DIR}/$@-3.csv && \
	printf 'A\n' | cmp - ${TMP_DIR}/$@-5.csv && ${TEST_PASS} || ${TEST_FAIL})

# a file whose widest row lies past the first load: deleting the one column loaded so far is not
# refused (the rewrite reads every row), and once an op has counted every column, deleting the
# one visible column loaded so far is not refused either
test-sheet-columns-far: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(echo A; seq 1 2000; echo 1,2,3) > ${TMP_DIR}/$@.csv
	@(seq 0 2000 | sed 's/.*//'; echo 2,3) > ${TMP_DIR}/$@-expected.csv
	@(echo A,B; seq 1 2000 | sed 's/.*/&,&/'; echo 1,2,3,4) > ${TMP_DIR}/$@-2.csv
	@(echo A; echo 1; echo; seq 2 2000; echo 1,3,4) > ${TMP_DIR}/$@-2-expected.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ Right C-o "d" "c" && \
	${EXPECT} $@ deleted && \
	tmux -L $@ send-keys -t $@ ":w" Enter ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	cmp ${TMP_DIR}/$@-expected.csv ${TMP_DIR}/$@.csv && \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@-2.csv" && \
	${EXPECT} $@ open-2 && \
	tmux -L $@ send-keys -t $@ Right ":hide-column" Enter C-o "o" C-o "d" "c" && \
	${EXPECT} $@ deleted-2 && \
	tmux -L $@ send-keys -t $@ ":w" Enter ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	cmp ${TMP_DIR}/$@-2-expected.csv ${TMP_DIR}/$@-2.csv && ${TEST_PASS} || ${TEST_FAIL})

# after the widest row is deleted, the column count is the widest row left, so $ then c inserts a
# column every row has; with the first data column hidden, o puts the cursor on the first
# visible column of the new row
test-sheet-columns-more: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A\n1\n2,3,4\n' > ${TMP_DIR}/$@.csv
	@printf 'A,B\n1,2\n' > ${TMP_DIR}/$@-2.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ Down C-o "d" "d" "$$" C-o "c" && \
	${EXPECT} $@ inserted && \
	tmux -L $@ send-keys -t $@ ":w" Enter ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	printf 'A,\n1,\n' | cmp - ${TMP_DIR}/$@.csv && \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@-2.csv" && \
	${EXPECT} $@ open-2 && \
	tmux -L $@ send-keys -t $@ Right ":hide-column" Enter C-o "o" ":cell v" Enter && \
	${EXPECT} $@ hidden-first && \
	tmux -L $@ send-keys -t $@ ":w" Enter ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	printf 'A,B\n1,2\n,v\n' | cmp - ${TMP_DIR}/$@-2.csv && ${TEST_PASS} || ${TEST_FAIL})

# a column insert that would give a row more than the most columns the parser reads (1024 by
# default) is not done: refused at once when the cursor has passed such a row, else the rewrite
# finds it (here, a row past the first load) and stops, leaving the buffer unmodified
test-sheet-columns-limit: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(echo A,B,C; seq 1 2000 | sed 's/.*/&,&,&/'; seq 1 1024 | paste -sd, -) > ${TMP_DIR}/$@.csv
	@cp ${TMP_DIR}/$@.csv ${TMP_DIR}/$@-orig.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ Right C-o "C" && \
	${EXPECT} $@ not-done && \
	tmux -L $@ send-keys -t $@ "G" C-o "c" && \
	${EXPECT} $@ refused && \
	tmux -L $@ send-keys -t $@ ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	cmp ${TMP_DIR}/$@-orig.csv ${TMP_DIR}/$@.csv && ${TEST_PASS} || ${TEST_FAIL})

# with :compare highlighting on, a load that widens the screen buffer (here, a wide last row
# past the first load) re-sizes the highlights with the cells; built with ASan
# (-fsanitize=address), it checks that no highlight is read or written past its array
test-sheet-compare-grow: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(echo A,B; seq 1 2000 | sed 's/.*/&,&/'; echo 1,2,3,4,5,6,7,8) > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 8 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ ":compare 1v2" Enter "G" && \
	${EXPECT} $@ bottom && \
	tmux -L $@ send-keys -t $@ ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# a <ctrl>o sequence leaves no key state behind in normal mode: 3 <ctrl>o o G goes to the last
# row, not row 3 (the count does not carry over), and g <ctrl>o o g does not pair the two g's
test-sheet-rows-keys: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(echo A; seq 1 9) > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 14 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "3" C-o "o" "G" && \
	${EXPECT} $@ count && \
	tmux -L $@ send-keys -t $@ "g" C-o "o" "g" && \
	${EXPECT} $@ g && \
	tmux -L $@ send-keys -t $@ ":q!" Enter && \
	${WAIT_FOR_EXIT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# :q with unsaved changes quits only when "yes" is typed in full
test-sheet-quit-confirm: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B\n1,x\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "l" "i" C-a "Q" Enter ":q" Enter && \
	${EXPECT} $@ confirm && \
	tmux -L $@ send-keys -t $@ "y" Enter && \
	${EXPECT} $@ not-quit && \
	tmux -L $@ send-keys -t $@ ":q" Enter "YES" Enter && \
	${EXPECT} $@ not-quit && \
	tmux -L $@ send-keys -t $@ ":q" Enter && \
	${EXPECT} $@ confirm && \
	tmux -L $@ send-keys -t $@ Escape && \
	${EXPECT} $@ not-quit && \
	tmux -L $@ send-keys -t $@ ":q" Enter "yes" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	printf 'A,B\n1,x\n' | cmp - ${TMP_DIR}/$@.csv && ${TEST_PASS} || ${TEST_FAIL})

# <ctrl>c outside edit mode copies the cell under the cursor to the system clipboard, and
# cancels a prompt or a picker. The clipboard tool is a fake on PATH, so what it receives can
# be compared here without touching the developer's own clipboard
test-sheet-ctrl-c: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B\n1,xyzzy\n' > ${TMP_DIR}/$@.csv
	@rm -rf ${TMP_DIR}/$@-bin ${TMP_DIR}/$@-clip.txt && mkdir -p ${TMP_DIR}/$@-bin
	@printf '#!/bin/sh\n/bin/cat > "$$CLIP_FILE"\n' > ${TMP_DIR}/$@-bin/pbcopy
	@printf '#!/bin/sh\n/bin/cat > "$$CLIP_FILE"\n' > ${TMP_DIR}/$@-bin/wl-copy
	@printf '#!/bin/sh\n/bin/cat > "$$CLIP_FILE"\n' > ${TMP_DIR}/$@-bin/xclip
	@printf '#!/bin/sh\n/bin/cat > "$$CLIP_FILE"\n' > ${TMP_DIR}/$@-bin/xsel
	@chmod +x ${TMP_DIR}/$@-bin/pbcopy ${TMP_DIR}/$@-bin/wl-copy ${TMP_DIR}/$@-bin/xclip ${TMP_DIR}/$@-bin/xsel
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "cd ${TMP_DIR} && exec env PATH=${TMP_DIR}/$@-bin:$$PATH CLIP_FILE=${TMP_DIR}/$@-clip.txt ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ Right Right C-c && \
	${EXPECT} $@ copied && \
	printf 'xyzzy' | cmp -s - ${TMP_DIR}/$@-clip.txt && \
	tmux -L $@ send-keys -t $@ ":" "abc" && \
	${EXPECT} $@ prompt && \
	tmux -L $@ send-keys -t $@ C-c && \
	${EXPECT} $@ prompt-cancelled && \
	tmux -L $@ send-keys -t $@ ":compare" Enter && \
	${EXPECT} $@ picker && \
	tmux -L $@ send-keys -t $@ C-c && \
	${EXPECT} $@ picker-cancelled && \
	tmux -L $@ send-keys -t $@ ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# with no clipboard tool to run, <ctrl>c says so instead of copying
test-sheet-copy-no-tool: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B\n1,xyzzy\n' > ${TMP_DIR}/$@.csv
	@rm -rf ${TMP_DIR}/$@-empty && mkdir -p ${TMP_DIR}/$@-empty
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "cd ${TMP_DIR} && exec env PATH=${TMP_DIR}/$@-empty ${RC_PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ Right Right C-c && \
	${EXPECT} $@ no-tool && \
	tmux -L $@ send-keys -t $@ ":editmode" Enter Right C-c && \
	${EXPECT} $@ edit-mode-no-tool && \
	tmux -L $@ send-keys -t $@ Escape ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# a cell too long for the screen buffer holds only a prefix, so <ctrl>c refuses it
test-sheet-copy-too-long: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@awk 'BEGIN{print "A,B"; for(i=0;i<40000;i++) printf "z"; print ",x"}' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ Right C-c && \
	${EXPECT} $@ too-long && \
	tmux -L $@ send-keys -t $@ ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# a message has its few seconds on the status line, gives the line back to the usual hint, and
# reappears when the action is repeated. The timeout is set small here so the test is quick;
# every other sheet test keeps messages up for as long as it needs them. The filtered stage is
# the one that would fail if a message a worker installs itself (the "(N filtered rows) " note)
# were born expired
test-sheet-status-timeout: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B\n1,xyzzy\n' > ${TMP_DIR}/$@.csv
	@rm -rf ${TMP_DIR}/$@-bin && mkdir -p ${TMP_DIR}/$@-bin
	@printf '#!/bin/sh\n/bin/cat > /dev/null\n' > ${TMP_DIR}/$@-bin/pbcopy
	@printf '#!/bin/sh\n/bin/cat > /dev/null\n' > ${TMP_DIR}/$@-bin/wl-copy
	@printf '#!/bin/sh\n/bin/cat > /dev/null\n' > ${TMP_DIR}/$@-bin/xclip
	@printf '#!/bin/sh\n/bin/cat > /dev/null\n' > ${TMP_DIR}/$@-bin/xsel
	@chmod +x ${TMP_DIR}/$@-bin/pbcopy ${TMP_DIR}/$@-bin/wl-copy ${TMP_DIR}/$@-bin/xclip ${TMP_DIR}/$@-bin/xsel
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "cd ${TMP_DIR} && exec env PATH=${TMP_DIR}/$@-bin:$$PATH ZSVSHEET_STATUS_TIMEOUT_MS=1500 ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ Right Right C-c && \
	${EXPECT} $@ copied && \
	sleep 0.5 && \
	${EXPECT} $@ copied && \
	sleep 2 && \
	${EXPECT} $@ gone && \
	tmux -L $@ send-keys -t $@ C-c && \
	${EXPECT} $@ copied && \
	tmux -L $@ send-keys -t $@ "f" "xyzzy" Enter && \
	${EXPECT} $@ filtered && \
	sleep 2 && \
	${EXPECT} $@ filtered-gone && \
	tmux -L $@ send-keys -t $@ ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# edit mode: <ctrl>c copies the cell, both into sheet's own clipboard and to the one the fakes
# on PATH stand in for, and <ctrl>v pastes into a cell (line breaks kept, though the screen shows
# them as spaces) or, while typing, into the value (line breaks become spaces)
test-sheet-edit-mode-clipboard: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B\n1,x\n2,y\n"\303\251\nb",w\n' > ${TMP_DIR}/$@.csv
	@rm -rf ${TMP_DIR}/$@-bin ${TMP_DIR}/$@-clip.txt && mkdir -p ${TMP_DIR}/$@-bin
	@printf '#!/bin/sh\n/bin/cat > "$$CLIP_FILE"\n' > ${TMP_DIR}/$@-bin/pbcopy
	@printf '#!/bin/sh\n/bin/cat > "$$CLIP_FILE"\n' > ${TMP_DIR}/$@-bin/wl-copy
	@printf '#!/bin/sh\n/bin/cat > "$$CLIP_FILE"\n' > ${TMP_DIR}/$@-bin/xclip
	@printf '#!/bin/sh\n/bin/cat > "$$CLIP_FILE"\n' > ${TMP_DIR}/$@-bin/xsel
	@chmod +x ${TMP_DIR}/$@-bin/pbcopy ${TMP_DIR}/$@-bin/wl-copy ${TMP_DIR}/$@-bin/xclip ${TMP_DIR}/$@-bin/xsel
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "cd ${TMP_DIR} && exec env PATH=${TMP_DIR}/$@-bin:$$PATH CLIP_FILE=${TMP_DIR}/$@-clip.txt ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ ":editmode" Enter Right C-v && \
	${EXPECT} $@ empty && \
	tmux -L $@ send-keys -t $@ C-c && \
	${EXPECT} $@ copied && \
	printf '1' | cmp -s - ${TMP_DIR}/$@-clip.txt && \
	tmux -L $@ send-keys -t $@ Right C-v && \
	${EXPECT} $@ pasted && \
	tmux -L $@ send-keys -t $@ Down "z" C-v && \
	${EXPECT} $@ typing-paste && \
	tmux -L $@ send-keys -t $@ "w" C-c Escape Left C-v C-s && \
	${EXPECT} $@ typing-copy && \
	tmux -L $@ send-keys -t $@ Down C-c Right C-v Up "z" C-v Enter C-s && \
	${EXPECT} $@ multiline && \
	tmux -L $@ send-keys -t $@ F2 && \
	${EXPECT} $@ f2-multiline && \
	tmux -L $@ send-keys -t $@ Escape ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	printf 'A,B\n1,1\nz1w,z\303\251 b\n"\303\251\nb","\303\251\nb"\n' | cmp - ${TMP_DIR}/$@.csv && ${TEST_PASS} || ${TEST_FAIL})

# <ctrl>\ quits at once and leaves the terminal usable (canonical input and echo back on), even
# under a parent shell that does not restore the terminal itself
test-sheet-quit-signal: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B\n1,x\n' > ${TMP_DIR}/$@.csv && rm -f ${TMP_DIR}/$@.stty
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "cd ${TMP_DIR} && exec sh -c 'trap : QUIT; ${PREFIX} $< $@.csv; stty -a > $@.stty'" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ 'C-\' && \
	${WAIT_FOR_EXIT} $@ && \
	grep -Eq '(^| )icanon' ${TMP_DIR}/$@.stty && grep -Eq '(^| )echo( |$$)' ${TMP_DIR}/$@.stty && ${TEST_PASS} || ${TEST_FAIL})

# a parent that ignores SIGQUIT keeps <ctrl>\ from ending sheet, and keys still reach it
test-sheet-quit-signal-ignored: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B\n1,x\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "cd ${TMP_DIR} && exec sh -c \"trap '' QUIT; exec ${PREFIX} $< $@.csv\"" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ 'C-\' l l && \
	${EXPECT} $@ still-running && \
	tmux -L $@ send-keys -t $@ ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# <ctrl>z suspends to the shell (job control) and fg resumes, with keys still reaching the app.
# The shell is sh, which every platform has; a stopped job leaves $? above 128
test-sheet-suspend: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B\n1,x\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "cd ${TMP_DIR} && exec env PS1='$$ ' SHEET='${PREFIX} $<' sh -i" && \
	${TYPE_COMMAND} $@ '$$SHEET $@.csv' && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ C-z && \
	${TYPE_COMMAND} $@ '[ $$? -gt 128 ] && echo SUSP""ENDED' && \
	for i in $$(seq 50); do tmux -L $@ capture-pane -p -t $@ | grep -q SUSPENDED && break; sleep 0.1; done && \
	tmux -L $@ capture-pane -p -t $@ | grep -q SUSPENDED && \
	${TYPE_COMMAND} $@ fg && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ l l && \
	${EXPECT} $@ moved && \
	tmux -L $@ send-keys -t $@ ":q" Enter && \
	${TYPE_COMMAND} $@ exit && \
	${WAIT_FOR_EXIT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# undo and redo of cell edits: a stored value is a step, the cursor goes to the cell, and a new edit
# drops what was undone. Undoing everything leaves nothing to save (:q does not ask), and a short
# row its length
test-sheet-undo-cell: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B,C\n1,x,y\n2\n3,p,q\n' > ${TMP_DIR}/$@.csv && cp ${TMP_DIR}/$@.csv ${TMP_DIR}/$@-orig.csv
	@(tmux -L $@ kill-server 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 8 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "u" && \
	${EXPECT} $@ none && \
	tmux -L $@ send-keys -t $@ "l" "i" C-a "X" Enter ":cell \"a b\"" Enter "j" "l" ":cell Z" Enter "h" "k" "k" ":cell HDR" Enter && \
	${EXPECT} $@ edited && \
	tmux -L $@ send-keys -t $@ "G" "u" && \
	${EXPECT} $@ header && \
	tmux -L $@ send-keys -t $@ C-r && \
	${EXPECT} $@ redone && \
	tmux -L $@ send-keys -t $@ ":undo" Enter "u" "u" "u" && \
	${EXPECT} $@ all && \
	tmux -L $@ send-keys -t $@ ":w $@-out.csv" Enter C-r ":redo" Enter ":cell new" Enter C-r && \
	${EXPECT} $@ dropped && \
	tmux -L $@ send-keys -t $@ "u" && \
	${EXPECT} $@ to-second && \
	tmux -L $@ send-keys -t $@ ":undo 2" Enter && \
	${EXPECT} $@ usage && \
	tmux -L $@ send-keys -t $@ "u" "u" && \
	${EXPECT} $@ clean && \
	tmux -L $@ send-keys -t $@ ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	cmp ${TMP_DIR}/$@-orig.csv ${TMP_DIR}/$@.csv && \
	cmp ${TMP_DIR}/$@-orig.csv ${TMP_DIR}/$@-out.csv && ${TEST_PASS} || ${TEST_FAIL})

# undo and redo of every row and column insert and delete, with cell edits before and between them:
# undoing them all gives back the file's bytes, and redoing them all the bytes they had given
test-sheet-undo-struct: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B,C\n1,x,y\n2\n3,"p,p",q\n4,r,s\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 10 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "l" "l" ":cell E" Enter C-o "d" "d" C-o "o" ":cell new" Enter C-o "O" "l" C-o "c" ":cell c" Enter C-o "C" && \
	${EXPECT} $@ inserted && \
	tmux -L $@ send-keys -t $@ "h" C-o "d" "c" "G" C-o "d" "r" "g" "g" "k" C-o "d" "d" C-o "O" ":w $@-1.csv" Enter && \
	${EXPECT} $@ done && \
	tmux -L $@ send-keys -t $@ "u" && \
	${EXPECT} $@ header-insert && \
	tmux -L $@ send-keys -t $@ "u" && \
	${EXPECT} $@ header-delete && \
	tmux -L $@ send-keys -t $@ "u" && \
	${EXPECT} $@ row-delete && \
	tmux -L $@ send-keys -t $@ "u" && \
	${EXPECT} $@ column-delete && \
	tmux -L $@ send-keys -t $@ "u" "u" "u" "u" "u" "u" && \
	${EXPECT} $@ two-left && \
	tmux -L $@ send-keys -t $@ "u" "u" && \
	${EXPECT} $@ undone && \
	tmux -L $@ send-keys -t $@ ":w $@-2.csv" Enter && \
	${EXPECT} $@ undone-saved && \
	tmux -L $@ send-keys -t $@ C-r C-r C-r C-r C-r C-r C-r C-r C-r C-r C-r C-r ":w $@-3.csv" Enter && \
	${EXPECT} $@ redone && \
	tmux -L $@ send-keys -t $@ "u" "u" "u" "u" "u" "u" "u" "u" "u" "u" "u" "u" && \
	${EXPECT} $@ undone-again && \
	tmux -L $@ send-keys -t $@ ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	cmp ${TMP_DIR}/$@.csv ${TMP_DIR}/$@-2.csv && \
	cmp ${TMP_DIR}/$@-1.csv ${TMP_DIR}/$@-3.csv && \
	! cmp -s ${TMP_DIR}/$@-1.csv ${TMP_DIR}/$@-2.csv && ${TEST_PASS} || ${TEST_FAIL})

# undo moves to a change far from the screen, through the restored file's index, also from
# the header while the rows below it are scrolled
test-sheet-undo-large: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(echo n,v; seq 1 3000 | sed 's/.*/&,&/') > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "G" C-o "d" "d" "1500G" "l" ":cell far" Enter "g" "g" C-o "d" "d" "G" && \
	${EXPECT} $@ done && \
	tmux -L $@ send-keys -t $@ "u" && \
	${EXPECT} $@ top && \
	tmux -L $@ send-keys -t $@ "u" && \
	${EXPECT} $@ middle && \
	tmux -L $@ send-keys -t $@ "g" "g" "u" && \
	${EXPECT} $@ bottom && \
	tmux -L $@ send-keys -t $@ C-r C-r && \
	${EXPECT} $@ redone && \
	tmux -L $@ send-keys -t $@ "u" "u" && \
	${EXPECT} $@ undone && \
	tmux -L $@ send-keys -t $@ "1497G" ":cell m" Enter "g" "g" "k" ":cell H" Enter "1500G" "u" "u" && \
	${EXPECT} $@ from-header && \
	tmux -L $@ send-keys -t $@ ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# undo goes back past a save, in place or not, and the result is itself unsaved until the next save.
# If the opened file was moved away, a save says that undo cannot go back to it, and later steps still work
test-sheet-undo-save: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B\n1,x\n2,y\n' > ${TMP_DIR}/$@.csv && cp ${TMP_DIR}/$@.csv ${TMP_DIR}/$@-orig.csv
	@(tmux -L $@ kill-server 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "l" "l" ":cell X" Enter ":w" Enter "u" && \
	${EXPECT} $@ in-place && \
	tmux -L $@ send-keys -t $@ C-r && \
	${EXPECT} $@ in-place-redone && \
	tmux -L $@ send-keys -t $@ "u" ":cell Q" Enter && \
	${EXPECT} $@ diverged && \
	tmux -L $@ send-keys -t $@ "u" C-o "d" "d" ":w" Enter && \
	${EXPECT} $@ saved && \
	printf 'A,B\n2,y\n' | cmp - ${TMP_DIR}/$@.csv && \
	tmux -L $@ send-keys -t $@ "u" && \
	${EXPECT} $@ undone && \
	tmux -L $@ send-keys -t $@ ":w" Enter && \
	${EXPECT} $@ undone-saved && \
	cmp ${TMP_DIR}/$@.csv ${TMP_DIR}/$@-orig.csv && \
	tmux -L $@ send-keys -t $@ C-r && \
	${EXPECT} $@ redone && \
	tmux -L $@ send-keys -t $@ "u" && \
	${EXPECT} $@ clean && \
	tmux -L $@ send-keys -t $@ ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	tmux -L $@ new-session -x 110 -y 6 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open-wide && \
	tmux -L $@ send-keys -t $@ C-o "d" "d" "l" "l" ":cell Y" Enter && \
	${EXPECT} $@ before-move && \
	mv ${TMP_DIR}/$@.csv ${TMP_DIR}/$@-moved.csv && \
	tmux -L $@ send-keys -t $@ ":w" Enter && \
	${EXPECT} $@ moved && \
	tmux -L $@ send-keys -t $@ "u" && \
	${EXPECT} $@ moved-undone && \
	tmux -L $@ send-keys -t $@ "u" && \
	${EXPECT} $@ moved-none && \
	tmux -L $@ send-keys -t $@ ":q!" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	printf 'A,B\n2,Y\n' | cmp - ${TMP_DIR}/$@.csv && ${TEST_PASS} || ${TEST_FAIL})

# a view's undo can lead back to the file it opened, also after another view of that file saves over it
test-sheet-undo-other-view: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B\n1,x\n2,y\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ C-o "d" "d" "e" "$@.csv" Enter && \
	${EXPECT} $@ second && \
	tmux -L $@ send-keys -t $@ "l" "l" ":cell LONGER" Enter ":w" Enter && \
	${EXPECT} $@ second-saved && \
	tmux -L $@ send-keys -t $@ Escape && \
	${EXPECT} $@ back && \
	tmux -L $@ send-keys -t $@ "u" && \
	${EXPECT} $@ undone && \
	tmux -L $@ send-keys -t $@ ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	printf 'A,B\n1,LONGER\n2,y\n' | cmp - ${TMP_DIR}/$@.csv && ${TEST_PASS} || ${TEST_FAIL})

# a filter writes pending edits to a new data file: undo and redo still work across it, and the
# filter result has a history of its own
test-sheet-undo-commit: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B\n1,foo\n2,bar\n3,food\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 8 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "l" "l" ":cell foot" Enter "f" "foo" Enter && \
	${EXPECT} $@ filtered && \
	tmux -L $@ send-keys -t $@ "u" && \
	${EXPECT} $@ own-history && \
	tmux -L $@ send-keys -t $@ "l" ":cell mine" Enter "u" && \
	${EXPECT} $@ own-undone && \
	tmux -L $@ send-keys -t $@ Escape && \
	${EXPECT} $@ back && \
	tmux -L $@ send-keys -t $@ ":cell again" Enter "u" && \
	${EXPECT} $@ second && \
	tmux -L $@ send-keys -t $@ "u" && \
	${EXPECT} $@ first && \
	tmux -L $@ send-keys -t $@ C-r C-r && \
	${EXPECT} $@ redone && \
	tmux -L $@ send-keys -t $@ "u" "u" "f" "foot" Enter && \
	${EXPECT} $@ filtered-undone && \
	tmux -L $@ send-keys -t $@ Escape && \
	${EXPECT} $@ back-again && \
	tmux -L $@ send-keys -t $@ ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# undo keeps the temp files of inserts and deletes up to a size limit, dropping the oldest steps but
# never the latest insert or delete, and removes them all on exit. A save that drops steps says so
test-sheet-undo-limit: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(echo n; seq 1 50) > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; \
	D=$$(mktemp -d ${TMP_DIR}/$@.XXXXXX) && \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "cd ${TMP_DIR} && TMPDIR=$$D ZSVSHEET_UNDO_MAX_BYTES=300 ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ ":cell a" Enter C-o "d" "d" C-o "d" "d" C-o "d" "d" C-o "d" "d" C-o "d" "d" && \
	${EXPECT} $@ deleted && \
	[ -n "$$(ls $$D)" ] && \
	tmux -L $@ send-keys -t $@ "u" "u" "u" "u" "u" "u" && \
	${EXPECT} $@ oldest && \
	tmux -L $@ send-keys -t $@ ":q" Enter && \
	${EXPECT} $@ still-modified && \
	tmux -L $@ send-keys -t $@ "yes" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	[ -z "$$(ls $$D)" ] && \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "cd ${TMP_DIR} && TMPDIR=$$D ZSVSHEET_UNDO_MAX_BYTES=1 ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ C-o "d" "d" C-o "d" "d" C-o "d" "d" "u" "u" "u" && \
	${EXPECT} $@ latest && \
	tmux -L $@ send-keys -t $@ ":q!" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	tmux -L $@ new-session -x 110 -y 6 -d -s $@ "cd ${TMP_DIR} && TMPDIR=$$D ZSVSHEET_UNDO_MAX_BYTES=1 ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open-wide && \
	tmux -L $@ send-keys -t $@ C-o "d" "d" C-o "d" "d" ":w" Enter && \
	${EXPECT} $@ save-drops && \
	tmux -L $@ send-keys -t $@ "u" "u" && \
	${EXPECT} $@ after-save && \
	tmux -L $@ send-keys -t $@ ":q!" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	[ -z "$$(ls $$D)" ] && ${TEST_PASS} || ${TEST_FAIL})

# edit mode's undo and redo keys. While a value is typed they do nothing, and <ctrl>z suspends
# outside edit mode only, before and after it
test-sheet-undo-mode: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B\n1,x\n2,y\n' > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 7 -d -s $@ "cd ${TMP_DIR} && exec env PS1='$$ ' SHEET='${PREFIX} $<' sh -i" && \
	${TYPE_COMMAND} $@ '$$SHEET $@.csv' && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ ":editmode" Enter && \
	${EXPECT} $@ on && \
	tmux -L $@ send-keys -t $@ Right Right "u" Enter "v" Enter C-z && \
	${EXPECT} $@ undo && \
	tmux -L $@ send-keys -t $@ C-z && \
	${EXPECT} $@ undo-2 && \
	tmux -L $@ send-keys -t $@ C-y && \
	${EXPECT} $@ redo && \
	tmux -L $@ send-keys -t $@ C-o "u" && \
	${EXPECT} $@ prefix-undo && \
	tmux -L $@ send-keys -t $@ C-o C-r && \
	${EXPECT} $@ prefix-redo && \
	tmux -L $@ send-keys -t $@ "t" C-z C-y "w" Enter && \
	${EXPECT} $@ typing && \
	tmux -L $@ send-keys -t $@ Escape && \
	${EXPECT} $@ off && \
	tmux -L $@ send-keys -t $@ C-z && \
	${TYPE_COMMAND} $@ '[ $$? -gt 128 ] && echo SUSP""ENDED' && \
	for i in $$(seq 50); do tmux -L $@ capture-pane -p -t $@ | grep -q SUSPENDED && break; sleep 0.1; done && \
	tmux -L $@ capture-pane -p -t $@ | grep -q SUSPENDED && \
	${TYPE_COMMAND} $@ fg && \
	tmux -L $@ send-keys -t $@ ":editmode" Enter && \
	${EXPECT} $@ on-again && \
	tmux -L $@ send-keys -t $@ C-z && \
	${EXPECT} $@ resumed && \
	tmux -L $@ send-keys -t $@ Escape ":q!" Enter && \
	${TYPE_COMMAND} $@ exit && \
	${WAIT_FOR_EXIT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# undo gives back the whole of a value longer than the screen holds, also once a filter has written
# the edit to a new data file
test-sheet-undo-cut: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(echo A,B; awk 'BEGIN{printf "1,\""; for(i=0;i<5000;i++) printf "%09d,", i; print "\""}'; echo 2,y) > ${TMP_DIR}/$@.csv
	@(tmux -L $@ kill-server 2>/dev/null; \
	tmux -L $@ new-session -x 60 -y 6 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "l" "l" ":cell s" Enter "f" "y" Enter && \
	${EXPECT} $@ filtered && \
	tmux -L $@ send-keys -t $@ Escape && \
	${EXPECT} $@ back && \
	tmux -L $@ send-keys -t $@ "u" ":w $@-1.csv" Enter && \
	${EXPECT} $@ undone && \
	tmux -L $@ send-keys -t $@ ":cell t" Enter "u" C-r && \
	${EXPECT} $@ redone && \
	tmux -L $@ send-keys -t $@ "u" ":w $@-2.csv" Enter && \
	${EXPECT} $@ undone-2 && \
	tmux -L $@ send-keys -t $@ ":q!" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	cmp ${TMP_DIR}/$@.csv ${TMP_DIR}/$@-1.csv && \
	cmp ${TMP_DIR}/$@.csv ${TMP_DIR}/$@-2.csv && ${TEST_PASS} || ${TEST_FAIL})

# columns hidden on either side of an insert stay hidden through its undo and redo; an edit in a
# hidden column is undone where it is; column changes wait while :compare is on; a file with only a
# header works
test-sheet-undo-columns: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(echo A,B,C,D,E; seq 1 1200 | sed 's/.*/&,b,c,d,e/'; echo 1,2,3,4,5,6,7,8) > ${TMP_DIR}/$@.csv
	@printf 'A,B\n' > ${TMP_DIR}/$@-1.csv
	@(tmux -L $@ kill-server 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ ":hide-column B" Enter ":hide-column D" Enter "l" "l" C-o "c" && \
	${EXPECT} $@ inserted && \
	tmux -L $@ send-keys -t $@ "u" && \
	${EXPECT} $@ undone && \
	tmux -L $@ send-keys -t $@ C-r && \
	${EXPECT} $@ redone && \
	tmux -L $@ send-keys -t $@ "u" && \
	${EXPECT} $@ undone-again && \
	tmux -L $@ send-keys -t $@ ":cell HID" Enter ":hide-column" Enter "u" && \
	${EXPECT} $@ hidden-edit && \
	tmux -L $@ send-keys -t $@ ":unhide-column" Enter C-o "d" "c" ":compare 1v2" Enter "u" && \
	${EXPECT} $@ compare && \
	tmux -L $@ send-keys -t $@ ":q!" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	tmux -L $@ new-session -x 80 -y 6 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@-1.csv" && \
	${EXPECT} $@ open-1 && \
	tmux -L $@ send-keys -t $@ "k" "l" ":cell H" Enter C-o "o" "u" && \
	${EXPECT} $@ header-only && \
	tmux -L $@ send-keys -t $@ C-r && \
	${EXPECT} $@ header-only-redone && \
	tmux -L $@ send-keys -t $@ "u" "u" && \
	${EXPECT} $@ header-only-undone && \
	tmux -L $@ send-keys -t $@ ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && ${TEST_PASS} || ${TEST_FAIL})

# a buffer without a file (help) saves its cells
test-sheet-edit-help: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@printf 'A,B\n1,x\n' > ${TMP_DIR}/$@.csv
	@rm -f ${TMP_DIR}/$@-out.csv
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 5 -d -s $@ "cd ${TMP_DIR} && ${PREFIX} $< $@.csv" && \
	${EXPECT} $@ open && \
	tmux -L $@ send-keys -t $@ "?" "j" "l" "i" C-a "QUIT" Enter ":w $@-out.csv" Enter && \
	${EXPECT} $@ saved && \
	tmux -L $@ send-keys -t $@ ":q" Enter && \
	${WAIT_FOR_EXIT} $@ && \
	head -2 ${TMP_DIR}/$@-out.csv | cmp - expected/$@-out.csv && ${TEST_PASS} || ${TEST_FAIL})

benchmark-sheet-index: ${BUILD_DIR}/bin/zsv_sheet${EXE} ${TIMINGS_CSV}
	@${TEST_INIT}
	@if [ "${BIG_FILE}" = "none" ]; then \
		echo "Need to set BIG_FILE to a CSV file; ideally 10GB+"; \
	fi
	@echo 'set-option default-terminal "${TMUX_TERM}"' > ~/.tmux.conf
	@(tmux -L $@ kill-server 2>/dev/null; rm -f ${TMP_DIR}/tmux-$$(id -u)/$@ 2>/dev/null; \
	tmux -L $@ new-session -x 80 -y 50 -d -s "$@" "${PREFIX} $< ${BIG_FILE}" && \
	${EXPECT} $@ indexed && \
	tmux -L $@ send-keys -t $@ "G" && \
	${EXPECT} $@ && ${TEST_PASS} || ${TEST_FAIL})
