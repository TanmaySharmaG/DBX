#define _POSIX_C_SOURCE 200809L
#include "dbx.h"
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <direct.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

static const char *join_sql =
    "SELECT s.Name, d.DepartmentName, s.Marks FROM Students AS s JOIN "
    "Departments AS d ON s.DepartmentID = d.ID WHERE s.Marks >= 80 ORDER BY "
    "s.ID;";
int dbx_compare_plans(DbxEngine *e, int tx, const char *sql, FILE *out) {
  DbxResult a, b;
  dbx_execute(e, tx, sql, "nested", &a);
  dbx_execute(e, tx, sql, "hash", &b);
  if (!a.ok || !b.ok) {
    dbx_result_print(!a.ok ? &a : &b, out);
    dbx_result_free(&a);
    dbx_result_free(&b);
    return 0;
  }
  int equal = a.ncols == b.ncols &&
              a.count == b.count; /* Compare a multiset so unspecified JOIN
                                     output ordering is immaterial. */
  unsigned char *used = dbx_alloc(b.count, 1);
  if (!used)
    equal = 0;
  for (size_t i = 0; i < a.count && equal; i++) {
    int found = 0;
    for (size_t j = 0; j < b.count && !found; j++)
      if (!used[j]) {
        int match = 1;
        for (int c = 0; c < a.ncols; c++)
          if (dbx_compare(a.rows[i * (size_t)a.ncols + c],
                          b.rows[j * (size_t)b.ncols + c])) {
            match = 0;
            break;
          }
        if (match) {
          used[j] = 1;
          found = 1;
        }
      }
    if (!found)
      equal = 0;
  }
  free(used);
  fprintf(out,
          "PLAN COMPARISON | identical returned row multisets: %s\nUse ORDER "
          "BY when comparing LIMIT/OFFSET across plans.\n\n",
          equal ? "YES" : "NO (check LIMIT with unspecified ordering)");
  fprintf(out, "NESTED PLAN\n");
  dbx_result_print(&a, out);
  fprintf(out, "\nHASH PLAN\n");
  dbx_result_print(&b, out);
  dbx_result_free(&a);
  dbx_result_free(&b);
  return equal;
}
static int temporary_directory(char *out, size_t cap) {
#ifdef _WIN32
  char base[MAX_PATH], name[MAX_PATH];
  if (!GetTempPathA(MAX_PATH, base) || !GetTempFileNameA(base, "dbx", 0, name))
    return 0;
  if (!DeleteFileA(name) || _mkdir(name))
    return 0;
  snprintf(out, cap, "%s", name);
  return 1;
#else
  snprintf(out, cap, "/tmp/dbx-demo-XXXXXX");
  return mkdtemp(out) != NULL;
#endif
}
static void remove_demo(const char *dir) {
  const char *files[] = {"dbx.pages", "dbx.wal", "dbx.lock", "dbx.pages.tmp"};
  for (int i = 0; i < 4; i++) {
    char name[640];
    snprintf(name, sizeof name, "%s/%s", dir, files[i]);
    remove(name);
  }
#ifdef _WIN32
  _rmdir(dir);
#else
  rmdir(dir);
#endif
}
static int query(DbxEngine *e, int tx, const char *sql, FILE *out) {
  DbxResult r;
  dbx_execute(e, tx, sql, "auto", &r);
  dbx_result_print(&r, out);
  int ok = r.ok;
  dbx_result_free(&r);
  return ok;
}
int dbx_demo(DbxEngine *unused, const char *name, FILE *out) {
  (void)unused;
  char directory[512];
  if (!temporary_directory(directory, sizeof directory))
    return 0;
  DbxEngine *e = dbx_alloc(1, sizeof *e);
  if (!e) {
    remove_demo(directory);
    return 0;
  }
  int opened = dbx_open(e, directory), ok = 0;
  if (!opened) {
    fprintf(out, "%s\n", e->error);
    goto done;
  }
  if (!dbx_seed(e)) {
    fprintf(out, "%s\n", e->error);
    goto done;
  }
  fprintf(out, "ISOLATED DEMO | your own database is untouched\n\n");
  if (!strcmp(name, "joins") || !strcmp(name, "optimizer")) {
    ok = dbx_compare_plans(e, 0, join_sql, out);
  } else if (!strcmp(name, "mvcc")) {
    int reader = dbx_begin(e), writer = dbx_begin(e);
    fprintf(out, "1. T%d and T%d start at the same committed revision.\n",
            reader, writer);
    query(e, reader, "SELECT Name, Marks FROM Students WHERE ID = 103;", out);
    fprintf(out, "\n2. T%d stages Marks = 99 and sees its own write.\n",
            writer);
    query(e, writer, "UPDATE Students SET Marks = 99 WHERE ID = 103;", out);
    query(e, writer, "SELECT Name, Marks FROM Students WHERE ID = 103;", out);
    fprintf(out,
            "\n3. Writer commits. Original reader retains its snapshot.\n");
    if (!dbx_commit(e, writer))
      goto done;
    query(e, reader, "SELECT Name, Marks FROM Students WHERE ID = 103;", out);
    fprintf(out, "\n4. A new read sees 99.\n");
    query(e, 0, "SELECT Name, Marks FROM Students WHERE ID = 103;", out);
    fprintf(out,
            "\n5. Old reader tries a conflicting write. Commit must fail.\n");
    query(e, reader, "UPDATE Students SET Marks = 88 WHERE ID = 103;", out);
    if (dbx_commit(e, reader)) {
      fprintf(out, "UNEXPECTED: conflict was not rejected!\n");
      goto done;
    }
    fprintf(out, "EXPECTED CONFLICT: %s\n", e->error);
    dbx_rollback(e, reader);
    dbx_versions(e, out);
    ok = 1;
  } else if (!strcmp(name, "recovery")) {
    fprintf(out, "1. Checkpoint the original database.\n");
    if (!dbx_checkpoint(e))
      goto done;
    fprintf(out, "2. Commit an update only to the durable WAL.\n");
    if (!query(e, 0, "UPDATE Students SET Marks = 98 WHERE ID = 103;", out))
      goto done;
    fprintf(out,
            "3. Close without a new checkpoint and reopen from pages + WAL.\n");
    dbx_close(e);
    opened = 0;
    if (!dbx_open(e, directory)) {
      fprintf(out, "%s\n", e->error);
      goto done;
    }
    opened = 1;
    dbx_stats(e, out);
    ok = e->recovered > 0 &&
         query(e, 0, "SELECT ID, Marks FROM Students WHERE ID = 103;", out);
    fprintf(out, "\nThis demo reopens after a WAL-only commit. Automated C "
                 "tests additionally kill child processes before and after the "
                 "commit marker.\n");
  } else if (!strcmp(name, "pages")) {
    if (!dbx_checkpoint(e))
      goto done;
    dbx_pages(e, out);
    unsigned char page[DBX_PAGE_SIZE];
    dbx_buffer_read(e, 0, page);
    dbx_buffer_read(e, 0, page);
    fprintf(out, "\nTwo repeated reads of page 0 are genuine buffer hits.\n");
    dbx_pages(e, out);
    ok = 1;
  } else
    fprintf(out, "Demos: joins, mvcc, recovery, pages.\n");
done:
  if (opened)
    dbx_close(e);
  free(e);
  remove_demo(directory);
  return ok;
}
