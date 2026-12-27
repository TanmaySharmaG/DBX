#ifndef DBX_H
#define DBX_H
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define DBX_TABLES 16
#define DBX_COLUMNS 12
#define DBX_TEXT 192
#define DBX_NAME 48
#define DBX_RESULT_COLUMNS (DBX_COLUMNS * 2)
#define DBX_PAGE_SIZE 4096
#define DBX_BUFFER_SLOTS 8
#define DBX_MAX_ROWS 20000
#define DBX_MAX_VERSIONS 60000
#define DBX_MAX_RESULT 2000

typedef enum { DBX_NULL, DBX_INT, DBX_REAL, DBX_STRING } DbxType;
typedef struct {
  DbxType type;
  double number;
  char text[DBX_TEXT];
} DbxValue;
typedef struct {
  char name[DBX_NAME];
  DbxType type;
  int primary, not_null;
} DbxColumn;
typedef struct {
  uint64_t id, born, dead;
  DbxValue values[DBX_COLUMNS];
} DbxVersion;
typedef struct {
  char name[DBX_NAME];
  int ncols, pk;
  DbxColumn cols[DBX_COLUMNS];
  DbxVersion *versions;
  size_t count, capacity;
} DbxTable;
typedef struct {
  uint64_t revision, next_id;
  int ntables;
  DbxTable tables[DBX_TABLES];
} DbxDatabase;
typedef struct {
  int table, kind;
  uint64_t id, base;
  DbxValue values[DBX_COLUMNS];
} DbxWrite;
typedef struct {
  int active, id;
  uint64_t snapshot;
  DbxWrite *writes;
  size_t count, capacity;
} DbxTransaction;
typedef struct {
  int ok, ncols, affected, cache_hit, transaction_id;
  size_t count, matched;
  char error[256], message[256], columns[DBX_RESULT_COLUMNS][DBX_NAME * 2];
  DbxValue *rows;
  double elapsed_ms;
  char plan[4096];
  uint64_t examined, comparisons, hash_probes;
  double estimated_cost, estimated_rows;
  size_t input_rows[2], filtered_rows[2];
  double estimated_inputs[2];
  int plan_sides, sorted;
  char algorithm[64];
} DbxResult;
typedef struct {
  int valid;
  uint32_t page;
  uint64_t used;
  unsigned char bytes[DBX_PAGE_SIZE];
} DbxFrame;
typedef struct {
  DbxFrame frames[DBX_BUFFER_SLOTS];
  uint64_t clock, hits, misses, evictions, reads, writes;
} DbxBuffer;
typedef struct {
  char sql[8192];
  DbxResult result;
  uint64_t used;
  int valid;
} DbxCacheEntry;
typedef struct DbxEngine {
  DbxDatabase db;
  DbxTransaction transactions[16];
  int next_tx;
  uint64_t next_id, queries, cache_clock, cache_hits, cache_misses,
      cache_evictions;
  DbxCacheEntry cache[24];
  DbxBuffer buffer;
  char directory[512], error[256];
  void *lock_handle;
  uint64_t recovered, wal_bytes, checkpoint_revision;
  int poisoned;
  /* Tests can terminate a child process at documented durability boundaries. */
  int crash_point;
} DbxEngine;

DbxValue dbx_null(void);
DbxValue dbx_int(double value);
DbxValue dbx_real(double value);
DbxValue dbx_text(const char *text);
int dbx_compare(DbxValue a, DbxValue b);
uint32_t dbx_hash_value(DbxValue value);
void dbx_format(DbxValue value, char *out, size_t capacity);
double dbx_clock_ms(void);
int dbx_equal_name(const char *a, const char *b);
void *dbx_alloc(size_t count, size_t size);
int dbx_open(DbxEngine *engine, const char *directory);
void dbx_close(DbxEngine *engine);
int dbx_begin(DbxEngine *engine);
int dbx_commit(DbxEngine *engine, int transaction);
int dbx_rollback(DbxEngine *engine, int transaction);
int dbx_checkpoint(DbxEngine *engine);
int dbx_vacuum(DbxEngine *engine);
int dbx_seed(DbxEngine *engine);
void dbx_execute(DbxEngine *engine, int transaction, const char *sql,
                 const char *strategy, DbxResult *out);
void dbx_result_free(DbxResult *result);
void dbx_result_print(const DbxResult *result, FILE *out);
int dbx_result_csv(const DbxResult *result, const char *file);
void dbx_stats(DbxEngine *engine, FILE *out);
void dbx_tables(DbxEngine *engine, FILE *out);
void dbx_versions(DbxEngine *engine, FILE *out);
void dbx_pages(DbxEngine *engine, FILE *out);
int dbx_inspect(DbxEngine *engine, const char *table, const char *column,
                FILE *out);
int dbx_benchmark(FILE *out, int rows);
int dbx_demo(DbxEngine *engine, const char *name, FILE *out);
int dbx_compare_plans(DbxEngine *engine, int transaction, const char *sql,
                      FILE *out);

/* Shared engine internals. */
int dbx_table_index(const DbxDatabase *db, const char *name);
int dbx_column_index(const DbxTable *table, const char *name);
int dbx_validate(const DbxTable *table, const DbxValue *values, char *error,
                 size_t cap);
void dbx_database_free(DbxDatabase *db);
int dbx_database_clone(const DbxDatabase *source, DbxDatabase *target);
int dbx_publish(DbxEngine *engine, DbxDatabase *next);
DbxTransaction *dbx_transaction(DbxEngine *engine, int id);
int dbx_view(DbxEngine *engine, int tx, int table, DbxVersion **rows,
             size_t *count);
int dbx_stage(DbxEngine *engine, int tx, int table, int kind,
              const DbxVersion *row, const DbxValue *values);
void dbx_cache_clear(DbxEngine *engine);
int dbx_storage_open(DbxEngine *engine);
void dbx_storage_close(DbxEngine *engine);
int dbx_wal_commit(DbxEngine *engine, const DbxDatabase *db);
int dbx_storage_checkpoint(DbxEngine *engine);
int dbx_buffer_read(DbxEngine *engine, uint32_t page, unsigned char *out);

/* Real C indexes over a materialized MVCC-visible table. */
typedef struct DbxIndex DbxIndex;
typedef struct {
  size_t *items, count, capacity;
} DbxIds;
typedef struct {
  size_t bplus_nodes, bplus_leaves, bplus_splits, trie_nodes, skip_levels,
      hash_buckets;
  size_t hash_collisions, bloom_bits_set, records;
} DbxIndexStats;
DbxIndex *dbx_index_build(const DbxVersion *rows, size_t count, int column,
                          DbxType type);
void dbx_index_free(DbxIndex *index);
int dbx_index_equal(DbxIndex *index, DbxValue value, DbxIds *ids);
int dbx_index_range(DbxIndex *index, double lo, double hi, int skip,
                    DbxIds *ids);
int dbx_index_prefix(DbxIndex *index, const char *prefix, DbxIds *ids);
void dbx_index_print(DbxIndex *index, FILE *out);
DbxIndexStats dbx_index_stats(DbxIndex *index);
void dbx_ids_free(DbxIds *ids);
int dbx_ids_add(DbxIds *ids, size_t id);
int dbx_top_k(const DbxVersion *rows, size_t count, int column, size_t k,
              DbxIds *out);
#endif
