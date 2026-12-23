/*
 * Copyright (C) 2021 Liquidaty and zsv contributors. All rights reserved.
 *
 * This file is part of zsv/lib, distributed under the MIT license as defined at
 * https://opensource.org/licenses/MIT
 */

/*
 * Indexed lookups for a csv table created with cache=1.
 *
 * A join, or a correlated subquery, scans its inner csv table once per outer row, and each
 * scan parses the whole file. Where such a scan is constrained by `column = value`, this
 * code copies the columns the statement uses into a table of a private, temporary SQLite
 * database, indexes the constrained columns, and answers each later scan with the rows
 * that have those values.
 *
 * The statement returns the same rows, in the same order, with the same errors, as it does
 * when every scan reads the file:
 * - a lookup returns rows in file order, and SQLite checks each one against the constraint
 *   again (omit is 0), so a lookup only has to return every row that can match
 * - zsv_csv_cache_best_index() uses a constraint only where a match implies equal text, and
 *   only on a table whose WHERE terms can neither raise an error nor vary between
 *   evaluations: a lookup evaluates the constraint's right-hand side once per scan, and
 *   leaves every term unevaluated for the rows it skips
 * - the caller compares the statement's plan with and without lookups and allows them only
 *   if it is the same (see zsv_csv_cache_lookups())
 * - after any failure of the copy, the scan and every later one read the file
 *
 * Included by sqlite3_csv_vtab-zsv.c, in the translation unit of sqlite3.c, whose planner
 * structures zsv_csv_cache_best_index() reads.
 *
 * Slots live until the table is disconnected: the cache is meant for a connection that runs
 * one statement, as `zsv sql` does.
 */

#include <limits.h>
#include <sys/stat.h>
#include "sqlite3_csv_vtab-cache.h"

/* File sizes that the scans of one slot parse before they turn to lookups. The copy and an
** index cost several scans, so a loop that ends sooner is faster without them */
#define ZSV_CSV_CACHE_RESCAN_FILES 8

/* A slot whose lookups return, on average, more than one row in
** ZSV_CSV_CACHE_PROBE_ROW_SHARE of the copy reads the file again, which is faster than a
** lookup of that size. The average is taken once ZSV_CSV_CACHE_PROBE_LOOKUPS have run */
#define ZSV_CSV_CACHE_PROBE_LOOKUPS 4
#define ZSV_CSV_CACHE_PROBE_ROW_SHARE 4

/* A scan that uses a constraint is estimated one LogEst step below a full scan (cost 1000000,
** 25 rows), in cost and in rows alike. SQLite keeps a constrained plan only if it is cheaper,
** and with equal steps a join costs the same whichever of its loops is the lookup, so the
** planner keeps the join order it chooses without constraints */
#define ZSV_CSV_CACHE_LOOKUP_COST 950000
#define ZSV_CSV_CACHE_LOOKUP_ROWS 23

extern sqlite3_module CsvModule;

/* A constrained scan in the plan of a statement: one xBestIndex result that reached xFilter */
struct zsv_csv_cache_slot {
  struct zsv_csv_cache_slot *next;
  int idxNum;
  sqlite3_int64 nStreamed; /* bytes that its scans of the file parsed */
  sqlite3_int64 nLookup;
  sqlite3_int64 nLookupRow; /* rows that its lookups returned */
  sqlite3_stmt *pStmt;      /* its prepared lookup, while no cursor runs it */
};

struct zsv_csv_cache {
  char *zName;                      /* table name */
  sqlite3_int64 nFileBytes;         /* size of the file when the table was connected */
  unsigned char lookups;            /* xBestIndex may use constraints */
  int nPlan;                        /* the last idxNum given out */
  sqlite3_uint64 colUsed;           /* columns that statements use: sqlite3_index_info.colUsed of every plan */
  struct zsv_csv_cache_slot *pSlot; /* most recent first */
  sqlite3 *db;                      /* the copy: NULL until built, and after a failure */
  int rcFail;                       /* why the copy was given up; it is not built again */
  sqlite3_uint64 colCached;         /* colUsed when the copy was built */
  sqlite3_int64 nRow;               /* rows in the copy */
  sqlite3_int64 nScan;              /* scans of the file */
  int nCol;
  int aPos[]; /* per table column: its result column in a lookup and its parameter in the build; 0 if not cached */
};

/* Give pTab a cache, unless the size of its file is unknown */
static int zsv_csv_cache_new(struct zsvTable *pTab, const char *zName, size_t nCol) {
  struct zsv_csv_cache *c;
  struct stat st;
  if (stat(pTab->zFilename, &st))
    return SQLITE_OK;
  if (!(c = sqlite3_malloc64(sizeof(*c) + nCol * sizeof(c->aPos[0]))))
    return SQLITE_NOMEM;
  memset(c, 0, sizeof(*c) + nCol * sizeof(c->aPos[0]));
  c->nFileBytes = (sqlite3_int64)st.st_size;
  c->nCol = (int)nCol; /* a declared table has at most SQLITE_MAX_COLUMN columns */
  if (!(c->zName = sqlite3_mprintf("%s", zName))) {
    sqlite3_free(c);
    return SQLITE_NOMEM;
  }
  pTab->cache = c;
  return SQLITE_OK;
}

/* Give up the copy: scans read the file from now on. A cursor that is running a lookup keeps
** its statement, and with it the database, until the table is disconnected */
static void zsv_csv_cache_drop(struct zsv_csv_cache *c, int rc) {
  for (struct zsv_csv_cache_slot *slot = c->pSlot; slot; slot = slot->next) {
    sqlite3_finalize(slot->pStmt);
    slot->pStmt = NULL;
  }
  sqlite3_close_v2(c->db);
  c->db = NULL;
  c->rcFail = rc;
}

/* Free the cache. If verbose, report to stderr what it did */
static void zsv_csv_cache_delete(struct zsv_csv_cache *c, int verbose) {
  sqlite3_int64 nLookup = 0;
  char *report;
  int rcFail = c->rcFail;
  zsv_csv_cache_drop(c, rcFail);
  for (struct zsv_csv_cache_slot *next, *slot = c->pSlot; slot; slot = next) {
    next = slot->next;
    nLookup += slot->nLookup;
    sqlite3_free(slot);
  }
  if (verbose) {
    if (rcFail)
      report = sqlite3_mprintf("%s: file scans %lld, cache failed (%s), lookups %lld\n", c->zName, c->nScan,
                               sqlite3_errstr(rcFail), nLookup);
    else
      report =
        sqlite3_mprintf("%s: file scans %lld, rows cached %lld, lookups %lld\n", c->zName, c->nScan, c->nRow, nLookup);
    if (report)
      fputs(report, stderr);
    sqlite3_free(report);
  }
  sqlite3_free(c->zName);
  sqlite3_free(c);
}

void zsv_csv_cache_lookups(sqlite3 *db, int allow) {
  sqlite3_mutex_enter(db->mutex);
  for (int i = 0; i < db->nDb; i++) {
    Schema *pSchema = db->aDb[i].pSchema;
    for (HashElem *e = pSchema ? sqliteHashFirst(&pSchema->tblHash) : NULL; e; e = sqliteHashNext(e)) {
      Table *pTable = sqliteHashData(e);
      VTable *pVTable = IsVirtual(pTable) ? sqlite3GetVTable(db, pTable) : NULL;
      if (pVTable && pVTable->pVtab && pVTable->pVtab->pModule == &CsvModule &&
          ((struct zsvTable *)pVTable->pVtab)->cache)
        ((struct zsvTable *)pVTable->pVtab)->cache->lookups = allow != 0;
    }
  }
  sqlite3_mutex_leave(db->mutex);
}

void zsv_csv_cache_scan_order(sqlite3_stmt *stmt, sqlite3_str *out) {
  const Vdbe *v = (const Vdbe *)stmt;
  for (int i = 0; i < v->nOp; i++)
    if (v->aOp[i].opcode == OP_VFilter)
      sqlite3_str_appendf(out, " %d", v->aOp[i].p1);
}

/* Walker callback: stop at a function call that can raise an error or return a different
** value for the same arguments. The functions named here do neither. LIKE and GLOB raise an
** error for an ESCAPE that is not one character, and for a pattern over the length limit,
** so they pass only with a literal pattern within it and no ESCAPE */
static int zsv_csv_cache_expr_check(Walker *pWalker, Expr *pExpr) {
  static const char *const azTotal[] = {"coalesce", "ifnull", "instr",  "length", "lower",  "ltrim",
                                        "nullif",   "rtrim",  "substr", "trim",   "typeof", "upper"};
  if (pExpr->op == TK_FUNCTION || pExpr->op == TK_AGG_FUNCTION) {
    const char *zName = pExpr->u.zToken;
    const ExprList *pArgs = pExpr->x.pList;
    size_t i = 0;
    while (i < sizeof(azTotal) / sizeof(azTotal[0]) && sqlite3StrICmp(zName, azTotal[i]))
      i++;
    if (i == sizeof(azTotal) / sizeof(azTotal[0]) &&
        !((!sqlite3StrICmp(zName, "like") || !sqlite3StrICmp(zName, "glob")) && pArgs && pArgs->nExpr == 2 &&
          pArgs->a[0].pExpr->op == TK_STRING &&
          sqlite3Strlen30(pArgs->a[0].pExpr->u.zToken) <=
            pWalker->pParse->db->aLimit[SQLITE_LIMIT_LIKE_PATTERN_LENGTH]))
      return WRC_Abort;
  }
  return WRC_Continue;
}

/*
 * xBestIndex for a table with a cache. Each constraint used takes one argument of xFilter,
 * and idxStr lists their columns in that order, as the copy names them: "c2,c5".
 */
static void zsv_csv_cache_best_index(struct zsv_csv_cache *c, sqlite3_index_info *p) {
  const WhereClause *pWC = ((HiddenIndexInfo *)&p[1])->pWC;
  sqlite3_str *idxStr;
  Walker walker;
  Bitmask self;
  int nKey = 0;

  c->colUsed |= p->colUsed;
  if (!c->lookups || !p->nConstraint || c->nPlan == INT_MAX)
    return;
  self = sqlite3WhereGetMask(&pWC->pWInfo->sMaskSet, pWC->a[p->aConstraint[0].iTermOffset].leftCursor);

  /* A lookup skips rows that a scan of the file passes to every term SQLite evaluates in this
  ** table's loop: the terms that refer to the table, and those that refer to no table of the
  ** join. One that can raise an error would raise it for a row the lookup skips */
  memset(&walker, 0, sizeof(walker));
  walker.pParse = pWC->pWInfo->pParse;
  walker.xExprCallback = zsv_csv_cache_expr_check;
  walker.xSelectCallback = sqlite3SelectWalkFail; /* a subquery can raise any error */
  for (int i = 0; i < pWC->nTerm; i++)
    if (((pWC->a[i].prereqAll & self) || !pWC->a[i].prereqAll) && sqlite3WalkExpr(&walker, pWC->a[i].pExpr))
      return;

  idxStr = sqlite3_str_new(NULL);
  for (int i = 0; i < p->nConstraint; i++) {
    const struct sqlite3_index_constraint *pConstraint = &p->aConstraint[i];
    const WhereTerm *pTerm = &pWC->a[pConstraint->iTermOffset];
    if (!pConstraint->usable || pConstraint->op != SQLITE_INDEX_CONSTRAINT_EQ)
      continue;
    /* SQLite runs one scan per value of an IN list, in the list's order */
    if (pTerm->eOperator & WO_IN)
      continue;
    /* The right-hand side may depend only on tables earlier in the FROM clause, so that any
    ** other join order loses its lookups and the planner keeps this one */
    if (pTerm->prereqRight & ~(self - 1))
      continue;
    /* A cell is text. Under BINARY, and with no numeric affinity ('5' = 05), a value equals
    ** it only if the value's text has the same bytes, which is what the index compares. The
    ** rowid has INTEGER affinity, so a constraint on it is never used */
    if (sqlite3_stricmp(sqlite3_vtab_collation(p, i), "BINARY") ||
        comparisonAffinity(pTerm->pExpr) >= SQLITE_AFF_NUMERIC)
      continue;
    p->aConstraintUsage[i].argvIndex = ++nKey;
    sqlite3_str_appendf(idxStr, "%sc%d", nKey > 1 ? "," : "", pConstraint->iColumn);
  }
  if (!(p->idxStr = sqlite3_str_finish(idxStr))) { /* no constraint to use, or out of memory */
    for (int i = 0; i < p->nConstraint; i++)
      p->aConstraintUsage[i].argvIndex = 0;
    return;
  }
  p->needToFreeIdxStr = 1;
  p->idxNum = ++c->nPlan;
  p->estimatedCost = ZSV_CSV_CACHE_LOOKUP_COST;
  p->estimatedRows = ZSV_CSV_CACHE_LOOKUP_ROWS;
}

/* The slot of idxNum, made at its first xFilter. NULL: out of memory */
static struct zsv_csv_cache_slot *zsv_csv_cache_slot(struct zsv_csv_cache *c, int idxNum) {
  struct zsv_csv_cache_slot *slot = c->pSlot;
  while (slot && slot->idxNum != idxNum)
    slot = slot->next;
  if (!slot && (slot = sqlite3_malloc64(sizeof(*slot)))) {
    memset(slot, 0, sizeof(*slot));
    slot->idxNum = idxNum;
    slot->next = c->pSlot;
    c->pSlot = slot;
  }
  return slot;
}

/*
 * Copy the columns in colUsed, whose last bit stands for column 63 and every later one,
 * into table t of a new private database. Its file is temporary: SQLite creates it once the
 * copy outgrows the page cache, and deletes it on close. Column i of the csv table is c<i>,
 * with no type, so that a cell is stored as it is: text, or NULL where the row has no such
 * cell. Rows are inserted in file order, so SQLite gives each the rowid it has in the csv
 * table.
 */
static int zsv_csv_cache_build(struct zsvTable *pTab) {
  struct zsv_csv_cache *c = pTab->cache;
  struct zsvCursor cur;
  sqlite3 *db = NULL;
  sqlite3_stmt *insert = NULL;
  sqlite3_str *cols = sqlite3_str_new(NULL), *params = sqlite3_str_new(NULL);
  char *zCols, *zParams, *zCreate, *zInsert;
  sqlite3_int64 nRow = 0;
  int n = 0;
  int rc;

  memset(&cur, 0, sizeof(cur));
  cur.base.pVtab = &pTab->base;
  for (int i = 0; i < c->nCol; i++) {
    c->aPos[i] = (c->colUsed >> (i < 63 ? i : 63)) & 1 ? ++n : 0;
    if (c->aPos[i]) {
      sqlite3_str_appendf(cols, "%sc%d", n > 1 ? "," : "", i);
      sqlite3_str_appendall(params, n > 1 ? ",?" : "?");
    }
  }
  zCols = sqlite3_str_finish(cols);
  zParams = sqlite3_str_finish(params);
  zCreate = sqlite3_mprintf("BEGIN; CREATE TABLE t(%s)", zCols);
  zInsert = sqlite3_mprintf("INSERT INTO t VALUES(%s)", zParams);
  rc = zCols && zParams && zCreate && zInsert ? SQLITE_OK : SQLITE_NOMEM;
  if (rc == SQLITE_OK && sqlite3FaultSim(zsv_csv_cache_test_build))
    rc = SQLITE_IOERR;
  if (rc == SQLITE_OK)
    rc = sqlite3_open_v2("", &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL);
  if (rc == SQLITE_OK) {
    /* an index build then reads its sort file instead of mapping it, which keeps it out of
    ** the resident set */
    sqlite3_test_control(SQLITE_TESTCTRL_SORTER_MMAP, db, 0);
    rc = sqlite3_exec(db, zCreate, NULL, NULL, NULL);
  }
  if (rc == SQLITE_OK)
    rc = sqlite3_prepare_v2(db, zInsert, -1, &insert, NULL);
  if (rc == SQLITE_OK)
    rc = zsvCursor_init(&cur, pTab);
  for (; rc == SQLITE_OK && cur.parser_status == zsv_status_row; nRow++) {
    for (int i = 0; rc == SQLITE_OK && i < c->nCol; i++)
      if (c->aPos[i]) {
        /* the cell stays in the parser's buffer until the next row is read */
        struct zsv_cell cell = zsv_get_cell(cur.parser, (size_t)i);
        rc = sqlite3_bind_text64(insert, c->aPos[i], (const char *)cell.str, cell.len, SQLITE_STATIC, SQLITE_UTF8);
      }
    if (rc == SQLITE_OK) {
      sqlite3_step(insert);
      rc = sqlite3_reset(insert); /* the result of the step */
    }
    if (rc == SQLITE_OK)
      rc = zsvtabNext(&cur.base);
  }
  if (rc == SQLITE_OK)
    rc = sqlite3_exec(db, "COMMIT", NULL, NULL, NULL);
  sqlite3_finalize(insert);
  zsvCursor_free(&cur);
  if (rc == SQLITE_OK) {
    c->db = db;
    c->nRow = nRow;
    c->colCached = c->colUsed;
    if (sqlite3FaultSim(zsv_csv_cache_test_columns))
      c->colUsed = ~c->colCached;
  } else {
    sqlite3_close(db);
    c->rcFail = rc;
  }
  sqlite3_free(zCols);
  sqlite3_free(zParams);
  sqlite3_free(zCreate);
  sqlite3_free(zInsert);
  return rc;
}

/* Index the copy on zCols (a slot's idxStr) unless it already is, and prepare the lookup of
** the rows that have the nKey bound values in those columns, in file order */
static int zsv_csv_cache_prepare(struct zsv_csv_cache *c, const char *zCols, int nKey, sqlite3_stmt **ppStmt) {
  sqlite3_str *params = sqlite3_str_new(NULL);
  char *zParams, *zIndex, *zSelect;
  int rc;
  for (int i = 0; i < nKey; i++)
    sqlite3_str_appendall(params, i ? ",?" : "?");
  zParams = sqlite3_str_finish(params);
  zIndex = sqlite3_mprintf("CREATE INDEX IF NOT EXISTS \"%s\" ON t(%s)", zCols, zCols);
  zSelect = sqlite3_mprintf("SELECT rowid,* FROM t WHERE (%s)=(%s) ORDER BY rowid", zCols, zParams);
  rc = zParams && zIndex && zSelect ? SQLITE_OK : SQLITE_NOMEM;
  if (rc == SQLITE_OK && sqlite3FaultSim(zsv_csv_cache_test_index))
    rc = SQLITE_IOERR;
  if (rc == SQLITE_OK)
    rc = sqlite3_exec(c->db, zIndex, NULL, NULL, NULL);
  if (rc == SQLITE_OK)
    rc = sqlite3_prepare_v2(c->db, zSelect, -1, ppStmt, NULL);
  sqlite3_free(zParams);
  sqlite3_free(zIndex);
  sqlite3_free(zSelect);
  return rc;
}

/*
 * xFilter with arguments: give cur the lookup of the rows whose constrained columns equal
 * argv, building the copy first if the table has none. Returns 0 if the scan must read the
 * file instead, which it does until the slot's scans have parsed
 * ZSV_CSV_CACHE_RESCAN_FILES times the file, and for good once the copy has failed or the
 * slot's lookups have proved too large.
 */
static int zsv_csv_cache_lookup(struct zsvCursor *cur, int idxNum, const char *idxStr, int argc, sqlite3_value **argv) {
  struct zsvTable *pTab = (struct zsvTable *)cur->base.pVtab;
  struct zsv_csv_cache *c = pTab->cache;
  struct zsv_csv_cache_slot *slot = zsv_csv_cache_slot(c, idxNum);
  sqlite3_stmt *stmt;
  int rc = SQLITE_OK;

  if (!slot)
    return 0;
  cur->slot = slot; /* zsv_csv_cache_scan_end() adds to it what a scan of the file parses */
  if (c->rcFail ||
      !(sqlite3FaultSim(zsv_csv_cache_test_eager) || slot->nStreamed / ZSV_CSV_CACHE_RESCAN_FILES >= c->nFileBytes))
    return 0;
  if (!c->db && zsv_csv_cache_build(pTab) != SQLITE_OK)
    return 0;
  /* the copy holds the columns of the statements planned before it was built */
  if (c->colUsed != c->colCached)
    return 0;
  if (slot->nLookup >= ZSV_CSV_CACHE_PROBE_LOOKUPS &&
      (double)slot->nLookupRow / (double)slot->nLookup > (double)c->nRow / ZSV_CSV_CACHE_PROBE_ROW_SHARE)
    return 0;

  stmt = slot->pStmt;
  slot->pStmt = NULL;
  if (!stmt)
    rc = zsv_csv_cache_prepare(c, idxStr, argc, &stmt);
  for (int i = 0; rc == SQLITE_OK && i < argc; i++) {
    /* A number is looked up by its text, which SQLite compares with the cell when the
    ** comparison has TEXT affinity. Where the text finds rows that the value does not equal,
    ** as for a blob, SQLite's own check rejects them */
    if (sqlite3_value_type(argv[i]) == SQLITE_NULL)
      rc = sqlite3_bind_null(stmt, i + 1);
    else {
      /* argv[i] is a register of the calling statement that keeps its value for the whole scan */
      const unsigned char *z = sqlite3_value_text(argv[i]);
      rc =
        z ? sqlite3_bind_text(stmt, i + 1, (const char *)z, sqlite3_value_bytes(argv[i]), SQLITE_STATIC) : SQLITE_NOMEM;
    }
  }
  if (rc != SQLITE_OK) {
    sqlite3_finalize(stmt);
    zsv_csv_cache_drop(c, rc);
    return 0;
  }
  cur->lookup = stmt;
  slot->nLookup++;
  return 1;
}

/*
 * Step cur's lookup to its next row. If that fails, give up the copy and continue the scan
 * in the file after the last row returned: the scan then returns rows the lookup would have
 * skipped, each of which SQLite checks against the constraints as it checks the lookup's.
 */
static int zsv_csv_cache_next(struct zsvCursor *cur) {
  struct zsvTable *pTab = (struct zsvTable *)cur->base.pVtab;
  sqlite_int64 last = cur->rowCount;
  int rc = sqlite3FaultSim(zsv_csv_cache_test_read) ? SQLITE_IOERR : sqlite3_step(cur->lookup);
  if (rc == SQLITE_ROW) {
    cur->rowCount = sqlite3_column_int64(cur->lookup, 0);
    cur->parser_status = zsv_status_row;
    cur->slot->nLookupRow++;
    return SQLITE_OK;
  }
  if (rc == SQLITE_DONE) {
    cur->parser_status = zsv_status_done;
    return SQLITE_OK;
  }
  sqlite3_finalize(cur->lookup);
  cur->lookup = NULL;
  zsv_csv_cache_drop(pTab->cache, rc);
  rc = zsvCursor_init(cur, pTab);
  while (rc == SQLITE_OK && cur->parser_status == zsv_status_row && cur->rowCount <= last)
    rc = zsvtabNext(&cur->base);
  return rc;
}

/* The value of table column iCol in the current row of cur's lookup */
static void zsv_csv_cache_column(const struct zsvCursor *cur, sqlite3_context *ctx, int iCol) {
  const struct zsv_csv_cache *c = ((struct zsvTable *)cur->base.pVtab)->cache;
  sqlite3_result_value(ctx, sqlite3_column_value(cur->lookup, c->aPos[iCol]));
}

/* A scan of cur's slot ends: count what it parsed from the file, and leave its lookup with
** the slot for the next scan */
static void zsv_csv_cache_scan_end(struct zsvCursor *cur) {
  struct zsv_csv_cache_slot *slot = cur->slot;
  if (cur->parser)
    slot->nStreamed += (sqlite3_int64)zsv_cum_scanned_length(cur->parser);
  if (cur->lookup) {
    sqlite3_reset(cur->lookup);
    sqlite3_finalize(slot->pStmt);
    slot->pStmt = cur->lookup;
    cur->lookup = NULL;
  }
  cur->slot = NULL;
}
