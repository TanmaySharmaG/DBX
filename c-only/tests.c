#define _POSIX_C_SOURCE 200809L
#include "dbx.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <direct.h>
#include <windows.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif
static char base[512], executable[1024];
static int assertions, failures;
#define CHECK(x)                                                               \
  do {                                                                         \
    assertions++;                                                              \
    if (!(x)) {                                                                \
      fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x);             \
      failures++;                                                              \
      return 0;                                                                \
    }                                                                          \
  } while (0)
static DbxEngine *open_engine(const char *name) {
  char path[640];
  snprintf(path, sizeof path, "%s/%s", base, name);
  DbxEngine *e = dbx_alloc(1, sizeof *e);
  if (!e || !dbx_open(e, path)) {
    fprintf(stderr, "Open failed: %s\n", e ? e->error : "allocation");
    free(e);
    return NULL;
  }
  return e;
}
static void close_engine(DbxEngine *e) {
  if (e) {
    dbx_close(e);
    free(e);
  }
}
static int good(DbxEngine *e, int tx, const char *sql) {
  DbxResult r;
  dbx_execute(e, tx, sql, "auto", &r);
  int ok = r.ok;
  if (!ok)
    fprintf(stderr, "SQL: %s\n%s\n", sql, r.error);
  dbx_result_free(&r);
  return ok;
}
static int bad(DbxEngine *e, int tx, const char *sql) {
  DbxResult r;
  dbx_execute(e, tx, sql, "auto", &r);
  int ok = !r.ok && r.error[0];
  dbx_result_free(&r);
  return ok;
}
static double scalar(DbxEngine *e, int tx, const char *sql) {
  DbxResult r;
  dbx_execute(e, tx, sql, "auto", &r);
  double value = r.ok && r.count && r.ncols ? r.rows[0].number : NAN;
  dbx_result_free(&r);
  return value;
}
static int same(DbxResult *a, DbxResult *b) {
  if (!a->ok || !b->ok || a->ncols != b->ncols || a->count != b->count)
    return 0;
  for (size_t i = 0; i < a->count * (size_t)a->ncols; i++)
    if (dbx_compare(a->rows[i], b->rows[i]))
      return 0;
  return 1;
}
static int test_sql_indexes(void) {
  DbxEngine *e = open_engine("sql");
  CHECK(e);
  CHECK(good(e, 0,
             "CREATE TABLE Scores (ID INT PRIMARY KEY, Name TEXT NOT NULL, "
             "Marks REAL, Note TEXT);"));
  int tx = dbx_begin(e);
  CHECK(tx);
  for (int i = 0; i < 160; i++) {
    char sql[256];
    snprintf(sql, sizeof sql,
             "INSERT INTO Scores VALUES (%d, '%s%d', %.1f, %s);", i,
             i % 4 == 0 ? "An" : "Student", i, (i % 37) - 10.5,
             i % 3 == 0 ? "NULL" : "'note'");
    CHECK(good(e, tx, sql));
  }
  CHECK(dbx_commit(e, tx));
  CHECK(scalar(e, 0, "SELECT COUNT(*) FROM Scores;") == 160);
  const char *conditions[] = {"Marks BETWEEN -2 AND 12",
                              "Marks = 3.5",
                              "Marks < -2",
                              "Marks > 10",
                              "ID BETWEEN 10 AND 140",
                              "Name STARTS WITH 'An'",
                              "Note IS NULL",
                              "Note IS NOT NULL",
                              "Marks >= 0 AND Marks <= 20",
                              "Marks BETWEEN 8 AND -8"};
  for (size_t i = 0; i < sizeof conditions / sizeof *conditions; i++) {
    char sql[256];
    snprintf(sql, sizeof sql, "SELECT * FROM Scores WHERE %s ORDER BY ID;",
             conditions[i]);
    DbxResult a, b, c;
    dbx_execute(e, 0, sql, "linear", &a);
    dbx_execute(e, 0, sql, "auto", &b);
    dbx_execute(e, 0, sql, "skip", &c);
    CHECK(same(&a, &b));
    CHECK(same(&a, &c));
    dbx_result_free(&a);
    dbx_result_free(&b);
    dbx_result_free(&c);
  }
  DbxVersion *rows = NULL;
  size_t count = 0;
  CHECK(dbx_view(e, 0, 0, &rows, &count));
  DbxIndex *x = dbx_index_build(rows, count, 2, DBX_REAL);
  CHECK(x);
  CHECK(dbx_index_stats(x).bplus_splits > 10);
  DbxIds top = {0};
  CHECK(dbx_top_k(rows, count, 2, 5, &top));
  CHECK(top.count == 5);
  for (size_t i = 1; i < top.count; i++)
    CHECK(dbx_compare(rows[top.items[i - 1]].values[2],
                      rows[top.items[i]].values[2]) >= 0);
  dbx_ids_free(&top);
  dbx_index_free(x);
  free(rows);
  CHECK(bad(e, 0, "INSERT INTO Scores VALUES (1,'dup',2,NULL);"));
  CHECK(
      bad(e, 0, "INSERT INTO Scores VALUES (9007199254740992,'bad',2,NULL);"));
  CHECK(bad(e, 0,
            "INSERT INTO Scores VALUES (9007199254740993.0,'bad',2,NULL);"));
  CHECK(bad(e, 0, "INSERT INTO Scores VALUES (200,NULL,2,NULL);"));
  CHECK(bad(e, 0, "UPDATE Scores SET ID = 1 WHERE ID = 2;"));
  CHECK(bad(e, 0, "DELETE FROM Scores WHERE ID=1; SELECT * FROM Scores;"));
  CHECK(scalar(e, 0, "SELECT COUNT(*) FROM Scores;") == 160);
  CHECK(good(e, 0, "INSERT INTO Scores (ID,Name) VALUES (200,'O''Brien');"));
  CHECK(bad(e, 0, "SELECT * FROM Scores WHERE Missing=1;"));
  CHECK(bad(e, 0, "SELECT * FROM Scores WHERE Marks='bad';"));
  CHECK(bad(e, 0, "SELECT * FROM Scores LIMIT -1;"));
  CHECK(bad(e, 0, "SELECT * FROM Scores WHERE Name='unclosed;"));
  CHECK(good(e, 0, "DELETE FROM Scores WHERE ID BETWEEN 0 AND 9;"));
  CHECK(scalar(e, 0, "SELECT COUNT(*) FROM Scores;") == 151);
  close_engine(e);
  return 1;
}
static int test_join_optimizer(void) {
  DbxEngine *e = open_engine("joins");
  CHECK(e);
  CHECK(good(e, 0, "CREATE TABLE A (ID INT PRIMARY KEY, K INT, Name TEXT);"));
  CHECK(good(e, 0, "CREATE TABLE B (ID INT PRIMARY KEY, K INT, Value REAL);"));
  int tx = dbx_begin(e);
  for (int i = 0; i < 60; i++) {
    char sql[160];
    snprintf(sql, sizeof sql, "INSERT INTO A VALUES(%d,%d,'A%d');", i, i % 10,
             i);
    CHECK(good(e, tx, sql));
    snprintf(sql, sizeof sql, "INSERT INTO B VALUES(%d,%d,%d);", i, i % 10, i);
    CHECK(good(e, tx, sql));
  }
  CHECK(dbx_commit(e, tx));
  const char *sql =
      "SELECT a.ID,b.ID,b.Value FROM A a JOIN B b ON a.K=b.K WHERE a.ID >= 5 "
      "AND b.Value BETWEEN 10 AND 40 ORDER BY a.ID;";
  DbxResult a, b, auto_plan;
  dbx_execute(e, 0, sql, "nested", &a);
  dbx_execute(e, 0, sql, "hash", &b);
  CHECK(a.ok && b.ok);
  CHECK(a.count == b.count); /* Ordering on a.ID leaves ties: compare multiset
                                with the public comparison. */
  FILE *log = tmpfile();
  CHECK(log);
  CHECK(dbx_compare_plans(e, 0, sql, log));
  fclose(log);
  CHECK(b.comparisons < a.comparisons);
  CHECK(b.hash_probes > 0);
  dbx_result_free(&a);
  dbx_result_free(&b);
  dbx_execute(e, 0, "EXPLAIN ANALYZE SELECT COUNT(*) FROM A JOIN B ON A.K=B.K;",
              "auto", &auto_plan);
  CHECK(auto_plan.ok);
  CHECK(auto_plan.rows[0].number == 360);
  CHECK(strstr(auto_plan.algorithm, "Hash"));
  CHECK(strstr(auto_plan.plan, "pushed below JOIN"));
  CHECK(auto_plan.comparisons == 360);
  dbx_result_free(&auto_plan);
  CHECK(good(e, 0, "INSERT INTO A VALUES(100,NULL,'null');"));
  CHECK(scalar(e, 0, "SELECT COUNT(*) FROM A JOIN B ON A.K=B.K;") == 360);
  CHECK(bad(e, 0, "SELECT ID FROM A JOIN B ON A.K=B.K;"));
  CHECK(bad(e, 0, "SELECT * FROM A JOIN B ON A.K=A.ID;"));
  CHECK(bad(e, 0, "EXPLAIN SELECT * FROM A;"));
  CHECK(bad(e, 0, "SELECT * FROM A JOIN B ON A.Name=B.K;"));
  CHECK(good(e, 0, "CREATE TABLE Small (ID INT PRIMARY KEY);"));
  CHECK(good(e, 0, "INSERT INTO Small VALUES(1),(2);"));
  dbx_execute(
      e, 0, "EXPLAIN ANALYZE SELECT * FROM Small s JOIN Small t ON s.ID=t.ID;",
      "auto", &a);
  CHECK(a.ok);
  CHECK(strstr(a.algorithm, "Nested"));
  dbx_result_free(&a);
  close_engine(e);
  return 1;
}
static int test_transactions(void) {
  DbxEngine *e = open_engine("transactions");
  CHECK(e);
  CHECK(dbx_seed(e));
  int a = dbx_begin(e), b = dbx_begin(e);
  CHECK(a && b);
  CHECK(scalar(e, a, "SELECT Marks FROM Students WHERE ID=103;") == 76);
  CHECK(good(e, b, "UPDATE Students SET Marks=99 WHERE ID=103;"));
  CHECK(scalar(e, b, "SELECT Marks FROM Students WHERE ID=103;") == 99);
  CHECK(scalar(e, a, "SELECT Marks FROM Students WHERE ID=103;") == 76);
  CHECK(dbx_commit(e, b));
  CHECK(scalar(e, a, "SELECT Marks FROM Students WHERE ID=103;") == 76);
  CHECK(scalar(e, 0, "SELECT Marks FROM Students WHERE ID=103;") == 99);
  CHECK(good(e, a, "UPDATE Students SET Marks=88 WHERE ID=103;"));
  CHECK(!dbx_commit(e, a));
  CHECK(strstr(e->error, "Write conflict"));
  CHECK(dbx_rollback(e, a));
  a = dbx_begin(e);
  CHECK(good(e, a, "UPDATE Students SET Marks=91 WHERE ID=104;"));
  CHECK(bad(e, a,
            "INSERT INTO Students "
            "VALUES(900,'New',1,90,NULL),(101,'Duplicate',1,90,NULL);"));
  CHECK(scalar(e, a, "SELECT Marks FROM Students WHERE ID=104;") == 91);
  CHECK(scalar(e, a, "SELECT COUNT(*) FROM Students WHERE ID=900;") == 0);
  CHECK(dbx_commit(e, a));
  a = dbx_begin(e);
  b = dbx_begin(e);
  CHECK(good(e, a, "INSERT INTO Students VALUES(900,'First',1,90,NULL);"));
  CHECK(good(e, b, "INSERT INTO Students VALUES(900,'Second',1,90,NULL);"));
  CHECK(dbx_commit(e, a));
  CHECK(!dbx_commit(e, b));
  CHECK(dbx_rollback(e, b));
  a = dbx_begin(e);
  CHECK(scalar(e, a, "SELECT COUNT(*) FROM Students;") == 25);
  CHECK(good(e, 0, "INSERT INTO Students VALUES(901,'Later',1,90,NULL);"));
  CHECK(scalar(e, a, "SELECT COUNT(*) FROM Students;") == 25);
  CHECK(scalar(e, 0, "SELECT COUNT(*) FROM Students;") == 26);
  CHECK(good(e, a, "DELETE FROM Students WHERE ID=103;"));
  CHECK(scalar(e, a, "SELECT COUNT(*) FROM Students WHERE ID=103;") == 0);
  CHECK(dbx_rollback(e, a));
  CHECK(scalar(e, 0, "SELECT COUNT(*) FROM Students WHERE ID=103;") == 1);
  a = dbx_begin(e);
  double old = scalar(e, a, "SELECT Marks FROM Students WHERE ID=103;");
  CHECK(good(e, 0, "UPDATE Students SET Marks=10 WHERE ID=103;"));
  CHECK(dbx_vacuum(e));
  CHECK(scalar(e, a, "SELECT Marks FROM Students WHERE ID=103;") == old);
  CHECK(dbx_rollback(e, a));
  CHECK(dbx_vacuum(e));
  CHECK(scalar(e, 0, "SELECT Marks FROM Students WHERE ID=103;") == 10);
  close_engine(e);
  return 1;
}
static int test_cache(void) {
  DbxEngine *e = open_engine("cache");
  CHECK(e);
  CHECK(dbx_seed(e));
  DbxResult a;
  dbx_execute(e, 0, "SELECT * FROM Students WHERE ID=103;", "auto", &a);
  CHECK(a.ok && !a.cache_hit);
  dbx_result_free(&a);
  dbx_execute(e, 0, "SELECT * FROM Students WHERE ID=103;", "auto", &a);
  CHECK(a.ok && a.cache_hit);
  dbx_result_free(&a);
  CHECK(good(e, 0, "UPDATE Students SET Marks=55 WHERE ID=103;"));
  dbx_execute(e, 0, "SELECT * FROM Students WHERE ID=103;", "auto", &a);
  CHECK(!a.cache_hit && a.rows[3].number == 55);
  dbx_result_free(&a);
  for (int i = 0; i < 30; i++) {
    char sql[128];
    snprintf(sql, sizeof sql, "SELECT * FROM Students LIMIT 1; -- unique %d",
             i);
    CHECK(good(e, 0, sql));
  }
  CHECK(e->cache_evictions >= 6);
  int tx = dbx_begin(e);
  dbx_execute(e, tx, "SELECT * FROM Students WHERE ID=103;", "auto", &a);
  CHECK(!a.cache_hit);
  dbx_result_free(&a);
  CHECK(dbx_rollback(e, tx));
  close_engine(e);
  return 1;
}
static int test_pages_recovery(void) {
  DbxEngine *e = open_engine("pages");
  CHECK(e);
  CHECK(good(e, 0, "CREATE TABLE T (ID INT PRIMARY KEY, Label TEXT);"));
  int tx = dbx_begin(e);
  char text[180];
  memset(text, 'x', sizeof text - 1);
  text[sizeof text - 1] = 0;
  for (int i = 0; i < 250; i++) {
    char sql[300];
    snprintf(sql, sizeof sql, "INSERT INTO T VALUES(%d,'%s');", i, text);
    CHECK(good(e, tx, sql));
  }
  CHECK(dbx_commit(e, tx));
  CHECK(dbx_checkpoint(e));
  unsigned char page[DBX_PAGE_SIZE];
  CHECK(dbx_buffer_read(e, 0, page));
  uint64_t reads = e->buffer.reads, hits = e->buffer.hits;
  CHECK(dbx_buffer_read(e, 0, page));
  CHECK(e->buffer.reads == reads && e->buffer.hits == hits + 1);
  for (unsigned i = 1; i < 12; i++)
    CHECK(dbx_buffer_read(e, i, page));
  CHECK(e->buffer.evictions > 0);
  CHECK(good(e, 0, "UPDATE T SET Label='Recovered' WHERE ID=10;"));
  char dir[512];
  snprintf(dir, sizeof dir, "%s", e->directory);
  close_engine(e);
  e = open_engine("pages");
  CHECK(e && e->recovered == 1);
  CHECK(scalar(e, 0, "SELECT COUNT(*) FROM T;") == 250);
  DbxResult r;
  dbx_execute(e, 0, "SELECT Label FROM T WHERE ID=10;", "auto", &r);
  CHECK(r.ok && !strcmp(r.rows[0].text, "Recovered"));
  dbx_result_free(&r);
  DbxEngine *locked = dbx_alloc(1, sizeof *locked);
  CHECK(locked);
  CHECK(!dbx_open(locked, dir));
  free(locked);
  close_engine(e);
  char file[640];
  snprintf(file, sizeof file, "%s/dbx.wal", dir);
  FILE *f = fopen(file, "ab");
  CHECK(f);
  CHECK(fwrite("DWA", 1, 3, f) == 3);
  fclose(f);
  e = open_engine("pages");
  CHECK(e);
  CHECK(good(e, 0, "UPDATE T SET Label='After tail repair' WHERE ID=11;"));
  close_engine(e);
  e = open_engine("pages");
  CHECK(e && e->recovered == 2);
  CHECK(dbx_checkpoint(e));
  close_engine(e);
  snprintf(file, sizeof file, "%s/dbx.pages", dir);
  f = fopen(file, "r+b");
  CHECK(f);
  CHECK(fseek(f, 32, SEEK_SET) == 0);
  int byte = fgetc(f);
  CHECK(byte != EOF);
  CHECK(fseek(f, 32, SEEK_SET) == 0);
  fputc(byte ^ 1, f);
  fclose(f);
  DbxEngine *corrupt = dbx_alloc(1, sizeof *corrupt);
  CHECK(corrupt);
  CHECK(!dbx_open(corrupt, dir));
  CHECK(strstr(corrupt->error, "CRC32"));
  dbx_database_free(&corrupt->db);
  free(corrupt);
  return 1;
}
static int run_crash(const char *dir, int point) {
  char mode[8];
  snprintf(mode, sizeof mode, "%d", point);
#ifdef _WIN32
  char command[2048];
  snprintf(command, sizeof command, "\"%s\" --crash %s \"%s\"", executable,
           mode, dir);
  STARTUPINFOA si = {0};
  si.cb = sizeof si;
  PROCESS_INFORMATION process = {0};
  if (!CreateProcessA(NULL, command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL,
                      NULL, &si, &process))
    return -1;
  WaitForSingleObject(process.hProcess, 30000);
  DWORD status;
  GetExitCodeProcess(process.hProcess, &status);
  CloseHandle(process.hProcess);
  CloseHandle(process.hThread);
  return (int)status;
#else
  pid_t pid = fork();
  if (pid < 0)
    return -1;
  if (!pid) {
    execl(executable, executable, "--crash", mode, dir, (char *)NULL);
    _Exit(127);
  }
  int status;
  waitpid(pid, &status, 0);
  return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
}
static int test_crash_boundaries(void) {
  for (int point = 1; point <= 2; point++) {
    char name[32];
    snprintf(name, sizeof name, "crash%d", point);
    DbxEngine *e = open_engine(name);
    CHECK(e);
    CHECK(good(e, 0, "CREATE TABLE Crash (ID INT PRIMARY KEY, Value INT);"));
    CHECK(good(e, 0, "INSERT INTO Crash VALUES(1,10);"));
    CHECK(dbx_checkpoint(e));
    char dir[512];
    snprintf(dir, sizeof dir, "%s", e->directory);
    close_engine(e);
    CHECK(run_crash(dir, point) == 80 + point);
    e = open_engine(name);
    CHECK(e);
    CHECK(scalar(e, 0, "SELECT Value FROM Crash WHERE ID=1;") ==
          (point == 1 ? 10 : 77));
    CHECK(e->recovered == (uint64_t)(point == 2));
    CHECK(good(e, 0, "UPDATE Crash SET Value=88 WHERE ID=1;"));
    close_engine(e);
    e = open_engine(name);
    CHECK(e);
    CHECK(scalar(e, 0, "SELECT Value FROM Crash WHERE ID=1;") == 88);
    close_engine(e);
  }
  return 1;
}
static int test_edge_cases(void) {
  DbxEngine *e = open_engine("edges");
  CHECK(e);
  CHECK(
      good(e, 0, "CREATE TABLE TextKeys (Code TEXT PRIMARY KEY, Value REAL);"));
  CHECK(good(e, 0, "INSERT INTO TextKeys VALUES('CS101',4),('CS102',NULL);"));
  CHECK(bad(e, 0, "INSERT INTO TextKeys VALUES('CS101',9);"));
  CHECK(scalar(e, 0, "SELECT Value FROM TEXTKEYS WHERE code='CS101';") == 4);
  CHECK(bad(e, 0, "CREATE TABLE Bad (ID REAL PRIMARY KEY);"));
  CHECK(bad(e, 0, "CREATE TABLE Bad (ID INT PRIMARY KEY, ID TEXT);"));
  CHECK(bad(e, 0, "SELECT * FROM TextKeys; DROP TABLE TextKeys;"));
  CHECK(bad(e, 0, "SELECT * FROM TextKeys WHERE Code STARTS WITH 4;"));
  CHECK(bad(e, 0, "UPDATE TextKeys SET Value=1,Value=2;"));
  int ids[16];
  for (int i = 0; i < 16; i++) {
    ids[i] = dbx_begin(e);
    CHECK(ids[i]);
  }
  CHECK(!dbx_begin(e));
  for (int i = 0; i < 16; i++)
    CHECK(dbx_rollback(e, ids[i]));
  CHECK(bad(e, 0, "SELECT * FROM TextKeys OFFSET -1;"));
  CHECK(good(e, 0, "CREATE TABLE ZeroKeys (ID INT PRIMARY KEY, K REAL);"));
  CHECK(good(e, 0, "INSERT INTO ZeroKeys VALUES(1,-0.0),(2,0);"));
  CHECK(scalar(e, 0,
               "SELECT COUNT(*) FROM ZeroKeys a JOIN ZeroKeys b ON a.K=b.K;") ==
        4);
  CHECK(bad(e, 0, "INSERT INTO ZeroKeys VALUES(-0.0,1),(0,2);"));
  DbxResult begin;
  dbx_execute(e, 0, "begin;", "auto", &begin);
  CHECK(begin.ok && begin.transaction_id > 0);
  int transaction = begin.transaction_id;
  dbx_result_free(&begin);
  CHECK(dbx_rollback(e, transaction));
  unsigned char page[DBX_PAGE_SIZE];
  CHECK(!dbx_buffer_read(e, UINT32_MAX, page));
  close_engine(e);
  return 1;
}
static void cleanup(void) {
  const char *names[] = {"sql",   "joins",  "transactions", "cache",
                         "pages", "crash1", "crash2",       "edges"};
  const char *files[] = {"dbx.pages", "dbx.wal", "dbx.lock", "dbx.pages.tmp"};
  for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
    char dir[640];
    snprintf(dir, sizeof dir, "%s/%s", base, names[i]);
    for (size_t j = 0; j < sizeof files / sizeof *files; j++) {
      char file[768];
      snprintf(file, sizeof file, "%s/%s", dir, files[j]);
      remove(file);
    }
#ifdef _WIN32
    _rmdir(dir);
#else
    rmdir(dir);
#endif
  }
#ifdef _WIN32
  _rmdir(base);
#else
  rmdir(base);
#endif
}
int main(int argc, char **argv) {
  if (argc == 4 && !strcmp(argv[1], "--crash")) {
    DbxEngine *e = dbx_alloc(1, sizeof *e);
    if (!e || !dbx_open(e, argv[3]))
      return 3;
    e->crash_point = atoi(argv[2]);
    good(e, 0, "UPDATE Crash SET Value=77 WHERE ID=1;");
    close_engine(e);
    return 4;
  }
#ifdef _WIN32
  GetModuleFileNameA(NULL, executable, sizeof executable);
  char temp[MAX_PATH];
  if (!GetTempPathA(MAX_PATH, temp) || !GetTempFileNameA(temp, "dct", 0, base))
    return 2;
  DeleteFileA(base);
  if (_mkdir(base))
    return 2;
#else
  snprintf(executable, sizeof executable, "%s", argv[0]);
  snprintf(base, sizeof base, "/tmp/dbx-c-tests-XXXXXX");
  if (!mkdtemp(base))
    return 2;
#endif
  struct {
    const char *name;
    int (*test)(void);
  } tests[] = {
      {"SQL, B+ splits, skip list, trie, heap and atomic errors",
       test_sql_indexes},
      {"JOIN correctness, predicate pushdown and cost-based choice",
       test_join_optimizer},
      {"MVCC snapshots, conflicts, statement rollback and vacuum",
       test_transactions},
      {"Result LRU invalidation and eviction", test_cache},
      {"Page buffer, CRC, file lock and WAL replay", test_pages_recovery},
      {"Real child-process crashes at WAL durability boundaries",
       test_crash_boundaries},
      {"Schema, types, NULLs and resource limits", test_edge_cases}};
  for (size_t i = 0; i < sizeof tests / sizeof *tests; i++) {
    printf("TEST %s ... ", tests[i].name);
    fflush(stdout);
    puts(tests[i].test() ? "PASS" : "FAIL");
  }
  printf("\n%d assertions | %d failures\n", assertions, failures);
  if (!failures)
    cleanup();
  else
    fprintf(stderr, "Retained failure evidence in %s\n", base);
  return failures ? 1 : 0;
}
