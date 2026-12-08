#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sqlite3.h>
#include <errno.h>
#include <limits.h>

#include <zsv.h>
#include <zsv/utils/writer.h>
#include <zsv/utils/dirs.h>
#include <zsv/utils/file.h>
#include <zsv/utils/os.h>
#include <zsv/utils/overwrite.h>
#include <zsv/utils/overwrite_writer.h>

static enum zsv_status zsv_overwrite_writer_init(struct zsv_overwrite *data) {
  enum zsv_status err = zsv_status_ok;
  int tmp_err = 0;
  if (zsv_mkdirs(data->ctx->src, 1) && !zsv_file_readable(data->ctx->src, &tmp_err, NULL)) {
    err = zsv_status_error;
    perror(data->ctx->src);
    return err;
  }

  sqlite3_stmt *query = NULL;

  if (sqlite3_open_v2(data->ctx->src, &data->ctx->sqlite3.db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK ||
      data->mode == zsvsheet_mode_add || data->mode == zsvsheet_mode_bulk || data->mode == zsvsheet_mode_remove ||
      data->mode == zsvsheet_mode_clear) {
    sqlite3_close(data->ctx->sqlite3.db);
    if (sqlite3_open_v2(data->ctx->src, &data->ctx->sqlite3.db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL) !=
        SQLITE_OK) {
      err = zsv_status_error;
      fprintf(stderr, "Failed to open conn: %s\n", sqlite3_errmsg(data->ctx->sqlite3.db));
      return err;
    }

    if (sqlite3_exec(data->ctx->sqlite3.db, "PRAGMA foreign_keys = on", NULL, NULL, NULL) != SQLITE_OK) {
      err = zsv_status_error;
      fprintf(stderr, "Could not enable foreign keys: %s\n", sqlite3_errmsg(data->ctx->sqlite3.db));
      return err;
    }

    if (sqlite3_prepare_v2(data->ctx->sqlite3.db,
                           "CREATE TABLE IF NOT EXISTS overwrites ( row integer, column integer, value string, "
                           "timestamp varchar(25), author varchar(25) );",
                           -1, &query, NULL) == SQLITE_OK) {
      if (sqlite3_step(query) != SQLITE_DONE) {
        err = zsv_status_error;
        fprintf(stderr, "Failed to step: %s\n", sqlite3_errmsg(data->ctx->sqlite3.db));
        sqlite3_finalize(query);
        return err;
      }
    } else {
      err = zsv_status_error;
      fprintf(stderr, "Failed to prepare1: %s\n", sqlite3_errmsg(data->ctx->sqlite3.db));
    }

    if (query)
      sqlite3_finalize(query);

    if (sqlite3_prepare_v2(data->ctx->sqlite3.db, "CREATE UNIQUE INDEX overwrites_uix ON overwrites (row, column)", -1,
                           &query, NULL) == SQLITE_OK) {
      if (sqlite3_step(query) != SQLITE_DONE) {
        err = zsv_status_error;
        fprintf(stderr, "Failed to step: %s\n", sqlite3_errmsg(data->ctx->sqlite3.db));
        sqlite3_finalize(query);
        return err;
      }
      if (query)
        sqlite3_finalize(query);
    }
  }

  if (!data->ctx->sqlite3.db)
    err = zsv_status_error;

  return err;
}

struct zsv_overwrite *zsv_overwrite_writer_new(struct zsv_overwrite_args *args, struct zsv_overwrite_opts *ctx_opts) {
  struct zsv_overwrite *data = calloc(1, sizeof(*data));
  if (!data)
    return NULL;
  data->force = args->force;
  data->all = args->all;
  data->a1 = args->a1;
  data->bulk_file = args->bulk_file;
  data->mode = args->mode;
  data->ctx = zsv_overwrite_context_new(ctx_opts);
  data->overwrite = args->overwrite;
  data->next = args->next;
  struct zsv_csv_writer_options writer_opts = {0};
  data->writer = zsv_writer_new(&writer_opts);

  enum zsv_status err = zsv_status_ok;
  if (data->mode == zsvsheet_mode_list) {
    if ((err = (zsv_overwrite_open(data->ctx)))) // use open when it's read-only
      fprintf(stderr, "Failed to initialize database\n");
  } else {
    if ((err = zsv_overwrite_writer_init(data))) // use init when writing to db
      fprintf(stderr, "Failed to initialize database\n");
  }

  if (err != zsv_status_ok) {
    zsv_overwrite_writer_delete(data);
    return NULL;
  }
  return data;
}

void zsv_overwrite_writer_delete(struct zsv_overwrite *data) {
  if (data) {
    if (data->writer)
      zsv_writer_delete(data->writer);

    if (data->ctx)
      zsv_overwrite_context_delete(data->ctx);

    free(data);
  }
}

enum zsv_status zsv_overwrite_writer_add(struct zsv_overwrite *data) {
  if (!data->overwrite->val.str) {
    fprintf(stderr, "No value for row %zu and column %zu\n", data->overwrite->row_ix, data->overwrite->col_ix);
    return zsv_status_error;
  }
  if (data->force)
    data->ctx->sqlite3.sql =
      "INSERT OR REPLACE INTO overwrites (row, column, value, timestamp, author) VALUES (?, ?, ?, ?, ?)";
  else if (data->overwrite->old_value.len > 0) // only a cell that holds the old value
    data->ctx->sqlite3.sql =
      "UPDATE overwrites SET value = ?3, timestamp = ?4, author = ?5 WHERE row = ?1 AND column = ?2 AND value = ?6";
  else
    data->ctx->sqlite3.sql = "INSERT INTO overwrites (row, column, value, timestamp, author) VALUES (?, ?, ?, ?, ?)";

  enum zsv_status err = zsv_status_ok;
  sqlite3_stmt *query = NULL;

  if (sqlite3_prepare_v2(data->ctx->sqlite3.db, data->ctx->sqlite3.sql, -1, &query, NULL) == SQLITE_OK) {
    sqlite3_bind_int64(query, 1, data->overwrite->row_ix);
    sqlite3_bind_int64(query, 2, data->overwrite->col_ix);
    sqlite3_bind_text(query, 3, (const char *)data->overwrite->val.str, data->overwrite->val.len, SQLITE_STATIC);
    if (data->overwrite->timestamp)
      sqlite3_bind_int64(query, 4, data->overwrite->timestamp);
    else
      sqlite3_bind_null(query, 4);
    if (data->overwrite->author.len > 0)
      sqlite3_bind_text(query, 5, (const char *)data->overwrite->author.str, data->overwrite->author.len,
                        SQLITE_STATIC);
    else
      sqlite3_bind_text(query, 5, "", -1, SQLITE_STATIC);

    if (data->overwrite->old_value.len > 0)
      sqlite3_bind_text(query, 6, (const char *)data->overwrite->old_value.str, data->overwrite->old_value.len,
                        SQLITE_STATIC);

    if (sqlite3_step(query) != SQLITE_DONE) {
      err = zsv_status_error;
      fprintf(stderr, "Value already exists at row %zu and column %zu, use --force to force insert\n",
              data->overwrite->row_ix, data->overwrite->col_ix);
    } else if (!data->force && data->overwrite->old_value.len > 0 && !sqlite3_changes(data->ctx->sqlite3.db)) {
      err = zsv_status_error;
      fprintf(stderr, "Old value does not match the value at row %zu and column %zu\n", data->overwrite->row_ix,
              data->overwrite->col_ix);
    }
  } else {
    err = zsv_status_error;
    fprintf(stderr, "Failed to prepare2: %s\n", sqlite3_errmsg(data->ctx->sqlite3.db));
  }

  if (query)
    sqlite3_finalize(query);

  return err;
}

enum zsv_status zsv_overwrite_writer_remove(struct zsv_overwrite *data) {
  enum zsv_status err = zsv_status_ok;
  if (data->all) {
    err = zsv_overwrite_writer_clear(data);
    // remove --all also deletes the database, once it is closed. In bulk mode this function runs once per bulk
    // row, and the database stays open for the rest
    if (err == zsv_status_ok && data->mode == zsvsheet_mode_remove) {
      sqlite3_finalize(data->ctx->sqlite3.stmt);
      data->ctx->sqlite3.stmt = NULL;
      sqlite3_close(data->ctx->sqlite3.db);
      data->ctx->sqlite3.db = NULL;
      if (zsv_remove(data->ctx->src)) {
        perror(data->ctx->src);
        err = zsv_status_error;
      }
    }
    return err;
  }

  data->ctx->sqlite3.sql = data->overwrite->old_value.len > 0
                             ? "DELETE FROM overwrites WHERE row = ? AND column = ? AND value = ?"
                             : "DELETE FROM overwrites WHERE row = ? AND column = ?";

  sqlite3_stmt *query = NULL;
  if (sqlite3_prepare_v2(data->ctx->sqlite3.db, data->ctx->sqlite3.sql, -1, &query, NULL) != SQLITE_OK) {
    err = zsv_status_error;
    fprintf(stderr, "Could not prepare: %s\n", sqlite3_errmsg(data->ctx->sqlite3.db));
    return err;
  }
  sqlite3_bind_int64(query, 1, data->overwrite->row_ix);
  sqlite3_bind_int64(query, 2, data->overwrite->col_ix);
  if (data->overwrite->old_value.len > 0)
    sqlite3_bind_text(query, 3, (const char *)data->overwrite->old_value.str, data->overwrite->old_value.len,
                      SQLITE_STATIC);

  if (sqlite3_step(query) != SQLITE_DONE) {
    err = zsv_status_error;
    fprintf(stderr, "Could not step: %s\n", sqlite3_errmsg(data->ctx->sqlite3.db));
  }
  sqlite3_finalize(query);
  return err;
}

enum zsv_status zsv_overwrite_writer_bulk(struct zsv_overwrite *data) {
  // the bulk file gets its own context, so that a sqlite3 file has its own connection
  struct zsv_overwrite_opts src_opts = {.src = (const char *)data->bulk_file};
  struct zsv_overwrite_ctx *src = zsv_overwrite_context_new(&src_opts);
  if (!src || !src->src) {
    zsv_overwrite_context_delete(src);
    fprintf(stderr, "Out of memory\n");
    return zsv_status_memory;
  }
  if (zsv_overwrite_open(src) != zsv_status_ok) {
    zsv_overwrite_context_delete(src);
    fprintf(stderr, "Could not open\n");
    return zsv_status_error;
  }
  data->overwrite->have = 1;
  // all entries or none: the first failure ends the transaction with a rollback
  sqlite3 *db = data->ctx->sqlite3.db;
  enum zsv_status err = zsv_status_ok;
  if (sqlite3_exec(db, "BEGIN TRANSACTION", NULL, NULL, NULL) != SQLITE_OK) {
    fprintf(stderr, "Could not begin transaction: %s\n", sqlite3_errmsg(db));
    err = zsv_status_error;
  } else {
    char entry_failed = 0;
    for (;;) {
      if ((err = zsv_overwrite_next(src, data->overwrite)) != zsv_status_ok || !data->overwrite->have)
        break;
      if ((err = data->next(data)) != zsv_status_ok) {
        entry_failed = 1;
        break;
      }
      data->overwrite->timestamp = 0;
    }
    if (err == zsv_status_ok && sqlite3_exec(db, "COMMIT", NULL, NULL, NULL) != SQLITE_OK) {
      fprintf(stderr, "Could not commit changes: %s\n", sqlite3_errmsg(db));
      err = zsv_status_error;
    }
    if (err != zsv_status_ok) {
      sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
      const char *bulk_file = (const char *)data->bulk_file;
      if (!entry_failed)
        fprintf(stderr, "Saved no entries from %s\n", bulk_file);
      else if (src->data_row) // a CSV file
        fprintf(stderr, "Saved no entries from %s: its data row %zu (row %zu, column %zu) failed\n", bulk_file,
                src->data_row, data->overwrite->row_ix, data->overwrite->col_ix);
      else
        fprintf(stderr, "Saved no entries from %s: its entry for row %zu, column %zu failed\n", bulk_file,
                data->overwrite->row_ix, data->overwrite->col_ix);
    }
  }
  zsv_overwrite_context_delete(src);
  return err;
}

enum zsv_status zsv_overwrite_writer_clear(struct zsv_overwrite *data) {
  enum zsv_status err = zsv_status_ok;
  sqlite3_stmt *query = NULL;
  if (sqlite3_prepare_v2(data->ctx->sqlite3.db, "DELETE FROM overwrites", -1, &query, NULL) == SQLITE_OK) {
    if (sqlite3_step(query) != SQLITE_DONE) {
      err = zsv_status_error;
      fprintf(stderr, "Failed to step: %s\n", sqlite3_errmsg(data->ctx->sqlite3.db));
    }
  } else {
    err = zsv_status_error;
    fprintf(stderr, "Could not prepare: %s\n", sqlite3_errmsg(data->ctx->sqlite3.db));
  }
  if (query)
    sqlite3_finalize(query);
  return err;
}
