/*
 * Copyright (C) 2021 Liquidaty and the zsv/lib contributors
 * All rights reserved
 *
 * This file is part of zsv/lib, distributed under the license defined at
 * https://opensource.org/licenses/MIT
 */

#ifndef ZSV_DB_H
#define ZSV_DB_H

#include <sqlite3.h>
#include <jsonwriter.h>

// zsv_dbtable2json return values
enum zsv_dbtable2json_status {
  zsv_dbtable2json_ok = 0,
  zsv_dbtable2json_error = 1,     // nothing written
  zsv_dbtable2json_incomplete = 2 // valid JSON written, rows cut short by a failed step
};

// zsv_dbtable2json: convert a db table to json
// @limit: if nonzero, limit number of rows processed
// @return a zsv_dbtable2json_status
int zsv_dbtable2json(sqlite3 *db, const char *tname, jsonwriter_handle jsw, size_t limit);

#endif
