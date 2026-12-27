#define _POSIX_C_SOURCE 200809L
#include "dbx.h"
#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

void *dbx_alloc(size_t n, size_t s) {
  if (s && n > SIZE_MAX / s)
    return NULL;
  return calloc(n ? n : 1, s ? s : 1);
}
DbxValue dbx_null(void) {
  DbxValue v = {0};
  return v;
}
DbxValue dbx_int(double n) {
  DbxValue v = {0};
  v.type = DBX_INT;
  v.number = n;
  return v;
}
DbxValue dbx_real(double n) {
  DbxValue v = dbx_int(n);
  v.type = DBX_REAL;
  return v;
}
DbxValue dbx_text(const char *s) {
  DbxValue v = {0};
  v.type = DBX_STRING;
  snprintf(v.text, sizeof v.text, "%s", s);
  return v;
}
int dbx_equal_name(const char *a, const char *b) {
  while (*a && *b) {
    if (tolower((unsigned char)*a++) != tolower((unsigned char)*b++))
      return 0;
  }
  return *a == *b;
}
int dbx_compare(DbxValue a, DbxValue b) {
  if (a.type == DBX_NULL)
    return b.type == DBX_NULL ? 0 : -1;
  if (b.type == DBX_NULL)
    return 1;
  if (a.type != DBX_STRING && b.type != DBX_STRING)
    return (a.number > b.number) - (a.number < b.number);
  if (a.type != b.type)
    return (a.type > b.type) - (a.type < b.type);
  return strcmp(a.text, b.text);
}
void dbx_format(DbxValue v, char *out, size_t cap) {
  if (v.type == DBX_NULL)
    snprintf(out, cap, "NULL");
  else if (v.type == DBX_STRING)
    snprintf(out, cap, "%s", v.text);
  else
    snprintf(out, cap, "%.15g", v.number);
}
uint32_t dbx_hash_value(DbxValue v) {
  char text[DBX_TEXT + 4];
  if (v.type != DBX_STRING && v.number == 0)
    v.number = 0;
  dbx_format(v, text, sizeof text);
  uint32_t h = 2166136261u;
  for (size_t i = 0; text[i]; ++i) {
    h ^= (unsigned char)text[i];
    h *= 16777619u;
  }
  return h;
}
double dbx_clock_ms(void) {
#ifdef _WIN32
  LARGE_INTEGER f, n;
  QueryPerformanceFrequency(&f);
  QueryPerformanceCounter(&n);
  return (double)n.QuadPart * 1000.0 / (double)f.QuadPart;
#else
  struct timespec t;
  if (clock_gettime(CLOCK_MONOTONIC, &t))
    timespec_get(&t, TIME_UTC);
  return (double)t.tv_sec * 1000.0 + (double)t.tv_nsec / 1000000.0;
#endif
}
int dbx_table_index(const DbxDatabase *d, const char *n) {
  for (int i = 0; i < d->ntables; i++)
    if (dbx_equal_name(d->tables[i].name, n))
      return i;
  return -1;
}
int dbx_column_index(const DbxTable *t, const char *n) {
  for (int i = 0; i < t->ncols; i++)
    if (dbx_equal_name(t->cols[i].name, n))
      return i;
  return -1;
}
int dbx_validate(const DbxTable *t, const DbxValue *v, char *err, size_t cap) {
  for (int i = 0; i < t->ncols; i++) {
    if (v[i].type == DBX_NULL) {
      if (t->cols[i].not_null || t->cols[i].primary) {
        snprintf(err, cap, "%s must not be NULL.", t->cols[i].name);
        return 0;
      }
      continue;
    }
    if (t->cols[i].type == DBX_STRING) {
      if (v[i].type != DBX_STRING) {
        snprintf(err, cap, "%s requires TEXT.", t->cols[i].name);
        return 0;
      }
    } else if (v[i].type == DBX_STRING || !isfinite(v[i].number) ||
               (t->cols[i].type == DBX_INT &&
                (floor(v[i].number) != v[i].number ||
                 fabs(v[i].number) > 9007199254740991.0))) {
      snprintf(err, cap, "%s requires a valid %s.", t->cols[i].name,
               t->cols[i].type == DBX_INT ? "INT" : "REAL");
      return 0;
    }
  }
  return 1;
}
void dbx_database_free(DbxDatabase *d) {
  for (int i = 0; i < d->ntables; i++)
    free(d->tables[i].versions);
  memset(d, 0, sizeof *d);
}
int dbx_database_clone(const DbxDatabase *s, DbxDatabase *d) {
  memset(d, 0, sizeof *d);
  d->revision = s->revision;
  d->next_id = s->next_id;
  d->ntables = s->ntables;
  for (int i = 0; i < s->ntables; i++) {
    d->tables[i] = s->tables[i];
    d->tables[i].versions = NULL;
    d->tables[i].capacity = d->tables[i].count;
    if (s->tables[i].count) {
      d->tables[i].versions = dbx_alloc(s->tables[i].count, sizeof(DbxVersion));
      if (!d->tables[i].versions) {
        dbx_database_free(d);
        return 0;
      }
      memcpy(d->tables[i].versions, s->tables[i].versions,
             s->tables[i].count * sizeof(DbxVersion));
    }
  }
  return 1;
}
void dbx_result_free(DbxResult *r) {
  free(r->rows);
  memset(r, 0, sizeof *r);
}
void dbx_cache_clear(DbxEngine *e) {
  for (int i = 0; i < 24; i++) {
    dbx_result_free(&e->cache[i].result);
    e->cache[i].valid = 0;
  }
}
int dbx_open(DbxEngine *e, const char *directory) {
  memset(e, 0, sizeof *e);
  if (strlen(directory) >= sizeof e->directory - 40) {
    snprintf(e->error, sizeof e->error, "Data directory path is too long.");
    return 0;
  }
  snprintf(e->directory, sizeof e->directory, "%s", directory);
  e->next_tx = 1;
  if (!dbx_storage_open(e)) {
    dbx_storage_close(e);
    dbx_database_free(&e->db);
    return 0;
  }
  e->next_id = e->db.next_id ? e->db.next_id : 1;
  return 1;
}
void dbx_close(DbxEngine *e) {
  for (int i = 0; i < 16; i++)
    free(e->transactions[i].writes);
  dbx_cache_clear(e);
  dbx_database_free(&e->db);
  dbx_storage_close(e);
}
DbxTransaction *dbx_transaction(DbxEngine *e, int id) {
  for (int i = 0; i < 16; i++)
    if (e->transactions[i].active && e->transactions[i].id == id)
      return &e->transactions[i];
  return NULL;
}
int dbx_begin(DbxEngine *e) {
  if (e->poisoned) {
    snprintf(
        e->error, sizeof e->error,
        "Storage outcome uncertain: close and reopen DBX before continuing.");
    return 0;
  }
  for (int i = 0; i < 16; i++)
    if (!e->transactions[i].active) {
      DbxTransaction *t = &e->transactions[i];
      memset(t, 0, sizeof *t);
      t->active = 1;
      t->id = e->next_tx++;
      t->snapshot = e->db.revision;
      return t->id;
    }
  snprintf(e->error, sizeof e->error, "At most 16 active transactions.");
  return 0;
}
int dbx_rollback(DbxEngine *e, int id) {
  DbxTransaction *t = dbx_transaction(e, id);
  if (!t) {
    snprintf(e->error, sizeof e->error, "Transaction is not active.");
    return 0;
  }
  free(t->writes);
  memset(t, 0, sizeof *t);
  return 1;
}
int dbx_view(DbxEngine *e, int tx, int ti, DbxVersion **out, size_t *n) {
  if (ti < 0 || ti >= e->db.ntables) {
    snprintf(e->error, sizeof e->error, "Invalid table reference.");
    return 0;
  }
  DbxTransaction *t = tx ? dbx_transaction(e, tx) : NULL;
  if (tx && !t) {
    snprintf(e->error, sizeof e->error, "Transaction is not active.");
    return 0;
  }
  DbxTable *table = &e->db.tables[ti];
  uint64_t snap = t ? t->snapshot : e->db.revision;
  size_t cap = table->count + (t ? t->count : 0);
  DbxVersion *rows = dbx_alloc(cap, sizeof *rows);
  if (!rows)
    return 0;
  size_t count = 0;
  for (size_t i = 0; i < table->count; i++) {
    DbxVersion *v = &table->versions[i];
    if (v->born <= snap && (!v->dead || v->dead > snap))
      rows[count++] = *v;
  }
  if (t)
    for (size_t i = 0; i < t->count; i++) {
      DbxWrite *w = &t->writes[i];
      if (w->table != ti)
        continue;
      size_t j;
      for (j = 0; j < count; j++)
        if (rows[j].id == w->id)
          break;
      if (w->kind == 3) {
        if (j < count)
          rows[j] = rows[--count];
      } else {
        if (j == count) {
          memset(&rows[count], 0, sizeof *rows);
          rows[count].id = w->id;
          rows[count].born = w->base;
          ++count;
        }
        memcpy(rows[j].values, w->values, sizeof w->values);
      }
    }
  *out = rows;
  *n = count;
  return 1;
}
int dbx_stage(DbxEngine *e, int tx, int ti, int kind, const DbxVersion *row,
              const DbxValue *values) {
  if (ti < 0 || ti >= e->db.ntables || kind < 1 || kind > 3 || !row ||
      (kind != 3 && !values)) {
    snprintf(e->error, sizeof e->error, "Invalid staged write.");
    return 0;
  }
  DbxTransaction *t = dbx_transaction(e, tx);
  if (!t)
    return 0;
  for (size_t i = 0; i < t->count; i++)
    if (t->writes[i].table == ti && t->writes[i].id == row->id) {
      DbxWrite *w = &t->writes[i];
      if (w->kind == 1 && kind == 3) {
        memmove(w, w + 1, (t->count - i - 1) * sizeof *w);
        --t->count;
        return 1;
      }
      if (w->kind != 1)
        w->kind = kind;
      if (values)
        memcpy(w->values, values, sizeof w->values);
      return 1;
    }
  if (t->count == t->capacity) {
    size_t cap = t->capacity ? t->capacity * 2 : 16;
    DbxWrite *p = realloc(t->writes, cap * sizeof *p);
    if (!p)
      return 0;
    t->writes = p;
    t->capacity = cap;
  }
  DbxWrite *w = &t->writes[t->count++];
  memset(w, 0, sizeof *w);
  w->table = ti;
  w->kind = kind;
  w->id = row->id;
  w->base = row->born;
  if (values)
    memcpy(w->values, values, sizeof w->values);
  return 1;
}
static int append_version(DbxTable *t, DbxVersion row) {
  if (t->count >= DBX_MAX_VERSIONS)
    return 0;
  if (t->count == t->capacity) {
    size_t cap = t->capacity ? t->capacity * 2 : 16;
    DbxVersion *p = realloc(t->versions, cap * sizeof *p);
    if (!p)
      return 0;
    t->versions = p;
    t->capacity = cap;
  }
  t->versions[t->count++] = row;
  return 1;
}
int dbx_publish(DbxEngine *e, DbxDatabase *next) {
  if (e->poisoned) {
    snprintf(e->error, sizeof e->error, "Reopen DBX after storage failure.");
    return 0;
  }
  next->revision = e->db.revision + 1;
  next->next_id = e->next_id;
  if (!dbx_wal_commit(e, next))
    return 0;
  dbx_database_free(&e->db);
  e->db = *next;
  memset(next, 0, sizeof *next);
  dbx_cache_clear(e);
  return 1;
}
int dbx_commit(DbxEngine *e, int id) {
  DbxTransaction *t = dbx_transaction(e, id);
  if (!t) {
    snprintf(e->error, sizeof e->error, "Transaction is not active.");
    return 0;
  }
  if (!t->count)
    return dbx_rollback(e, id);
  DbxDatabase next;
  if (!dbx_database_clone(&e->db, &next))
    goto memory;
  uint64_t revision = e->db.revision + 1;
  for (size_t i = 0; i < t->count; i++) {
    DbxWrite *w = &t->writes[i];
    if (w->table < 0 || w->table >= next.ntables) {
      snprintf(e->error, sizeof e->error,
               "Invalid transaction table reference.");
      goto fail;
    }
    DbxTable *table = &next.tables[w->table];
    if (w->kind != 1) {
      size_t j;
      for (j = 0; j < table->count; j++)
        if (table->versions[j].id == w->id && !table->versions[j].dead)
          break;
      if (j == table->count || table->versions[j].born != w->base) {
        snprintf(e->error, sizeof e->error,
                 "Write conflict on row %llu. Roll back transaction %d.",
                 (unsigned long long)w->id, id);
        goto fail;
      }
      table->versions[j].dead = revision;
    }
    if (w->kind != 3) {
      DbxVersion v = {0};
      v.id = w->id;
      v.born = revision;
      memcpy(v.values, w->values, sizeof v.values);
      if (!append_version(table, v))
        goto memory_next;
    }
  }
  for (int ti = 0; ti < next.ntables; ti++) {
    DbxTable *table = &next.tables[ti];
    size_t count = 0;
    DbxVersion *live = dbx_alloc(table->count, sizeof *live);
    if (!live)
      goto memory_next;
    for (size_t i = 0; i < table->count; i++)
      if (!table->versions[i].dead)
        live[count++] = table->versions[i];
    if (count > DBX_MAX_ROWS) {
      free(live);
      snprintf(e->error, sizeof e->error, "Table limit is %d live rows.",
               DBX_MAX_ROWS);
      goto fail;
    }
    DbxIndex *index =
        dbx_index_build(live, count, table->pk, table->cols[table->pk].type);
    if (!index) {
      free(live);
      goto memory_next;
    }
    int valid = 1;
    for (size_t i = 0; i < count; i++) {
      DbxIds ids = {0};
      if (!dbx_validate(table, live[i].values, e->error, sizeof e->error) ||
          !dbx_index_equal(index, live[i].values[table->pk], &ids) ||
          ids.count != 1)
        valid = 0;
      dbx_ids_free(&ids);
      if (!valid)
        break;
    }
    dbx_index_free(index);
    free(live);
    if (!valid) {
      snprintf(e->error, sizeof e->error,
               "Duplicate primary key or invalid row in %s; commit rejected.",
               table->name);
      goto fail;
    }
  }
  if (!dbx_publish(e, &next))
    goto fail;
  dbx_rollback(e, id);
  return 1;
memory_next:
  snprintf(e->error, sizeof e->error,
           "Out of memory or version limit; checkpoint/vacuum and retry.");
fail:
  dbx_database_free(&next);
  return 0;
memory:
  snprintf(e->error, sizeof e->error, "Out of memory.");
  return 0;
}
int dbx_checkpoint(DbxEngine *e) { return dbx_storage_checkpoint(e); }
int dbx_vacuum(DbxEngine *e) {
  uint64_t oldest = e->db.revision;
  for (int i = 0; i < 16; i++)
    if (e->transactions[i].active && e->transactions[i].snapshot < oldest)
      oldest = e->transactions[i].snapshot;
  DbxDatabase next;
  if (!dbx_database_clone(&e->db, &next))
    return 0;
  for (int ti = 0; ti < next.ntables; ti++) {
    DbxTable *t = &next.tables[ti];
    size_t n = 0;
    for (size_t i = 0; i < t->count; i++)
      if (!t->versions[i].dead || t->versions[i].dead > oldest)
        t->versions[n++] = t->versions[i];
    t->count = n;
  }
  if (!dbx_publish(e, &next)) {
    dbx_database_free(&next);
    return 0;
  }
  return dbx_checkpoint(e);
}
