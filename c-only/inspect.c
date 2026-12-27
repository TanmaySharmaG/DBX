#include "dbx.h"
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

void dbx_result_print(const DbxResult *r, FILE *out) {
  if (!r->ok) {
    fprintf(out, "ERROR: %s\n", r->error);
    return;
  }
  if (r->message[0])
    fprintf(out, "%s\n", r->message);
  if (r->ncols) {
    for (int c = 0; c < r->ncols; c++)
      fprintf(out, "%-22.22s%s", r->columns[c],
              c == r->ncols - 1 ? "\n" : " | ");
    for (int c = 0; c < r->ncols; c++)
      fprintf(out, "----------------------%s",
              c == r->ncols - 1 ? "\n" : "-+-");
    size_t shown = r->count < 100 ? r->count : 100;
    for (size_t i = 0; i < shown; i++)
      for (int c = 0; c < r->ncols; c++) {
        char value[DBX_TEXT];
        dbx_format(r->rows[i * (size_t)r->ncols + c], value, sizeof value);
        for (char *p = value; *p; p++)
          if ((unsigned char)*p < 32)
            *p = ' ';
        fprintf(out, "%-22.22s%s", value, c == r->ncols - 1 ? "\n" : " | ");
      }
    fprintf(
        out, "%zu returned / %zu matched%s\n", r->count, r->matched,
        r->count > shown
            ? " (preview limited to 100 rows; CSV exports all returned rows)"
            : "");
  }
  fprintf(out, "%.3f ms | %s%s\n", r->elapsed_ms,
          r->cache_hit      ? "LRU result cache"
          : r->algorithm[0] ? r->algorithm
                            : "C transaction engine",
          r->cache_hit ? " (cached original plan below)" : "");
  if (r->plan[0])
    fprintf(out, "%s", r->plan);
}
static void csv_cell(FILE *f, const char *s) {
  fputc('"', f);
  for (; *s; s++) {
    if (*s == '"')
      fputc('"', f);
    fputc(*s, f);
  }
  fputc('"', f);
}
int dbx_result_csv(const DbxResult *r, const char *file) {
  if (!r->ok || !r->ncols)
    return 0;
  FILE *f = fopen(file, "wb");
  if (!f)
    return 0;
  for (int c = 0; c < r->ncols; c++) {
    if (c)
      fputc(',', f);
    csv_cell(f, r->columns[c]);
  }
  fputc('\n', f);
  for (size_t i = 0; i < r->count; i++) {
    for (int c = 0; c < r->ncols; c++) {
      if (c)
        fputc(',', f);
      char text[DBX_TEXT];
      dbx_format(r->rows[i * (size_t)r->ncols + c], text, sizeof text);
      csv_cell(f, text);
    }
    fputc('\n', f);
  }
  int ok = !ferror(f);
  if (fclose(f))
    ok = 0;
  return ok;
}
void dbx_tables(DbxEngine *e, FILE *out) {
  fprintf(out, "CATALOG | %d tables | committed revision %llu\n", e->db.ntables,
          (unsigned long long)e->db.revision);
  for (int ti = 0; ti < e->db.ntables; ti++) {
    DbxTable *t = &e->db.tables[ti];
    size_t live = 0;
    for (size_t i = 0; i < t->count; i++)
      if (!t->versions[i].dead)
        live++;
    fprintf(out, "\n%s: %zu live rows, %zu MVCC versions\n", t->name, live,
            t->count);
    for (int c = 0; c < t->ncols; c++)
      fprintf(out, "  %-20s %-5s %s%s\n", t->cols[c].name,
              t->cols[c].type == DBX_INT    ? "INT"
              : t->cols[c].type == DBX_REAL ? "REAL"
                                            : "TEXT",
              t->cols[c].primary ? "PRIMARY KEY " : "",
              t->cols[c].not_null ? "NOT NULL" : "");
  }
}
void dbx_stats(DbxEngine *e, FILE *out) {
  size_t live = 0, versions = 0;
  int active = 0;
  for (int ti = 0; ti < e->db.ntables; ti++) {
    versions += e->db.tables[ti].count;
    for (size_t i = 0; i < e->db.tables[ti].count; i++)
      if (!e->db.tables[ti].versions[i].dead)
        live++;
  }
  for (int i = 0; i < 16; i++)
    active += e->transactions[i].active;
  fprintf(
      out,
      "DBX 2.0 | C17 DATABASE ENGINE\n\nDirectory: %s\nTables: %d | live rows: "
      "%zu | versions: %zu\nCommitted revision: %llu | active transactions: %d "
      "| query calls: %llu\nDurability: redo WAL + commit markers + fsync; "
      "checkpoint revision %llu\nRecovery: %llu committed WAL images replayed "
      "on this open\nWAL bytes: %llu | page size %d | buffer frames %d\nPage "
      "buffer: hits %llu / misses %llu / evictions %llu / reads %llu / writes "
      "%llu\nResult LRU: hits %llu / misses %llu / evictions %llu (24 "
      "slots)\n\nSnapshot isolation: repeatable reads, read-your-writes, "
      "first-committer-wins.\nWrite skew remains possible; this is not "
      "serializable isolation.\nA file lock admits one engine process per data "
      "directory.\nQuery timings and counters are measured; costs are "
      "heuristic work units.\n",
      e->directory, e->db.ntables, live, versions,
      (unsigned long long)e->db.revision, active,
      (unsigned long long)e->queries,
      (unsigned long long)e->checkpoint_revision,
      (unsigned long long)e->recovered, (unsigned long long)e->wal_bytes,
      DBX_PAGE_SIZE, DBX_BUFFER_SLOTS, (unsigned long long)e->buffer.hits,
      (unsigned long long)e->buffer.misses,
      (unsigned long long)e->buffer.evictions,
      (unsigned long long)e->buffer.reads, (unsigned long long)e->buffer.writes,
      (unsigned long long)e->cache_hits, (unsigned long long)e->cache_misses,
      (unsigned long long)e->cache_evictions);
  fprintf(out, "\nACTIVE TRANSACTIONS\n");
  for (int i = 0; i < 16; i++)
    if (e->transactions[i].active)
      fprintf(out, "T%d | snapshot %llu | staged row writes %zu\n",
              e->transactions[i].id,
              (unsigned long long)e->transactions[i].snapshot,
              e->transactions[i].count);
  fprintf(out, "\nRESULT CACHE (most recent use ticks)\n");
  for (int i = 0; i < 24; i++)
    if (e->cache[i].valid)
      fprintf(out, "  tick %-5llu | %.100s\n",
              (unsigned long long)e->cache[i].used, e->cache[i].sql);
}
void dbx_versions(DbxEngine *e, FILE *out) {
  fprintf(out, "MVCC VERSIONS | visible at snapshot S iff born <= S and (dead "
               "= 0 or dead > S)\n");
  for (int ti = 0; ti < e->db.ntables; ti++) {
    DbxTable *t = &e->db.tables[ti];
    fprintf(
        out,
        "\n%s\nrow ID  | born    | dead    | primary key | first text value\n",
        t->name);
    for (size_t i = 0; i < t->count && i < 100; i++) {
      DbxVersion *v = &t->versions[i];
      char key[DBX_TEXT];
      dbx_format(v->values[t->pk], key, sizeof key);
      const char *text = "";
      for (int c = 0; c < t->ncols; c++)
        if (v->values[c].type == DBX_STRING) {
          text = v->values[c].text;
          break;
        }
      fprintf(out, "%-7llu | %-7llu | %-7llu | %-11.11s | %.60s\n",
              (unsigned long long)v->id, (unsigned long long)v->born,
              (unsigned long long)v->dead, key, text);
    }
    if (t->count > 100)
      fprintf(out, "... first 100 versions shown\n");
  }
}
int dbx_inspect(DbxEngine *e, const char *table, const char *column,
                FILE *out) {
  int ti = dbx_table_index(&e->db, table);
  if (ti < 0) {
    fprintf(out, "Unknown table.\n");
    return 0;
  }
  DbxTable *t = &e->db.tables[ti];
  int col = column && *column ? dbx_column_index(t, column) : t->pk;
  if (col < 0) {
    fprintf(out, "Unknown column.\n");
    return 0;
  }
  DbxVersion *rows = NULL;
  size_t count = 0;
  if (!dbx_view(e, 0, ti, &rows, &count))
    return 0;
  DbxIndex *x = dbx_index_build(rows, count, col, t->cols[col].type);
  if (!x) {
    free(rows);
    return 0;
  }
  fprintf(out, "STATISTICS / %s.%s\n", t->name, t->cols[col].name);
  size_t distinct = 0, nulls = 0;
  double min = DBL_MAX, max = -DBL_MAX;
  for (size_t i = 0; i < count; i++) {
    DbxValue v = rows[i].values[col];
    if (v.type == DBX_NULL) {
      nulls++;
      continue;
    }
    DbxIds equal = {0};
    dbx_index_equal(x, v, &equal);
    if (equal.count && equal.items[0] == i)
      distinct++;
    dbx_ids_free(&equal);
    if (v.type != DBX_STRING) {
      if (v.number < min)
        min = v.number;
      if (v.number > max)
        max = v.number;
    }
  }
  fprintf(out, "Rows %zu | distinct non-NULL values %zu | NULLs %zu\n", count,
          distinct, nulls);
  if (min <= max) {
    size_t bins[8] = {0};
    for (size_t i = 0; i < count; i++)
      if (rows[i].values[col].type != DBX_NULL) {
        size_t bin = max == min ? 0
                                : (size_t)((rows[i].values[col].number - min) /
                                           (max - min) * 7.999);
        if (bin > 7)
          bin = 7;
        bins[bin]++;
      }
    fprintf(out, "Numeric range %.8g .. %.8g | eight-bin observed histogram\n",
            min, max);
    for (int i = 0; i < 8; i++)
      fprintf(out, "  bin %d: %zu\n", i, bins[i]);
  }
  dbx_index_print(x, out);
  fprintf(out, "Indexes are built from committed MVCC-visible rows for this "
               "inspection.\n");
  dbx_index_free(x);
  free(rows);
  return 1;
}
int dbx_seed(DbxEngine *e) {
  if (dbx_table_index(&e->db, "Students") >= 0 ||
      dbx_table_index(&e->db, "Departments") >= 0) {
    snprintf(e->error, sizeof e->error,
             "Sample tables already exist; no data was overwritten.");
    return 0;
  }
  DbxResult r;
  const char *create[] = {
      "CREATE TABLE Departments (ID INT PRIMARY KEY, DepartmentName TEXT NOT "
      "NULL);",
      "CREATE TABLE Students (ID INT PRIMARY KEY, Name TEXT NOT NULL, "
      "DepartmentID INT, Marks REAL, Email TEXT);"};
  for (int i = 0; i < 2; i++) {
    dbx_execute(e, 0, create[i], "auto", &r);
    if (!r.ok) {
      snprintf(e->error, sizeof e->error, "%s", r.error);
      dbx_result_free(&r);
      return 0;
    }
    dbx_result_free(&r);
  }
  int tx = dbx_begin(e);
  if (!tx)
    return 0;
  dbx_execute(e, tx,
              "INSERT INTO Departments VALUES (1, 'Computer Science'), (2, "
              "'Mathematics'), (3, 'Physics'), (4, 'Electronics');",
              "auto", &r);
  int ok = r.ok;
  dbx_result_free(&r);
  const char *names[] = {
      "Ananya Sharma", "Arjun Mehta", "Anika Patel", "Rohan Gupta",
      "Priya Nair",    "Aditya Rao",  "Sneha Iyer",  "Vikram Singh",
      "Aditi Joshi",   "Karan Desai", "Ishita Das",  "Rahul Kumar",
      "Ansh Verma",    "Meera Shah",  "Neha Reddy",  "Dev Malhotra",
      "Anjali Bose",   "Riya Kapoor", "Kabir Sethi", "Sana Khan",
      "Aarav Jain",    "Diya Menon",  "Nikhil Bhat", "Tara Roy"};
  for (int i = 0; i < 24 && ok; i++) {
    char sql[512];
    snprintf(sql, sizeof sql,
             "INSERT INTO Students VALUES (%d, '%s', %d, %d, "
             "'student%d@dbx.example');",
             101 + i, names[i], i % 4 + 1, 62 + (i * 7) % 37, 101 + i);
    dbx_execute(e, tx, sql, "auto", &r);
    ok = r.ok;
    if (!ok)
      snprintf(e->error, sizeof e->error, "%s", r.error);
    dbx_result_free(&r);
  }
  if (ok)
    ok = dbx_commit(e, tx);
  if (!ok)
    dbx_rollback(e, tx);
  return ok;
}
static volatile size_t benchmark_sink;
static int double_compare(const void *a, const void *b) {
  double x = *(const double *)a, y = *(const double *)b;
  return (x > y) - (x < y);
}
int dbx_benchmark(FILE *out, int count) {
  if (count < 1000 || count > DBX_MAX_ROWS) {
    fprintf(out, "Benchmark size: 1000..%d.\n", DBX_MAX_ROWS);
    return 0;
  }
  DbxVersion *rows = dbx_alloc((size_t)count, sizeof *rows);
  if (!rows)
    return 0;
  for (int i = 0; i < count; i++) {
    rows[i].values[0] = dbx_int(i + 1);
    char s[64];
    snprintf(s, sizeof s, "%s%d", i % 20 == 0 ? "An" : "Student", i);
    rows[i].values[1] = dbx_text(s);
  }
  double start = dbx_clock_ms();
  DbxIndex *num = dbx_index_build(rows, (size_t)count, 0, DBX_INT),
           *text = dbx_index_build(rows, (size_t)count, 1, DBX_STRING);
  double build = dbx_clock_ms() - start;
  if (!num || !text) {
    dbx_index_free(num);
    dbx_index_free(text);
    free(rows);
    return 0;
  }
  fprintf(out, "C17 BENCHMARK | %d synthetic records | index build %.3f ms\n",
          count, build);
  fprintf(out, "Each sample: 100 operations. 5 warmups, 7 samples, median and "
               "max (not a population p95).\nBoth paths collect row "
               "references; data preparation is excluded.\n");
  for (int kind = 0; kind < 3; kind++) {
    for (int indexed = 0; indexed < 2; indexed++) {
      double samples[7];
      for (int sample = -1; sample < 7; sample++) {
        int operations = sample < 0 ? 5 : 100;
        start = dbx_clock_ms();
        for (int op = 0; op < operations; op++) {
          int target =
              (int)(((uint64_t)(op + 17) * 7919u) % (unsigned)count) + 1;
          DbxIds ids = {0};
          if (indexed) {
            if (kind == 0)
              dbx_index_equal(num, dbx_int(target), &ids);
            else if (kind == 1)
              dbx_index_range(num, target, target + count / 100, 0, &ids);
            else
              dbx_index_prefix(text, "An", &ids);
          } else
            for (int i = 0; i < count; i++) {
              int match =
                  kind == 0 ? rows[i].values[0].number == target
                  : kind == 1
                      ? rows[i].values[0].number >= target &&
                            rows[i].values[0].number <= target + count / 100
                      : !strncmp(rows[i].values[1].text, "An", 2);
              if (match)
                dbx_ids_add(&ids, (size_t)i);
            }
          benchmark_sink += ids.count;
          dbx_ids_free(&ids);
        }
        if (sample >= 0)
          samples[sample] = (dbx_clock_ms() - start) / operations;
      }
      qsort(samples, 7, sizeof(double), double_compare);
      fprintf(out, "%-12s %-12s median %.6f ms/op | max sample %.6f ms/op\n",
              kind == 0   ? "Exact"
              : kind == 1 ? "Range"
                          : "Prefix",
              indexed ? (kind == 0   ? "Hash"
                         : kind == 1 ? "B+ tree"
                                     : "Trie")
                      : "Linear",
              samples[3], samples[6]);
    }
  }
  DbxIds top = {0};
  dbx_top_k(rows, (size_t)count, 0, 5, &top);
  fprintf(out, "Heap top-5 collected %zu rows | checksum %zu\n", top.count,
          (size_t)benchmark_sink);
  dbx_ids_free(&top);
  dbx_index_free(num);
  dbx_index_free(text);
  free(rows);
  return 1;
}
