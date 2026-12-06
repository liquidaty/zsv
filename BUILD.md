# Building and installing the library and/or CLI

## From source

GCC is the recommended compiler, but clang is also supported.

To build from source, you'll need a basic unix toolchain with `sh` and
`make`/`gmake`:

```shell
./configure && sudo make install
```

To uninstall:

```shell
sudo make uninstall
```

To build the independent executables in a local build folder,
use `make install` instead of `make all`.

### Building and installing only the library

```shell
./configure && cd src && sudo make install
```

## A note on compilers

GCC 11+ is the recommended compiler. Compared with clang, gcc in some cases
seems to produce faster code for reasons we have not yet determined.

## Building and testing the online playground

The playground in `playground/` is built with emscripten. Its console runs the CLI
(`cli.em.js`). `zsv sheet` runs in a separate module (`zsv_sheet.em.js`), drawn by
`app/sheet/vtcurses.c` in an [xterm.js](https://xtermjs.org) terminal over the console. To
build both into `playground/`:

```shell
CC=emcc CFLAGS="-msse2 -msimd128" CONFIGFILE=config.emcc CROSS_COMPILING=yes NO_THREADING=1 STATIC_BUILD=1 \
  emconfigure ./configure --enable-pic --disable-pie
emmake make install CONFIGFILE=config.emcc PREFIX=/tmp/zsv-wasm NO_STDIN=1 NO_PLAYGROUND=0
emmake make -C app build-sheet CONFIGFILE=config.emcc NO_STDIN=1 NO_PLAYGROUND=0 ZSVSHEET_VTCURSES=1
cp /tmp/zsv-wasm/bin/cli.em.{js,wasm} build/*/rel/emcc/bin/zsv_sheet.em.{js,wasm} playground/
```

Without the `CFLAGS` setting, the build is the slower non-SIMD one, which the page loads on
iOS from `playground/non-simd/`.

To try it in a browser, serve the directory and open http://127.0.0.1:8000:

```shell
node scripts/playground/sheet-test.mjs --serve playground
```

To run the page test that CI runs, install Playwright in a scratch directory and run the
script from there:

```shell
cd "$(mktemp -d)" && npm install playwright@1.64.1 && npx playwright install chromium
node /path/to/zsv/scripts/playground/sheet-test.mjs /path/to/zsv/playground
```

`ZSVSHEET_VTCURSES=1` also works natively, which runs the tmux-based sheet tests against
the same drawing code. Remove an existing curses build of `zsv_sheet` first, because make does
not rebuild it when only the flag changes:

```shell
rm -f build/*/rel/*/bin/zsv_sheet
make -C app/test worldcitiespop_mil.csv # test data, which test-sheet alone fetches too late
make -C app/test test-sheet ZSVSHEET_VTCURSES=1
```
