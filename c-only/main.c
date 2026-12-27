#include "dbx.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static void help(FILE *out) {
  fprintf(
      out,
      "DBX 2.0 / C17 DATABASE WORKBENCH\n\nNative implementation: interface, "
      "SQL, optimizer, JOINs, indexes, MVCC, WAL and pages are C.\n\nSQL: "
      "CREATE TABLE / INSERT / SELECT / UPDATE / DELETE\n     INNER JOIN ... "
      "ON a.key = b.key / WHERE ... AND ...\n     ORDER BY ... ASC|DESC / "
      "LIMIT / OFFSET / COUNT(*)\n     EXPLAIN ANALYZE SELECT ... / BEGIN / "
      "COMMIT / ROLLBACK\n\nCommands (one line each; SQL may span lines in "
      "interactive mode):\n .help                    This guide\n .tables      "
      "            Catalog and schemas\n .stats                   Engine, "
      "cache, WAL, transaction counters\n .seed                    Add "
      "Students and Departments samples (never overwrites)\n .strategy "
      "auto|linear|skip|nested|hash\n .compare SELECT ...      Execute two "
      "JOIN algorithms; compare row multisets\n .begin                   Start "
      "and select another snapshot transaction\n .use ID                  "
      "Select a transaction (0 = autocommit)\n .commit / .rollback      Finish "
      "selected transaction\n .versions                Inspect version "
      "birth/death revisions\n .checkpoint              Write durable 4 KB "
      "pages; reset WAL\n .vacuum                  Reclaim old versions safe "
      "for active snapshots\n .pages                   Inspect real disk pages "
      "and LRU buffer\n .readpage N              Read an actual page through "
      "the buffer manager\n .indexes TABLE COLUMN    B+ tree, skip list, hash, "
      "Bloom, trie, heap stats\n .benchmark N             Actual C benchmark "
      "(1000..20000 rows)\n .demo joins|mvcc|recovery|pages  Isolated "
      "demonstrations\n .export FILE.csv         Export the last returned "
      "result\n .quit                    Exit; active uncommitted transactions "
      "are discarded\n\nJOIN example:\n SELECT s.Name, d.DepartmentName, "
      "s.Marks FROM Students s\n JOIN Departments d ON s.DepartmentID = d.ID\n "
      "WHERE s.Marks >= 80 ORDER BY s.ID;\n\nLimits: 16 tables, 12 columns, "
      "191-byte TEXT, 20,000 live rows/table,\n60,000 retained versions/table, "
      "2,000 returned rows, 1,000,000 JOIN pairs.\nSnapshot isolation permits "
      "write skew; no serializable isolation, foreign keys,\nGROUP BY, OR, "
      "DROP, ALTER, or general SQL compatibility.\n");
}
static int prefix(const char *s, const char *p) {
  return strncmp(s, p, strlen(p)) == 0;
}
int main(int argc, char **argv) {
  const char *directory = "data", *script = NULL, *single = NULL;
  int crash = 0;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--data") && i + 1 < argc)
      directory = argv[++i];
    else if (!strcmp(argv[i], "--script") && i + 1 < argc)
      script = argv[++i];
    else if (!strcmp(argv[i], "--execute") && i + 1 < argc)
      single = argv[++i];
    else if (!strcmp(argv[i], "--crash-point") && i + 1 < argc)
      crash = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--help")) {
      help(stdout);
      return 0;
    } else {
      fprintf(
          stderr,
          "Usage: dbx [--data DIRECTORY] [--script FILE | --execute SQL]\n");
      return 2;
    }
  }
  DbxEngine *engine = dbx_alloc(1, sizeof *engine);
  if (!engine)
    return 1;
  if (!dbx_open(engine, directory)) {
    fprintf(stderr, "DBX startup: %s\n", engine->error);
    free(engine);
    return 1;
  }
  engine->crash_point = crash;
  FILE *in = stdin;
  if (script) {
    in = fopen(script, "r");
    if (!in) {
      fprintf(stderr, "Cannot open script.\n");
      dbx_close(engine);
      free(engine);
      return 1;
    }
  }
  int interactive = !script && !single, tx = 0, errors = 0;
  char strategy[16] = "auto", line[8192], sql[8192] = "";
  size_t used = 0;
  DbxResult last = {0};
  if (interactive) {
    fprintf(stdout,
            "\nDBX 2.0 | PURE C17 DATABASE WORKBENCH\nType .help, .seed or "
            "SQL. Data directory: %s\n",
            directory);
    dbx_stats(engine, stdout);
  }
  for (;;) {
    if (single) {
      snprintf(line, sizeof line, "%s", single);
      single = NULL;
    } else {
      if (interactive) {
        printf(used ? " ...> " : "dbx[T%d/%s]> ", tx, strategy);
        fflush(stdout);
      }
      if (!fgets(line, sizeof line, in))
        break;
    }
    line[strcspn(line, "\r\n")] = 0;
    char *s = line;
    while (isspace((unsigned char)*s))
      s++;
    if (!*s)
      continue;
    if (*s == '.') {
      if (used) {
        fprintf(stderr, "Finish the SQL statement first.\n");
        continue;
      }
      if (!strcmp(s, ".quit"))
        break;
      else if (!strcmp(s, ".help"))
        help(stdout);
      else if (!strcmp(s, ".tables"))
        dbx_tables(engine, stdout);
      else if (!strcmp(s, ".stats"))
        dbx_stats(engine, stdout);
      else if (!strcmp(s, ".seed")) {
        if (!dbx_seed(engine)) {
          fprintf(stderr, "%s\n", engine->error);
          errors++;
        } else
          printf("Sample Students and Departments loaded.\n");
      } else if (prefix(s, ".strategy ")) {
        const char *v = s + 10;
        if (strcmp(v, "auto") && strcmp(v, "linear") && strcmp(v, "skip") &&
            strcmp(v, "nested") && strcmp(v, "hash")) {
          fprintf(stderr, "Invalid strategy.\n");
          errors++;
        } else
          snprintf(strategy, sizeof strategy, "%s", v);
      } else if (prefix(s, ".compare ")) {
        if (!dbx_compare_plans(engine, tx, s + 9, stdout))
          errors++;
      } else if (!strcmp(s, ".begin")) {
        int id = dbx_begin(engine);
        if (id) {
          tx = id;
          printf("Selected T%d.\n", id);
        } else {
          fprintf(stderr, "%s\n", engine->error);
          errors++;
        }
      } else if (prefix(s, ".use ")) {
        int id = atoi(s + 5);
        if (id && !dbx_transaction(engine, id)) {
          fprintf(stderr, "No such active transaction.\n");
          errors++;
        } else
          tx = id;
      } else if (!strcmp(s, ".commit") || !strcmp(s, ".rollback")) {
        if (!tx) {
          fprintf(stderr, "No selected transaction.\n");
          errors++;
        } else if (!strcmp(s, ".commit") ? dbx_commit(engine, tx)
                                         : dbx_rollback(engine, tx)) {
          printf("T%d finished.\n", tx);
          tx = 0;
        } else {
          fprintf(stderr, "%s\n", engine->error);
          errors++;
        }
      } else if (!strcmp(s, ".versions"))
        dbx_versions(engine, stdout);
      else if (!strcmp(s, ".checkpoint") || !strcmp(s, ".vacuum")) {
        int ok = !strcmp(s, ".checkpoint") ? dbx_checkpoint(engine)
                                           : dbx_vacuum(engine);
        if (!ok) {
          fprintf(stderr, "%s\n", engine->error);
          errors++;
        } else
          printf("Checkpoint revision %llu installed.\n",
                 (unsigned long long)engine->db.revision);
      } else if (!strcmp(s, ".pages"))
        dbx_pages(engine, stdout);
      else if (prefix(s, ".readpage ")) {
        unsigned char page[DBX_PAGE_SIZE];
        unsigned long id = strtoul(s + 10, NULL, 10);
        if (id > 1000000 || !dbx_buffer_read(engine, (uint32_t)id, page)) {
          fprintf(stderr, "%s\n", engine->error);
          errors++;
        } else
          printf("Read page %lu through buffer; hits %llu misses %llu.\n", id,
                 (unsigned long long)engine->buffer.hits,
                 (unsigned long long)engine->buffer.misses);
      } else if (prefix(s, ".indexes ")) {
        char table[DBX_NAME], column[DBX_NAME] = "";
        if (sscanf(s + 9, "%47s %47s", table, column) >= 1)
          dbx_inspect(engine, table, column, stdout);
      } else if (prefix(s, ".benchmark ")) {
        if (!dbx_benchmark(stdout, atoi(s + 11)))
          errors++;
      } else if (prefix(s, ".demo ")) {
        if (!dbx_demo(engine, s + 6, stdout))
          errors++;
      } else if (prefix(s, ".export ")) {
        if (!dbx_result_csv(&last, s + 8)) {
          fprintf(stderr, "Export failed or no result.\n");
          errors++;
        } else
          printf("CSV saved.\n");
      } else {
        fprintf(stderr, "Unknown command; use .help.\n");
        errors++;
      }
      if (!interactive && !script)
        break;
      continue;
    }
    size_t n = strlen(s);
    if (used + n + 2 >= sizeof sql) {
      fprintf(stderr, "SQL exceeds 8191 bytes.\n");
      used = 0;
      sql[0] = 0;
      errors++;
      continue;
    }
    memcpy(sql + used, s, n);
    used += n;
    sql[used++] = '\n';
    sql[used] = 0;
    if (interactive && !strchr(s, ';'))
      continue;
    dbx_result_free(&last);
    dbx_execute(engine, tx, sql, strategy, &last);
    dbx_result_print(&last, stdout);
    if (last.ok) {
      if (last.transaction_id)
        tx = last.transaction_id;
      if (tx && !dbx_transaction(engine, tx))
        tx = 0;
    } else
      errors++;
    used = 0;
    sql[0] = 0;
    if (!interactive && !script)
      break;
  }
  if (used) {
    fprintf(stderr, "Incomplete SQL at end of input.\n");
    errors++;
  }
  dbx_result_free(&last);
  if (in != stdin)
    fclose(in);
  dbx_close(engine);
  free(engine);
  return errors ? 1 : 0;
}
