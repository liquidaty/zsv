THIS_MAKEFILE_DIR:=$(shell dirname $(realpath $(lastword $(MAKEFILE_LIST))))
THIS_MAKEFILE := $(lastword $(MAKEFILE_LIST))

### helper funcs
COLOR_NONE=\033[0m
COLOR_GREEN=\033[1;32m
COLOR_RED=\033[1;31m
COLOR_BLUE=\033[1;34m
COLOR_PINK=\033[1;35m
COLOR_YELLOW=\033[1;33m

CONFIGFILE ?= ../../../config.mk
ifneq ($(QUIET),1)
  $(info # Using config file ${CONFIGFILE})
endif
include ${CONFIGFILE}

CONFIGFILEPATH=$(shell ls ${CONFIGFILE} >/dev/null 2>/dev/null && realpath ${CONFIGFILE})
ifeq ($(CONFIGFILEPATH),)
  $(error Config file ${CONFIGFILE} not found)
endif

ifeq ($(filter clean,$(MAKECMDGOALS)),)
ifeq ($(SELECT_EXE),)
  $(error Missing SELECT_EXE)
endif

ifeq ($(COUNT_EXE),)
  $(error Missing COUNT_EXE)
endif

$(info SELECT_EXE=$(SELECT_EXE))
$(info COUNT_EXE=$(COUNT_EXE))
endif

WIN=
ifeq ($(WIN),)
  # MINGW = 1 in config.mk (configure's host check; not the environment, and a CC given
  # on the command line does not undo it), or a w64 compiler
  WIN=$(if $(and $(filter file,$(origin MINGW)),$(filter 1,$(MINGW))),1,$(if $(findstring w64,$(CC)),1,0))
endif

ifeq ($(WIN),1)
  TMP_DIR=./tmp
else
  TMP_DIR=${THIS_MAKEFILE_DIR}/tmp
endif

TEST_INIT=mkdir -p ${TMP_DIR} && rm -rf ${TMP_DIR}/test* && printf "${COLOR_PINK}$@: ${COLOR_NONE}\n"
TEST_SKIP=printf "${COLOR_BLUE}$@: ${COLOR_YELLOW}Skipped${COLOR_NONE}\n"
TEST_PASS=printf "${COLOR_BLUE}$@: ${COLOR_GREEN}Passed${COLOR_NONE}\n"
TEST_FAIL=(printf "${COLOR_BLUE}$@: ${COLOR_RED}Failed!${COLOR_NONE}\n" && exit 1)

LEAKS=
ifneq ($(LEAKS),)
  PREFIX=${THIS_MAKEFILE_DIR}/../leaks-run.sh
  SUFFIX=>${TMP_DIR}/leaks.txt; grep leak ${TMP_DIR}/leaks.txt | grep bytes \# # stop processing at this step
  CHECK=\# # don't run this step
else
  PREFIX=
  SUFFIX=>${TMP_DIR}/$@.out
  CHECK=
endif

help:
	@echo "# targets:"
	@echo "#    make test # run all tests"
	@echo "#    make test-parallel-N # run one test, N = 1 to 12"

test: test-parallel-1 test-parallel-2 test-parallel-3 test-parallel-4 test-parallel-5 test-parallel-6 test-parallel-7 test-parallel-8 test-parallel-9 test-parallel-10 test-parallel-11 test-parallel-12

test-parallel-1: $(SELECT_EXE) ../worldcitiespop_mil.csv
	@${TEST_INIT}
	@${SELECT_EXE} ../worldcitiespop_mil.csv > ${TMP_DIR}/$@.serial.tmp
	@mv ${TMP_DIR}/$@.serial.tmp ${TMP_DIR}/$@.serial
	@${SELECT_EXE} ../worldcitiespop_mil.csv -j 4 > ${TMP_DIR}/$@.parallel.tmp
	@mv ${TMP_DIR}/$@.parallel.tmp ${TMP_DIR}/$@.parallel
	@${CMP} ${TMP_DIR}/$@.serial ${TMP_DIR}/$@.parallel && ${TEST_PASS} || ${TEST_FAIL}
	@rm -f ${TMP_DIR}/$@.serial.tmp ${TMP_DIR}/$@.serial ${TMP_DIR}/$@.parallel.tmp ${TMP_DIR}/$@.parallel

test-parallel-2: $(COUNT_EXE) ../worldcitiespop_mil.csv
	@${TEST_INIT}
	@${COUNT_EXE} ../worldcitiespop_mil.csv > ${TMP_DIR}/$@.serial.tmp
	@mv ${TMP_DIR}/$@.serial.tmp ${TMP_DIR}/$@.serial
	@${COUNT_EXE} ../worldcitiespop_mil.csv -j 4 > ${TMP_DIR}/$@.parallel.tmp
	@mv ${TMP_DIR}/$@.parallel.tmp ${TMP_DIR}/$@.parallel
	@${CMP} ${TMP_DIR}/$@.serial ${TMP_DIR}/$@.parallel && ${TEST_PASS} || ${TEST_FAIL}
	@rm -f ${TMP_DIR}/$@.serial.tmp ${TMP_DIR}/$@.serial ${TMP_DIR}/$@.parallel.tmp ${TMP_DIR}/$@.parallel

# patch, not `git apply`: the latter resolves the paths in the diff relative to
# the repository root, so it only works inside a checkout -- in the Docker image,
# which has no .git (.dockerignore excludes it), it failed with "No such file or
# directory". The file to patch is named explicitly, so neither the paths in the
# diff nor the value of TMP_DIR matter. -F0 is required to match `git apply`'s
# strictness: patch defaults to 2 lines of fuzz and would otherwise still apply
# this hunk after the context had drifted, silently producing a fixture that no
# longer exercises the chunk boundary it was built for. </dev/null makes any
# prompt (e.g. a reversed patch) fail rather than hang.
${TMP_DIR}/chunk_break.csv: ../worldcitiespop_mil.csv
	@head -100000 ../worldcitiespop_mil.csv > ${TMP_DIR}/chunk_break.csv.tmp
	@patch -l -F0 ${TMP_DIR}/chunk_break.csv.tmp chunk_break.diff < /dev/null
	@mv ${TMP_DIR}/chunk_break.csv.tmp ${TMP_DIR}/chunk_break.csv

${TMP_DIR}/chunk_clean.csv: ${TMP_DIR}/chunk_break.csv
	@${SELECT_EXE} --whitespace-clean-no-newline ${TMP_DIR}/chunk_break.csv > $@

test-parallel-3: $(SELECT_EXE) ${TMP_DIR}/chunk_break.csv ${TMP_DIR}/chunk_clean.csv
	@${TEST_INIT}
	@${SELECT_EXE} ${TMP_DIR}/chunk_break.csv -j 3 --whitespace-clean-no-newline > ${TMP_DIR}/$@.out -v 2>${TMP_DIR}/$@.err
	@${CMP} ${TMP_DIR}/$@.out ${TMP_DIR}/chunk_clean.csv && ${TEST_PASS} || ${TEST_FAIL}
	@${CMP} ${TMP_DIR}/$@.err expected/$@.err && ${TEST_PASS} || ${TEST_FAIL}

test-parallel-4: $(COUNT_EXE) ${TMP_DIR}/chunk_break.csv
	@${TEST_INIT}
	@${COUNT_EXE} ${TMP_DIR}/chunk_break.csv -j 3 > ${TMP_DIR}/$@.out -v 2>${TMP_DIR}/$@.err
	@${CMP} ${TMP_DIR}/$@.out expected/$@.out && ${TEST_PASS} || ${TEST_FAIL}
	@${CMP} ${TMP_DIR}/$@.err expected/$@.err && ${TEST_PASS} || ${TEST_FAIL}

test-parallel-5: $(SELECT_EXE) ../worldcitiespop_mil.csv
	@${TEST_INIT}
	@${SELECT_EXE} --regex-search '^[BSZ]an Tala[qt]' ../worldcitiespop_mil.csv > ${TMP_DIR}/$@.out
	@${SELECT_EXE} -j 10 --regex-search '^[BSZ]an Tala[qt]' ../worldcitiespop_mil.csv > ${TMP_DIR}/$@.parallel.out
	@${CMP} ${TMP_DIR}/$@.out ${TMP_DIR}/$@.parallel.out && ${TEST_PASS} || ${TEST_FAIL}
	@[ `wc -l < ${TMP_DIR}/$@.out` = 49 ] && ${TEST_PASS} || ${TEST_FAIL}

# count --parser fast -j N gives the serial compat count, with no chunk re-parsed for a wrong split:
# each chunk boundary hands the row after it to the next chunk exactly once. Also with CRLF line ends
test-parallel-6: $(COUNT_EXE) ../worldcitiespop_mil.csv
	@${TEST_INIT}
	@sed 's/$$/\r/' ../worldcitiespop_mil.csv > ${TMP_DIR}/$@.crlf.csv
	@(for f in ../worldcitiespop_mil.csv ${TMP_DIR}/$@.crlf.csv; do \
	  ${COUNT_EXE} --parser compat $$f > ${TMP_DIR}/$@.serial || exit 1; \
	  for j in 3 4; do ${COUNT_EXE} --parser fast -j $$j -v $$f > ${TMP_DIR}/$@.parallel 2>${TMP_DIR}/$@.err && \
	    ${CMP} ${TMP_DIR}/$@.serial ${TMP_DIR}/$@.parallel && ! grep -q 'Overlap detected' ${TMP_DIR}/$@.err || exit 1; done; \
	done) && ${TEST_PASS} || ${TEST_FAIL}
	@rm -f ${TMP_DIR}/$@.crlf.csv ${TMP_DIR}/$@.serial ${TMP_DIR}/$@.parallel ${TMP_DIR}/$@.err

# count -j N applies the header options (-R, -d, -0) once, as a serial count does, under either
# parser, with no chunk re-parsed for a wrong split
test-parallel-7: $(COUNT_EXE) ../worldcitiespop_mil.csv
	@${TEST_INIT}
	@(for p in fast compat; do for o in "-R 3" "-d 2" "-0 h1,h2,h3,h4,h5,h6,h7"; do \
	  ${COUNT_EXE} --parser $$p $$o ../worldcitiespop_mil.csv > ${TMP_DIR}/$@.serial || exit 1; \
	  ${COUNT_EXE} --parser $$p $$o -j 4 -v ../worldcitiespop_mil.csv > ${TMP_DIR}/$@.parallel 2>${TMP_DIR}/$@.err && \
	  ${CMP} ${TMP_DIR}/$@.serial ${TMP_DIR}/$@.parallel && ! grep -q 'Overlap detected' ${TMP_DIR}/$@.err || exit 1; \
	done; done) && ${TEST_PASS} || ${TEST_FAIL}
	@rm -f ${TMP_DIR}/$@.serial ${TMP_DIR}/$@.parallel ${TMP_DIR}/$@.err

# select -0 -j N gives the serial output byte for byte, under either parser: the inserted header
# row's bytes are not counted as input, so every chunk starts at a row start
test-parallel-8: $(SELECT_EXE) ../worldcitiespop_mil.csv
	@${TEST_INIT}
	@(for p in fast compat; do \
	  ${SELECT_EXE} --parser $$p -0 h1,h2,h3,h4,h5,h6,h7 ../worldcitiespop_mil.csv > ${TMP_DIR}/$@.$$p.serial || exit 1; \
	  ${SELECT_EXE} --parser $$p -0 h1,h2,h3,h4,h5,h6,h7 -j 4 ../worldcitiespop_mil.csv > ${TMP_DIR}/$@.$$p.parallel || exit 1; \
	done)
	@${CMP} ${TMP_DIR}/$@.fast.serial ${TMP_DIR}/$@.fast.parallel && ${TEST_PASS} || ${TEST_FAIL}
	@${CMP} ${TMP_DIR}/$@.compat.serial ${TMP_DIR}/$@.compat.parallel && ${TEST_PASS} || ${TEST_FAIL}
	@rm -f ${TMP_DIR}/$@.fast.serial ${TMP_DIR}/$@.fast.parallel ${TMP_DIR}/$@.compat.serial ${TMP_DIR}/$@.compat.parallel

# select and count -j N give the serial result after a row longer than the parse buffer: the offsets that
# end each chunk count the cut row's bytes. Under either parser
test-parallel-9: $(SELECT_EXE) $(COUNT_EXE) ../worldcitiespop_mil.csv
	@${TEST_INIT}
	@head -100000 ../worldcitiespop_mil.csv | \
	  awk 'NR == 11 { s = "x"; while (length(s) < 5000) s = s s; print s } { print }' > ${TMP_DIR}/$@.csv
	@(for p in fast compat; do for x in "$(SELECT_EXE)" "$(COUNT_EXE)"; do \
	  $$x --parser $$p -r 1024 -B 4096 ${TMP_DIR}/$@.csv > ${TMP_DIR}/$@.serial 2>/dev/null || exit 1; \
	  $$x --parser $$p -r 1024 -B 4096 -j 4 ${TMP_DIR}/$@.csv > ${TMP_DIR}/$@.parallel 2>/dev/null || exit 1; \
	  ${CMP} ${TMP_DIR}/$@.serial ${TMP_DIR}/$@.parallel || exit 1; \
	done; done) && ${TEST_PASS} || ${TEST_FAIL}
	@rm -f ${TMP_DIR}/$@.csv ${TMP_DIR}/$@.serial ${TMP_DIR}/$@.parallel

# select --fixed / --fixed-auto -j N gives the serial output: every chunk parses fixed-width. LF and CRLF row
# ends, with blank rows
test-parallel-10: $(SELECT_EXE)
	@${TEST_INIT}
	@awk 'BEGIN { print "name val"; for (i = 0; i < 400000; i++) { printf "%-5s%-4d\n", "n" (i % 1000), i % 10000; \
	  if (i % 7 == 0) print "" } }' > ${TMP_DIR}/$@.txt
	@sed 's/$$/\r/' ${TMP_DIR}/$@.txt > ${TMP_DIR}/$@.crlf.txt
	@(for f in ${TMP_DIR}/$@.txt ${TMP_DIR}/$@.crlf.txt; do for o in "--fixed 5,9" "--fixed-auto"; do \
	  ${SELECT_EXE} $$o $$f > ${TMP_DIR}/$@.serial || exit 1; \
	  ${SELECT_EXE} $$o -j 3 $$f > ${TMP_DIR}/$@.parallel || exit 1; \
	  ${CMP} ${TMP_DIR}/$@.serial ${TMP_DIR}/$@.parallel || exit 1; \
	done; done) && ${TEST_PASS} || ${TEST_FAIL}
	@rm -f ${TMP_DIR}/$@.txt ${TMP_DIR}/$@.crlf.txt ${TMP_DIR}/$@.serial ${TMP_DIR}/$@.parallel

# select -B ... -j N gives the serial output: each chunk's buffer is the main parser's, so rows over the default
# buffer size are not cut, and a --fixed offset past it is accepted
test-parallel-11: $(SELECT_EXE)
	@${TEST_INIT}
	@awk 'BEGIN { for (i = 0; i < 400; i++) { printf "%d,", i; \
	  if (i % 20 == 0) for (k = 0; k < 20000; k++) printf "abcdefghij"; print "" } }' > ${TMP_DIR}/$@.txt
	@(for o in "" "--fixed 5,150000"; do \
	  ${SELECT_EXE} -B 1048576 $$o ${TMP_DIR}/$@.txt > ${TMP_DIR}/$@.serial || exit 1; \
	  ${SELECT_EXE} -B 1048576 $$o -j 2 ${TMP_DIR}/$@.txt > ${TMP_DIR}/$@.parallel || exit 1; \
	  ${CMP} ${TMP_DIR}/$@.serial ${TMP_DIR}/$@.parallel || exit 1; \
	done) && ${TEST_PASS} || ${TEST_FAIL}
	@rm -f ${TMP_DIR}/$@.txt ${TMP_DIR}/$@.serial ${TMP_DIR}/$@.parallel

# select --fixed -j N prints a warning about the offsets once, as a serial select does
test-parallel-12: $(SELECT_EXE)
	@${TEST_INIT}
	@awk 'BEGIN { print "name val"; for (i = 0; i < 400000; i++) printf "%-5s%-4d\n", "n" (i % 1000), i % 10000 }' \
	  > ${TMP_DIR}/$@.txt
	@${SELECT_EXE} --fixed 5,5,9 -j 4 ${TMP_DIR}/$@.txt 2>${TMP_DIR}/$@.err >/dev/null && \
	  [ `grep -c 'offset 5 repeated' ${TMP_DIR}/$@.err` = 1 ] && ${TEST_PASS} || ${TEST_FAIL}
	@rm -f ${TMP_DIR}/$@.txt ${TMP_DIR}/$@.err

clean:
	rm -rf ${TMP_DIR}

.PHONY: test% clean
