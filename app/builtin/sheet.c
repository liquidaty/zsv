/*
 * Copyright (C) 2021 Liquidaty and the zsv/lib contributors
 * All rights reserved
 *
 * This file is part of zsv/lib, distributed under the license defined at
 * https://opensource.org/licenses/MIT
 */

// The sheet command of a CLI built without sheet (ZSV_HELP_SHEET): its usage, for `zsv help sheet`
// and `zsv sheet --help`, where another program runs sheet itself (the playground page)

#include <stdio.h>
#include <string.h>

#define APPNAME "sheet"
#include "../sheet/usage.c"
#undef APPNAME

static int main_sheet(int argc, const char *argv[]) {
  if (argc > 1 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))) {
    zsvsheet_usage();
    return 0;
  }
  fprintf(stderr, "sheet is not included in this build\n");
  return 1;
}
