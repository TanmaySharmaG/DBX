#include "dbx.h"
#include <ctype.h>
#include <float.h>
#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#define TOKENS 2048
#define CONDITIONS 24
typedef struct {
  char text[DBX_TEXT];
  int quoted;
} Token;
typedef struct {
  Token tokens[TOKENS];
  int count, pos;
  char error[256];
} Parser;
typedef struct {
  int side, col;
  char qualifier[DBX_NAME], name[DBX_NAME];
} Ref;
typedef struct {
  Ref ref;
  int op;
  DbxValue a, b;
} Condition;
typedef struct {
  int tables[2], sides, join_left, join_right, nconds, nprojections, count_star,
      order, desc, limit, offset;
  char aliases[2][DBX_NAME];
  Condition conds[CONDITIONS];
  Ref projections[DBX_RESULT_COLUMNS], order_ref;
  int star, explain, analyze;
} Select;
typedef struct {
  size_t left, right;
} Pair;
typedef struct {
  Pair *items;
  size_t count, capacity;
} Pairs;
static void fail(Parser *p, const char *format, ...) {
  if (p->error[0])
    return;
  va_list args;
  va_start(args, format);
  vsnprintf(p->error, sizeof p->error, format, args);
  va_end(args);
}
static const char *peek(Parser *p) {
  return p->pos < p->count ? p->tokens[p->pos].text : "";
}
static int is(Parser *p, const char *s) {
  return p->pos < p->count && !p->tokens[p->pos].quoted &&
         dbx_equal_name(peek(p), s);
}
static int eat(Parser *p, const char *s) {
  if (is(p, s)) {
    p->pos++;
    return 1;
  }
  return 0;
}
static int expect(Parser *p, const char *s) {
  if (eat(p, s))
    return 1;
  fail(p, "Expected %s near '%s'.", s, peek(p));
  return 0;
}
static int name(Parser *p, char *out) {
  const char *s = peek(p);
  if (p->pos >= p->count || p->tokens[p->pos].quoted ||
      !(isalpha((unsigned char)*s) || *s == '_') || strlen(s) >= DBX_NAME) {
    fail(p, "Expected an identifier (maximum %d bytes).", DBX_NAME - 1);
    return 0;
  }
  for (size_t i = 0; s[i]; i++)
    if (!isalnum((unsigned char)s[i]) && s[i] != '_') {
      fail(p, "Invalid identifier.");
      return 0;
    }
  snprintf(out, DBX_NAME, "%s", s);
  p->pos++;
  return 1;
}
static int tokenize(Parser *p, const char *s) {
  size_t length = strlen(s);
  if (length > 8191) {
    fail(p, "SQL is limited to 8191 bytes.");
    return 0;
  }
  for (size_t i = 0; i < length;) {
    if (isspace((unsigned char)s[i])) {
      i++;
      continue;
    }
    if (s[i] == '-' && s[i + 1] == '-') {
      while (s[i] && s[i] != '\n')
        i++;
      continue;
    }
    if (p->count == TOKENS) {
      fail(p, "Too many SQL tokens.");
      return 0;
    }
    Token *t = &p->tokens[p->count++];
    size_t n = 0;
    if (s[i] == '\'') {
      t->quoted = 1;
      i++;
      int closed = 0;
      while (s[i]) {
        if (s[i] == '\'') {
          i++;
          if (s[i] == '\'')
            i++;
          else {
            closed = 1;
            break;
          }
          if (n < DBX_TEXT - 1)
            t->text[n++] = '\'';
          else
            goto long_token;
        } else {
          if (n == DBX_TEXT - 1)
            goto long_token;
          t->text[n++] = s[i++];
        }
      }
      if (!closed) {
        fail(p, "Unterminated SQL string.");
        return 0;
      }
    } else {
      size_t start = i;
      if (isalpha((unsigned char)s[i]) || s[i] == '_') {
        while (isalnum((unsigned char)s[i]) || s[i] == '_')
          i++;
      } else if (isdigit((unsigned char)s[i]) ||
                 ((s[i] == '-' || s[i] == '+') &&
                  isdigit((unsigned char)s[i + 1]))) {
        i++;
        while (isdigit((unsigned char)s[i]) || s[i] == '.')
          i++;
        if (s[i] == 'e' || s[i] == 'E') {
          i++;
          if (s[i] == '+' || s[i] == '-')
            i++;
          while (isdigit((unsigned char)s[i]))
            i++;
        }
      } else {
        char c = s[i++];
        if ((c == '<' && (s[i] == '=' || s[i] == '>')) ||
            ((c == '>' || c == '!') && s[i] == '='))
          i++;
      }
      n = i - start;
      if (n >= DBX_TEXT)
        goto long_token;
      memcpy(t->text, s + start, n);
    }
    t->text[n] = 0;
  }
  return 1;
long_token:
  fail(p, "Text values and tokens are limited to %d bytes.", DBX_TEXT - 1);
  return 0;
}
static DbxValue literal(Parser *p) {
  if (p->pos >= p->count) {
    fail(p, "Expected a value.");
    return dbx_null();
  }
  Token *t = &p->tokens[p->pos++];
  if (t->quoted)
    return dbx_text(t->text);
  if (dbx_equal_name(t->text, "NULL"))
    return dbx_null();
  char *end;
  double v = strtod(t->text, &end);
  if (end == t->text || *end || !isfinite(v) ||
      (!strpbrk(t->text, ".eE") && fabs(v) > 9007199254740991.0)) {
    fail(p, "Expected NULL, a finite number, or single-quoted text.");
    return dbx_null();
  }
  return strpbrk(t->text, ".eE") ? dbx_real(v) : dbx_int(v);
}
static int finish(Parser *p) {
  eat(p, ";");
  if (p->pos != p->count)
    fail(p, "Unsupported syntax or multiple statements near '%s'.", peek(p));
  return !p->error[0];
}
static int unsigned_integer(Parser *p, int maximum) {
  DbxValue v = literal(p);
  if (v.type != DBX_INT || v.number < 0 || v.number > maximum) {
    fail(p, "Expected an integer between 0 and %d.", maximum);
    return 0;
  }
  return (int)v.number;
}
static int parse_ref(Parser *p, Ref *r) {
  memset(r, 0, sizeof *r);
  r->side = -1;
  r->col = -1;
  if (!name(p, r->name))
    return 0;
  if (eat(p, ".")) {
    snprintf(r->qualifier, sizeof r->qualifier, "%s", r->name);
    if (!name(p, r->name))
      return 0;
  }
  return 1;
}
static int resolve(Parser *p, DbxEngine *e, Select *s, Ref *r) {
  int found = 0;
  for (int side = 0; side < s->sides; side++) {
    DbxTable *t = &e->db.tables[s->tables[side]];
    if (r->qualifier[0] && !dbx_equal_name(r->qualifier, s->aliases[side]) &&
        !dbx_equal_name(r->qualifier, t->name))
      continue;
    int col = dbx_column_index(t, r->name);
    if (col >= 0) {
      r->side = side;
      r->col = col;
      found++;
    }
  }
  if (found != 1) {
    fail(p,
         found ? "Ambiguous column '%s'; qualify it with its table."
               : "Unknown column '%s'.",
         r->name);
    return 0;
  }
  return 1;
}
/* = != < <= > >= BETWEEN PREFIX IS NULL IS NOT NULL */
static int conditions(Parser *p, DbxEngine *e, Select *s) {
  if (!eat(p, "WHERE"))
    return 1;
  do {
    if (s->nconds == CONDITIONS) {
      fail(p, "At most %d AND conditions.", CONDITIONS);
      return 0;
    }
    Condition *c = &s->conds[s->nconds++];
    if (!parse_ref(p, &c->ref) || !resolve(p, e, s, &c->ref))
      return 0;
    if (eat(p, "BETWEEN")) {
      c->op = 6;
      c->a = literal(p);
      expect(p, "AND");
      c->b = literal(p);
    } else if (eat(p, "STARTS")) {
      expect(p, "WITH");
      c->op = 7;
      c->a = literal(p);
    } else if (eat(p, "IS")) {
      c->op = eat(p, "NOT") ? 9 : 8;
      expect(p, "NULL");
    } else {
      if (eat(p, "="))
        c->op = 0;
      else if (eat(p, "!=") || eat(p, "<>"))
        c->op = 1;
      else if (eat(p, "<="))
        c->op = 3;
      else if (eat(p, "<"))
        c->op = 2;
      else if (eat(p, ">="))
        c->op = 5;
      else if (eat(p, ">"))
        c->op = 4;
      else {
        fail(p, "Unsupported comparison near '%s'.", peek(p));
        return 0;
      }
      c->a = literal(p);
    }
    DbxColumn *col = &e->db.tables[s->tables[c->ref.side]].cols[c->ref.col];
    if (c->op < 8) {
      if (c->a.type != DBX_NULL &&
          ((col->type == DBX_STRING) != (c->a.type == DBX_STRING)))
        fail(p, "Comparison type does not match %s.", col->name);
      if (c->op == 6 &&
          (c->b.type == DBX_NULL ||
           (col->type == DBX_STRING) != (c->b.type == DBX_STRING)))
        fail(p, "BETWEEN types do not match.");
      if (c->op == 7 && (col->type != DBX_STRING || c->a.type != DBX_STRING))
        fail(p, "STARTS WITH requires TEXT.");
    }
  } while (eat(p, "AND"));
  return !p->error[0];
}
static int matches(Condition *c, DbxVersion *v) {
  DbxValue value = v->values[c->ref.col];
  if (c->op == 8)
    return value.type == DBX_NULL;
  if (c->op == 9)
    return value.type != DBX_NULL;
  if (value.type == DBX_NULL || c->a.type == DBX_NULL)
    return 0;
  int cmp = dbx_compare(value, c->a);
  switch (c->op) {
  case 0:
    return cmp == 0;
  case 1:
    return cmp != 0;
  case 2:
    return cmp < 0;
  case 3:
    return cmp <= 0;
  case 4:
    return cmp > 0;
  case 5:
    return cmp >= 0;
  case 6:
    return cmp >= 0 && dbx_compare(value, c->b) <= 0;
  case 7:
    return strncmp(value.text, c->a.text, strlen(c->a.text)) == 0;
  default:
    return 0;
  }
}
static int row_matches(Select *s, int side, DbxVersion *r) {
  for (int i = 0; i < s->nconds; i++)
    if (s->conds[i].ref.side == side && !matches(&s->conds[i], r))
      return 0;
  return 1;
}
static int table_source(Parser *p, DbxEngine *e, Select *s, int side) {
  char n[DBX_NAME];
  if (!name(p, n))
    return 0;
  s->tables[side] = dbx_table_index(&e->db, n);
  if (s->tables[side] < 0) {
    fail(p, "Unknown table '%s'.", n);
    return 0;
  }
  snprintf(s->aliases[side], DBX_NAME, "%s", n);
  if (eat(p, "AS")) {
    if (!name(p, s->aliases[side]))
      return 0;
  } else if (p->pos < p->count && !is(p, "JOIN") && !is(p, "INNER") &&
             !is(p, "ON") && !is(p, "WHERE") && !is(p, "ORDER") &&
             !is(p, "LIMIT") && !is(p, "OFFSET") && !is(p, ";")) {
    if (!name(p, s->aliases[side]))
      return 0;
  }
  return 1;
}
static int parse_select(Parser *p, DbxEngine *e, Select *s) {
  s->limit = 1000;
  s->sides = 1;
  if (eat(p, "COUNT")) {
    expect(p, "(");
    expect(p, "*");
    expect(p, ")");
    s->count_star = 1;
  } else if (eat(p, "*"))
    s->star = 1;
  else {
    do {
      if (s->nprojections == DBX_RESULT_COLUMNS) {
        fail(p, "Too many projected columns.");
        return 0;
      }
      if (!parse_ref(p, &s->projections[s->nprojections++]))
        return 0;
    } while (eat(p, ","));
  }
  expect(p, "FROM");
  if (!table_source(p, e, s, 0))
    return 0;
  int inner = eat(p, "INNER");
  if (inner || is(p, "JOIN")) {
    expect(p, "JOIN");
    s->sides = 2;
    if (!table_source(p, e, s, 1))
      return 0;
    if (dbx_equal_name(s->aliases[0], s->aliases[1])) {
      fail(p, "JOIN requires distinct table names or aliases.");
      return 0;
    }
    expect(p, "ON");
    Ref a, b;
    if (!parse_ref(p, &a) || !resolve(p, e, s, &a))
      return 0;
    expect(p, "=");
    if (!parse_ref(p, &b) || !resolve(p, e, s, &b))
      return 0;
    if (a.side == b.side) {
      fail(p, "JOIN keys must belong to different sides.");
      return 0;
    }
    s->join_left = a.side == 0 ? a.col : b.col;
    s->join_right = a.side == 1 ? a.col : b.col;
    DbxType left = e->db.tables[s->tables[0]].cols[s->join_left].type,
            right = e->db.tables[s->tables[1]].cols[s->join_right].type;
    if ((left == DBX_STRING) != (right == DBX_STRING)) {
      fail(p, "JOIN key types are incompatible.");
      return 0;
    }
  }
  if (s->star) {
    for (int side = 0; side < s->sides; side++)
      for (int col = 0; col < e->db.tables[s->tables[side]].ncols; col++) {
        Ref *r = &s->projections[s->nprojections++];
        r->side = side;
        r->col = col;
        snprintf(r->name, DBX_NAME, "%s",
                 e->db.tables[s->tables[side]].cols[col].name);
      }
  } else
    for (int i = 0; i < s->nprojections; i++)
      if (!resolve(p, e, s, &s->projections[i]))
        return 0;
  if (!conditions(p, e, s))
    return 0;
  if (eat(p, "ORDER")) {
    expect(p, "BY");
    s->order = 1;
    if (!parse_ref(p, &s->order_ref) || !resolve(p, e, s, &s->order_ref))
      return 0;
    s->desc = eat(p, "DESC");
    if (!s->desc)
      eat(p, "ASC");
  }
  if (eat(p, "LIMIT"))
    s->limit = unsigned_integer(p, DBX_MAX_RESULT);
  if (eat(p, "OFFSET"))
    s->offset = unsigned_integer(p, 1000000);
  if (s->count_star && s->order)
    fail(p, "COUNT(*) does not support ORDER BY.");
  return finish(p);
}
static int pair_add(Pairs *p, size_t a, size_t b) {
  if (p->count >= 1000000)
    return 0;
  if (p->count == p->capacity) {
    size_t cap = p->capacity ? p->capacity * 2 : 32;
    Pair *items = realloc(p->items, cap * sizeof *items);
    if (!items)
      return 0;
    p->items = items;
    p->capacity = cap;
  }
  p->items[p->count++] = (Pair){a, b};
  return 1;
}
static int id_compare(const void *a, const void *b) {
  size_t x = *(const size_t *)a, y = *(const size_t *)b;
  return (x > y) - (x < y);
}
static double estimate_condition(Condition *c, DbxVersion *rows, size_t n) {
  if (!n)
    return 0;
  size_t nulls = 0;
  double lo = DBL_MAX, hi = -DBL_MAX;
  for (size_t i = 0; i < n; i++) {
    DbxValue v = rows[i].values[c->ref.col];
    if (v.type == DBX_NULL)
      nulls++;
    else if (v.type != DBX_STRING) {
      if (v.number < lo)
        lo = v.number;
      if (v.number > hi)
        hi = v.number;
    }
  }
  double live = (double)(n - nulls);
  if (c->op == 8)
    return (double)nulls;
  if (c->op == 9)
    return live;
  if (c->op == 0)
    return fmax(1.0, sqrt(live));
  if (c->op == 1)
    return live * .9;
  if (c->op == 7)
    return live * .15;
  if (lo > hi || c->a.type == DBX_STRING)
    return live * .3;
  double range = hi - lo + 1.0, fraction = .5;
  if (c->op == 6)
    fraction = (c->b.number - c->a.number + 1.0) / range;
  else if (c->op == 2 || c->op == 3)
    fraction = (c->a.number - lo) / range;
  else if (c->op == 4 || c->op == 5)
    fraction = (hi - c->a.number) / range;
  return live * fmax(0.0, fmin(1.0, fraction));
}
static int filter_side(DbxEngine *e, Select *s, int side, DbxVersion *rows,
                       size_t n, const char *strategy, DbxIds *out,
                       DbxResult *r, double *estimated, char *path,
                       size_t pathcap, double *preparation) {
  int chosen = -1, kind = 0;
  double best = (double)n;
  *estimated = (double)n;
  snprintf(path, pathcap, "Linear scan");
  for (int i = 0; i < s->nconds; i++) {
    Condition *c = &s->conds[i];
    if (c->ref.side != side)
      continue;
    double estimate = estimate_condition(c, rows, n);
    if (c->ref.col == e->db.tables[s->tables[side]].pk && c->op == 0)
      estimate = n ? 1 : 0;
    *estimated = fmin(*estimated, estimate);
    if (!strcmp(strategy, "linear"))
      continue;
    int candidate = c->op == 0   ? 1
                    : c->op == 7 ? 3
                    : ((c->op == 6 || c->op == 2 || c->op == 3 || c->op == 4 ||
                        c->op == 5) &&
                       c->a.type != DBX_STRING)
                        ? 2
                        : 0;
    double cost = candidate == 1   ? 2.0 + estimate
                  : candidate == 3 ? strlen(c->a.text) + estimate
                                   : log2((double)n + 1.0) + estimate;
    if (candidate && cost < best) {
      best = cost;
      chosen = i;
      kind = candidate;
    }
  }
  DbxIds candidates = {0};
  if (chosen >= 0) {
    Condition *c = &s->conds[chosen];
    DbxColumn *col = &e->db.tables[s->tables[side]].cols[c->ref.col];
    double start = dbx_clock_ms();
    DbxIndex *x = dbx_index_build(rows, n, c->ref.col, col->type);
    *preparation += dbx_clock_ms() - start;
    if (!x)
      return 0;
    int ok = 1;
    if (kind == 1) {
      ok = dbx_index_equal(x, c->a, &candidates);
      snprintf(path, pathcap, "Bloom Filter -> Hash Table");
    } else if (kind == 3) {
      ok = dbx_index_prefix(x, c->a.text, &candidates);
      snprintf(path, pathcap, "Trie prefix index");
    } else {
      double lo = -DBL_MAX, hi = DBL_MAX;
      if (c->op == 6) {
        lo = c->a.number;
        hi = c->b.number;
      } else if (c->op == 2 || c->op == 3)
        hi = c->a.number;
      else
        lo = c->a.number;
      int skip = !strcmp(strategy, "skip");
      ok = dbx_index_range(x, lo, hi, skip, &candidates);
      snprintf(path, pathcap, "%s range index", skip ? "Skip List" : "B+ Tree");
    }
    dbx_index_free(x);
    if (!ok) {
      dbx_ids_free(&candidates);
      return 0;
    }
  } else
    for (size_t i = 0; i < n; i++)
      if (!dbx_ids_add(&candidates, i)) {
        dbx_ids_free(&candidates);
        return 0;
      }
  if (candidates.count > 1)
    qsort(candidates.items, candidates.count, sizeof(size_t), id_compare);
  for (size_t i = 0; i < candidates.count; i++) {
    r->examined++;
    if (row_matches(s, side, &rows[candidates.items[i]]) &&
        !dbx_ids_add(out, candidates.items[i])) {
      dbx_ids_free(&candidates);
      return 0;
    }
  }
  dbx_ids_free(&candidates);
  return 1;
}
static DbxValue sort_value(Pair p, Ref ref, DbxVersion *left,
                           DbxVersion *right) {
  return ref.side == 0 ? left[p.left].values[ref.col]
                       : right[p.right].values[ref.col];
}
static void merge_sort(Pair *p, Pair *temp, size_t lo, size_t hi, Ref ref,
                       int desc, DbxVersion *l, DbxVersion *r) {
  if (hi - lo < 2)
    return;
  size_t mid = lo + (hi - lo) / 2;
  merge_sort(p, temp, lo, mid, ref, desc, l, r);
  merge_sort(p, temp, mid, hi, ref, desc, l, r);
  size_t a = lo, b = mid, n = lo;
  while (a < mid && b < hi) {
    int cmp =
        dbx_compare(sort_value(p[a], ref, l, r), sort_value(p[b], ref, l, r));
    if (desc)
      cmp = -cmp;
    temp[n++] = cmp <= 0 ? p[a++] : p[b++];
  }
  while (a < mid)
    temp[n++] = p[a++];
  while (b < hi)
    temp[n++] = p[b++];
  memcpy(p + lo, temp + lo, (hi - lo) * sizeof *p);
}
static int run_select(DbxEngine *e, int tx, Select *s, const char *strategy,
                      DbxResult *r) {
  DbxVersion *rows[2] = {0};
  size_t counts[2] = {0};
  DbxIds ids[2] = {{0}};
  char paths[2][80] = {{0}};
  double estimates[2] = {0}, prep = 0;
  Pairs pairs = {0};
  int ok = 0;
  for (int side = 0; side < s->sides; side++) {
    if (!dbx_view(e, tx, s->tables[side], &rows[side], &counts[side]))
      goto done;
  }
  /* Estimates are gathered independently from actual execution counts. */
  for (int side = 0; side < s->sides; side++)
    if (!filter_side(e, s, side, rows[side], counts[side], strategy, &ids[side],
                     r, &estimates[side], paths[side], sizeof paths[side],
                     &prep))
      goto done;
  double nested_cost = estimates[0] * estimates[1],
         hash_cost = estimates[0] + estimates[1] +
                     1.6 * fmin(estimates[0], estimates[1]) + 4;
  r->plan_sides = s->sides;
  r->sorted = s->order;
  for (int side = 0; side < s->sides; side++) {
    r->input_rows[side] = counts[side];
    r->filtered_rows[side] = ids[side].count;
    r->estimated_inputs[side] = estimates[side];
  }
  int hash =
      s->sides == 2 && (strcmp(strategy, "nested") &&
                        (!strcmp(strategy, "hash") || hash_cost < nested_cost));
  snprintf(r->algorithm, sizeof r->algorithm, "%.63s",
           s->sides == 1 ? paths[0]
           : hash        ? "Hash JOIN"
                         : "Nested-loop JOIN");
  r->estimated_cost = s->sides == 1 ? estimates[0] + log2((double)counts[0] + 1)
                      : hash        ? hash_cost
                                    : nested_cost;
  r->estimated_rows =
      s->sides == 1 ? estimates[0] : fmax(estimates[0], estimates[1]);
  if (s->sides == 1) {
    for (size_t i = 0; i < ids[0].count; i++)
      if (!pair_add(&pairs, ids[0].items[i], 0))
        goto done;
  } else if (!hash) {
    for (size_t i = 0; i < ids[0].count; i++)
      for (size_t j = 0; j < ids[1].count; j++) {
        DbxValue a = rows[0][ids[0].items[i]].values[s->join_left],
                 b = rows[1][ids[1].items[j]].values[s->join_right];
        r->comparisons++;
        if (a.type != DBX_NULL && b.type != DBX_NULL && !dbx_compare(a, b) &&
            !pair_add(&pairs, ids[0].items[i], ids[1].items[j]))
          goto done;
      }
  } else {
    int build = ids[0].count < ids[1].count ? 0 : 1, probe = 1 - build;
    int columns[2] = {s->join_left, s->join_right};
    size_t buckets = 16;
    while (buckets < ids[build].count * 2)
      buckets *= 2;
    int *heads = dbx_alloc(buckets, sizeof(int)),
        *next = dbx_alloc(ids[build].count, sizeof(int));
    if (!heads || !next) {
      free(heads);
      free(next);
      goto done;
    }
    for (size_t i = 0; i < buckets; i++)
      heads[i] = -1;
    for (size_t i = 0; i < ids[build].count; i++) {
      DbxValue v = rows[build][ids[build].items[i]].values[columns[build]];
      size_t bucket = dbx_hash_value(v) % buckets;
      next[i] = heads[bucket];
      heads[bucket] = (int)i;
    }
    int failed = 0;
    for (size_t i = 0; i < ids[probe].count && !failed; i++) {
      DbxValue v = rows[probe][ids[probe].items[i]].values[columns[probe]];
      if (v.type == DBX_NULL)
        continue;
      r->hash_probes++;
      for (int j = heads[dbx_hash_value(v) % buckets]; j >= 0; j = next[j]) {
        DbxValue b = rows[build][ids[build].items[j]].values[columns[build]];
        r->comparisons++;
        if (b.type != DBX_NULL && !dbx_compare(v, b)) {
          size_t left = build == 0 ? ids[build].items[j] : ids[probe].items[i],
                 right = build == 1 ? ids[build].items[j] : ids[probe].items[i];
          if (!pair_add(&pairs, left, right)) {
            failed = 1;
            break;
          }
        }
      }
    }
    free(heads);
    free(next);
    if (failed)
      goto done;
  }
  r->matched = pairs.count;
  if (s->order && pairs.count) {
    Pair *temp = dbx_alloc(pairs.count, sizeof *temp);
    if (!temp)
      goto done;
    merge_sort(pairs.items, temp, 0, pairs.count, s->order_ref, s->desc,
               rows[0], rows[1]);
    free(temp);
  }
  r->ncols = s->count_star ? 1 : s->nprojections;
  if (s->count_star)
    snprintf(r->columns[0], sizeof r->columns[0], "COUNT(*)");
  else
    for (int c = 0; c < s->nprojections; c++) {
      Ref ref = s->projections[c];
      if (s->sides == 2)
        snprintf(r->columns[c], sizeof r->columns[c], "%s.%s",
                 s->aliases[ref.side],
                 e->db.tables[s->tables[ref.side]].cols[ref.col].name);
      else
        snprintf(r->columns[c], sizeof r->columns[c], "%s", ref.name);
    }
  size_t total = s->count_star ? 1 : pairs.count;
  size_t start = (size_t)s->offset;
  if (start > total)
    start = total;
  r->count = total - start;
  if (r->count > (size_t)s->limit)
    r->count = (size_t)s->limit;
  r->rows = dbx_alloc(r->count * (size_t)r->ncols, sizeof(DbxValue));
  if (!r->rows)
    goto done;
  if (!s->count_star && r->count && !pairs.items)
    goto done;
  for (size_t i = 0; i < r->count; i++) {
    if (s->count_star)
      r->rows[i] = dbx_int((double)pairs.count);
    else
      for (int c = 0; c < r->ncols; c++) {
        Ref ref = s->projections[c];
        Pair pair = pairs.items[start + i];
        r->rows[i * (size_t)r->ncols + c] =
            rows[ref.side][ref.side ? pair.right : pair.left].values[ref.col];
      }
  }
  snprintf(
      r->plan, sizeof r->plan,
      "%s\n  Project%s -> %zu matched rows; %zu returned\n  %s%s\n  Left: %s | "
      "snapshot rows %zu | estimated after filter %.1f | actual %zu\n%s  "
      "Actual candidates examined: %llu | key comparisons: %llu | hash probes: "
      "%llu\n  Estimated candidate/join work: %.1f units | estimated output "
      "%.1f rows\n  MVCC materialization precedes access paths. Index "
      "preparation: %.3f ms\n  Estimates use PK uniqueness / numeric min-max / "
      "heuristic selectivity; JOIN cardinality assumes broad overlap.\n  Cost "
      "excludes common materialization, per-query filter index build, "
      "projection and sorting; not a calibrated latency prediction.\n",
      s->explain ? "EXPLAIN ANALYZE (execution measured)" : "EXECUTION PLAN",
      s->order ? " / stable merge sort" : "", pairs.count, r->count,
      r->algorithm,
      s->sides == 2 ? "; single-table predicates pushed below JOIN" : "",
      paths[0], counts[0], estimates[0], ids[0].count,
      s->sides == 2 ? "  Right filter shown below.\n" : "",
      (unsigned long long)r->examined, (unsigned long long)r->comparisons,
      (unsigned long long)r->hash_probes, r->estimated_cost, r->estimated_rows,
      prep);
  if (s->sides == 2) {
    size_t used = strlen(r->plan);
    snprintf(r->plan + used, sizeof r->plan - used,
             "  Right: %s | snapshot rows %zu | estimated after filter %.1f | "
             "actual %zu\n  Alternative estimates: nested %.1f; hash %.1f. "
             "Hash builds the smaller filtered side.\n",
             paths[1], counts[1], estimates[1], ids[1].count, nested_cost,
             hash_cost);
  }
  if (s->explain &&
      !s->analyze) { /* EXPLAIN is currently inspection with execution; reject
                        misleading labeling at parser. */
  }
  r->ok = 1;
  ok = 1;
done:
  for (int side = 0; side < 2; side++) {
    free(rows[side]);
    dbx_ids_free(&ids[side]);
  }
  free(pairs.items);
  if (!ok && !r->error[0])
    snprintf(r->error, sizeof r->error,
             "Query exceeded memory or the 1,000,000 intermediate-pair limit.");
  return ok;
}
static int create_table(Parser *p, DbxEngine *e, int tx, DbxResult *r) {
  if (tx) {
    fail(p, "Schema changes use autocommit; commit/rollback the current "
            "transaction first.");
    return 0;
  }
  expect(p, "TABLE");
  DbxTable table = {0};
  if (!name(p, table.name))
    return 0;
  if (dbx_table_index(&e->db, table.name) >= 0 || e->db.ntables == DBX_TABLES) {
    fail(p, "Table already exists or catalog is full.");
    return 0;
  }
  expect(p, "(");
  int primary = 0;
  do {
    if (table.ncols == DBX_COLUMNS) {
      fail(p, "At most %d columns.", DBX_COLUMNS);
      return 0;
    }
    DbxColumn *c = &table.cols[table.ncols];
    if (!name(p, c->name))
      return 0;
    for (int i = 0; i < table.ncols; i++)
      if (dbx_equal_name(table.cols[i].name, c->name))
        fail(p, "Duplicate column name.");
    if (eat(p, "INT") || eat(p, "INTEGER"))
      c->type = DBX_INT;
    else if (eat(p, "REAL"))
      c->type = DBX_REAL;
    else if (eat(p, "TEXT"))
      c->type = DBX_STRING;
    else {
      fail(p, "Types are INT, REAL, TEXT.");
      return 0;
    }
    int keep = 1;
    while (keep) {
      if (eat(p, "PRIMARY")) {
        expect(p, "KEY");
        if (c->primary || c->type == DBX_REAL) {
          fail(p, "Invalid primary key.");
          return 0;
        }
        c->primary = c->not_null = 1;
        table.pk = table.ncols;
        primary++;
      } else if (eat(p, "NOT")) {
        expect(p, "NULL");
        c->not_null = 1;
      } else
        keep = 0;
    }
    table.ncols++;
  } while (eat(p, ","));
  expect(p, ")");
  if (primary != 1)
    fail(p, "Exactly one INT or TEXT primary key is required.");
  if (!finish(p))
    return 0;
  DbxDatabase next;
  if (!dbx_database_clone(&e->db, &next)) {
    fail(p, "Out of memory.");
    return 0;
  }
  next.tables[next.ntables++] = table;
  if (!dbx_publish(e, &next)) {
    fail(p, "%s", e->error);
    dbx_database_free(&next);
    return 0;
  }
  r->ok = 1;
  snprintf(r->message, sizeof r->message, "Created table %s.", table.name);
  return 1;
}
static int mutate(Parser *p, DbxEngine *e, int tx, const char *command,
                  DbxResult *r) {
  char table_name[DBX_NAME];
  if (!strcmp(command, "INSERT"))
    expect(p, "INTO");
  if (!strcmp(command, "DELETE"))
    expect(p, "FROM");
  if (!name(p, table_name))
    return 0;
  int ti = dbx_table_index(&e->db, table_name);
  if (ti < 0) {
    fail(p, "Unknown table '%s'.", table_name);
    return 0;
  }
  DbxTable *t = &e->db.tables[ti];
  DbxVersion *view = NULL;
  size_t count = 0;
  if (!dbx_view(e, tx, ti, &view, &count)) {
    fail(p, "%s", e->error);
    return 0;
  }
  int active = tx ? tx : dbx_begin(e);
  DbxTransaction *tr = dbx_transaction(e, active);
  if (!tr) {
    free(view);
    fail(p, "%s", e->error);
    return 0;
  } /* Statement savepoint: errors preserve earlier writes in an explicit
       transaction. */
  size_t before = tr->count;
  DbxWrite *backup = dbx_alloc(before, sizeof *backup);
  if (!backup) {
    free(view);
    if (!tx)
      dbx_rollback(e, active);
    fail(p, "Out of memory.");
    return 0;
  }
  if (before)
    memcpy(backup, tr->writes, before * sizeof *backup);
  int affected = 0;
  if (!strcmp(command, "INSERT")) {
    int columns[DBX_COLUMNS], ncols = t->ncols;
    for (int c = 0; c < ncols; c++)
      columns[c] = c;
    if (eat(p, "(")) {
      ncols = 0;
      do {
        char n[DBX_NAME];
        if (!name(p, n))
          break;
        int col = dbx_column_index(t, n);
        if (col < 0 || ncols == DBX_COLUMNS) {
          fail(p, "Unknown or excess INSERT column.");
          break;
        }
        for (int j = 0; j < ncols; j++)
          if (columns[j] == col)
            fail(p, "Duplicate INSERT column.");
        columns[ncols++] = col;
      } while (eat(p, ","));
      expect(p, ")");
    }
    expect(p, "VALUES");
    do {
      DbxVersion row = {0};
      row.id = e->next_id++;
      expect(p, "(");
      for (int c = 0; c < ncols; c++) {
        row.values[columns[c]] = literal(p);
        if (c < ncols - 1)
          expect(p, ",");
      }
      expect(p, ")");
      if (!dbx_validate(t, row.values, p->error, sizeof p->error) ||
          p->error[0])
        break; /* Check against visible rows and this statement's earlier
                  inserts. */
      for (size_t i = 0; i < count; i++)
        if (!dbx_compare(view[i].values[t->pk], row.values[t->pk]))
          fail(p, "Duplicate primary key.");
      for (size_t i = before; i < tr->count; i++)
        if (tr->writes[i].table == ti && tr->writes[i].kind != 3 &&
            !dbx_compare(tr->writes[i].values[t->pk], row.values[t->pk]))
          fail(p, "Duplicate primary key in INSERT.");
      if (p->error[0])
        break;
      if (count + (size_t)affected >= DBX_MAX_ROWS ||
          !dbx_stage(e, active, ti, 1, &row, row.values)) {
        fail(p, "Row limit or allocation failure.");
        break;
      }
      affected++;
    } while (eat(p, ","));
  } else {
    Select selection = {0};
    selection.sides = 1;
    selection.tables[0] = ti;
    snprintf(selection.aliases[0], DBX_NAME, "%s", t->name);
    int assign[DBX_COLUMNS], nassign = 0;
    DbxValue values[DBX_COLUMNS];
    if (!strcmp(command, "UPDATE")) {
      expect(p, "SET");
      do {
        char n[DBX_NAME];
        if (!name(p, n))
          break;
        int col = dbx_column_index(t, n);
        if (col < 0 || nassign == DBX_COLUMNS) {
          fail(p, "Unknown or excess UPDATE column.");
          break;
        }
        for (int j = 0; j < nassign; j++)
          if (assign[j] == col)
            fail(p, "Duplicate UPDATE assignment.");
        expect(p, "=");
        assign[nassign] = col;
        values[nassign++] = literal(p);
      } while (eat(p, ","));
    }
    conditions(p, e, &selection);
    if (finish(p))
      for (size_t i = 0; i < count; i++)
        if (row_matches(&selection, 0, &view[i])) {
          DbxValue row[DBX_COLUMNS];
          memcpy(row, view[i].values, sizeof row);
          for (int j = 0; j < nassign; j++)
            row[assign[j]] = values[j];
          if (!dbx_validate(t, row, p->error, sizeof p->error))
            break;
          if (!dbx_stage(e, active, ti, !strcmp(command, "DELETE") ? 3 : 2,
                         &view[i], row)) {
            fail(p, "Out of memory.");
            break;
          }
          affected++;
        }
  }
  finish(p);
  if (!p->error[0]) { /* Ensure the statement itself is atomic, including
                         primary-key changes. */
    DbxVersion *after = NULL;
    size_t n = 0;
    if (!dbx_view(e, active, ti, &after, &n))
      fail(p, "Out of memory.");
    else {
      DbxIndex *index = dbx_index_build(after, n, t->pk, t->cols[t->pk].type);
      if (!index)
        fail(p, "Out of memory.");
      else {
        for (size_t i = 0; i < n; i++) {
          DbxIds ids = {0};
          if (!dbx_index_equal(index, after[i].values[t->pk], &ids) ||
              ids.count != 1)
            fail(p, "Duplicate primary key; statement rolled back.");
          dbx_ids_free(&ids);
          if (p->error[0])
            break;
        }
        dbx_index_free(index);
      }
      free(after);
    }
  }
  if (p->error[0]) {
    if (before)
      memcpy(tr->writes, backup, before * sizeof *backup);
    tr->count = before;
    if (!tx)
      dbx_rollback(e, active);
  } else if (!tx && !dbx_commit(e, active)) {
    fail(p, "%s", e->error);
    dbx_rollback(e, active);
  } else {
    r->ok = 1;
    r->affected = affected;
    snprintf(r->message, sizeof r->message, "%d row(s) %s. %s", affected,
             !strcmp(command, "INSERT")   ? "inserted"
             : !strcmp(command, "UPDATE") ? "updated"
                                          : "deleted",
             tx ? "Staged in transaction; COMMIT to persist."
                : "Committed durably to WAL.");
  }
  free(backup);
  free(view);
  return r->ok;
}
static int result_copy(DbxResult *out, const DbxResult *source) {
  *out = *source;
  out->rows = NULL;
  size_t n = source->count * (size_t)source->ncols;
  if (n) {
    out->rows = dbx_alloc(n, sizeof(DbxValue));
    if (!out->rows) {
      memset(out, 0, sizeof *out);
      return 0;
    }
    memcpy(out->rows, source->rows, n * sizeof(DbxValue));
  }
  return 1;
}
void dbx_execute(DbxEngine *e, int tx, const char *sql, const char *strategy,
                 DbxResult *r) {
  memset(r, 0, sizeof *r);
  double start = dbx_clock_ms();
  e->queries++;
  Parser *p = dbx_alloc(1, sizeof *p);
  if (!p) {
    snprintf(r->error, sizeof r->error, "Out of memory.");
    return;
  }
  if (e->poisoned) {
    fail(p, "Reopen DBX after the uncertain storage outcome.");
    goto done;
  }
  if (tx && !dbx_transaction(e, tx)) {
    fail(p, "Transaction is not active.");
    goto done;
  }
  if (!strategy)
    strategy = "auto";
  if (strcmp(strategy, "auto") && strcmp(strategy, "linear") &&
      strcmp(strategy, "skip") && strcmp(strategy, "nested") &&
      strcmp(strategy, "hash")) {
    fail(p, "Strategies: auto, linear, skip, nested, hash.");
    goto done;
  }
  if (!tokenize(p, sql))
    goto done;
  int explain = eat(p, "EXPLAIN"), analyze = 0;
  if (explain) {
    analyze = eat(p, "ANALYZE");
    if (!analyze) {
      fail(p, "Use EXPLAIN ANALYZE: this educational planner measures actual "
              "execution.");
      goto done;
    }
  }
  if (eat(p, "SELECT")) {
    Select s = {0};
    s.explain = explain;
    s.analyze = analyze;
    if (!parse_select(p, e, &s))
      goto done;
    int cacheable = !tx && !explain && !strcmp(strategy, "auto");
    if (cacheable)
      for (int i = 0; i < 24; i++)
        if (e->cache[i].valid && !strcmp(e->cache[i].sql, sql)) {
          if (!result_copy(r, &e->cache[i].result)) {
            fail(p, "Out of memory.");
            goto done;
          }
          e->cache_hits++;
          r->cache_hit = 1;
          e->cache[i].used = ++e->cache_clock;
          snprintf(r->message, sizeof r->message,
                   "LRU result cache hit; engine work was not repeated.");
          goto done;
        }
    if (cacheable)
      e->cache_misses++;
    run_select(e, tx, &s, strategy, r);
    if (cacheable && r->ok) {
      int victim = 0;
      for (int i = 0; i < 24; i++) {
        if (!e->cache[i].valid) {
          victim = i;
          break;
        }
        if (e->cache[i].used < e->cache[victim].used)
          victim = i;
      }
      DbxCacheEntry *c = &e->cache[victim];
      if (c->valid)
        e->cache_evictions++;
      dbx_result_free(&c->result);
      c->valid = result_copy(&c->result, r);
      if (c->valid) {
        snprintf(c->sql, sizeof c->sql, "%s", sql);
        c->used = ++e->cache_clock;
      }
    }
  } else if (explain)
    fail(p, "EXPLAIN ANALYZE supports SELECT only.");
  else if (eat(p, "CREATE"))
    create_table(p, e, tx, r);
  else if (eat(p, "INSERT"))
    mutate(p, e, tx, "INSERT", r);
  else if (eat(p, "UPDATE"))
    mutate(p, e, tx, "UPDATE", r);
  else if (eat(p, "DELETE"))
    mutate(p, e, tx, "DELETE", r);
  else if (eat(p, "BEGIN")) {
    eat(p, "TRANSACTION");
    if (finish(p)) {
      if (tx)
        fail(p, "Nested transactions are not supported.");
      else {
        int id = dbx_begin(e);
        if (!id)
          fail(p, "%s", e->error);
        else {
          r->ok = 1;
          r->affected = id;
          r->transaction_id = id;
          snprintf(r->message, sizeof r->message,
                   "Transaction %d started at snapshot %llu.", id,
                   (unsigned long long)e->db.revision);
        }
      }
    }
  } else if (eat(p, "COMMIT") || eat(p, "ROLLBACK")) {
    int commit = dbx_equal_name(p->tokens[p->pos - 1].text, "COMMIT");
    if (finish(p)) {
      if (!tx)
        fail(p, "No transaction selected. BEGIN first.");
      else if (commit ? dbx_commit(e, tx) : dbx_rollback(e, tx)) {
        r->ok = 1;
        snprintf(r->message, sizeof r->message, "Transaction %d %s.", tx,
                 commit ? "committed" : "rolled back");
      } else
        fail(p, "%s", e->error);
    }
  } else
    fail(p, "Supported: CREATE TABLE, INSERT, SELECT, INNER JOIN, UPDATE, "
            "DELETE, BEGIN, COMMIT, ROLLBACK, EXPLAIN ANALYZE.");
done:
  if (p->error[0]) {
    r->ok = 0;
    snprintf(r->error, sizeof r->error, "%s", p->error);
  }
  r->elapsed_ms = dbx_clock_ms() - start;
  free(p);
}
