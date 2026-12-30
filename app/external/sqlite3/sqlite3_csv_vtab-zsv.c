/* clang-format off */
/*
 * This file has been modified from its original form, in order to use the ZSV csv parser
 * The preamble / disclaimer to the original file is included below
 * The modifications to this file are subject to the same license (MIT) as the ZSV parser
 * as described at https://github.com/liquidaty/zsv/blob/main/LICENSE
 */

/*
** 2016-05-28
**
** The author disclaims copyright to this source code.  In place of
** a legal notice, here is a blessing:
**
**    May you do good and not evil.
**    May you find forgiveness for yourself and forgive others.
**    May you share freely, never taking more than you give.
**
******************************************************************************
**
** This file contains the implementation of an SQLite virtual table for
** reading CSV files
**
** Usage:
**
**    .load ./csv
**    CREATE VIRTUAL TABLE temp.csv USING csv(filename=FILENAME);
**    SELECT * FROM csv;
**
** The input file is assumed to have a single header row, followed by data rows
** Instead of specifying a file, the text of the CSV can be loaded using
** the data= parameter.
**
** If the columns=N parameter is supplied, then the CSV file is assumed to have
** N columns.  If both the columns= and schema= parameters are omitted, then
** the number and names of the columns is determined by the first line of
** the CSV input.
**
** Some extra debugging features (used for testing virtual tables) are available
** if this module is compiled with -DSQLITE_TEST.
*/
#include "sqlite3.h"
#include "sqlite3ext.h"
SQLITE_EXTENSION_INIT1
#include <string.h>
#include <stdlib.h>
#include <assert.h>
#include <stdarg.h>
#include <ctype.h>
#include <stdio.h>
#include <limits.h>
#include <signal.h>
#include <sys/stat.h>
#include <zsv.h>
#include <zsv/utils/string.h>
#include <zsv/utils/arg.h>
#include <zsv/utils/prop.h>
#include <zsv/utils/signal.h>
#include "sqlite3_csv_vtab-mem.c"

/*
 * A write that would take a file past the process's file size limit (RLIMIT_FSIZE) raises
 * SIGXFSZ, which by default ends the process. ZSV_SIGXFSZ_IGNORE(saved) ignores the signal,
 * so that the write fails with EFBIG, and stores its previous disposition in `saved`;
 * ZSV_SIGXFSZ_RESTORE(saved) sets that again with signal(), so a handler that was installed
 * with sigaction() loses its flags and mask. Both do nothing on a platform without the
 * signal, and on wasi, where signal() needs the emulation library at link time. The
 * disposition belongs to the whole process: use the pair where no other thread depends on it.
 *
 * Defined here because a build that copies this file may use installed zsv headers of an
 * earlier version
 */
#if defined(SIGXFSZ) && !defined(__wasi__)
typedef void (*zsv_sigxfsz_disposition)(int);
#define ZSV_SIGXFSZ_IGNORE(saved) ((saved) = signal(SIGXFSZ, SIG_IGN))
#define ZSV_SIGXFSZ_RESTORE(saved) ((void)((saved) != SIG_ERR && signal(SIGXFSZ, (saved)) == SIG_ERR))
#else
typedef int zsv_sigxfsz_disposition;
#define ZSV_SIGXFSZ_IGNORE(saved) ((saved) = 0)
#define ZSV_SIGXFSZ_RESTORE(saved) ((void)(saved))
#endif

#ifndef SQLITE_OMIT_VIRTUALTABLE

/*
** A macro to hint to the compiler that a function should not be
** inlined.
*/
#if defined(__GNUC__)
#  define CSV_NOINLINE  __attribute__((noinline))
#elif defined(_MSC_VER) && _MSC_VER>=1310
#  define CSV_NOINLINE  __declspec(noinline)
#else
#  define CSV_NOINLINE
#endif


/* Max size of the error message in a CsvReader */
#define CSV_MXERR 200

/* Size of the CsvReader input buffer */
#define CSV_INBUFSZ 1024

/* Forward references to the various virtual table methods implemented
** in this file. */
static int zsvtabCreate(sqlite3*, void*, int, const char*const*,
                           sqlite3_vtab**,char**);
static int zsvtabConnect(sqlite3*, void*, int, const char*const*,
                           sqlite3_vtab**,char**);
static int zsvtabBestIndex(sqlite3_vtab*,sqlite3_index_info*);
static int zsvtabDisconnect(sqlite3_vtab*);
static int zsvtabOpen(sqlite3_vtab*, sqlite3_vtab_cursor**);
static int zsvtabClose(sqlite3_vtab_cursor*);
static int zsvtabFilter(sqlite3_vtab_cursor*, int idxNum, const char *idxStr,
                          int argc, sqlite3_value **argv);
static int zsvtabNext(sqlite3_vtab_cursor*);
static int zsvtabEof(sqlite3_vtab_cursor*);
static int zsvtabColumn(sqlite3_vtab_cursor*,sqlite3_context*,int);
static int zsvtabRowid(sqlite3_vtab_cursor*,sqlite3_int64*);

/* An instance of the CSV virtual table.
** Holds only configuration: each scan runs on a cursor-owned parser (see
** zsvCursor), so the table itself keeps no live parser or file handle and is
** safe to share across the concurrent cursors SQLite opens for self joins,
** correlated subqueries, etc. */
typedef struct zsvTable {
  sqlite3_vtab base;              /* Base class.  Must be first */
  char *zFilename;                /* Name of the CSV file */
  struct zsv_opts parser_opts;    /* template; per-cursor copies set .stream */
  struct zsv_prop_handler custom_prop_handler;
  struct zsv_csv_cache *cache;    /* indexed lookups; NULL unless created with cache=1 or cache=memory */
} zsvTable;

struct zsvTable *zsvTable_new(const char *filename) {
  struct zsvTable *z = sqlite3_malloc(sizeof(*z));
  if(z) {
    memset(z, 0, sizeof(*z));
    struct sqlite3_zsv_data *d = sqlite3_zsv_data_find(filename);
    if(d) {
      z->parser_opts = d->opts; // zsv_get_default_opts();
      z->custom_prop_handler = d->custom_prop_handler; // zsv_get_default_custom_prop_handler();
    }
  }
  return z;
}

/* Allowed values for tstFlags */
#define CSVTEST_FIDX  0x0001      /* Pretend that constrained searchs cost less*/

/* A cursor for the CSV virtual table. Each cursor owns an independent parser and
** file handle so concurrent scans over the same table maintain separate scan
** state and never free memory another cursor still references. */
typedef struct zsvCursor {
  sqlite3_vtab_cursor base;       /* Base class.  Must be first */
  FILE *stream;                   /* this cursor's own handle on the CSV file */
  zsv_parser parser;
  enum zsv_status parser_status;  /* zsv_status_row while the scan is on a row */
  sqlite_int64 rowCount;
  struct zsv_csv_cache_slot *slot; /* which scan of the plan this is, in a table with a cache */
  sqlite3_value *aKey;            /* the slot's nKey constraint values; NULL: the scan has none */
  sqlite3_stmt *lookup;           /* the scan reads this instead of the file */
  unsigned int memoRow;           /* the scan reads this row of the slot's memo instead of either; 0: no row */
  unsigned int memoLeft;          /* rows of the memo after memoRow */
  unsigned int memoFill;          /* the memo entry that takes the rows of lookup; 0: none */
} zsvCursor;

static int zsvCursor_init(struct zsvCursor *cur, struct zsvTable *pTab);
static void zsvCursor_free(struct zsvCursor *cur);
/*
 * Indexed lookups for a csv table created with cache=1 or cache=memory.
 *
 * A join, or a correlated subquery, scans its inner csv table once per outer row, and each
 * scan parses the whole file. Where such a scan is constrained by `column = value`, this
 * code copies the columns the statement uses into a table of a private, temporary SQLite
 * database, indexes the constrained columns, and answers each later scan with the rows
 * that have those values. The database is in a temporary file, or in memory for a table
 * created with cache=memory. A slot keeps the rows of its lookups in a memo of bounded
 * size, for later scans with the same values.
 *
 * The statement returns the same rows, in the same order, and raises the same errors in
 * its expressions, as it does when every scan reads the file:
 * - a scan with constraints returns exactly the rows that satisfy them, in file order,
 *   whether it reads a lookup or the file, so SQLite does not check them again (omit is 1)
 * - zsv_csv_cache_best_index() uses a constraint only where a match implies equal text, and
 *   only on a table whose WHERE terms can neither raise an error nor vary between
 *   evaluations: a lookup evaluates the constraint's right-hand side once per scan, and
 *   leaves every term unevaluated for the rows it skips
 * - the caller compares the statement's plan with and without lookups and allows them only
 *   if it is the same (see zsv_csv_cache_lookups())
 * - after any failure of the copy, the scan and every later one read the file
 *
 * The copy keeps its temporary disk space until the table is disconnected. A statement
 * whose own sort needs that space as well can fail with "database or disk is full" where
 * it succeeds when every scan reads the file.
 *
 * Memos, and copies in memory with their indexes, share zsv_csv_cache_memory. SQLite's page
 * cache for a copy in a file, about 2 MB each, is not counted. Where memory runs out, a memo
 * stops growing, a slot whose index does not fit reads the file, and so does every slot of a
 * table whose copy does not fit.
 *
 * A scan that no constraint can serve keeps reading the file. zsv_csv_cache_warn() tells
 * the user once such scans have read a lot again (ZSV_CSV_CACHE_WARN_REREAD_BYTES or _ROWS).
 *
 * zsv_csv_cache_best_index() reads planner structures of sqlite3.c, which is why this file
 * is compiled in its translation unit.
 *
 * Slots live until the table is disconnected: the cache is meant for a connection that runs
 * one statement, as `zsv sql` does.
 */

/* File sizes that the scans of one slot parse before they turn to lookups. The copy and an
** index cost several scans, so a loop that ends sooner is faster without them */
#define ZSV_CSV_CACHE_RESCAN_FILES 8

/* A slot whose lookups return, on average, more than one row in
** ZSV_CSV_CACHE_PROBE_ROW_SHARE of the copy reads the file again, which is faster than a
** lookup of that size. The average is taken once ZSV_CSV_CACHE_PROBE_LOOKUPS have run */
#define ZSV_CSV_CACHE_PROBE_LOOKUPS 4
#define ZSV_CSV_CACHE_PROBE_ROW_SHARE 4

/* An index holds the columns that are not its keys as well, so that a lookup reads its rows
** from the index alone, only where a row of the copy averages fewer bytes than this. The
** extra columns cost a second sort and write of every row, in proportion to its bytes, and
** save a seek into the table for each row that a lookup returns: with rows of this size
** they pay once lookups have returned about 3 times the rows of the copy. An index entry
** of 1000 bytes no longer fits its page, and then saves no seek */
#define ZSV_CSV_CACHE_COVER_ROW_BYTES 256

/* A copy in memory may take this share of the memory that is left when it is built: an index
** that holds every column, and the sort that builds it, each need about as much or more */
#define ZSV_CSV_CACHE_COPY_SHARE 3

/* Size limit of a slot's memo while no lookup has repeated, where lookups return fewer rows
** than ZSV_CSV_CACHE_MEMO_ROWS on average: a join on a unique key repeats none, and a
** repeated lookup of one row saves little. Any other memo may take all the memory that is
** left. A join can go through every value before it repeats one, so a memo that returns
** several rows per lookup grows without waiting for a repeat. A memo that is full starts
** again if it has answered at least as many lookups as it has missed, and is given up otherwise */
#define ZSV_CSV_CACHE_MEMO_TRIAL_BYTES (1 << 20)
#define ZSV_CSV_CACHE_MEMO_ROWS 4
#define ZSV_CSV_CACHE_MEMO_BUCKETS 4096 /* a power of 2 */

/* A scan that uses a constraint is estimated one LogEst step below a full scan (cost 1000000,
** 25 rows), in cost and in rows alike. SQLite keeps a constrained plan only if it is cheaper,
** and with equal steps a join costs the same whichever of its loops is the lookup, so the
** planner keeps the join order it chooses without constraints */
#define ZSV_CSV_CACHE_LOOKUP_COST 950000
#define ZSV_CSV_CACHE_LOOKUP_ROWS 23

/* Bytes, or rows, that the scans of an unconstrained slot parse again, after the slot's first
** scan, before zsv_csv_cache_warn() reports them. Either takes from a few tenths of a second to
** about two seconds: long rows take most of their time to parse, and short ones in SQLite */
#define ZSV_CSV_CACHE_WARN_REREAD_BYTES ((sqlite3_int64)1 << 30)
#define ZSV_CSV_CACHE_WARN_REREAD_ROWS 10000000

extern sqlite3_module CsvModule;

/* Bytes that the caches of the process may keep in memory, and keep now */
static struct {
  sqlite3_int64 nMax;
  sqlite3_int64 nUsed;
} zsv_csv_cache_memory;

void zsv_csv_cache_set_memory(sqlite3_int64 nByte) {
  zsv_csv_cache_memory.nMax = nByte;
}

static sqlite3_int64 zsv_csv_cache_memory_left(void) {
  return zsv_csv_cache_memory.nMax > zsv_csv_cache_memory.nUsed ? zsv_csv_cache_memory.nMax - zsv_csv_cache_memory.nUsed
                                                                : 0;
}

/*
 * The rows that a slot's lookups returned, by constraint values. `a` holds entries, at offsets
 * that are multiples of 8, and 0 is no entry. An entry is a struct zsv_csv_memo_entry, its key
 * (the length and the bytes of each value) and its rows, each a struct zsv_csv_memo_row and
 * the bytes of its cells
 */
struct zsv_csv_memo {
  unsigned char *a;
  unsigned int nUsed;
  unsigned int nAlloc;
  unsigned int nReader; /* cursors that read or fill an entry */
  sqlite3_int64 nHit;
  sqlite3_int64 nMiss;
  unsigned int aBucket[ZSV_CSV_CACHE_MEMO_BUCKETS]; /* the first entry of each chain */
};

struct zsv_csv_memo_entry {
  unsigned int next;
  unsigned int hash;
  unsigned int nKeyByte;
  unsigned int nRow;
};

#define ZSV_CSV_MEMO_START 8          /* offset of the first entry */
#define ZSV_CSV_MEMO_NULL 0x80000000u /* the cell is NULL; not a bit of any offset */

struct zsv_csv_memo_row {
  sqlite3_int64 n;     /* rowid in the csv table */
  unsigned int aEnd[]; /* per column of the copy: where its bytes end, after those of the columns before it */
};

/* A scan in the plan of a statement: one xBestIndex result that reached xFilter */
struct zsv_csv_cache_slot {
  struct zsv_csv_cache_slot *next;
  int idxNum;
  struct zsv_csv_memo *memo; /* NULL before the first lookup, and once given up */
  unsigned char memoOff;     /* the memo was given up */
  unsigned char fileOnly;    /* its index does not fit in memory: its scans read the file */
  sqlite3_int64 nScan;     /* its scans of the file */
  sqlite3_int64 nStreamed; /* bytes that those scans parsed */
  sqlite3_int64 nReread;   /* rows that those scans, after the first, read */
  sqlite3_int64 nLookup;
  sqlite3_int64 nRepeat;    /* its lookups that the memo answered */
  sqlite3_int64 nLookupRow; /* rows that its lookups returned */
  sqlite3_stmt *pStmt;      /* its prepared lookup, while no cursor runs it */
  int nKey;                 /* its constraints */
  struct zsv_csv_cache_key {
    int iCol;           /* table column */
    unsigned char text; /* the comparison has TEXT affinity: a number equals a cell that has its text */
  } aKey[];
};

struct zsv_csv_cache {
  char *zName;                      /* table name */
  sqlite3_int64 nFileBytes;         /* size of the file when the table was connected */
  unsigned char lookups;            /* xBestIndex may use constraints */
  unsigned char memory;             /* the copy is made in memory */
  int nPlan;                        /* the last idxNum given out */
  sqlite3_uint64 colUsed;           /* columns that statements use: sqlite3_index_info.colUsed of every plan */
  struct zsv_csv_cache_slot *pSlot; /* most recent first */
  sqlite3 *db;                      /* the copy: NULL until built, and after a failure */
  int rcFail;                       /* why the copy was given up; it is not built again */
  sqlite3_uint64 colCached;         /* colUsed when the copy was built */
  sqlite3_int64 nRow;               /* rows in the copy */
  sqlite3_int64 nByte;              /* bytes in the cells of the copy */
  sqlite3_int64 nScan;              /* scans of the file */
  sqlite3_int64 nMemory;            /* its share of zsv_csv_cache_memory.nUsed: a copy in memory */
  int nCached;                      /* columns in the copy */
  int nCol;
  struct {
    int iPos; /* its result column in a lookup and its parameter in the build; 0 if not cached */
    sqlite3_int64 nByte; /* bytes in its cells of the copy */
  } aCol[]; /* per table column */
};

/*
 * Test points, each named by a letter. A test build passes zsv_csv_cache_test() the letters
 * of the points to take:
 *   e     the copy is built at a slot's first lookup, without waiting for rescans
 *   b     the build of the copy fails
 *   i     the build of an index fails
 *   r<n>  the read of the n-th row that lookups return fails
 *   c     a statement prepared after the build uses other columns
 *   w     zsv_csv_cache_warn() does not wait for ZSV_CSV_CACHE_WARN_REREAD_BYTES or _ROWS
 */
static const char *zsv_csv_cache_test_points;

void zsv_csv_cache_test(const char *points) {
  zsv_csv_cache_test_points = points;
}

static int zsv_csv_cache_test_point(char point) {
  static int reads;
  const char *z = zsv_csv_cache_test_points ? strchr(zsv_csv_cache_test_points, point) : NULL;
  return z && (point != 'r' || ++reads == atoi(z + 1));
}

/* Give pTab a cache, unless the size of its file is unknown */
static int zsv_csv_cache_new(struct zsvTable *pTab, const char *zName, size_t nCol, int memory) {
  struct zsv_csv_cache *c;
  struct stat st;
  if (stat(pTab->zFilename, &st))
    return SQLITE_OK;
  if (!(c = sqlite3_malloc64(sizeof(*c) + nCol * sizeof(c->aCol[0]))))
    return SQLITE_NOMEM;
  memset(c, 0, sizeof(*c) + nCol * sizeof(c->aCol[0]));
  c->nFileBytes = (sqlite3_int64)st.st_size;
  c->memory = memory != 0;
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
  zsv_csv_cache_memory.nUsed -= c->nMemory;
  c->nMemory = 0;
  c->rcFail = rc;
}

static void zsv_csv_memo_delete(struct zsv_csv_cache_slot *slot) {
  if (slot->memo) {
    zsv_csv_cache_memory.nUsed -= slot->memo->nAlloc;
    sqlite3_free(slot->memo->a);
  }
  sqlite3_free(slot->memo);
  slot->memo = NULL;
}

/* Free the cache. If verbose, report to stderr what it did */
static void zsv_csv_cache_delete(struct zsv_csv_cache *c, int verbose) {
  sqlite3_int64 nLookup = 0, nRepeat = 0;
  char *report;
  int rcFail = c->rcFail;
  zsv_csv_cache_drop(c, rcFail);
  for (struct zsv_csv_cache_slot *next, *slot = c->pSlot; slot; slot = next) {
    next = slot->next;
    nLookup += slot->nLookup;
    nRepeat += slot->nRepeat;
    zsv_csv_memo_delete(slot);
    sqlite3_free(slot);
  }
  if (verbose) {
    if (rcFail)
      report = sqlite3_mprintf("%s: file scans %lld, cache failed (%s), lookups %lld\n", c->zName, c->nScan,
                               sqlite3_errstr(rcFail), nLookup);
    else
      report =
        sqlite3_mprintf("%s: file scans %lld, rows cached %lld, lookups %lld, repeated %lld\n", c->zName, c->nScan,
                        c->nRow, nLookup, nRepeat);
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

int zsv_sql_hide_view_columns(sqlite3 *db, int first) {
  int rc = sqlite3_exec(db, "explain select * from temp.data", NULL, NULL, NULL); /* sets the view's aCol */
  if (rc == SQLITE_OK) {
    sqlite3_mutex_enter(db->mutex);
    Table *pTable = sqlite3FindTable(db, "data", "temp");
    for (int i = first; pTable && i < pTable->nCol; i++)
      pTable->aCol[i].colFlags |= COLFLAG_HIDDEN;
    sqlite3_mutex_leave(db->mutex);
  }
  return rc;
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
 * xBestIndex for a table with a cache. Every plan gets its own idxNum, which names its slot.
 * Each constraint used takes one argument of xFilter, and idxStr lists their columns in that
 * order, as the copy names them: "c2,C5". A capital C marks a comparison that has TEXT
 * affinity; SQLite ignores the case of a name.
 */
static void zsv_csv_cache_best_index(struct zsv_csv_cache *c, sqlite3_index_info *p) {
  const WhereClause *pWC = ((HiddenIndexInfo *)&p[1])->pWC;
  sqlite3_str *idxStr;
  Walker walker;
  Bitmask self;
  int nKey = 0;

  c->colUsed |= p->colUsed;
  if (c->nPlan == INT_MAX) /* idxNum stays 0, and its plans share a slot and use no constraint */
    return;
  p->idxNum = ++c->nPlan;
  if (!c->lookups || !p->nConstraint)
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
    p->aConstraintUsage[i].omit = 1;
    sqlite3_str_appendf(idxStr, "%s%c%d", nKey > 1 ? "," : "",
                        comparisonAffinity(pTerm->pExpr) == SQLITE_AFF_TEXT ? 'C' : 'c', pConstraint->iColumn);
  }
  if (!(p->idxStr = sqlite3_str_finish(idxStr))) { /* no constraint to use, or out of memory */
    for (int i = 0; i < p->nConstraint; i++)
      p->aConstraintUsage[i].argvIndex = p->aConstraintUsage[i].omit = 0;
    return;
  }
  p->needToFreeIdxStr = 1;
  p->estimatedCost = ZSV_CSV_CACHE_LOOKUP_COST;
  p->estimatedRows = ZSV_CSV_CACHE_LOOKUP_ROWS;
}

/* The slot of idxNum, made at its first xFilter, whose idxStr lists nKey columns. NULL: out of memory */
static struct zsv_csv_cache_slot *zsv_csv_cache_slot(struct zsv_csv_cache *c, int idxNum, const char *idxStr,
                                                     int nKey) {
  struct zsv_csv_cache_slot *slot = c->pSlot;
  while (slot && slot->idxNum != idxNum)
    slot = slot->next;
  if (!slot && (slot = sqlite3_malloc64(sizeof(*slot) + (size_t)nKey * sizeof(slot->aKey[0])))) {
    memset(slot, 0, sizeof(*slot));
    slot->idxNum = idxNum;
    slot->nKey = nKey;
    for (int i = 0; i < nKey; i++) {
      slot->aKey[i].text = *idxStr == 'C';
      slot->aKey[i].iCol = atoi(++idxStr);
      idxStr += strcspn(idxStr, ",");
      idxStr += *idxStr == ',';
    }
    slot->next = c->pSlot;
    c->pSlot = slot;
  }
  return slot;
}

/*
 * Leave in each constraint value of cur the text that a cell must have to equal it, or
 * something that is not text if no cell can equal it: a cell is text, which equals no NULL,
 * blob or number. A comparison that has TEXT affinity converts a number to text first, but,
 * as OP_Eq does, only one that has no text form already (replace() can return one that has).
 */
static void zsv_csv_cache_convert_keys(struct zsvCursor *cur) {
  for (int i = 0; i < cur->slot->nKey; i++) {
    Mem *v = &cur->aKey[i];
    if (v->flags & (MEM_Int | MEM_Real | MEM_IntReal)) {
      if (cur->slot->aKey[i].text && !(v->flags & MEM_Str))
        sqlite3VdbeMemStringify(v, SQLITE_UTF8, 1);
      else
        sqlite3VdbeMemSetNull(v);
    }
  }
}

/* The text of cur's i-th constraint value, with its length in *pn, or NULL if no cell equals it */
static const char *zsv_csv_cache_key_text(const struct zsvCursor *cur, int i, int *pn) {
  sqlite3_value *v = &cur->aKey[i];
  const char *z = sqlite3_value_type(v) == SQLITE_TEXT ? (const char *)sqlite3_value_text(v) : NULL;
  *pn = z ? sqlite3_value_bytes(v) : 0;
  return z;
}

/* 1 if the row that cur's parser is on satisfies the constraints of the scan */
static int zsv_csv_cache_row_matches(const struct zsvCursor *cur) {
  for (int i = 0; i < cur->slot->nKey; i++) {
    int n;
    const char *z = zsv_csv_cache_key_text(cur, i, &n);
    struct zsv_cell cell = zsv_get_cell(cur->parser, (size_t)cur->slot->aKey[i].iCol);
    if (!z || !cell.str || cell.len != (size_t)n || memcmp(cell.str, z, cell.len))
      return 0;
  }
  return 1;
}

/* 1 once the scans of slot have parsed ZSV_CSV_CACHE_RESCAN_FILES times the file: from then
** on a slot with a constraint looks its rows up */
static int zsv_csv_cache_rescanned(const struct zsv_csv_cache *c, const struct zsv_csv_cache_slot *slot) {
  return slot->nStreamed / ZSV_CSV_CACHE_RESCAN_FILES >= c->nFileBytes;
}

/*
 * A scan of slot, which has no constraint, starts. Warn on stderr, once per process, if the
 * slot's earlier scans have parsed ZSV_CSV_CACHE_WARN_REREAD_BYTES or _ROWS after its first: a loop
 * runs the scan once per row, and a slot with a constraint would now look its rows up.
 */
static void zsv_csv_cache_warn(const struct zsv_csv_cache *c, const struct zsv_csv_cache_slot *slot) {
  static unsigned char warned;
  char *warning;
  if (warned || !zsv_csv_cache_rescanned(c, slot) ||
      (slot->nStreamed - c->nFileBytes < ZSV_CSV_CACHE_WARN_REREAD_BYTES &&
       slot->nReread < ZSV_CSV_CACHE_WARN_REREAD_ROWS && !zsv_csv_cache_test_point('w')))
    return;
  warning = sqlite3_mprintf("Warning: table %s has been read %lld times, once for each row of an outer query or join.\n"
                            "A join on column = column is faster, and so is a window function such as\n"
                            "  lag(x) over (partition by k order by cast(n as integer))\n",
                            c->zName, slot->nScan);
  if (warning) {
    fputs(warning, stderr);
    warned = 1;
  }
  sqlite3_free(warning);
}

/* Keep db and its sorts in memory, and let its tables and indexes take nByte. A sort is not
** limited: zsv_csv_cache_index_memory() estimates it */
static int zsv_csv_cache_limit_db(sqlite3 *db, sqlite3_int64 nByte) {
  char *z = sqlite3_mprintf("PRAGMA temp_store=MEMORY; PRAGMA page_size=4096; PRAGMA max_page_count=%lld",
                            nByte / 4096 + 1);
  int rc = z ? sqlite3_exec(db, z, NULL, NULL, NULL) : SQLITE_NOMEM;
  sqlite3_free(z);
  return rc;
}

/* Count the memory of c's copy, which is in memory, in zsv_csv_cache_memory */
static void zsv_csv_cache_count_memory(struct zsv_csv_cache *c) {
  int nNow = 0, nHigh;
  sqlite3_db_status(c->db, SQLITE_DBSTATUS_CACHE_USED, &nNow, &nHigh, 0);
  zsv_csv_cache_memory.nUsed += nNow - c->nMemory;
  c->nMemory = nNow;
}

/* About how much memory an index of c's copy on nCol columns with nByte bytes of cells takes,
** with the sort that builds it. For each row the sort allocates a header of 16 bytes and the
** record, and the index stores the record: a byte or more per column, up to 9 for the row
** number, and the cells */
static sqlite3_int64 zsv_csv_cache_index_memory(const struct zsv_csv_cache *c, int nCol, sqlite3_int64 nByte) {
  sqlite3_int64 nRecord = nByte + c->nRow * (12 + nCol);
  return (nRecord + c->nRow * 32) + (nRecord + nRecord / 4);
}

/*
 * Copy the columns in colUsed, whose last bit stands for column 63 and every later one,
 * into table t of a new private database. It is in memory if c->memory is set. Otherwise it has
 * a temporary file, which SQLite creates once the copy outgrows the page cache, and deletes on
 * close. Column i of the csv table is c<i>,
 * with no type, so that a cell is stored as it is: text, or NULL where the row has no such
 * cell. Rows are inserted in file order, so SQLite gives each, as n, the rowid it has in
 * the csv table.
 */
static int zsv_csv_cache_build(struct zsvTable *pTab) {
  struct zsv_csv_cache *c = pTab->cache;
  struct zsvCursor cur;
  sqlite3 *db = NULL;
  sqlite3_stmt *insert = NULL;
  sqlite3_str *cols = sqlite3_str_new(NULL), *params = sqlite3_str_new(NULL);
  char *zCols, *zParams, *zCreate, *zInsert;
  sqlite3_int64 nRow = 0, nByte = 0;
  zsv_sigxfsz_disposition sigxfsz;
  int n = 0;
  int rc;

  ZSV_SIGXFSZ_IGNORE(sigxfsz); /* a write past the file size limit fails, as any other write error does */
  memset(&cur, 0, sizeof(cur));
  cur.base.pVtab = &pTab->base;
  for (int i = 0; i < c->nCol; i++) {
    c->aCol[i].iPos = (c->colUsed >> (i < 63 ? i : 63)) & 1 ? ++n : 0;
    if (c->aCol[i].iPos) {
      sqlite3_str_appendf(cols, ",c%d", i);
      sqlite3_str_appendall(params, ",?");
    }
  }
  zCols = sqlite3_str_finish(cols);
  zParams = sqlite3_str_finish(params);
  zCreate = sqlite3_mprintf("BEGIN; CREATE TABLE t(n INTEGER PRIMARY KEY%s)", zCols);
  zInsert = sqlite3_mprintf("INSERT INTO t VALUES(NULL%s)", zParams);
  rc = zCols && zParams && zCreate && zInsert ? SQLITE_OK : SQLITE_NOMEM;
  if (rc == SQLITE_OK && zsv_csv_cache_test_point('b'))
    rc = SQLITE_IOERR;
  /* the connection needs no mutex: only the methods of pTab use it, and the connection of
  ** pTab runs one of those at a time */
  if (rc == SQLITE_OK)
    rc = sqlite3_open_v2(c->memory ? ":memory:" : "", &db,
                         SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX, NULL);
  if (rc == SQLITE_OK && c->memory)
    rc = zsv_csv_cache_limit_db(db, zsv_csv_cache_memory_left() / ZSV_CSV_CACHE_COPY_SHARE);
  if (rc == SQLITE_OK) {
    /* where sorts use files, an index build then reads its sort file instead of mapping it, which keeps it out of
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
      if (c->aCol[i].iPos) {
        /* the cell stays in the parser's buffer until the next row is read */
        struct zsv_cell cell = zsv_get_cell(cur.parser, (size_t)i);
        rc = sqlite3_bind_text64(insert, c->aCol[i].iPos, (const char *)cell.str, cell.len, SQLITE_STATIC, SQLITE_UTF8);
        nByte += (sqlite3_int64)cell.len;
        c->aCol[i].nByte += (sqlite3_int64)cell.len;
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
  if (rc == SQLITE_OK && c->memory)
    rc = zsv_csv_cache_limit_db(db, zsv_csv_cache_memory_left());
  sqlite3_finalize(insert);
  zsvCursor_free(&cur);
  if (rc == SQLITE_OK) {
    c->db = db;
    c->nCached = n;
    c->nRow = nRow;
    c->nByte = nByte;
    c->colCached = c->colUsed;
    if (c->memory)
      zsv_csv_cache_count_memory(c);
    if (zsv_csv_cache_test_point('c'))
      c->colUsed = ~c->colCached;
  } else {
    sqlite3_close(db);
    c->rcFail = rc;
  }
  sqlite3_free(zCols);
  sqlite3_free(zParams);
  sqlite3_free(zCreate);
  sqlite3_free(zInsert);
  ZSV_SIGXFSZ_RESTORE(sigxfsz);
  return rc;
}

/* 1 if a constraint of slot is on table column iCol */
static int zsv_csv_cache_is_key(const struct zsv_csv_cache_slot *slot, int iCol) {
  int i = 0;
  while (i < slot->nKey && slot->aKey[i].iCol != iCol)
    i++;
  return i < slot->nKey;
}

/*
 * Index the copy on zCols (a slot's idxStr) unless it already is, and prepare the lookup of
 * the rows that have the slot's bound values in those columns, in file order. The index holds
 * the row number after zCols, so that its entries for one key are in file order. Where rows
 * are short (see ZSV_CSV_CACHE_COVER_ROW_BYTES) it holds every other column of the copy
 * after that, and a lookup reads them without a seek into the table for each row. The
 * lookup names the index, so that it cannot be prepared without one. If the copy is in
 * memory and the index does not fit there, sets slot->fileOnly and returns SQLITE_FULL.
 */
static int zsv_csv_cache_prepare(struct zsv_csv_cache *c, struct zsv_csv_cache_slot *slot, const char *zCols,
                                 sqlite3_stmt **ppStmt) {
  sqlite3_str *index = sqlite3_str_new(NULL), *params = sqlite3_str_new(NULL);
  char *zParams, *zIndex, *zSelect;
  zsv_sigxfsz_disposition sigxfsz;
  sqlite3_int64 nByte = 0; /* bytes of cells in the index */
  int nCol = 0;            /* its columns */
  int rc;
  int covering = c->nByte / ZSV_CSV_CACHE_COVER_ROW_BYTES < c->nRow;
  sqlite3_str_appendf(index, "CREATE INDEX IF NOT EXISTS \"%s\" ON t(%s,n", zCols, zCols);
  for (int i = 0; i < c->nCol; i++) {
    int is_key = zsv_csv_cache_is_key(slot, i);
    if (is_key || (covering && c->aCol[i].iPos)) {
      nByte += c->aCol[i].nByte;
      nCol++;
      if (!is_key)
        sqlite3_str_appendf(index, ",c%d", i);
    }
  }
  sqlite3_str_appendall(index, ")");
  for (int i = 0; i < slot->nKey; i++)
    sqlite3_str_appendall(params, i ? ",?" : "?");
  zParams = sqlite3_str_finish(params);
  zIndex = sqlite3_str_finish(index);
  zSelect =
    sqlite3_mprintf("SELECT * FROM t INDEXED BY \"%s\" WHERE (%s)=(%s) ORDER BY n", zCols, zCols, zParams);
  rc = zParams && zIndex && zSelect ? SQLITE_OK : SQLITE_NOMEM;
  if (rc == SQLITE_OK && zsv_csv_cache_test_point('i'))
    rc = SQLITE_IOERR;
  if (rc == SQLITE_OK && c->memory && zsv_csv_cache_index_memory(c, nCol, nByte) > zsv_csv_cache_memory_left()) {
    slot->fileOnly = 1;
    rc = SQLITE_FULL;
  }
  if (rc == SQLITE_OK) {
    ZSV_SIGXFSZ_IGNORE(sigxfsz); /* as in zsv_csv_cache_build() */
    rc = sqlite3_exec(c->db, zIndex, NULL, NULL, NULL);
    ZSV_SIGXFSZ_RESTORE(sigxfsz);
    if (c->memory)
      zsv_csv_cache_count_memory(c);
  }
  if (rc == SQLITE_OK)
    rc = sqlite3_prepare_v2(c->db, zSelect, -1, ppStmt, NULL);
  sqlite3_free(zParams);
  sqlite3_free(zIndex);
  sqlite3_free(zSelect);
  return rc;
}

/* Make room for n more bytes in slot's memo. Returns 0 if that passes its limit or memory runs out */
static int zsv_csv_memo_reserve(struct zsv_csv_cache_slot *slot, sqlite3_uint64 n) {
  struct zsv_csv_memo *memo = slot->memo;
  sqlite3_uint64 nMax = (sqlite3_uint64)zsv_csv_cache_memory_left() + memo->nAlloc;
  sqlite3_uint64 nAlloc = memo->nAlloc ? memo->nAlloc : 1024;
  unsigned char *a;
  if (nMax >= ZSV_CSV_MEMO_NULL)
    nMax = ZSV_CSV_MEMO_NULL - 1;
  if (nMax > ZSV_CSV_CACHE_MEMO_TRIAL_BYTES && !memo->nHit &&
      slot->nLookupRow / ZSV_CSV_CACHE_MEMO_ROWS < slot->nLookup)
    nMax = ZSV_CSV_CACHE_MEMO_TRIAL_BYTES;
  if (n > nMax || memo->nUsed + n > nMax)
    return 0;
  if (memo->nUsed + n <= memo->nAlloc)
    return 1;
  while (nAlloc < memo->nUsed + n)
    nAlloc *= 2;
  if (nAlloc > nMax)
    nAlloc = nMax;
  if (!(a = sqlite3_realloc64(memo->a, nAlloc)))
    return 0;
  zsv_csv_cache_memory.nUsed += (sqlite3_int64)nAlloc - memo->nAlloc;
  memo->a = a;
  memo->nAlloc = (unsigned int)nAlloc;
  return 1;
}

/* slot's memo is full: start it again or give it up (see ZSV_CSV_CACHE_MEMO_TRIAL_BYTES), unless a
** cursor is reading it */
static void zsv_csv_memo_full(struct zsv_csv_cache_slot *slot) {
  struct zsv_csv_memo *memo = slot->memo;
  if (memo->nReader)
    return;
  if (memo->nHit >= memo->nMiss) {
    memset(memo->aBucket, 0, sizeof(memo->aBucket));
    memo->nUsed = ZSV_CSV_MEMO_START;
    memo->nHit = memo->nMiss = 0;
  } else {
    zsv_csv_memo_delete(slot);
    slot->memoOff = 1;
  }
}

/* Bytes of a struct zsv_csv_memo_row for the columns of the copy, without its cells */
static unsigned int zsv_csv_memo_row_header(const struct zsv_csv_cache *c) {
  return (unsigned int)(sizeof(struct zsv_csv_memo_row) + (size_t)c->nCached * sizeof(unsigned int));
}

/* Offset of what follows the row at iRow */
static unsigned int zsv_csv_memo_row_end(const struct zsv_csv_cache *c, const struct zsv_csv_memo *memo,
                                         unsigned int iRow) {
  const struct zsv_csv_memo_row *row = (const struct zsv_csv_memo_row *)(memo->a + iRow);
  return iRow + (unsigned int)ROUND8(zsv_csv_memo_row_header(c) + (row->aEnd[c->nCached - 1] & ~ZSV_CSV_MEMO_NULL));
}

/* Offset of the rows of an entry whose key has nKeyByte bytes, from the start of the entry */
#define ZSV_CSV_MEMO_ROWS(nKeyByte) ((unsigned int)ROUND8(sizeof(struct zsv_csv_memo_entry) + (nKeyByte)))

/*
 * Look cur's constraint values up in the memo of its slot. If they have an entry, put cur on
 * its first row, or at the end of the scan if it has none, and return 1. Otherwise return 0,
 * with cur->memoFill set where the memo is to take the rows of cur's lookup.
 */
static int zsv_csv_memo_find(struct zsvCursor *cur) {
  struct zsv_csv_cache_slot *slot = cur->slot;
  struct zsv_csv_memo *memo = slot->memo;
  struct zsv_csv_memo_entry *entry;
  unsigned int hash = 2166136261u, iEntry; /* FNV-1a */
  sqlite3_uint64 nKeyByte = 0;
  unsigned char *zKey;

  if (slot->memoOff)
    return 0;
  if (!memo) {
    if (!(memo = sqlite3_malloc64(sizeof(*memo))))
      return 0;
    memset(memo, 0, sizeof(*memo));
    memo->nUsed = ZSV_CSV_MEMO_START;
    slot->memo = memo;
  }
  for (int i = 0; i < slot->nKey; i++) {
    int n;
    const char *z = zsv_csv_cache_key_text(cur, i, &n);
    if (!z)
      return 0;
    for (int j = 0; j < n; j++)
      hash = (hash ^ (unsigned char)z[j]) * 16777619u;
    nKeyByte += sizeof(n) + (sqlite3_uint64)n;
  }
  for (iEntry = memo->aBucket[hash % ZSV_CSV_CACHE_MEMO_BUCKETS]; iEntry; iEntry = entry->next) {
    entry = (struct zsv_csv_memo_entry *)(memo->a + iEntry);
    if (entry->hash == hash && entry->nKeyByte == nKeyByte) {
      int i = 0;
      zKey = (unsigned char *)&entry[1];
      for (; i < slot->nKey; i++) {
        int n;
        const char *z = zsv_csv_cache_key_text(cur, i, &n);
        if (memcmp(zKey, &n, sizeof(n)) || memcmp(zKey + sizeof(n), z, (size_t)n))
          break;
        zKey += sizeof(n) + (size_t)n;
      }
      if (i == slot->nKey)
        break;
    }
  }
  if (iEntry) {
    memo->nHit++;
    if (entry->nRow) {
      memo->nReader++;
      cur->memoRow = iEntry + ZSV_CSV_MEMO_ROWS(entry->nKeyByte);
      cur->memoLeft = entry->nRow - 1;
      cur->rowCount = ((struct zsv_csv_memo_row *)(memo->a + cur->memoRow))->n;
      cur->parser_status = zsv_status_row;
      slot->nLookupRow += entry->nRow;
    } else
      cur->parser_status = zsv_status_done;
    return 1;
  }
  memo->nMiss++;
  /* an entry is filled while nothing else uses the memo: the entry is its last until complete */
  if (memo->nReader)
    return 0;
  if (!zsv_csv_memo_reserve(slot, ROUND8(sizeof(*entry) + nKeyByte)))
    zsv_csv_memo_full(slot);
  else {
    entry = (struct zsv_csv_memo_entry *)(memo->a + memo->nUsed);
    entry->hash = hash;
    entry->nKeyByte = (unsigned int)nKeyByte;
    entry->nRow = 0;
    zKey = (unsigned char *)&entry[1];
    for (int i = 0; i < slot->nKey; i++) {
      int n;
      const char *z = zsv_csv_cache_key_text(cur, i, &n);
      memcpy(zKey, &n, sizeof(n));
      memcpy(zKey + sizeof(n), z, (size_t)n);
      zKey += sizeof(n) + (size_t)n;
    }
    memo->nReader++;
    cur->memoFill = memo->nUsed;
    memo->nUsed += ZSV_CSV_MEMO_ROWS(nKeyByte);
  }
  return 0;
}

/* cur stops using its slot's memo. An entry that it was filling is dropped, unless complete */
static void zsv_csv_memo_scan_end(struct zsvCursor *cur) {
  struct zsv_csv_memo *memo = cur->slot->memo;
  if (cur->memoFill)
    memo->nUsed = cur->memoFill;
  if (cur->memoFill || cur->memoRow)
    memo->nReader--;
  cur->memoFill = cur->memoRow = cur->memoLeft = 0;
}

/* Add the row that cur's lookup is on to the entry that cur fills. If it does not fit, the
** entry is dropped, and the memo is full */
static void zsv_csv_memo_add(struct zsvCursor *cur) {
  const struct zsv_csv_cache *c = ((struct zsvTable *)cur->base.pVtab)->cache;
  struct zsv_csv_memo *memo = cur->slot->memo;
  unsigned int nHeader = zsv_csv_memo_row_header(c), nCell = 0;
  struct zsv_csv_memo_row *row;
  sqlite3_uint64 n = nHeader;

  for (int i = 1; i <= c->nCached; i++)
    n += (sqlite3_uint64)sqlite3_column_bytes(cur->lookup, i);
  if (!zsv_csv_memo_reserve(cur->slot, ROUND8(n))) {
    zsv_csv_memo_scan_end(cur);
    zsv_csv_memo_full(cur->slot);
    return;
  }
  row = (struct zsv_csv_memo_row *)(memo->a + memo->nUsed);
  row->n = cur->rowCount;
  for (int i = 1; i <= c->nCached; i++) {
    const unsigned char *z = sqlite3_column_text(cur->lookup, i);
    unsigned int nByte = z ? (unsigned int)sqlite3_column_bytes(cur->lookup, i) : 0;
    if (nByte)
      memcpy((unsigned char *)row + nHeader + nCell, z, nByte);
    nCell += nByte;
    row->aEnd[i - 1] = nCell | (z ? 0 : ZSV_CSV_MEMO_NULL);
  }
  memo->nUsed += (unsigned int)ROUND8(nHeader + nCell);
  ((struct zsv_csv_memo_entry *)(memo->a + cur->memoFill))->nRow++;
}

/* cur's lookup has returned its last row: the entry that cur fills is complete */
static void zsv_csv_memo_complete(struct zsvCursor *cur) {
  struct zsv_csv_memo *memo = cur->slot->memo;
  struct zsv_csv_memo_entry *entry = (struct zsv_csv_memo_entry *)(memo->a + cur->memoFill);
  unsigned int *pBucket = &memo->aBucket[entry->hash % ZSV_CSV_CACHE_MEMO_BUCKETS];
  entry->next = *pBucket;
  *pBucket = cur->memoFill;
  cur->memoFill = 0;
  memo->nReader--;
}

/* Step cur to the next row of its memo entry */
static int zsv_csv_memo_next(struct zsvCursor *cur) {
  struct zsv_csv_memo *memo = cur->slot->memo;
  if (cur->memoLeft) {
    cur->memoLeft--;
    cur->memoRow = zsv_csv_memo_row_end(((struct zsvTable *)cur->base.pVtab)->cache, memo, cur->memoRow);
    cur->rowCount = ((struct zsv_csv_memo_row *)(memo->a + cur->memoRow))->n;
  } else
    cur->parser_status = zsv_status_done; /* memoRow stays set: scan_end releases the memo */
  return SQLITE_OK;
}

/* The value of table column iCol in cur's row of the memo */
static void zsv_csv_memo_column(const struct zsvCursor *cur, sqlite3_context *ctx, int iCol) {
  const struct zsv_csv_cache *c = ((struct zsvTable *)cur->base.pVtab)->cache;
  const unsigned char *a = cur->slot->memo->a + cur->memoRow;
  const unsigned int *aEnd = ((const struct zsv_csv_memo_row *)a)->aEnd;
  int i = c->aCol[iCol].iPos - 1;
  unsigned int start = i ? aEnd[i - 1] & ~ZSV_CSV_MEMO_NULL : 0;
  if (!(aEnd[i] & ZSV_CSV_MEMO_NULL))
    sqlite3_result_text(ctx, (const char *)a + zsv_csv_memo_row_header(c) + start, (int)(aEnd[i] - start),
                        SQLITE_TRANSIENT);
}

/*
 * Step cur's lookup to its next row. If that fails, give up the copy and continue the scan
 * in the file after the last row returned.
 */
static int zsv_csv_cache_next(struct zsvCursor *cur) {
  struct zsvTable *pTab = (struct zsvTable *)cur->base.pVtab;
  sqlite_int64 last = cur->rowCount;
  int rc = zsv_csv_cache_test_point('r') ? SQLITE_IOERR : sqlite3_step(cur->lookup);
  if (rc == SQLITE_ROW) {
    cur->rowCount = sqlite3_column_int64(cur->lookup, 0);
    cur->parser_status = zsv_status_row;
    cur->slot->nLookupRow++;
    if (cur->memoFill)
      zsv_csv_memo_add(cur);
    return SQLITE_OK;
  }
  if (rc == SQLITE_DONE) {
    cur->parser_status = zsv_status_done;
    if (cur->memoFill)
      zsv_csv_memo_complete(cur);
    return SQLITE_OK;
  }
  sqlite3_finalize(cur->lookup);
  cur->lookup = NULL;
  zsv_csv_memo_scan_end(cur);
  zsv_csv_cache_drop(pTab->cache, rc);
  rc = zsvCursor_init(cur, pTab);
  while (rc == SQLITE_OK && cur->parser_status == zsv_status_row && cur->rowCount <= last)
    rc = zsvtabNext(&cur->base);
  return rc;
}

/*
 * xFilter of a table with a cache. Returns 1, with *pRc set, if it put cur on the first row of
 * a memo entry or of a lookup, having built the copy first if the table had none. Returns 0 if
 * the scan must read the file. A scan without arguments always does. One with arguments does
 * until the slot's scans have parsed
 * ZSV_CSV_CACHE_RESCAN_FILES times the file, and for good once the copy has failed, the
 * slot's index does not fit in memory or its lookups have proved too large.
 */
static int zsv_csv_cache_filter(struct zsvCursor *cur, int idxNum, const char *idxStr, int argc, sqlite3_value **argv,
                                int *pRc) {
  struct zsvTable *pTab = (struct zsvTable *)cur->base.pVtab;
  struct zsv_csv_cache *c = pTab->cache;
  struct zsv_csv_cache_slot *slot = zsv_csv_cache_slot(c, idxNum, idxStr, argc);
  sqlite3_stmt *stmt;
  int rc = SQLITE_OK;

  *pRc = SQLITE_OK;
  if (!slot) {
    *pRc = SQLITE_NOMEM;
    return 1;
  }
  cur->slot = slot; /* zsv_csv_cache_scan_end() adds to it what a scan of the file parses */
  if (!argc) {
    zsv_csv_cache_warn(c, slot);
    return 0;
  }
  /* the arguments are consecutive registers of the calling statement (see OP_VFilter), which
  ** keep their values for the whole scan; argv itself is reused */
  assert(argv[argc - 1] == argv[0] + (argc - 1));
  cur->aKey = argv[0];
  zsv_csv_cache_convert_keys(cur);
  if (c->rcFail || slot->fileOnly || !(zsv_csv_cache_test_point('e') || zsv_csv_cache_rescanned(c, slot)))
    return 0;
  if (!c->db && zsv_csv_cache_build(pTab) != SQLITE_OK)
    return 0;
  /* the copy holds the columns of the statements planned before it was built */
  if (c->colUsed != c->colCached)
    return 0;
  if (slot->nLookup >= ZSV_CSV_CACHE_PROBE_LOOKUPS &&
      (double)slot->nLookupRow / (double)slot->nLookup > (double)c->nRow / ZSV_CSV_CACHE_PROBE_ROW_SHARE)
    return 0;

  if (zsv_csv_memo_find(cur)) {
    slot->nLookup++;
    slot->nRepeat++;
    return 1;
  }
  stmt = slot->pStmt;
  slot->pStmt = NULL;
  if (!stmt)
    rc = zsv_csv_cache_prepare(c, slot, idxStr, &stmt);
  for (int i = 0; rc == SQLITE_OK && i < argc; i++) {
    int n;
    const char *z = zsv_csv_cache_key_text(cur, i, &n);
    /* NULL finds no row */
    rc = z ? sqlite3_bind_text(stmt, i + 1, z, n, SQLITE_STATIC) : sqlite3_bind_null(stmt, i + 1);
  }
  if (rc != SQLITE_OK) {
    sqlite3_finalize(stmt);
    zsv_csv_memo_scan_end(cur);
    if (!slot->fileOnly)
      zsv_csv_cache_drop(c, rc);
    return 0;
  }
  cur->lookup = stmt;
  slot->nLookup++;
  *pRc = zsv_csv_cache_next(cur);
  return 1;
}

/* The value of table column iCol in the current row of cur's lookup: text, or NULL, as a scan of
** the file gives it */
static void zsv_csv_cache_column(const struct zsvCursor *cur, sqlite3_context *ctx, int iCol) {
  int i = ((struct zsvTable *)cur->base.pVtab)->cache->aCol[iCol].iPos;
  sqlite3_result_text(ctx, (const char *)sqlite3_column_text(cur->lookup, i), sqlite3_column_bytes(cur->lookup, i),
                      SQLITE_TRANSIENT);
}

/* A scan of cur's slot ends: count what it parsed from the file, and leave its lookup with
** the slot for the next scan */
static void zsv_csv_cache_scan_end(struct zsvCursor *cur) {
  struct zsv_csv_cache_slot *slot = cur->slot;
  if (cur->parser) {
    if (slot->nScan++)
      slot->nReread += cur->rowCount;
    slot->nStreamed += (sqlite3_int64)zsv_cum_scanned_length(cur->parser);
  }
  if (cur->lookup) {
    sqlite3_reset(cur->lookup);
    sqlite3_finalize(slot->pStmt);
    slot->pStmt = cur->lookup;
    cur->lookup = NULL;
  }
  zsv_csv_memo_scan_end(cur);
  cur->slot = NULL;
  cur->aKey = NULL;
}

/*
** The xConnect and xCreate methods do the same thing, but they must be
** different so that the virtual table is not an eponymous virtual table.
o*/
static int zsvtabCreate(
  sqlite3 *db,
  void *pAux,
  int argc, const char *const*argv,
  sqlite3_vtab **ppVtab,
  char **pzErr
){
 return zsvtabConnect(db, pAux, argc, argv, ppVtab, pzErr);
}

static void zsvTable_delete(struct zsvTable *z) {
  if(z) {
    if(z->cache)
      zsv_csv_cache_delete(z->cache, z->parser_opts.verbose);
    sqlite3_free(z->zFilename);
    sqlite3_free(z);
  }
}

/* Release a cursor's parser and file handle. Idempotent: safe to call on a
** partially-initialized or already-freed cursor. */
static void zsvCursor_free(struct zsvCursor *cur) {
  if(cur->slot)
    zsv_csv_cache_scan_end(cur);
  if(cur->parser) {
    zsv_delete(cur->parser);
    cur->parser = NULL;
  }
  if(cur->stream) {
    fclose(cur->stream);
    cur->stream = NULL;
  }
  cur->rowCount = 0;
}

/* Open pTab's file and construct a parser over it using pTab's saved options.
** On success *pStream and *pParser are set and owned by the caller; on failure
** both are left NULL (the stream, if opened, is closed here) and SQLITE_ERROR is
** returned. Shared by zsvCursor_init (per-cursor scan) and zsvtabConnect (a
** throwaway header read); each caller does its own zsv_next_row handling after,
** since that part diverges (stop-at-header vs skip-header-then-advance). */
static int zsvOpenParser(struct zsvTable *pTab, FILE **pStream, zsv_parser *pParser) {
  *pStream = NULL;
  *pParser = NULL;
  FILE *stream = fopen(pTab->zFilename, "rb");
  if(!stream)
    return SQLITE_ERROR;
  struct zsv_opts opts = pTab->parser_opts;
  opts.stream = stream;
  if(zsv_new_with_properties(&opts, &pTab->custom_prop_handler, pTab->zFilename, pParser) != zsv_status_ok) {
    fclose(stream);
    *pParser = NULL;
    return SQLITE_ERROR;
  }
  *pStream = stream;
  return SQLITE_OK;
}

/* A row or the end of input continues the scan; any other parser status (e.g. out of
** memory, overflow) fails it, so a cut-short read is not mistaken for end of input. */
static int zsvCursor_check(struct zsvCursor *cur) {
  switch(cur->parser_status) {
  case zsv_status_row:
  case zsv_status_done:
  case zsv_status_no_more_input:
    return SQLITE_OK;
  default:
    sqlite3_free(cur->base.pVtab->zErrMsg);
    cur->base.pVtab->zErrMsg = sqlite3_mprintf("Error reading CSV: %s", (const char *)zsv_parse_status_desc(cur->parser_status));
    return SQLITE_ERROR;
  }
}

/* Advance to the next row of the file that satisfies the constraints of the scan, if it has any */
static int zsvCursor_nextFileRow(struct zsvCursor *cur) {
  do {
    cur->parser_status = zsv_next_row(cur->parser);
    cur->rowCount++;
  } while(cur->aKey && cur->parser_status == zsv_status_row && !zsv_csv_cache_row_matches(cur));
  return zsvCursor_check(cur);
}

/* Open a fresh parser for this cursor, positioned at the first data row that the scan returns.
** Skips the header row exactly as zsvtabConnect does when building the schema. */
static int zsvCursor_init(struct zsvCursor *cur, struct zsvTable *pTab) {
  if(pTab->cache)
    pTab->cache->nScan++;
  if(zsvOpenParser(pTab, &cur->stream, &cur->parser) != SQLITE_OK)
    return SQLITE_ERROR;
  if((cur->parser_status = zsv_next_row(cur->parser)) != zsv_status_row) /* header */
    return SQLITE_ERROR;
  cur->rowCount = 0;
  return zsvCursor_nextFileRow(cur);                                     /* first data row */
}

#include "vtab_helper.c"

#define BLANK_COLUMN_NAME_PREFIX "Blank_Column"
unsigned blank_column_name_count = 0;

/* A distinct column name of the input. Names are compared with SQLite's own identifier comparison (ASCII
** case-insensitive), so that duplicates are exactly the names that SQLite would reject. */
struct zsv_csv_colname {
  const char *name;
  size_t ix;       /* 0-based index of the first column with this name */
  unsigned suffix; /* the next suffix to try for a later column with this name */
};

static int zsv_csv_colname_cmp(const void *a, const void *b) {
  return sqlite3_stricmp(((const struct zsv_csv_colname *)a)->name, ((const struct zsv_csv_colname *)b)->name);
}

static int zsv_csv_colname_ix_cmp(const void *a, const void *b) {
  size_t ix1 = ((const struct zsv_csv_colname *)a)->ix, ix2 = ((const struct zsv_csv_colname *)b)->ix;
  int c = zsv_csv_colname_cmp(a, b);
  return c ? c : (ix1 > ix2) - (ix1 < ix2);
}

/* Set names[] to the distinct names among base[0..n), sorted for zsv_csv_colname_find(), and return their count */
static size_t zsv_csv_colnames_init(struct zsv_csv_colname *names, char *const *base, size_t n) {
  size_t count = 0;
  for(size_t i = 0; i < n; i++)
    names[i] = (struct zsv_csv_colname){base[i], i, 2};
  qsort(names, n, sizeof(*names), zsv_csv_colname_ix_cmp);
  for(size_t i = 0; i < n; i++)
    if(!count || zsv_csv_colname_cmp(&names[count - 1], &names[i]))
      names[count++] = names[i];
  return count;
}

static struct zsv_csv_colname *zsv_csv_colname_find(struct zsv_csv_colname *names, size_t count, const char *name) {
  struct zsv_csv_colname key = {name, 0, 0};
  return bsearch(&key, names, count, sizeof(*names), zsv_csv_colname_cmp);
}

/* Append the `"col" TEXT, ...` specifications for each header cell to pStr.
** When `dedupe` is nonzero, duplicate column names are made unique by appending
** _2, _3, ... so input with repeated headers is loadable: the first occurrence of
** a name keeps it and later occurrences are renamed. A synthesized name is probed
** against every user-supplied name, so it never displaces an explicit column
** (a,a,a_2 -> a,a_3,a_2). It cannot equal another synthesized name: those of one
** name have different suffixes, and those of two names differ before the suffix.
** If `warn` is nonzero, one summary line naming up to 5 renames is printed to stderr
** (never silent, but collapsed to a single line); callers driving a curses UI
** (sheet) pass warn=0.
** When `dedupe` is zero, the first duplicate name is reported via *dup_errmsg
** (allocated with asprintf, naming the column and its 1-based positions) so the
** caller can fail with an actionable message instead of SQLite's generic one.
** Returns 0 on success, 1 if a duplicate was reported, -1 on out-of-memory. */
static int zsv_csv_append_column_defs(sqlite3_str *pStr, zsv_parser parser, int dedupe, int warn, char **dup_errmsg) {
  size_t ncols = zsv_cell_count(parser);
  char **base = NULL;  // user-supplied name (trimmed, or blank placeholder) per column
  char **final = NULL; // unique name assigned to each column (may alias base[i])
  struct zsv_csv_colname *names = NULL; // the distinct names in base
  size_t nnames = 0;
  sqlite3_str *summary = NULL;
  unsigned nrenamed = 0;
  int rc = 0;
  if(ncols) {
    base = sqlite3_malloc64((sqlite3_int64)(sizeof(*base) * ncols));
    final = sqlite3_malloc64((sqlite3_int64)(sizeof(*final) * ncols));
    names = sqlite3_malloc64((sqlite3_int64)(sizeof(*names) * ncols));
    if(!base || !final || !names) {
      rc = -1;
      goto done;
    }
    memset(base, 0, sizeof(*base) * ncols);
    memset(final, 0, sizeof(*final) * ncols);
  }

  // phase 1: capture every column's user-supplied name; blanks keep their placeholder
  for(size_t i = 0; i < ncols; i++) {
    struct zsv_cell cell = zsv_get_cell(parser, i);
    size_t len = cell.len;
    unsigned char *utf8_value = (unsigned char *)zsv_strtrim(cell.str, &len);
    if(!len) {
      if(blank_column_name_count++)
        base[i] = sqlite3_mprintf("%s_%u", BLANK_COLUMN_NAME_PREFIX, blank_column_name_count - 1);
      else
        base[i] = sqlite3_mprintf("%s", BLANK_COLUMN_NAME_PREFIX);
    } else
      base[i] = sqlite3_mprintf("%.*s", (int)len, utf8_value);
    if(!base[i]) {
      rc = -1;
      goto done;
    }
  }

  if(ncols)
    nnames = zsv_csv_colnames_init(names, base, ncols);

  // phase 2: assign a unique name to each column and emit its column def
  for(size_t i = 0; i < ncols; i++) {
    struct zsv_csv_colname *first = zsv_csv_colname_find(names, nnames, base[i]);
    if(first->ix == i)
      final[i] = base[i]; // first occurrence keeps its name (borrows base[i])
    else if(!dedupe) {
      if(asprintf(dup_errmsg, "duplicate column name \"%s\" at columns %d and %d", base[i], (int)(first->ix + 1),
                  (int)(i + 1)) < 0)
        *dup_errmsg = NULL;
      rc = *dup_errmsg ? 1 : -1;
      goto done;
    } else {
      // duplicate: bump the suffix past every user-supplied name, so disambiguation never collides with, or
      // displaces, an explicit column
      char *cand = NULL;
      do {
        sqlite3_free(cand);
        cand = sqlite3_mprintf("%s_%u", base[i], first->suffix++);
        if(!cand) {
          rc = -1;
          goto done;
        }
      } while(zsv_csv_colname_find(names, nnames, cand));
      final[i] = cand;
      if(warn) {
        if(!summary && !(summary = sqlite3_str_new(0))) {
          rc = -1;
          goto done;
        }
        if(nrenamed < 5)
          sqlite3_str_appendf(summary, "%s%s\xe2\x86\x92%s", nrenamed ? ", " : "", base[i], final[i]);
        nrenamed++;
      }
    }
    sqlite3_str_appendf(pStr, "%s\"%w\" TEXT", i > 0 ? "," : "", final[i]);
  }

  if(warn && nrenamed) {
    if(nrenamed > 5)
      sqlite3_str_appendf(summary, ", +%u more", nrenamed - 5);
    fprintf(stderr,
            "note: auto-renamed %u duplicate input column(s): %s"
            "  (pass --error-on-duplicate-columns to treat as an error)\n",
            nrenamed, sqlite3_str_value(summary));
  }

done:
  sqlite3_free(names);
  if(final) {
    for(size_t i = 0; i < ncols; i++)
      if(final[i] && final[i] != base[i]) // only synthesized names are owned separately
        sqlite3_free(final[i]);
    sqlite3_free(final);
  }
  if(base) {
    for(size_t i = 0; i < ncols; i++)
      sqlite3_free(base[i]);
    sqlite3_free(base);
  }
  if(summary)
    sqlite3_free(sqlite3_str_finish(summary));
  return rc;
}

/**
 * Parameters:
 *    filename=FILENAME          Name of file containing CSV content
 *    cache=1 | cache=memory     Let repeated scans constrained by column = value
 *                               read an indexed copy of the rows, in a temporary
 *                               file or in memory, once
 *                               zsv_csv_cache_lookups() allows it, and warn on
 *                               stderr of repeated scans that cannot
 *
 * The number of columns in the first row of the input file determines the
 * column names and column count
 */
static int zsvtabConnect(
  sqlite3 *db,
  void *_pAux,
  int argc, const char *const*argv,
  sqlite3_vtab **ppVtab,
  char **pzErr
){
  (void)(_pAux);
  zsvTable pTmp = { 0 };
  int rc = SQLITE_OK;        /* Result code from this routine */
  #define ZSVTABCONNECT_PARAM_MAX 4
  static const char *azParam[ZSVTABCONNECT_PARAM_MAX] = {
     "filename", "dedupe", "warn_renames", "cache"
  };
  char *azPValue[ZSVTABCONNECT_PARAM_MAX]; /* Parameter values */
  memset(azPValue, 0, sizeof(azPValue));
# define CSV_FILENAME     (azPValue[0])
# define CSV_DEDUPE       (azPValue[1])
# define CSV_WARN_RENAMES (azPValue[2])
# define CSV_CACHE        (azPValue[3])

  char *schema = NULL;
  zsvTable *pNew = NULL;
  zsv_parser hdr_parser = NULL; /* throwaway: reads the header row to build the schema */
  FILE *hdr_stream = NULL;

  char *errmsg = NULL;
  // set parameters
  for(int i=3; i<argc; i++){
    const char *z = argv[i];
    const char *zValue;
    size_t j;
    for(j=0; j<sizeof(azParam)/sizeof(azParam[0]); j++){
      if(csv_string_parameter(&errmsg, azParam[j], z, &azPValue[j]) ) break;
    }
    if( j<sizeof(azParam)/sizeof(azParam[0]) ){
      if( errmsg ) goto zsvtab_connect_error;
    } else {
      asprintf(&errmsg, "bad parameter: '%s'", z);
      goto zsvtab_connect_error;
    }
  }

  if(!CSV_FILENAME) {
    asprintf(&errmsg, "No csv filename provided");
    goto zsvtab_connect_error;
  }

  pNew = zsvTable_new(CSV_FILENAME);
  if(!pNew)
    goto zsvtab_connect_oom;
  if(pTmp.parser_opts.max_columns)
    pNew->parser_opts.max_columns = pTmp.parser_opts.max_columns;
  else if(!pNew->parser_opts.max_columns)
    pNew->parser_opts.max_columns = 2000; /* default max columns */

  pNew->zFilename = CSV_FILENAME;
  CSV_FILENAME = 0; // in use; don't free

  // Read the header row with a throwaway parser (each scan uses its own
  // cursor-owned parser, so the table holds no live parser or file handle).
  if(zsvOpenParser(pNew, &hdr_stream, &hdr_parser) != SQLITE_OK) {
    asprintf(&errmsg, "Unable to open for reading: %s", pNew->zFilename);
    goto zsvtab_connect_error;
  }

  enum zsv_status hdr_status = zsv_next_row(hdr_parser);
  if(hdr_status != zsv_status_row) {
    asprintf(&errmsg, "Could not fetch header row: %s", zsv_parse_status_desc(hdr_status));
    goto zsvtab_connect_error;
  }

  *ppVtab = (sqlite3_vtab*)pNew;

  // generate the CREATE TABLE statement. When `dedupe` is requested, repeated
  // column names are disambiguated (a,b,a -> a,b,a_2) so the table is loadable.
  int do_dedupe = CSV_DEDUPE && atoi(CSV_DEDUPE) != 0;
  int do_warn = CSV_WARN_RENAMES && atoi(CSV_WARN_RENAMES) != 0;
  sqlite3_str *pStr = sqlite3_str_new(0);
  sqlite3_str_appendf(pStr, "CREATE TABLE x(");
  int defstat = zsv_csv_append_column_defs(pStr, hdr_parser, do_dedupe, do_warn, &errmsg);
  if(defstat) {
    sqlite3_free(sqlite3_str_finish(pStr));
    if(defstat > 0) // duplicate column name; errmsg holds an actionable message
      goto zsvtab_connect_error;
    goto zsvtab_connect_oom;
  }
  sqlite3_str_appendf(pStr, ")");
  schema = sqlite3_str_finish(pStr);
  if(!schema)
    goto zsvtab_connect_oom;

#ifdef SQLITE_TEST
  pNew->tstFlags = tstFlags;
#endif

  rc = sqlite3_declare_vtab(db, schema);
  if( rc ){
    asprintf(&errmsg, "bad schema: '%s' - %s", schema, sqlite3_errmsg(db));
    goto zsvtab_connect_error;
  }
  int in_memory = CSV_CACHE && !strcmp(CSV_CACHE, "memory");
  if(CSV_CACHE && (in_memory || atoi(CSV_CACHE) != 0)
     && zsv_csv_cache_new(pNew, argv[2], zsv_cell_count(hdr_parser), in_memory) != SQLITE_OK)
    goto zsvtab_connect_oom;
  for(unsigned int i=0; i<sizeof(azPValue)/sizeof(azPValue[0]); i++) {
    sqlite3_free(azPValue[i]);
  }
  sqlite3_free(schema);
  zsv_delete(hdr_parser);
  fclose(hdr_stream);

  /* Rationale for DIRECTONLY:
  ** An attacker who controls a database schema could use this vtab
  ** to exfiltrate sensitive data from other files in the filesystem.
  ** And, recommended practice is to put all CSV virtual tables in the
  ** TEMP namespace, so they should still be usable from within TEMP
  ** views, so there shouldn't be a serious loss of functionality by
  ** prohibiting the use of this vtab from persistent triggers and views.
  */
  sqlite3_vtab_config(db, SQLITE_VTAB_DIRECTONLY);
  return SQLITE_OK;

zsvtab_connect_oom:
  rc = SQLITE_NOMEM;
  asprintf(&errmsg, "Out of memory!");

zsvtab_connect_error:
  if(hdr_parser) zsv_delete(hdr_parser);
  if(hdr_stream) fclose(hdr_stream);
  if( pNew ) zsvtabDisconnect(&pNew->base);
  for(unsigned int i=0; i<sizeof(azPValue)/sizeof(azPValue[0]); i++){
    sqlite3_free(azPValue[i]);
  }
  sqlite3_free(schema);
  if(errmsg) {
    sqlite3_free(*pzErr);
    *pzErr = sqlite3_mprintf("%s", errmsg);
    free(errmsg);
  }
  if( rc==SQLITE_OK ) rc = SQLITE_ERROR;
  return rc;
}

/*
** A forward full table scan, which is the only plan of a table without a
** cache. One with a cache may also use column = value constraints (see
** zsv_csv_cache_best_index).
*/
static int zsvtabBestIndex(
  sqlite3_vtab *tab,
  sqlite3_index_info *pIdxInfo
){
  zsvTable *pTab = (zsvTable*)tab;
  pIdxInfo->estimatedCost = 1000000;
  if(pTab->cache)
    zsv_csv_cache_best_index(pTab->cache, pIdxInfo);
  return SQLITE_OK;
}

/*
** This method is the destructor for a zsvTable object.
*/
static int zsvtabDisconnect(sqlite3_vtab *pVtab){
  zsvTable *p = (zsvTable*)pVtab;
  zsvTable_delete(p);
  return SQLITE_OK;
}

/*
** Constructor for a new zsvTable cursor object.
*/
static int zsvtabOpen(sqlite3_vtab *p, sqlite3_vtab_cursor **ppCursor){
  (void)(p);
  struct zsvCursor *pCur = sqlite3_malloc64(sizeof(*pCur));
  if( pCur==0 ) return SQLITE_NOMEM;
  memset(pCur, 0, sizeof(*pCur));
  *ppCursor = &pCur->base;
  return SQLITE_OK;
}

/*
** Destructor for a zsvCursor.
*/
static int zsvtabClose(sqlite3_vtab_cursor *cur){
  zsvCursor_free((struct zsvCursor*)cur);
  sqlite3_free(cur);
  return SQLITE_OK;
}

/*
** A scan with arguments (the values of the constraints that xBestIndex
** used) reads the rows that have those values from the table's cache when
** it can. Any other scan (re)opens this cursor's own parser at the start
** of the file.
*/
static int zsvtabFilter(
  sqlite3_vtab_cursor *pVtabCursor,
  int idxNum, const char *idxStr,
  int argc, sqlite3_value **argv
){
  struct zsvCursor *pCur = (struct zsvCursor*)pVtabCursor;
  zsvTable *pTab = (zsvTable*)pVtabCursor->pVtab;

  zsvCursor_free(pCur); // discard any prior scan (xFilter may be called repeatedly)
  int rc;
  if(pTab->cache && zsv_csv_cache_filter(pCur, idxNum, idxStr, argc, argv, &rc))
    return rc;
  rc = zsvCursor_init(pCur, pTab);
  if(rc != SQLITE_OK)
    zsvCursor_free(pCur);
  return rc;
}


/*
** Advance a zsvCursor to its next row of input.
** Set the EOF marker via the cursor's parser_status if we reach end of input.
*/
static int zsvtabNext(sqlite3_vtab_cursor *cur){
  struct zsvCursor *pCur = (struct zsvCursor*)cur;
  if(pCur->memoRow)
    return zsv_csv_memo_next(pCur);
  if(pCur->lookup)
    return zsv_csv_cache_next(pCur);
  return zsvCursor_nextFileRow(pCur);
}

/*
** Return TRUE if the cursor has been moved off of the last
** row of output.
*/
static int zsvtabEof(sqlite3_vtab_cursor *cur){
  struct zsvCursor *pCur = (struct zsvCursor*)cur;
  return pCur->parser_status != zsv_status_row;
}

/*
** Return values of columns for the row at which the zsvCursor
** is currently pointing.
*/
static int zsvtabColumn(
  sqlite3_vtab_cursor *cur,   /* The cursor */
  sqlite3_context *ctx,       /* First argument to sqlite3_result_...() */
  int i                       /* Which column to return */
){
  struct zsvCursor *pCur = (struct zsvCursor*)cur;
  if(pCur->memoRow) {
    zsv_csv_memo_column(pCur, ctx, i);
    return SQLITE_OK;
  }
  if(pCur->lookup) {
    zsv_csv_cache_column(pCur, ctx, i);
    return SQLITE_OK;
  }
  struct zsv_cell c = zsv_get_cell(pCur->parser, i);
  // the cell points into the parser buffer, which a later row overwrites, and
  // SQLite may hold the value across rows (e.g. min()/max()), so it must copy
  sqlite3_result_text(ctx, (char *)c.str, c.len, SQLITE_TRANSIENT);
  return SQLITE_OK;
}


/*
** Return the rowid for the current row.
*/
static int zsvtabRowid(sqlite3_vtab_cursor *cur, sqlite_int64 *pRowid){
  struct zsvCursor *pCur = (struct zsvCursor*)cur;
  *pRowid = pCur->rowCount;
  return SQLITE_OK;
}

sqlite3_module CsvModule = {
  0,                       /* iVersion */
  zsvtabCreate,            /* xCreate */
  zsvtabConnect,           /* xConnect */
  zsvtabBestIndex,         /* xBestIndex */
  zsvtabDisconnect,        /* xDisconnect */
  zsvtabDisconnect,        /* xDestroy */
  zsvtabOpen,              /* xOpen - open a cursor */
  zsvtabClose,             /* xClose - close a cursor */
  zsvtabFilter,            /* xFilter - configure scan constraints */
  zsvtabNext,              /* xNext - advance a cursor */
  zsvtabEof,               /* xEof - check for end of scan */
  zsvtabColumn,            /* xColumn - read data */
  zsvtabRowid,             /* xRowid - read data */
  0,                       /* xUpdate */
  0,                       /* xBegin */
  0,                       /* xSync */
  0,                       /* xCommit */
  0,                       /* xRollback */
  0,                       /* xFindMethod */
  0,                       /* xRename */
  0, 0, 0, 0 /* xSavepoint, xRelease, xRollbackTo, xShadowName */
};

#endif /* !defined(SQLITE_OMIT_VIRTUALTABLE) */


#ifdef _WIN32
__declspec(dllexport)
#endif
/*
** This routine is called when the extension is loaded.  The new
** CSV virtual table module is registered with the calling database
** connection.
*/
int sqlite3_csv_init(
  sqlite3 *db,
  char **pzErrMsg,
  const sqlite3_api_routines *pApi
){
  (void)(pzErrMsg);
#ifndef SQLITE_OMIT_VIRTUALTABLE
  int rc;
  SQLITE_EXTENSION_INIT2(pApi);
  pthread_mutex_t init = PTHREAD_MUTEX_INITIALIZER;
  memcpy(&sqlite3_zsv_data_mutex, &init, sizeof(init));
  rc = sqlite3_create_module_v2(db, "csv", &CsvModule, &sqlite3_zsv_data_g, (void (*)(void *))sqlite3_zsv_list_delete);
#ifdef SQLITE_TEST
  if( rc==SQLITE_OK ){
    rc = sqlite3_create_module(db, "csv_wr", &CsvModuleFauxWrite, 0);
  }
#endif
  return rc;
#else
  return SQLITE_OK;
#endif
}
/* clang-format on */
