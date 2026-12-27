#include "json.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static Json *node(JType t) {
  Json *v = calloc(1, sizeof *v);
  if (v)
    v->type = t;
  return v;
}
static char *copy(const char *s) {
  size_t n = strlen(s) + 1;
  char *p = malloc(n);
  if (p)
    memcpy(p, s, n);
  return p;
}
Json *j_obj(void) { return node(J_OBJECT); }
Json *j_arr(void) { return node(J_ARRAY); }
Json *j_null(void) { return node(J_NULL); }
Json *j_num(double n) {
  Json *v = node(J_NUMBER);
  if (v)
    v->number = n;
  return v;
}
Json *j_bool(int n) {
  Json *v = node(J_BOOL);
  if (v)
    v->number = !!n;
  return v;
}
Json *j_str(const char *s) {
  Json *v = node(J_STRING);
  if (v) {
    v->string = copy(s ? s : "");
    if (!v->string) {
      free(v);
      return NULL;
    }
  }
  return v;
}
void j_free(Json *v) {
  if (!v)
    return;
  for (size_t i = 0; i < v->count; i++) {
    j_free(v->items[i]);
    if (v->keys)
      free(v->keys[i]);
  }
  free(v->items);
  free(v->keys);
  free(v->string);
  free(v);
}
static int reserve(Json *v) {
  if (v->count < v->capacity)
    return 1;
  size_t cap = v->capacity ? v->capacity * 2 : 8;
  Json **items = realloc(v->items, cap * sizeof *items);
  if (!items)
    return 0;
  v->items = items;
  if (v->type == J_OBJECT) {
    char **keys = realloc(v->keys, cap * sizeof *keys);
    if (!keys)
      return 0;
    v->keys = keys;
  }
  v->capacity = cap;
  return 1;
}
int j_add(Json *v, Json *item) {
  if (!v || v->type != J_ARRAY || !item || !reserve(v)) {
    j_free(item);
    return 0;
  }
  v->items[v->count++] = item;
  return 1;
}
int j_set(Json *v, const char *key, Json *item) {
  if (!v || v->type != J_OBJECT || !item) {
    j_free(item);
    return 0;
  }
  for (size_t i = 0; i < v->count; i++)
    if (!strcmp(v->keys[i], key)) {
      j_free(v->items[i]);
      v->items[i] = item;
      return 1;
    }
  if (!reserve(v)) {
    j_free(item);
    return 0;
  }
  char *k = copy(key);
  if (!k) {
    j_free(item);
    return 0;
  }
  v->keys[v->count] = k;
  v->items[v->count++] = item;
  return 1;
}
Json *j_get(const Json *v, const char *k) {
  if (v && v->type == J_OBJECT)
    for (size_t i = 0; i < v->count; i++)
      if (!strcmp(v->keys[i], k))
        return v->items[i];
  return NULL;
}
const char *j_text(const Json *v, const char *k, const char *f) {
  Json *x = j_get(v, k);
  return x && x->type == J_STRING ? x->string : f;
}
double j_number(const Json *v, const char *k, double f) {
  Json *x = j_get(v, k);
  return x && x->type == J_NUMBER ? x->number : f;
}
int j_truth(const Json *v, const char *k, int f) {
  Json *x = j_get(v, k);
  return x && x->type == J_BOOL ? x->number != 0 : f;
}
typedef struct {
  char *data;
  size_t n, cap;
  int ok;
} Text;
static void add(Text *t, const char *s, size_t n) {
  if (!t->ok)
    return;
  if (n > 64u * 1024u * 1024u || t->n > 64u * 1024u * 1024u - n) {
    t->ok = 0;
    return;
  }
  if (t->n + n + 1 > t->cap) {
    size_t cap = t->cap ? t->cap * 2 : 256;
    while (cap < t->n + n + 1)
      cap *= 2;
    char *p = realloc(t->data, cap);
    if (!p) {
      t->ok = 0;
      return;
    }
    t->data = p;
    t->cap = cap;
  }
  memcpy(t->data + t->n, s, n);
  t->n += n;
  t->data[t->n] = 0;
}
static void chr(Text *t, char c) { add(t, &c, 1); }
static void quoted(Text *t, const char *s) {
  chr(t, '"');
  for (; *s; s++) {
    unsigned char c = (unsigned char)*s;
    switch (c) {
    case '"':
      add(t, "\\\"", 2);
      break;
    case '\\':
      add(t, "\\\\", 2);
      break;
    case '\n':
      add(t, "\\n", 2);
      break;
    case '\r':
      add(t, "\\r", 2);
      break;
    case '\t':
      add(t, "\\t", 2);
      break;
    default:
      if (c < 32) {
        char b[7];
        snprintf(b, sizeof b, "\\u%04x", c);
        add(t, b, 6);
      } else
        chr(t, (char)c);
    }
  }
  chr(t, '"');
}
static void dump(Text *t, const Json *v) {
  if (!v) {
    add(t, "null", 4);
    return;
  }
  switch (v->type) {
  case J_NULL:
    add(t, "null", 4);
    break;
  case J_BOOL:
    add(t, v->number ? "true" : "false", v->number ? 4 : 5);
    break;
  case J_NUMBER: {
    char b[48];
    if (!isfinite(v->number)) {
      add(t, "null", 4);
      break;
    }
    snprintf(b, sizeof b, "%.17g", v->number);
    add(t, b, strlen(b));
    break;
  }
  case J_STRING:
    quoted(t, v->string);
    break;
  case J_ARRAY:
  case J_OBJECT:
    chr(t, v->type == J_ARRAY ? '[' : '{');
    for (size_t i = 0; i < v->count; i++) {
      if (i)
        chr(t, ',');
      if (v->type == J_OBJECT) {
        quoted(t, v->keys[i]);
        chr(t, ':');
      }
      dump(t, v->items[i]);
    }
    chr(t, v->type == J_ARRAY ? ']' : '}');
    break;
  }
}
char *j_dump(const Json *v) {
  Text t = {0};
  t.ok = 1;
  dump(&t, v);
  if (!t.ok) {
    free(t.data);
    return NULL;
  }
  return t.data;
}
typedef struct {
  const char *p;
  char *err;
  size_t cap, nodes;
} Parse;
static void error(Parse *p, const char *s) {
  if (!p->err[0])
    snprintf(p->err, p->cap, "%s", s);
}
static void ws(Parse *p) {
  while (isspace((unsigned char)*p->p))
    p->p++;
}
static unsigned hex(Parse *p) {
  unsigned n = 0;
  for (int i = 0; i < 4; i++) {
    char c = *p->p;
    if (!isxdigit((unsigned char)c)) {
      error(p, "Invalid Unicode escape.");
      return 0;
    }
    p->p++;
    n = n * 16 + (unsigned)(isdigit((unsigned char)c)
                                ? c - '0'
                                : tolower((unsigned char)c) - 'a' + 10);
  }
  return n;
}
static char *string(Parse *p) {
  Text t = {0};
  t.ok = 1;
  if (*p->p++ != '"')
    return NULL;
  while (*p->p && *p->p != '"') {
    unsigned char c = (unsigned char)*p->p++;
    if (c < 32) {
      error(p, "Control character in JSON string.");
      break;
    }
    if (c == '\\') {
      if (!*p->p) {
        error(p, "Unterminated escape.");
        break;
      }
      c = (unsigned char)*p->p++;
      switch (c) {
      case '"':
      case '\\':
      case '/':
        chr(&t, (char)c);
        break;
      case 'b':
        chr(&t, '\b');
        break;
      case 'f':
        chr(&t, '\f');
        break;
      case 'n':
        chr(&t, '\n');
        break;
      case 'r':
        chr(&t, '\r');
        break;
      case 't':
        chr(&t, '\t');
        break;
      case 'u': {
        unsigned code = hex(p);
        if (code >= 0xd800 && code <= 0xdbff) {
          if (strncmp(p->p, "\\u", 2)) {
            error(p, "Missing low surrogate.");
            break;
          }
          p->p += 2;
          unsigned low = hex(p);
          if (low < 0xdc00 || low > 0xdfff) {
            error(p, "Invalid low surrogate.");
            break;
          }
          code = 0x10000 + ((code - 0xd800) << 10) + (low - 0xdc00);
        } else if (code >= 0xdc00 && code <= 0xdfff)
          error(p, "Unexpected low surrogate.");
        if (!code) {
          error(p, "NUL characters are not supported in SQL strings.");
          break;
        }
        if (code < 0x80)
          chr(&t, (char)code);
        else if (code < 0x800) {
          chr(&t, (char)(0xc0 | (code >> 6)));
          chr(&t, (char)(0x80 | (code & 63)));
        } else if (code < 0x10000) {
          chr(&t, (char)(0xe0 | (code >> 12)));
          chr(&t, (char)(0x80 | ((code >> 6) & 63)));
          chr(&t, (char)(0x80 | (code & 63)));
        } else {
          chr(&t, (char)(0xf0 | (code >> 18)));
          chr(&t, (char)(0x80 | ((code >> 12) & 63)));
          chr(&t, (char)(0x80 | ((code >> 6) & 63)));
          chr(&t, (char)(0x80 | (code & 63)));
        }
        break;
      }
      default:
        error(p, "Invalid JSON escape.");
        break;
      }
    } else
      chr(&t, (char)c);
    if (p->err[0])
      break;
  }
  if (*p->p != '"')
    error(p, "Unterminated JSON string.");
  else
    p->p++;
  if (!t.ok)
    error(p, "JSON allocation failed.");
  if (p->err[0]) {
    free(t.data);
    return NULL;
  }
  if (!t.data)
    return copy("");
  return t.data;
}
static Json *value(Parse *p, int depth) {
  ws(p);
  if (depth > 48 || ++p->nodes > 500000) {
    error(p, "JSON nesting or node limit exceeded.");
    return NULL;
  }
  if (*p->p == '"') {
    char *s = string(p);
    if (!s)
      return NULL;
    Json *v = node(J_STRING);
    if (!v) {
      free(s);
      return NULL;
    }
    v->string = s;
    return v;
  }
  if (*p->p == '{' || *p->p == '[') {
    int object = *p->p++ == '{';
    Json *v = object ? j_obj() : j_arr();
    if (!v)
      return NULL;
    ws(p);
    if (*p->p == (object ? '}' : ']')) {
      p->p++;
      return v;
    }
    for (;;) {
      ws(p);
      char *key = NULL;
      if (object) {
        if (*p->p != '"') {
          error(p, "Expected object key.");
          break;
        }
        key = string(p);
        if (!key)
          break;
        ws(p);
        if (*p->p != ':') {
          free(key);
          error(p, "Expected colon.");
          break;
        }
        p->p++;
        if (j_get(v, key)) {
          free(key);
          error(p, "Duplicate JSON key.");
          break;
        }
      }
      Json *x = value(p, depth + 1);
      if (!x) {
        free(key);
        break;
      }
      int ok = object ? j_set(v, key, x) : j_add(v, x);
      free(key);
      if (!ok) {
        error(p, "JSON allocation failed.");
        break;
      }
      ws(p);
      if (*p->p == (object ? '}' : ']')) {
        p->p++;
        return v;
      }
      if (*p->p != ',') {
        error(p, "Expected comma or closing bracket.");
        break;
      }
      p->p++;
    }
    j_free(v);
    return NULL;
  }
  if (!strncmp(p->p, "true", 4)) {
    p->p += 4;
    return j_bool(1);
  }
  if (!strncmp(p->p, "false", 5)) {
    p->p += 5;
    return j_bool(0);
  }
  if (!strncmp(p->p, "null", 4)) {
    p->p += 4;
    return j_null();
  }
  const char *start = p->p;
  if (*p->p == '-')
    p->p++;
  if (*p->p == '0')
    p->p++;
  else if (*p->p >= '1' && *p->p <= '9') {
    while (isdigit((unsigned char)*p->p))
      p->p++;
  } else {
    error(p, "Expected JSON value.");
    return NULL;
  }
  if (*p->p == '.') {
    p->p++;
    if (!isdigit((unsigned char)*p->p)) {
      error(p, "Invalid number.");
      return NULL;
    }
    while (isdigit((unsigned char)*p->p))
      p->p++;
  }
  if (*p->p == 'e' || *p->p == 'E') {
    p->p++;
    if (*p->p == '+' || *p->p == '-')
      p->p++;
    if (!isdigit((unsigned char)*p->p)) {
      error(p, "Invalid exponent.");
      return NULL;
    }
    while (isdigit((unsigned char)*p->p))
      p->p++;
  }
  char *end;
  double n = strtod(start, &end);
  if (end != p->p || !isfinite(n)) {
    error(p, "Invalid JSON number.");
    return NULL;
  }
  return j_num(n);
}
Json *j_parse(const char *s, char *err, size_t cap) {
  err[0] = 0;
  Parse p = {s, err, cap, 0};
  Json *v = value(&p, 0);
  ws(&p);
  if (*p.p)
    error(&p, "Trailing JSON input.");
  if (!v && !err[0])
    snprintf(err, cap, "JSON allocation failed.");
  if (err[0]) {
    j_free(v);
    return NULL;
  }
  return v;
}
