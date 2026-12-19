#!/bin/sh

set -e

echo "[INF] Running $0"

cat ./config.mk

usage() {
  echo "Usage: $0 <DESTDIR> <BINDIR> <LIBDIR> <INCLUDEDIR> <CC> <MINGW> <BUILD_SHAREDLIB> <BUILD_STATICLIB>" >&2
  exit 2
}

[ "$#" -eq 8 ] || usage

DESTDIR=$1
BINDIR=$2
LIBDIR=$3
INCLUDEDIR=$4
CC=$5
MINGW=$6
BUILD_SHAREDLIB=$7
BUILD_STATICLIB=$8

if [ -n "$DESTDIR" ]; then
  case "$BINDIR" in
    /*) ROOT_BINDIR="$DESTDIR$BINDIR" ;;
    *) ROOT_BINDIR="$DESTDIR/$BINDIR" ;;
  esac
  case "$LIBDIR" in
    /*) ROOT_LIBDIR="$DESTDIR$LIBDIR" ;;
    *) ROOT_LIBDIR="$DESTDIR/$LIBDIR" ;;
  esac
  case "$INCLUDEDIR" in
    /*) ROOT_INCLUDEDIR="$DESTDIR$INCLUDEDIR" ;;
    *) ROOT_INCLUDEDIR="$DESTDIR/$INCLUDEDIR" ;;
  esac
else
  ROOT_BINDIR=$BINDIR
  ROOT_LIBDIR=$LIBDIR
  ROOT_INCLUDEDIR=$INCLUDEDIR
fi

TMPDIR=${TMPDIR:-/tmp}
TEST_DIR=$(mktemp -d "$TMPDIR/zsv-installcheck.XXXXXX")
trap 'rm -rf "$TEST_DIR"' EXIT HUP INT TERM

TEST_SRC="$TEST_DIR/test.c"
TEST_OUT_STATIC="$TEST_DIR/static"
TEST_OUT_SHARED="$TEST_DIR/shared"

cat > "$TEST_SRC" <<'EOF'
#include <stdio.h>
#include <zsv.h>

int main(void) {
  const char *version = zsv_lib_version();
  printf("zsv_lib_version(): %s\n", version ? version : "");
  return version ? 0 : 1;
}
EOF

is_standard_path_pair() {
  [ -z "$DESTDIR" ] &&
    { [ "$ROOT_INCLUDEDIR" = /usr/include ] || [ "$ROOT_INCLUDEDIR" = /usr/local/include ]; } &&
    { [ "$ROOT_LIBDIR" = /usr/lib ] || [ "$ROOT_LIBDIR" = /usr/lib64 ] ||
      [ "$ROOT_LIBDIR" = /usr/local/lib ] || [ "$ROOT_LIBDIR" = /usr/local/lib64 ]; }
}

fail() {
  echo "[ERR] $*" >&2
  exit 1
}

list_shared_exports() {
  shared=$1
  echo "[INF] Exported symbols: $shared"
  EXPORT_OUTPUT="$TEST_DIR/exports.txt"

  if [ "$MINGW" = "1" ]; then
    PREFIXED_OBJDUMP=$(printf '%s' "$CC" | sed 's/gcc$/objdump/')
    if command -v "$PREFIXED_OBJDUMP" >/dev/null 2>&1; then
      OBJDUMP=$PREFIXED_OBJDUMP
    elif command -v objdump >/dev/null 2>&1; then
      OBJDUMP=objdump
    elif command -v llvm-objdump >/dev/null 2>&1; then
      OBJDUMP=llvm-objdump
    fi
    if [ -n "${OBJDUMP:-}" ]; then
      "$OBJDUMP" -p "$shared" > "$EXPORT_OUTPUT"
      EXPORTED=$(
        sed -n '/\[Ordinal\/Name Pointer\] Table/,/The Function Table/p' "$EXPORT_OUTPUT" |
          grep 'zsv_' |
          awk '{print $NF}' |
          grep '^zsv_' |
          sort -u
      )
      if [ -z "$EXPORTED" ]; then
        EXPORTED=$(
          sed -n '/Export Address Table --/,/The Function Table/p' "$EXPORT_OUTPUT" |
            grep ' zsv_' |
            sed 's/.*[[:space:]]//' |
            grep '^zsv_' |
            sort -u
        )
      fi
      [ -n "$EXPORTED" ] || fail "No zsv exports found in $shared"
      printf '%s\n' "$EXPORTED"
    else
      fail "Cannot list DLL exports: no objdump tool found"
    fi
  elif uname -s | grep -q Darwin; then
    if command -v nm >/dev/null 2>&1; then
      nm -g "$shared" > "$EXPORT_OUTPUT"
    elif command -v llvm-nm >/dev/null 2>&1; then
      llvm-nm -g "$shared" > "$EXPORT_OUTPUT"
    else
      fail "Cannot list dylib exports: no nm tool found"
    fi
    grep -v ' U ' "$EXPORT_OUTPUT"
  else
    if command -v nm >/dev/null 2>&1; then
      nm -D --defined-only "$shared" > "$EXPORT_OUTPUT"
    elif command -v llvm-nm >/dev/null 2>&1; then
      llvm-nm -D --defined-only "$shared" > "$EXPORT_OUTPUT"
    else
      fail "Cannot list shared-library exports: no nm tool found"
    fi
    cat "$EXPORT_OUTPUT"
  fi
}

if [ "$MINGW" = "1" ]; then
  ZSV_BIN="$ROOT_BINDIR/zsv.exe"
  [ -x "$ZSV_BIN" ] || fail "Missing installed executable: $ZSV_BIN"
  "$ZSV_BIN" version

  if [ "$BUILD_STATICLIB" = "1" ]; then
    [ -f "$ROOT_LIBDIR/libzsv.a" ] || fail "Missing installed static library: $ROOT_LIBDIR/libzsv.a"
    "$CC" -I"$ROOT_INCLUDEDIR" "$TEST_SRC" "$ROOT_LIBDIR/libzsv.a" \
      -lpthread -lshlwapi -lm -o "$TEST_OUT_STATIC.exe"
    "$TEST_OUT_STATIC.exe"
  fi
  if [ "$BUILD_SHAREDLIB" = "1" ]; then
    [ -f "$ROOT_LIBDIR/libzsv.dll" ] || fail "Missing $ROOT_LIBDIR/libzsv.dll"
    [ -f "$ROOT_LIBDIR/libzsv.dll.a" ] || fail "Missing $ROOT_LIBDIR/libzsv.dll.a"
    [ -f "$ROOT_BINDIR/libzsv.dll" ] || fail "Missing $ROOT_BINDIR/libzsv.dll"
    list_shared_exports "$ROOT_LIBDIR/libzsv.dll"

    echo "[INF] Testing dynamic linking with a test program"
    WINE_PATHS=$(find /usr/lib/gcc/x86_64-w64-mingw32 -name '*.dll' -printf '%h\n' 2>/dev/null | sort -u | paste -sd ';' -)
    WINEPATH="${WINE_PATHS};$ROOT_LIBDIR;$ROOT_BINDIR"
    export WINEPATH
    "$CC" -I"$ROOT_INCLUDEDIR" "$TEST_SRC" -L"$ROOT_LIBDIR" -lzsv \
      -o "$TEST_OUT_SHARED.exe"
    "$TEST_OUT_SHARED.exe"
  fi
elif uname -s | grep -q Darwin; then
  ZSV_BIN="$ROOT_BINDIR/zsv"
  [ -x "$ZSV_BIN" ] || fail "Missing installed executable: $ZSV_BIN"
  "$ZSV_BIN" version

  if [ "$BUILD_STATICLIB" = "1" ]; then
    [ -f "$ROOT_LIBDIR/libzsv.a" ] || fail "Missing installed static library: $ROOT_LIBDIR/libzsv.a"
    "$CC" -I"$ROOT_INCLUDEDIR" "$TEST_SRC" "$ROOT_LIBDIR/libzsv.a" \
      -lpthread -lm -o "$TEST_OUT_STATIC"
    "$TEST_OUT_STATIC"
  fi
  if [ "$BUILD_SHAREDLIB" = "1" ]; then
    [ -f "$ROOT_LIBDIR/libzsv.dylib" ] || fail "Missing $ROOT_LIBDIR/libzsv.dylib"
    list_shared_exports "$ROOT_LIBDIR/libzsv.dylib"
    echo "[INF] Testing dynamic linking with a test program"
    if is_standard_path_pair; then
      "$CC" "$TEST_SRC" -lzsv -o "$TEST_OUT_SHARED"
      "$TEST_OUT_SHARED"
    else
      "$CC" -I"$ROOT_INCLUDEDIR" "$TEST_SRC" \
        -L"$ROOT_LIBDIR" -lzsv -Wl,-rpath,"$ROOT_LIBDIR" \
        -o "$TEST_OUT_SHARED"
      "$TEST_OUT_SHARED"
    fi
    otool -L "$TEST_OUT_SHARED" | grep -q libzsv.dylib || fail "Sample executable is not linked to libzsv.dylib"
  fi
else
  ZSV_BIN="$ROOT_BINDIR/zsv"
  [ -x "$ZSV_BIN" ] || fail "Missing installed executable: $ZSV_BIN"
  "$ZSV_BIN" version

  if [ "$BUILD_STATICLIB" = "1" ]; then
    [ -f "$ROOT_LIBDIR/libzsv.a" ] || fail "Missing installed static library: $ROOT_LIBDIR/libzsv.a"
    "$CC" -I"$ROOT_INCLUDEDIR" "$TEST_SRC" "$ROOT_LIBDIR/libzsv.a" \
      -lpthread -ldl -lm -o "$TEST_OUT_STATIC"
    "$TEST_OUT_STATIC"
  fi
  if [ "$BUILD_SHAREDLIB" = "1" ]; then
    SHARED=$(find "$ROOT_LIBDIR" -maxdepth 1 -type f -o -type l 2>/dev/null |
      grep '/libzsv\.so' | head -n 1)
    [ -n "$SHARED" ] || fail "Missing installed libzsv.so"
    list_shared_exports "$SHARED"
    echo "[INF] Testing dynamic linking with a test program"

    if is_standard_path_pair; then
      "$CC" "$TEST_SRC" -lzsv -o "$TEST_OUT_SHARED"
      "$TEST_OUT_SHARED"
    else
      "$CC" -I"$ROOT_INCLUDEDIR" "$TEST_SRC" \
        -L"$ROOT_LIBDIR" -lzsv -Wl,-rpath,"$ROOT_LIBDIR" \
        -o "$TEST_OUT_SHARED"
      "$TEST_OUT_SHARED"
    fi
    if command -v ldd >/dev/null 2>&1; then
      ldd "$TEST_OUT_SHARED" | grep -q 'libzsv' || fail "Sample executable is not linked to libzsv"
    fi
  fi
fi

echo "[INF] Installed build verification passed"
