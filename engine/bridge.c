/* JSON transport adapter shared by the native Node bridge and browser Wasm.
 * Every SQL, index, transaction, optimizer and storage operation is C17. */
#include "../c-only/dbx.h"
#include "json.h"
#include <ctype.h>
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#define EXPORT EMSCRIPTEN_KEEPALIVE
#else
#define EXPORT
#endif
extern Json *dbx_index_json(DbxIndex *, const char *, const char *, int);
static DbxEngine *engine;
static int current_tx;
static char *response;
static double total_ms;
static uint64_t failures, examined;
static const char *type_name(DbxType t) {
  return t == DBX_STRING ? "TEXT" : t == DBX_REAL ? "REAL" : "INT";
}
static Json *error(const char *s) {
  Json *out = j_obj();
  j_set(out, "ok", j_bool(0));
  j_set(out, "error", j_str(s));
  return out;
}
static Json *success(const char *s) {
  Json *out = j_obj();
  j_set(out, "ok", j_bool(1));
  if (s)
    j_set(out, "message", j_str(s));
  return out;
}
static Json *value_json(DbxValue v) {
  return v.type == DBX_NULL     ? j_null()
         : v.type == DBX_STRING ? j_str(v.text)
                                : j_num(v.number);
}
static Json *row_json(const DbxValue *v, int n) {
  Json *row = j_arr();
  for (int i = 0; i < n; i++)
    j_add(row, value_json(v[i]));
  return row;
}
static Json *column_json(const char *name, DbxType type, int pk, int required) {
  Json *c = j_obj();
  j_set(c, "name", j_str(name));
  j_set(c, "type", j_str(type_name(type)));
  j_set(c, "primary", j_bool(pk));
  j_set(c, "notNull", j_bool(required));
  return c;
}
static Json *schema(DbxTable *t) {
  Json *columns = j_arr();
  for (int i = 0; i < t->ncols; i++)
    j_add(columns, column_json(t->cols[i].name, t->cols[i].type,
                               t->cols[i].primary, t->cols[i].not_null));
  return columns;
}
static Json *cache_json(void) {
  Json *out = j_obj(), *entries = j_arr();
  j_set(out, "capacity", j_num(24));
  j_set(out, "hits", j_num((double)engine->cache_hits));
  j_set(out, "misses", j_num((double)engine->cache_misses));
  j_set(out, "evictions", j_num((double)engine->cache_evictions));
  j_set(out, "kind", j_str("C bounded LRU result cache"));
  j_set(out, "entries", entries);
  unsigned char used[24] = {0};
  for (int k = 0; k < 24; k++) {
    int best = -1;
    for (int i = 0; i < 24; i++)
      if (!used[i] && engine->cache[i].valid &&
          (best < 0 || engine->cache[i].used > engine->cache[best].used))
        best = i;
    if (best < 0)
      break;
    used[best] = 1;
    Json *entry = j_obj();
    j_set(entry, "query", j_str(engine->cache[best].sql));
    j_set(entry, "rows", j_num((double)engine->cache[best].result.count));
    j_add(entries, entry);
  }
  return out;
}
static Json *catalog(void) {
  Json *out = success(NULL), *tables = j_arr();
  for (int ti = 0; ti < engine->db.ntables; ti++) {
    DbxTable *t = &engine->db.tables[ti];
    DbxVersion *rows = NULL;
    size_t n = 0;
    if (!dbx_view(engine, current_tx, ti, &rows, &n)) {
      j_free(out);
      return error(engine->error);
    }
    free(rows);
    Json *table = j_obj();
    j_set(table, "name", j_str(t->name));
    j_set(table, "columns", schema(t));
    j_set(table, "primaryKey", j_str(t->cols[t->pk].name));
    j_set(table, "recordCount", j_num((double)n));
    j_set(table, "indexCount", j_num(t->ncols * 2 + 2));
    j_add(tables, table);
  }
  j_set(out, "tables", tables);
  return out;
}
static uint64_t file_size(const char *base, const char *name) {
  char path[640];
  snprintf(path, sizeof path, "%s/%s", base, name);
  struct stat s;
  return stat(path, &s) ? 0 : (uint64_t)s.st_size;
}
static Json *statistics(void) {
  Json *out = success(NULL), *files = j_arr();
  size_t records = 0, versions = 0;
  for (int ti = 0; ti < engine->db.ntables; ti++) {
    DbxVersion *rows = NULL;
    size_t n = 0;
    if (dbx_view(engine, current_tx, ti, &rows, &n)) {
      records += n;
      free(rows);
    }
    versions += engine->db.tables[ti].count;
  }
  const char *names[] = {"dbx.pages", "dbx.wal"};
  uint64_t bytes = 0;
  for (int i = 0; i < 2; i++) {
    uint64_t size = file_size(engine->directory, names[i]);
    bytes += size;
    if (size) {
      Json *f = j_obj();
      j_set(f, "name", j_str(names[i]));
      j_set(f, "bytes", j_num((double)size));
      j_set(f, "kind",
            j_str(i ? "C redo WAL with commit markers"
                    : "C 4096-byte checkpoint pages"));
      j_add(files, f);
    }
  }
  j_set(out, "records", j_num((double)records));
  j_set(out, "tableCount", j_num(engine->db.ntables));
  j_set(out, "queries", j_num((double)engine->queries));
  j_set(out, "failed", j_num((double)failures));
  j_set(out, "averageMs",
        j_num(engine->queries ? total_ms / engine->queries : 0));
  j_set(out, "cache", cache_json());
  j_set(out, "storageBytes", j_num((double)bytes));
  j_set(out, "files", files);
  j_set(out, "rowsExamined", j_num((double)examined));
  j_set(
      out, "snapshotReads",
      j_num((double)engine->recovered + (engine->checkpoint_revision ? 1 : 0)));
  j_set(out, "snapshotWrites", j_num((double)engine->db.revision));
  j_set(out, "memoryBytes", j_null());
  j_set(out, "pageReads", j_num((double)engine->buffer.reads));
  j_set(out, "revision", j_num((double)engine->db.revision));
  j_set(out, "versions", j_num((double)versions));
  j_set(out, "selectedTransaction", j_num(current_tx));
  j_set(out, "engine", j_str("DBX C17"));
  j_set(out, "version", j_str("2.1.0"));
  j_set(out, "storageMode",
        j_str("C WAL + fixed checkpoint pages; MVCC versions and in-memory "
              "indexes"));
  return out;
}
static DbxType projected_type(const char *name, DbxResult *r, int c) {
  const char *column = strrchr(name, '.');
  column = column ? column + 1 : name;
  for (int ti = 0; ti < engine->db.ntables; ti++) {
    int col = dbx_column_index(&engine->db.tables[ti], column);
    if (col >= 0)
      return engine->db.tables[ti].cols[col].type;
  }
  for (size_t i = 0; i < r->count; i++)
    if (r->rows[i * (size_t)r->ncols + c].type != DBX_NULL)
      return r->rows[i * (size_t)r->ncols + c].type;
  return DBX_INT;
}
static void sql_type(const char *sql, char *out, size_t cap) {
  while (isspace((unsigned char)*sql) || (*sql == '-' && sql[1] == '-')) {
    if (*sql == '-')
      while (*sql && *sql != '\n')
        sql++;
    else
      sql++;
  }
  size_t n = 0;
  while (isalpha((unsigned char)*sql) && n + 1 < cap)
    out[n++] = (char)toupper((unsigned char)*sql++);
  out[n] = 0;
  if (!strcmp(out, "EXPLAIN"))
    snprintf(out, cap, "SELECT");
  if (!*out)
    snprintf(out, cap, "UNKNOWN");
}
static Json *plan_json(DbxResult *r) {
  Json *p = j_obj(), *inputs = j_arr();
  j_set(p, "algorithm", j_str(r->algorithm));
  j_set(p, "description", j_str(r->plan));
  j_set(p, "estimatedCost", j_num(r->estimated_cost));
  j_set(p, "estimatedRows", j_num(r->estimated_rows));
  j_set(p, "actualRows", j_num((double)r->matched));
  j_set(p, "comparisons", j_num((double)r->comparisons));
  j_set(p, "hashProbes", j_num((double)r->hash_probes));
  j_set(p, "rowsExamined", j_num((double)r->examined));
  j_set(p, "sorted", j_bool(r->sorted));
  j_set(p, "inputs", inputs);
  for (int i = 0; i < r->plan_sides; i++) {
    Json *x = j_obj();
    j_set(x, "side", j_str(i ? "Right" : "Left"));
    j_set(x, "inputRows", j_num((double)r->input_rows[i]));
    j_set(x, "estimatedRows", j_num(r->estimated_inputs[i]));
    j_set(x, "actualRows", j_num((double)r->filtered_rows[i]));
    j_add(inputs, x);
  }
  return p;
}
static Json *query(const Json *req) {
  const char *sql = j_text(req, "sql", NULL),
             *strategy = j_text(req, "strategy", "auto");
  if (!sql)
    return error("SQL must be a string.");
  int tx = (int)j_number(req, "transaction", current_tx);
  DbxResult r;
  dbx_execute(engine, tx, sql, strategy, &r);
  total_ms += r.elapsed_ms;
  examined += r.examined;
  if (!r.ok)
    failures++;
  if (r.ok && r.transaction_id)
    current_tx = r.transaction_id;
  if (current_tx && !dbx_transaction(engine, current_tx))
    current_tx = 0;
  Json *out = r.ok ? success(r.message) : error(r.error);
  char type[32];
  sql_type(sql, type, sizeof type);
  j_set(out, "type", j_str(type));
  j_set(out, "executionMs", j_num(r.elapsed_ms));
  j_set(out, "accessPath",
        j_str(r.cache_hit      ? "LRU result cache"
              : r.algorithm[0] ? r.algorithm
                               : "C transaction engine"));
  j_set(out, "indexPath", j_str(r.algorithm));
  j_set(out, "cacheStatus",
        j_str(!strcmp(type, "SELECT")
                  ? (r.cache_hit                        ? "HIT"
                     : !strcmp(strategy, "auto") && !tx ? "MISS"
                                                        : "BYPASS")
                  : "INVALIDATED"));
  j_set(out, "rowsExamined", j_num((double)r.examined));
  j_set(out, "revision", j_num((double)engine->db.revision));
  j_set(out, "selectedTransaction", j_num(current_tx));
  if (r.ncols && r.ok) {
    Json *columns = j_arr(), *rows = j_arr();
    for (int c = 0; c < r.ncols; c++)
      j_add(columns, column_json(r.columns[c],
                                 projected_type(r.columns[c], &r, c), 0, 0));
    for (size_t i = 0; i < r.count; i++)
      j_add(rows, row_json(r.rows + i * (size_t)r.ncols, r.ncols));
    j_set(out, "columns", columns);
    j_set(out, "rows", rows);
    j_set(out, "rowCount", j_num((double)r.count));
    j_set(out, "totalMatching", j_num((double)r.matched));
    j_set(out, "truncated",
          j_bool(strcmp(r.columns[0], "COUNT(*)") && r.count < r.matched));
    j_set(out, "plan", plan_json(&r));
  } else
    j_set(out, "affectedRows", j_num(r.affected));
  dbx_result_free(&r);
  return out;
}
static int row_match_search(DbxTable *t, DbxVersion *r, const char *search) {
  if (!*search)
    return 1;
  char needle[DBX_TEXT];
  if (strlen(search) >= sizeof needle)
    return 0;
  snprintf(needle, sizeof needle, "%s", search);
  for (char *p = needle; *p; p++)
    *p = (char)tolower((unsigned char)*p);
  for (int c = 0; c < t->ncols; c++) {
    char value[DBX_TEXT];
    dbx_format(r->values[c], value, sizeof value);
    for (char *p = value; *p; p++)
      *p = (char)tolower((unsigned char)*p);
    if (strstr(value, needle))
      return 1;
  }
  return 0;
}
static Json *browse(const Json *req) {
  int ti = dbx_table_index(&engine->db, j_text(req, "table", ""));
  if (ti < 0)
    return error("Unknown table.");
  DbxTable *t = &engine->db.tables[ti];
  int sort = dbx_column_index(t, j_text(req, "sort", t->cols[t->pk].name));
  if (sort < 0)
    return error("Unknown sort column.");
  const char *filter = j_text(req, "filterColumn", ""),
             *op = j_text(req, "filterOp", "="),
             *text = j_text(req, "filterValue", ""),
             *search = j_text(req, "search", "");
  int fc = *filter ? dbx_column_index(t, filter) : -1;
  if (*filter && fc < 0)
    return error("Unknown filter column.");
  DbxValue fv = dbx_text(text);
  if (fc >= 0 && t->cols[fc].type != DBX_STRING && strcmp(op, "null")) {
    char *end;
    double number = strtod(text, &end);
    if (end == text || *end || !isfinite(number))
      return error("Enter a numeric filter value.");
    fv = dbx_real(number);
  }
  if (fc >= 0 && strcmp(op, "=") && strcmp(op, "!=") && strcmp(op, ">=") &&
      strcmp(op, "<=") && strcmp(op, "contains") && strcmp(op, "null"))
    return error("Unsupported filter operator.");
  if (fc >= 0 && !strcmp(op, "contains") && t->cols[fc].type != DBX_STRING)
    return error("Contains requires TEXT.");
  DbxVersion *rows = NULL;
  size_t count = 0;
  if (!dbx_view(engine, current_tx, ti, &rows, &count))
    return error(engine->error);
  DbxIds ids = {0};
  for (size_t i = 0; i < count; i++) {
    if (!row_match_search(t, &rows[i], search))
      continue;
    int match = 1;
    if (fc >= 0) {
      DbxValue v = rows[i].values[fc];
      int cmp = dbx_compare(v, fv);
      match = !strcmp(op, "null")       ? v.type == DBX_NULL
              : v.type == DBX_NULL      ? 0
              : !strcmp(op, "contains") ? strstr(v.text, text) != NULL
              : !strcmp(op, "=")        ? cmp == 0
              : !strcmp(op, "!=")       ? cmp != 0
              : !strcmp(op, ">=")       ? cmp >= 0
                                        : cmp <= 0;
    }
    if (match && !dbx_ids_add(&ids, i)) {
      free(rows);
      dbx_ids_free(&ids);
      return error("Out of memory.");
    }
  } /* Stable insertion sort is limited to a bounded 20K table browser. SQL uses
       merge sort. */
  int descending = !strcmp(j_text(req, "direction", "asc"), "desc");
  for (size_t i = 1; i < ids.count; i++) {
    size_t id = ids.items[i], j = i;
    while (j) {
      int cmp = dbx_compare(rows[ids.items[j - 1]].values[sort],
                            rows[id].values[sort]);
      if (descending)
        cmp = -cmp;
      if (cmp <= 0)
        break;
      ids.items[j] = ids.items[j - 1];
      j--;
    }
    ids.items[j] = id;
  }
  int page = (int)j_number(req, "page", 1),
      size = (int)j_number(req, "pageSize", 25);
  if (page < 1)
    page = 1;
  if (page > 1000000)
    page = 1000000;
  if (size < 1)
    size = 1;
  if (size > 100)
    size = 100;
  size_t start = (size_t)(page - 1) * (size_t)size;
  Json *out = success(NULL), *result = j_arr();
  for (size_t i = start; i < ids.count && i - start < (size_t)size; i++)
    j_add(result, row_json(rows[ids.items[i]].values, t->ncols));
  j_set(out, "columns", schema(t));
  j_set(out, "rows", result);
  j_set(out, "total", j_num((double)ids.count));
  j_set(out, "page", j_num(page));
  j_set(out, "pageSize", j_num(size));
  j_set(out, "table", j_str(t->name));
  j_set(out, "primaryKey", j_str(t->cols[t->pk].name));
  free(rows);
  dbx_ids_free(&ids);
  return out;
}
static Json *inspect(const Json *req) {
  const char *kind = j_text(req, "structure", "bplus");
  if (!strcmp(kind, "lru"))
    return cache_json();
  int ti = dbx_table_index(&engine->db, j_text(req, "table", ""));
  if (ti < 0)
    return error("Unknown table.");
  DbxTable *t = &engine->db.tables[ti];
  int col = dbx_column_index(t, j_text(req, "column", t->cols[t->pk].name));
  if (!strcmp(kind, "hash") || !strcmp(kind, "bloom"))
    col = t->pk;
  if (col < 0)
    return error("Unknown column.");
  const char *input = j_text(req, "input", "");
  if (!strcmp(kind, "bloom") && t->cols[t->pk].type != DBX_STRING && *input) {
    char *end;
    double n = strtod(input, &end);
    if (end == input || *end || !isfinite(n) || floor(n) != n)
      return error("Enter an integer primary key.");
  }
  DbxVersion *rows = NULL;
  size_t count = 0;
  if (!dbx_view(engine, current_tx, ti, &rows, &count))
    return error(engine->error);
  DbxIndex *index = dbx_index_build(rows, count, col, t->cols[col].type);
  if (!index) {
    free(rows);
    return error("Out of memory.");
  }
  Json *out = dbx_index_json(index, kind, input, (int)j_number(req, "k", 5));
  if (!strcmp(kind, "heap")) {
    Json *top = j_get(out, "top");
    if (top)
      for (size_t i = 0; i < top->count; i++) {
        int ri = (int)j_number(top->items[i], "row", -1);
        if (ri >= 0 && (size_t)ri < count)
          j_set(top->items[i], "record", row_json(rows[ri].values, t->ncols));
      }
  }
  j_set(out, "table", j_str(t->name));
  j_set(out, "column", j_str(t->cols[col].name));
  j_set(out, "recordCount", j_num((double)count));
  j_set(out, "source", j_str("Live C17 engine"));
  dbx_index_free(index);
  free(rows);
  return out;
}
static Json *transactions(void) {
  Json *out = success(NULL), *list = j_arr(), *versions = j_arr();
  for (int i = 0; i < 16; i++) {
    DbxTransaction *t = &engine->transactions[i];
    if (t->active) {
      Json *x = j_obj();
      j_set(x, "id", j_num(t->id));
      j_set(x, "snapshot", j_num((double)t->snapshot));
      j_set(x, "writes", j_num((double)t->count));
      j_add(list, x);
    }
  }
  for (int ti = 0; ti < engine->db.ntables; ti++) {
    DbxTable *t = &engine->db.tables[ti];
    for (size_t i = 0; i < t->count && versions->count < 200; i++) {
      DbxVersion *v = &t->versions[i];
      Json *x = j_obj();
      j_set(x, "table", j_str(t->name));
      j_set(x, "rowId", j_num((double)v->id));
      j_set(x, "born", j_num((double)v->born));
      j_set(x, "dead", j_num((double)v->dead));
      j_set(x, "key", value_json(v->values[t->pk]));
      j_set(x, "values", row_json(v->values, t->ncols));
      j_add(versions, x);
    }
  }
  j_set(out, "selected", j_num(current_tx));
  j_set(out, "revision", j_num((double)engine->db.revision));
  j_set(out, "transactions", list);
  j_set(out, "versions", versions);
  j_set(
      out, "isolation",
      j_str(
          "Snapshot isolation; first-committer-wins. Write skew is possible."));
  return out;
}
static Json *transaction_action(const Json *req) {
  const char *op = j_text(req, "operation", "");
  int id = (int)j_number(req, "transactionId", current_tx);
  if (!strcmp(op, "begin")) {
    int next = dbx_begin(engine);
    if (!next)
      return error(engine->error);
    current_tx = next;
  } else if (!strcmp(op, "use")) {
    if (id && !dbx_transaction(engine, id))
      return error("Transaction is not active.");
    current_tx = id;
  } else if (!strcmp(op, "commit") || !strcmp(op, "rollback")) {
    int ok = !strcmp(op, "commit") ? dbx_commit(engine, id)
                                   : dbx_rollback(engine, id);
    if (!ok)
      return error(engine->error);
    if (current_tx == id)
      current_tx = 0;
  } else
    return error("Unknown transaction operation.");
  return transactions();
}
static Json *storage(void) {
  Json *out = success(NULL), *frames = j_arr();
  for (int i = 0; i < DBX_BUFFER_SLOTS; i++) {
    DbxFrame *f = &engine->buffer.frames[i];
    Json *x = j_obj();
    j_set(x, "slot", j_num(i));
    j_set(x, "valid", j_bool(f->valid));
    j_set(x, "page", j_num(f->page));
    j_set(x, "lastUsed", j_num((double)f->used));
    j_add(frames, x);
  }
  uint64_t bytes = file_size(engine->directory, "dbx.pages");
  j_set(out, "pageSize", j_num(DBX_PAGE_SIZE));
  j_set(out, "pageCount", j_num((double)(bytes / DBX_PAGE_SIZE)));
  j_set(out, "frames", frames);
  j_set(out, "hits", j_num((double)engine->buffer.hits));
  j_set(out, "misses", j_num((double)engine->buffer.misses));
  j_set(out, "reads", j_num((double)engine->buffer.reads));
  j_set(out, "writes", j_num((double)engine->buffer.writes));
  j_set(out, "evictions", j_num((double)engine->buffer.evictions));
  j_set(out, "walBytes", j_num((double)engine->wal_bytes));
  j_set(out, "revision", j_num((double)engine->db.revision));
  j_set(out, "checkpointRevision", j_num((double)engine->checkpoint_revision));
  j_set(out, "replayedCommits", j_num((double)engine->recovered));
  j_set(
      out, "note",
      j_str(
          "Pages store the serialized MVCC image; B+ nodes are in memory. "
          "Browser durability completes when IndexedDB commits the C files."));
  return out;
}
static Json *storage_action(const Json *req) {
  const char *op = j_text(req, "operation", "");
  if (!strcmp(op, "checkpoint")) {
    if (!dbx_checkpoint(engine))
      return error(engine->error);
  } else if (!strcmp(op, "vacuum")) {
    if (!dbx_vacuum(engine))
      return error(engine->error);
  } else if (!strcmp(op, "read")) {
    double id = j_number(req, "page", -1);
    unsigned char bytes[DBX_PAGE_SIZE];
    if (id < 0 || id > 16385 || floor(id) != id)
      return error("Invalid page ID.");
    if (!dbx_buffer_read(engine, (uint32_t)id, bytes))
      return error(engine->error);
  } else
    return error("Unknown storage operation.");
  return storage();
}
static int import_value(Json *j, DbxValue *out) {
  if (!j)
    return 0;
  if (j->type == J_NULL)
    *out = dbx_null();
  else if (j->type == J_STRING && strlen(j->string) < DBX_TEXT)
    *out = dbx_text(j->string);
  else if (j->type == J_NUMBER && isfinite(j->number))
    *out = floor(j->number) == j->number ? dbx_int(j->number)
                                         : dbx_real(j->number);
  else
    return 0;
  return 1;
}
static int valid_name(const char *s) {
  if (!s || !*s || strlen(s) >= DBX_NAME ||
      !(isalpha((unsigned char)*s) || *s == '_'))
    return 0;
  for (; *s; s++)
    if (!isalnum((unsigned char)*s) && *s != '_')
      return 0;
  return 1;
}
static Json *import_legacy(Json *source) {
  if (engine->db.ntables || engine->db.revision)
    return error("Legacy import requires an empty C database.");
  Json *tables = j_get(source, "tables");
  if (j_number(source, "format", 0) != 1 || !tables ||
      tables->type != J_ARRAY || tables->count > DBX_TABLES)
    return error(
        "Unsupported legacy catalog; original data has been retained.");
  DbxDatabase next = {0};
  uint64_t saved_id = engine->next_id;
  const char *failure =
      "Legacy rows exceed C engine limits; original data has been retained.";
  for (size_t ti = 0; ti < tables->count; ti++) {
    Json *item = tables->items[ti], *cols = j_get(item, "columns"),
         *rows = j_get(item, "rows");
    const char *name = j_text(item, "name", NULL);
    if (!valid_name(name) || dbx_table_index(&next, name) >= 0)
      goto fail;
    DbxTable *t = &next.tables[next.ntables++];
    snprintf(t->name, sizeof t->name, "%s", name);
    if (!cols || cols->type != J_ARRAY || !cols->count ||
        cols->count > DBX_COLUMNS) {
      failure = "Invalid column catalog or more than 12 columns; original data "
                "retained.";
      goto fail;
    }
    t->ncols = (int)cols->count;
    int primary = 0;
    for (int c = 0; c < t->ncols; c++) {
      Json *column = cols->items[c];
      const char *cn = j_text(column, "name", NULL),
                 *type = j_text(column, "type", "");
      if (!valid_name(cn))
        goto fail;
      for (int k = 0; k < c; k++)
        if (dbx_equal_name(t->cols[k].name, cn))
          goto fail;
      snprintf(t->cols[c].name, sizeof t->cols[c].name, "%s", cn);
      t->cols[c].type = !strcmp(type, "INT")    ? DBX_INT
                        : !strcmp(type, "REAL") ? DBX_REAL
                        : !strcmp(type, "TEXT") ? DBX_STRING
                                                : DBX_NULL;
      if (t->cols[c].type == DBX_NULL)
        goto fail;
      t->cols[c].primary = j_truth(column, "primary", 0);
      t->cols[c].not_null = j_truth(column, "notNull", 0);
      if (t->cols[c].primary) {
        primary++;
        t->pk = c;
        if (t->cols[c].type == DBX_REAL)
          goto fail;
      }
    }
    if (primary != 1 || !rows || rows->type != J_ARRAY ||
        rows->count > DBX_MAX_ROWS)
      goto fail;
    t->count = t->capacity = rows->count;
    t->versions = dbx_alloc(t->count, sizeof *t->versions);
    if (!t->versions)
      goto fail;
    for (size_t ri = 0; ri < t->count; ri++) {
      Json *row = rows->items[ri];
      if (row->type != J_ARRAY || row->count != (size_t)t->ncols)
        goto fail;
      DbxVersion *v = &t->versions[ri];
      v->id = engine->next_id++;
      v->born = 1;
      for (int c = 0; c < t->ncols; c++)
        if (!import_value(row->items[c], &v->values[c]))
          goto fail;
      if (!dbx_validate(t, v->values, engine->error, sizeof engine->error))
        goto fail;
    }
    DbxIndex *index =
        dbx_index_build(t->versions, t->count, t->pk, t->cols[t->pk].type);
    if (!index)
      goto fail;
    int valid = 1;
    for (size_t i = 0; i < t->count; i++) {
      DbxIds ids = {0};
      if (!dbx_index_equal(index, t->versions[i].values[t->pk], &ids) ||
          ids.count != 1)
        valid = 0;
      dbx_ids_free(&ids);
      if (!valid)
        break;
    }
    dbx_index_free(index);
    if (!valid)
      goto fail;
  }
  if (!dbx_publish(engine, &next)) {
    failure = engine->error;
    goto fail;
  }
  return success("Existing records migrated to the C engine. Original JSON "
                 "backup retained.");
fail:
  dbx_database_free(&next);
  engine->next_id = saved_id;
  return error(failure);
}
static int sql_ok(const char *sql, int tx) {
  DbxResult r;
  dbx_execute(engine, tx, sql, "auto", &r);
  int ok = r.ok;
  if (!ok)
    snprintf(engine->error, sizeof engine->error, "%s", r.error);
  dbx_result_free(&r);
  return ok;
}
static Json *seed_departments(void) {
  if (dbx_table_index(&engine->db, "Departments") >= 0)
    return success("Departments already exists; no data was overwritten.");
  if (!sql_ok("CREATE TABLE Departments (ID INT PRIMARY KEY, DepartmentName "
              "TEXT NOT NULL);",
              0) ||
      !sql_ok("INSERT INTO Departments VALUES(1,'Computer "
              "Science'),(2,'Mathematics'),(3,'Physics'),(4,'Electronics');",
              0))
    return error(engine->error);
  return success("Departments sample added. Join Students.Department to "
                 "Departments.DepartmentName.");
}
static Json *seed(void) {
  if (dbx_table_index(&engine->db, "Students") >= 0)
    return error(
        "Students already exists. Existing records were not overwritten.");
  if (!sql_ok("CREATE TABLE Students (ID INT PRIMARY KEY, Name TEXT NOT NULL, "
              "Department TEXT NOT NULL, Marks REAL NOT NULL, Email TEXT);",
              0))
    return error(engine->error);
  const char *names[] = {
      "Ananya Sharma", "Arjun Mehta", "Anika Patel", "Rohan Gupta",
      "Priya Nair",    "Aditya Rao",  "Sneha Iyer",  "Vikram Singh",
      "Aditi Joshi",   "Karan Desai", "Ishita Das",  "Rahul Kumar",
      "Ansh Verma",    "Meera Shah",  "Neha Reddy",  "Dev Malhotra",
      "Anjali Bose",   "Riya Kapoor", "Kabir Sethi", "Sana Khan",
      "Aarav Jain",    "Diya Menon",  "Nikhil Bhat", "Tara Roy"};
  const char *depts[] = {"Computer Science", "Mathematics", "Physics",
                         "Electronics"};
  int tx = dbx_begin(engine);
  if (!tx)
    return error(engine->error);
  for (int i = 0; i < 24; i++) {
    char sql[512], mail[64];
    snprintf(mail, sizeof mail, "%s", names[i]);
    char *space = strchr(mail, ' ');
    if (space)
      *space = 0;
    for (char *p = mail; *p; p++)
      *p = (char)tolower((unsigned char)*p);
    snprintf(sql, sizeof sql,
             "INSERT INTO Students VALUES(%d,'%s','%s',%d,'%s@dbx.example');",
             101 + i, names[i], depts[i % 4], 62 + (i * 7) % 37, mail);
    if (!sql_ok(sql, tx)) {
      dbx_rollback(engine, tx);
      return error(engine->error);
    }
  }
  if (!dbx_commit(engine, tx)) {
    dbx_rollback(engine, tx);
    return error(engine->error);
  }
  Json *out =
      success("24 sample records loaded into the real C Students table.");
  j_set(out, "records", j_num(24));
  return out;
}
static volatile size_t sink;
static int cmp_double(const void *a, const void *b) {
  double x = *(const double *)a, y = *(const double *)b;
  return (x > y) - (x < y);
}
static Json *benchmark(const Json *req) {
  int n = (int)j_number(req, "records", 1000);
  if (n < 1000 || n > 20000)
    return error("C benchmark size must be between 1000 and 20000.");
  DbxVersion *rows = dbx_alloc((size_t)n, sizeof *rows);
  if (!rows)
    return error("Out of memory.");
  for (int i = 0; i < n; i++) {
    rows[i].values[0] = dbx_int(i + 1);
    char name[64];
    snprintf(name, sizeof name, "%s%d", i % 20 == 0 ? "An" : "Student", i);
    rows[i].values[1] = dbx_text(name);
  }
  double start = dbx_clock_ms();
  DbxIndex *num = dbx_index_build(rows, (size_t)n, 0, DBX_INT),
           *text = dbx_index_build(rows, (size_t)n, 1, DBX_STRING);
  double build = dbx_clock_ms() - start;
  if (!num || !text) {
    dbx_index_free(num);
    dbx_index_free(text);
    free(rows);
    return error("Out of memory.");
  }
  Json *out = success(NULL);
  j_set(out, "records", j_num(n));
  j_set(out, "buildMs", j_num(build));
  j_set(out, "benchmarkVersion", j_num(3));
  for (int kind = 0; kind < 3; kind++) {
    Json *operation = j_obj();
    for (int indexed = 0; indexed < 2; indexed++) {
      double samples[7];
      for (int s = -1; s < 7; s++) {
        int ops = s < 0 ? 5 : 100;
        start = dbx_clock_ms();
        for (int i = 0; i < ops; i++) {
          int target = (int)(((uint64_t)(i + 17) * 7919u) % (unsigned)n) + 1;
          DbxIds ids = {0};
          if (indexed) {
            if (kind == 0)
              dbx_index_equal(num, dbx_int(target), &ids);
            else if (kind == 1)
              dbx_index_range(num, target, target + n / 100, 0, &ids);
            else
              dbx_index_prefix(text, "An", &ids);
          } else
            for (int row = 0; row < n; row++) {
              int match = kind == 0 ? row + 1 == target
                          : kind == 1
                              ? row + 1 >= target && row + 1 <= target + n / 100
                              : !strncmp(rows[row].values[1].text, "An", 2);
              if (match)
                dbx_ids_add(&ids, (size_t)row);
            }
          sink += ids.count;
          dbx_ids_free(&ids);
        }
        if (s >= 0)
          samples[s] = (dbx_clock_ms() - start) / ops;
      }
      qsort(samples, 7, sizeof(double), cmp_double);
      Json *measurement = j_obj();
      j_set(measurement, "medianMs", j_num(samples[3]));
      j_set(measurement, "p95Ms", j_num(samples[6]));
      j_set(measurement, "maxSampleMs", j_num(samples[6]));
      j_set(measurement, "samples", j_num(7));
      j_set(measurement, "operationsPerSample", j_num(100));
      j_set(operation,
            indexed ? (kind == 0   ? "hash"
                       : kind == 1 ? "bplus"
                                   : "trie")
                    : "linear",
            measurement);
    }
    j_set(out, kind == 0 ? "exact" : kind == 1 ? "range" : "prefix", operation);
  }
  j_set(out, "method",
        j_str("C indexes and equivalent linear paths collect row references; 5 "
              "warm-ups, 7 samples of 100 operations; median and highest "
              "sample (not population p95); build excluded."));
  dbx_index_free(num);
  dbx_index_free(text);
  free(rows);
  return out;
}
static Json *lab_demo(const Json *req) {
  FILE *f = tmpfile();
  if (!f)
    return error("Cannot create demo report.");
  int ok = dbx_demo(engine, j_text(req, "name", "mvcc"), f);
  fflush(f);
  long size = ftell(f);
  if (size < 0 || size > 256 * 1024) {
    fclose(f);
    return error("Demo output limit exceeded.");
  }
  rewind(f);
  char *text = dbx_alloc((size_t)size + 1, 1);
  if (!text) {
    fclose(f);
    return error("Out of memory.");
  }
  fread(text, 1, (size_t)size, f);
  fclose(f);
  Json *out = ok ? success(NULL) : error("Demo failed.");
  j_set(out, "report", j_str(text));
  free(text);
  return out;
}
static Json *dispatch(Json *req) {
  const char *action = j_text(req, "action", "query");
  if (!strcmp(action, "query"))
    return query(req);
  if (!strcmp(action, "stats"))
    return statistics();
  if (!strcmp(action, "tables"))
    return catalog();
  if (!strcmp(action, "browse"))
    return browse(req);
  if (!strcmp(action, "inspect"))
    return inspect(req);
  if (!strcmp(action, "seed"))
    return seed();
  if (!strcmp(action, "seed_departments"))
    return seed_departments();
  if (!strcmp(action, "benchmark"))
    return benchmark(req);
  if (!strcmp(action, "transactions"))
    return transactions();
  if (!strcmp(action, "transaction"))
    return transaction_action(req);
  if (!strcmp(action, "storage"))
    return storage();
  if (!strcmp(action, "storage_action"))
    return storage_action(req);
  if (!strcmp(action, "demo"))
    return lab_demo(req);
  if (!strcmp(action, "import"))
    return import_legacy(j_get(req, "snapshot"));
  return error("Unknown C engine action.");
}
static const char *answer(Json *out) {
  free(response);
  response = j_dump(out);
  j_free(out);
  return response ? response
                  : "{\"ok\":false,\"error\":\"Response allocation failed.\"}";
}
static Json *open_engine(const char *directory) {
  if (engine) {
    dbx_close(engine);
    free(engine);
    engine = NULL;
  }
  current_tx = 0;
  engine = dbx_alloc(1, sizeof *engine);
  if (!engine)
    return error("Out of memory.");
  if (!dbx_open(engine, directory))
    return error(engine->error);
  if (!engine->db.revision && !engine->db.ntables) {
    char path[640];
    snprintf(path, sizeof path, "%s/dbx.json", directory);
    FILE *f = fopen(path, "rb");
    if (f) {
      fseek(f, 0, SEEK_END);
      long size = ftell(f);
      rewind(f);
      if (size <= 0 || size > 16 * 1024 * 1024) {
        fclose(f);
        return error("Legacy JSON file is invalid or too large. Original file "
                     "retained.");
      }
      char *text = dbx_alloc((size_t)size + 1, 1);
      if (!text) {
        fclose(f);
        return error("Out of memory.");
      }
      size_t got = fread(text, 1, (size_t)size, f);
      fclose(f);
      char err[256];
      Json *legacy =
          got == (size_t)size ? j_parse(text, err, sizeof err) : NULL;
      free(text);
      if (!legacy)
        return error("Cannot parse legacy snapshot. Original file retained.");
      Json *result = import_legacy(legacy);
      j_free(legacy);
      return result;
    }
  }
  return success(NULL);
}
EXPORT const char *dbx_init(void) { return answer(open_engine("/data")); }
EXPORT const char *dbx_request(const char *text) {
  char err[256];
  Json *req = j_parse(text, err, sizeof err);
  if (!req)
    return answer(error(err));
  Json *out = engine ? dispatch(req) : error("C engine is not initialized.");
  Json *id = j_get(req, "id");
  if (id && id->type == J_NUMBER)
    j_set(out, "id", j_num(id->number));
  j_free(req);
  return answer(out);
}
#ifndef __EMSCRIPTEN__
int main(int argc, char **argv) {
  Json *init = open_engine(argc > 1 ? argv[1] : "data");
  if (!j_truth(init, "ok", 0)) {
    fprintf(stderr, "DBX C startup: %s\n",
            j_text(init, "error", "Unknown failure"));
    j_free(init);
    if (engine) {
      dbx_close(engine);
      free(engine);
    }
    return 1;
  }
  j_free(init);
  char *line = NULL;
  size_t cap = 0, n = 0;
  int c;
  while ((c = fgetc(stdin)) != EOF) {
    if (n + 2 > cap) {
      size_t next = cap ? cap * 2 : 4096;
      if (next > 32u * 1024u * 1024u)
        break;
      char *p = realloc(line, next);
      if (!p)
        break;
      line = p;
      cap = next;
    }
    if (c == '\n') {
      line[n] = 0;
      puts(dbx_request(line));
      fflush(stdout);
      n = 0;
    } else
      line[n++] = (char)c;
  }
  free(line);
  free(response);
  dbx_close(engine);
  free(engine);
  return 0;
}
#endif
