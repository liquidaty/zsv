#!/bin/sh

set -e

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

cat > "$TEST_DIR/shared.c" <<'EOF'
#include <stdio.h>
#include <zsv.h>

int main(void) {
  const char *version = zsv_lib_version();
  printf("%s\n", version ? version : "");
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

if [ "$MINGW" = "1" ]; then
  ZSV_BIN="$ROOT_BINDIR/zsv.exe"
  [ -x "$ZSV_BIN" ] || fail "Missing installed executable: $ZSV_BIN"
  "$ZSV_BIN" version

  if [ "$BUILD_STATICLIB" = "1" ]; then
    [ -f "$ROOT_LIBDIR/libzsv.a" ] || fail "Missing installed static library: $ROOT_LIBDIR/libzsv.a"
    "$CC" -I"$ROOT_INCLUDEDIR" "$TEST_DIR/shared.c" "$ROOT_LIBDIR/libzsv.a" \
      -lpthread -lshlwapi -lm -o "$TEST_DIR/static.exe"
    "$TEST_DIR/static.exe"
  fi
  if [ "$BUILD_SHAREDLIB" = "1" ]; then
    [ -f "$ROOT_LIBDIR/libzsv.dll" ] || fail "Missing $ROOT_LIBDIR/libzsv.dll"
    [ -f "$ROOT_LIBDIR/libzsv.dll.a" ] || fail "Missing $ROOT_LIBDIR/libzsv.dll.a"
    [ -f "$ROOT_BINDIR/libzsv.dll" ] || fail "Missing $ROOT_BINDIR/libzsv.dll"

    WINE_PATHS=$(find /usr/lib/gcc/x86_64-w64-mingw32 -name '*.dll' -printf '%h\n' 2>/dev/null | sort -u | paste -sd ';' -)
    WINEPATH="${WINE_PATHS};$ROOT_LIBDIR;$ROOT_BINDIR"
    export WINEPATH
    "$CC" -I"$ROOT_INCLUDEDIR" "$TEST_DIR/shared.c" -L"$ROOT_LIBDIR" -lzsv \
      -o "$TEST_DIR/shared.exe"
    "$TEST_DIR/shared.exe"
  fi
elif uname -s | grep -q Darwin; then
  ZSV_BIN="$ROOT_BINDIR/zsv"
  [ -x "$ZSV_BIN" ] || fail "Missing installed executable: $ZSV_BIN"
  "$ZSV_BIN" version

  if [ "$BUILD_STATICLIB" = "1" ]; then
    [ -f "$ROOT_LIBDIR/libzsv.a" ] || fail "Missing installed static library: $ROOT_LIBDIR/libzsv.a"
    "$CC" -I"$ROOT_INCLUDEDIR" "$TEST_DIR/shared.c" "$ROOT_LIBDIR/libzsv.a" \
      -lpthread -lm -o "$TEST_DIR/static"
    "$TEST_DIR/static"
  fi
  if [ "$BUILD_SHAREDLIB" = "1" ]; then
    [ -f "$ROOT_LIBDIR/libzsv.dylib" ] || fail "Missing $ROOT_LIBDIR/libzsv.dylib"
    if is_standard_path_pair; then
      "$CC" "$TEST_DIR/shared.c" -lzsv -o "$TEST_DIR/shared"
      "$TEST_DIR/shared"
    else
      "$CC" -I"$ROOT_INCLUDEDIR" "$TEST_DIR/shared.c" \
        -L"$ROOT_LIBDIR" -lzsv -Wl,-rpath,"$ROOT_LIBDIR" \
        -o "$TEST_DIR/shared"
      "$TEST_DIR/shared"
    fi
    otool -L "$TEST_DIR/shared" | grep -q libzsv.dylib || fail "Sample executable is not linked to libzsv.dylib"
  fi
else
  ZSV_BIN="$ROOT_BINDIR/zsv"
  [ -x "$ZSV_BIN" ] || fail "Missing installed executable: $ZSV_BIN"
  "$ZSV_BIN" version

  if [ "$BUILD_STATICLIB" = "1" ]; then
    [ -f "$ROOT_LIBDIR/libzsv.a" ] || fail "Missing installed static library: $ROOT_LIBDIR/libzsv.a"
    "$CC" -I"$ROOT_INCLUDEDIR" "$TEST_DIR/shared.c" "$ROOT_LIBDIR/libzsv.a" \
      -lpthread -ldl -lm -o "$TEST_DIR/static"
    "$TEST_DIR/static"
  fi
  if [ "$BUILD_SHAREDLIB" = "1" ]; then
    SHARED=$(find "$ROOT_LIBDIR" -maxdepth 1 -type f -o -type l 2>/dev/null |
      grep '/libzsv\.so' | head -n 1)
    [ -n "$SHARED" ] || fail "Missing installed libzsv.so"

    if is_standard_path_pair; then
      "$CC" "$TEST_DIR/shared.c" -lzsv -o "$TEST_DIR/shared"
      "$TEST_DIR/shared"
    else
      "$CC" -I"$ROOT_INCLUDEDIR" "$TEST_DIR/shared.c" \
        -L"$ROOT_LIBDIR" -lzsv -Wl,-rpath,"$ROOT_LIBDIR" \
        -o "$TEST_DIR/shared"
      "$TEST_DIR/shared"
    fi
    if command -v ldd >/dev/null 2>&1; then
      ldd "$TEST_DIR/shared" | grep -q 'libzsv' || fail "Sample executable is not linked to libzsv"
    fi
  fi
fi

echo "[INF] Installed build verification passed"
