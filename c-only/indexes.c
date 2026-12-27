#include "dbx.h"
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#ifdef DBX_WEB
#include "../engine/json.h"
#endif

#define ORDER 8
#define LEVELS 8
#define BLOOM_BITS 8192
typedef struct BNode {
  int leaf, n;
  double keys[ORDER];
  size_t ids[ORDER];
  struct BNode *child[ORDER + 1], *next;
} BNode;
typedef struct TrieNode TrieNode;
typedef struct TrieEdge {
  unsigned char ch;
  TrieNode *node;
  struct TrieEdge *next;
} TrieEdge;
struct TrieNode {
  TrieEdge *edges;
  DbxIds rows;
};
typedef struct SkipNode {
  double key;
  size_t row;
  int levels;
  struct SkipNode *next[LEVELS];
} SkipNode;
struct DbxIndex {
  const DbxVersion *rows;
  size_t count;
  int col;
  DbxType type;
  int *heads, *links;
  size_t buckets;
  unsigned char bloom[BLOOM_BITS / 8];
  BNode *root;
  TrieNode *trie;
  SkipNode head;
  uint32_t random;
  DbxIndexStats stats;
};
int dbx_ids_add(DbxIds *a, size_t id) {
  if (a->count == a->capacity) {
    size_t cap = a->capacity ? a->capacity * 2 : 16;
    size_t *p = realloc(a->items, cap * sizeof *p);
    if (!p)
      return 0;
    a->items = p;
    a->capacity = cap;
  }
  a->items[a->count++] = id;
  return 1;
}
void dbx_ids_free(DbxIds *a) {
  free(a->items);
  memset(a, 0, sizeof *a);
}
static BNode *node_new(DbxIndex *x, int leaf) {
  BNode *n = dbx_alloc(1, sizeof *n);
  if (n) {
    n->leaf = leaf;
    x->stats.bplus_nodes++;
    if (leaf)
      x->stats.bplus_leaves++;
  }
  return n;
}
static void node_free(BNode *n) {
  if (!n)
    return;
  if (!n->leaf)
    for (int i = 0; i <= n->n; i++)
      node_free(n->child[i]);
  free(n);
}
/* Overflow is at eight keys. Splits promote a separator, preserving linked
 * leaves. */
static int tree_insert(DbxIndex *x, BNode *n, double key, size_t row,
                       double *separator, BNode **right) {
  int pos = 0;
  while (pos < n->n && key >= n->keys[pos])
    pos++;
  if (n->leaf) {
    for (int j = n->n; j > pos; j--) {
      n->keys[j] = n->keys[j - 1];
      n->ids[j] = n->ids[j - 1];
    }
    n->keys[pos] = key;
    n->ids[pos] = row;
    n->n++;
  } else {
    double up;
    BNode *split = NULL;
    if (!tree_insert(x, n->child[pos], key, row, &up, &split))
      return 0;
    if (split) {
      for (int j = n->n; j > pos; j--) {
        n->keys[j] = n->keys[j - 1];
        n->child[j + 1] = n->child[j];
      }
      n->keys[pos] = up;
      n->child[pos + 1] = split;
      n->n++;
    }
  }
  if (n->n < ORDER) {
    *right = NULL;
    return 1;
  }
  BNode *r = node_new(x, n->leaf);
  if (!r)
    return 0;
  int middle = ORDER / 2;
  if (n->leaf) {
    r->n = ORDER - middle;
    for (int j = 0; j < r->n; j++) {
      r->keys[j] = n->keys[middle + j];
      r->ids[j] = n->ids[middle + j];
    }
    r->next = n->next;
    n->next = r;
    n->n = middle;
    *separator = r->keys[0];
  } else {
    *separator = n->keys[middle];
    r->n = ORDER - middle - 1;
    for (int j = 0; j < r->n; j++)
      r->keys[j] = n->keys[middle + 1 + j];
    for (int j = 0; j <= r->n; j++) {
      r->child[j] = n->child[middle + 1 + j];
      n->child[middle + 1 + j] = NULL;
    }
    n->n = middle;
  }
  x->stats.bplus_splits++;
  *right = r;
  return 1;
}
static TrieNode *trie_new(DbxIndex *x) {
  TrieNode *n = dbx_alloc(1, sizeof *n);
  if (n)
    x->stats.trie_nodes++;
  return n;
}
static void trie_free(TrieNode *n) {
  if (!n)
    return;
  TrieEdge *e = n->edges;
  while (e) {
    TrieEdge *next = e->next;
    trie_free(e->node);
    free(e);
    e = next;
  }
  dbx_ids_free(&n->rows);
  free(n);
}
static int trie_add(DbxIndex *x, const char *s, size_t row) {
  TrieNode *n = x->trie;
  for (size_t i = 0; s[i]; i++) {
    TrieEdge *e = n->edges;
    while (e && e->ch != (unsigned char)s[i])
      e = e->next;
    if (!e) {
      e = dbx_alloc(1, sizeof *e);
      if (!e)
        return 0;
      e->node = trie_new(x);
      if (!e->node) {
        free(e);
        return 0;
      }
      e->ch = (unsigned char)s[i];
      e->next = n->edges;
      n->edges = e;
    }
    n = e->node;
  }
  return dbx_ids_add(&n->rows, row);
}
static int trie_collect(TrieNode *n, DbxIds *out) {
  for (size_t i = 0; i < n->rows.count; i++)
    if (!dbx_ids_add(out, n->rows.items[i]))
      return 0;
  for (TrieEdge *e = n->edges; e; e = e->next)
    if (!trie_collect(e->node, out))
      return 0;
  return 1;
}
static uint32_t random_next(DbxIndex *x) {
  uint32_t r = x->random;
  r ^= r << 13;
  r ^= r >> 17;
  r ^= r << 5;
  x->random = r;
  return r;
}
static int skip_add(DbxIndex *x, double key, size_t row) {
  SkipNode *update[LEVELS];
  SkipNode *n = &x->head;
  for (int level = LEVELS - 1; level >= 0; level--) {
    while (n->next[level] &&
           (n->next[level]->key < key ||
            (n->next[level]->key == key && n->next[level]->row < row)))
      n = n->next[level];
    update[level] = n;
  }
  SkipNode *next = dbx_alloc(1, sizeof *next);
  if (!next)
    return 0;
  next->key = key;
  next->row = row;
  next->levels = 1;
  while (next->levels < LEVELS && (random_next(x) & 3u) == 0)
    next->levels++;
  if ((size_t)next->levels > x->stats.skip_levels)
    x->stats.skip_levels = (size_t)next->levels;
  for (int i = 0; i < next->levels; i++) {
    next->next[i] = update[i]->next[i];
    update[i]->next[i] = next;
  }
  return 1;
}
static size_t bloom_bit(uint32_t h, unsigned k) {
  uint32_t second = (h >> 16) | 1u;
  return (size_t)((h + k * second + k * k * 0x9e3779b9u) % BLOOM_BITS);
}
DbxIndex *dbx_index_build(const DbxVersion *rows, size_t count, int col,
                          DbxType type) {
  DbxIndex *x = dbx_alloc(1, sizeof *x);
  if (!x)
    return NULL;
  x->rows = rows;
  x->count = count;
  x->col = col;
  x->type = type;
  x->random = 0x817abc31u;
  x->buckets = 16;
  while (x->buckets < count * 2)
    x->buckets *= 2;
  x->heads = dbx_alloc(x->buckets, sizeof(int));
  x->links = dbx_alloc(count, sizeof(int));
  if (!x->heads || !x->links)
    goto fail;
  for (size_t i = 0; i < x->buckets; i++)
    x->heads[i] = -1;
  x->stats.hash_buckets = x->buckets;
  x->stats.records = count;
  if (type == DBX_STRING) {
    x->trie = trie_new(x);
    if (!x->trie)
      goto fail;
  } else {
    x->root = node_new(x, 1);
    if (!x->root)
      goto fail;
  }
  for (size_t i = 0; i < count; i++) {
    DbxValue v = rows[i].values[col];
    uint32_t h = dbx_hash_value(v);
    size_t bucket = h % x->buckets;
    if (x->heads[bucket] >= 0)
      x->stats.hash_collisions++;
    x->links[i] = x->heads[bucket];
    x->heads[bucket] = (int)i;
    for (unsigned k = 0; k < 3; k++) {
      size_t b = bloom_bit(h, k);
      if (!(x->bloom[b / 8] & (1u << (b % 8))))
        x->stats.bloom_bits_set++;
      x->bloom[b / 8] |= (unsigned char)(1u << (b % 8));
    }
    if (v.type == DBX_NULL)
      continue;
    if (type == DBX_STRING) {
      if (!trie_add(x, v.text, i))
        goto fail;
    } else {
      double separator;
      BNode *split = NULL;
      if (!tree_insert(x, x->root, v.number, i, &separator, &split))
        goto fail;
      if (split) {
        BNode *root = node_new(x, 0);
        if (!root) {
          node_free(split);
          goto fail;
        }
        root->n = 1;
        root->keys[0] = separator;
        root->child[0] = x->root;
        root->child[1] = split;
        x->root = root;
      }
      if (!skip_add(x, v.number, i))
        goto fail;
    }
  }
  return x;
fail:
  dbx_index_free(x);
  return NULL;
}
void dbx_index_free(DbxIndex *x) {
  if (!x)
    return;
  free(x->heads);
  free(x->links);
  node_free(x->root);
  trie_free(x->trie);
  SkipNode *n = x->head.next[0];
  while (n) {
    SkipNode *next = n->next[0];
    free(n);
    n = next;
  }
  free(x);
}
int dbx_index_equal(DbxIndex *x, DbxValue v, DbxIds *out) {
  uint32_t h = dbx_hash_value(v);
  for (unsigned k = 0; k < 3; k++) {
    size_t bit = bloom_bit(h, k);
    if (!(x->bloom[bit / 8] & (1u << (bit % 8))))
      return 1;
  }
  for (int n = x->heads[h % x->buckets]; n >= 0; n = x->links[n])
    if (!dbx_compare(x->rows[n].values[x->col], v) &&
        !dbx_ids_add(out, (size_t)n))
      return 0;
  return 1;
}
int dbx_index_range(DbxIndex *x, double lo, double hi, int skip, DbxIds *out) {
  if (lo > hi || x->type == DBX_STRING)
    return 1;
  if (skip) {
    SkipNode *n = &x->head;
    for (int level = LEVELS - 1; level >= 0; level--)
      while (n->next[level] && n->next[level]->key < lo)
        n = n->next[level];
    for (n = n->next[0]; n && n->key <= hi; n = n->next[0])
      if (!dbx_ids_add(out, n->row))
        return 0;
  } else {
    BNode *n = x->root;
    while (!n->leaf) {
      int pos = 0;
      while (pos < n->n && lo > n->keys[pos])
        pos++;
      n = n->child[pos];
    }
    for (; n; n = n->next)
      for (int i = 0; i < n->n; i++) {
        if (n->keys[i] > hi)
          return 1;
        if (n->keys[i] >= lo && !dbx_ids_add(out, n->ids[i]))
          return 0;
      }
  }
  return 1;
}
int dbx_index_prefix(DbxIndex *x, const char *prefix, DbxIds *out) {
  if (!x->trie)
    return 1;
  TrieNode *n = x->trie;
  for (size_t i = 0; prefix[i]; i++) {
    TrieEdge *e = n->edges;
    while (e && e->ch != (unsigned char)prefix[i])
      e = e->next;
    if (!e)
      return 1;
    n = e->node;
  }
  return trie_collect(n, out);
}
DbxIndexStats dbx_index_stats(DbxIndex *x) { return x->stats; }
static void tree_print(BNode *n, FILE *out, int depth, int *budget) {
  if (!n || !*budget)
    return;
  --*budget;
  fprintf(out, "%*s%s [", depth * 2, "", n->leaf ? "Leaf" : "Branch");
  for (int i = 0; i < n->n; i++)
    fprintf(out, "%s%.8g", i ? ", " : "", n->keys[i]);
  fprintf(out, "]%s\n", n->leaf && n->next ? " -> next leaf" : "");
  if (!n->leaf)
    for (int i = 0; i <= n->n; i++)
      tree_print(n->child[i], out, depth + 1, budget);
}
void dbx_index_print(DbxIndex *x, FILE *out) {
  DbxIndexStats s = x->stats;
  fprintf(out,
          "REAL C INDEXES | %zu records\nHash: %zu buckets, %zu collision "
          "insertions\nBloom: %zu / %d bits set; 3 probes; hash index verifies "
          "positives\n",
          s.records, s.hash_buckets, s.hash_collisions, s.bloom_bits_set,
          BLOOM_BITS);
  if (x->root) {
    fprintf(out, "B+ tree order 8: %zu nodes, %zu leaves, %zu splits\n",
            s.bplus_nodes, s.bplus_leaves, s.bplus_splits);
    int budget = 24;
    tree_print(x->root, out, 0, &budget);
    if (!budget)
      fprintf(out, "... tree preview limited to 24 nodes\n");
    fprintf(out, "Skip list: %zu occupied levels (cap %d)\n", s.skip_levels,
            LEVELS);
    for (int level = (int)s.skip_levels - 1; level >= 0; level--) {
      fprintf(out, "  L%d: ", level);
      SkipNode *n = x->head.next[level];
      int limit = 0;
      for (; n && limit < 18; n = n->next[level], limit++)
        fprintf(out, "%.5g -> ", n->key);
      fprintf(out, "%s\n", n ? "..." : "END");
    }
    DbxIds top = {0};
    if (dbx_top_k(x->rows, x->count, x->col, 5, &top)) {
      fprintf(out, "Min heap top-5 (descending): ");
      for (size_t i = 0; i < top.count; i++)
        fprintf(out, "%.8g ", x->rows[top.items[i]].values[x->col].number);
      fprintf(out, "\n");
    }
    dbx_ids_free(&top);
  }
  if (x->trie)
    fprintf(out,
            "Trie: %zu byte-character nodes; terminal row-reference lists\n",
            s.trie_nodes);
}
int dbx_top_k(const DbxVersion *r, size_t count, int col, size_t k,
              DbxIds *out) {
  if (!k)
    return 1;
  size_t *heap = dbx_alloc(k, sizeof *heap);
  if (!heap)
    return 0;
  size_t n = 0;
  for (size_t i = 0; i < count; i++) {
    if (r[i].values[col].type == DBX_NULL)
      continue;
    if (n < k) {
      size_t at = n++;
      heap[at] = i;
      while (at) {
        size_t p = (at - 1) / 2;
        if (dbx_compare(r[heap[p]].values[col], r[heap[at]].values[col]) <= 0)
          break;
        size_t t = heap[p];
        heap[p] = heap[at];
        heap[at] = t;
        at = p;
      }
    } else if (dbx_compare(r[i].values[col], r[heap[0]].values[col]) > 0) {
      heap[0] = i;
      size_t at = 0;
      for (;;) {
        size_t l = at * 2 + 1;
        if (l >= n)
          break;
        size_t child = l;
        if (l + 1 < n &&
            dbx_compare(r[heap[l + 1]].values[col], r[heap[l]].values[col]) < 0)
          child = l + 1;
        if (dbx_compare(r[heap[at]].values[col], r[heap[child]].values[col]) <=
            0)
          break;
        size_t t = heap[at];
        heap[at] = heap[child];
        heap[child] = t;
        at = child;
      }
    }
  }
  /* Extract the smallest into the array's end: descending heap sort, O(k log
   * k). */
  for (size_t remaining = n; remaining > 1; remaining--) {
    size_t value = heap[0];
    heap[0] = heap[remaining - 1];
    heap[remaining - 1] = value;
    size_t at = 0, length = remaining - 1;
    for (;;) {
      size_t child = at * 2 + 1;
      if (child >= length)
        break;
      if (child + 1 < length && dbx_compare(r[heap[child + 1]].values[col],
                                            r[heap[child]].values[col]) < 0)
        child++;
      if (dbx_compare(r[heap[at]].values[col], r[heap[child]].values[col]) <= 0)
        break;
      size_t swap = heap[at];
      heap[at] = heap[child];
      heap[child] = swap;
      at = child;
    }
  }
  for (size_t i = 0; i < n; i++) {
    if (!dbx_ids_add(out, heap[i])) {
      free(heap);
      return 0;
    }
  }
  free(heap);
  return 1;
}
#ifdef DBX_WEB
static Json *tree_json(BNode *n, int *budget) {
  Json *out = j_obj(), *keys = j_arr(), *children = j_arr(), *counts = j_arr();
  j_set(out, "leaf", j_bool(n->leaf));
  j_set(out, "keys", keys);
  j_set(out, "children", children);
  j_set(out, "counts", counts);
  if ((*budget)-- <= 0) {
    j_set(out, "truncated", j_bool(1));
    return out;
  }
  for (int i = 0; i < n->n; i++) {
    j_add(keys, j_num(n->keys[i]));
    j_add(counts, j_num(1));
  }
  if (!n->leaf)
    for (int i = 0; i <= n->n; i++) {
      if (*budget <= 0) {
        j_set(out, "truncated", j_bool(1));
        break;
      }
      j_add(children, tree_json(n->child[i], budget));
    }
  return out;
}
static Json *trie_json(TrieNode *n, const char *label, int depth, int *budget) {
  Json *out = j_obj(), *children = j_arr();
  j_set(out, "label", j_str(label));
  j_set(out, "terminal", j_num((double)n->rows.count));
  j_set(out, "children", children);
  if (depth >= 10 || (*budget)-- <= 0) {
    j_set(out, "truncated", j_bool(n->edges != NULL));
    return out;
  }
  int shown = 0;
  for (TrieEdge *edge = n->edges; edge; edge = edge->next) {
    if (shown++ == 8 || *budget <= 0) {
      j_set(out, "truncated", j_bool(1));
      break;
    }
    char s[16];
    if (edge->ch >= 32 && edge->ch < 127) {
      s[0] = (char)edge->ch;
      s[1] = 0;
    } else
      snprintf(s, sizeof s, "0x%02x", edge->ch);
    j_add(children, trie_json(edge->node, s, depth + 1, budget));
  }
  return out;
}
Json *dbx_index_json(DbxIndex *x, const char *kind, const char *input, int k) {
  if (!strcmp(kind, "bplus") && x->root) {
    int budget = 100;
    return tree_json(x->root, &budget);
  }
  if (!strcmp(kind, "trie") && x->trie) {
    int budget = 100;
    return trie_json(x->trie, "root", 0, &budget);
  }
  Json *out = j_obj();
  if (!strcmp(kind, "hash")) {
    Json *buckets = j_arr();
    j_set(out, "buckets", buckets);
    j_set(out, "bucketCount", j_num((double)x->buckets));
    j_set(out, "size", j_num((double)x->count));
    j_set(out, "loadFactor", j_num((double)x->count / x->buckets));
    int shown = 0;
    for (size_t b = 0; b < x->buckets && shown < 16; b++) {
      if (x->heads[b] < 0)
        continue;
      shown++;
      Json *bucket = j_obj(), *entries = j_arr();
      size_t total = 0;
      j_set(bucket, "bucket", j_num((double)b));
      j_set(bucket, "entries", entries);
      for (int i = x->heads[b]; i >= 0; i = x->links[i]) {
        total++;
        if (total <= 6) {
          Json *entry = j_obj();
          DbxValue v = x->rows[i].values[x->col];
          j_set(entry, "key",
                v.type == DBX_STRING ? j_str(v.text)
                : v.type == DBX_NULL ? j_null()
                                     : j_num(v.number));
          j_set(entry, "row", j_num(i));
          j_add(entries, entry);
        }
      }
      j_set(bucket, "total", j_num((double)total));
      j_add(buckets, bucket);
    }
    return out;
  }
  if (!strcmp(kind, "skip")) {
    Json *levels = j_arr();
    j_set(out, "levels", levels);
    j_set(out, "nodes", j_num((double)x->count));
    for (int level = (int)x->stats.skip_levels - 1; level >= 0; level--) {
      Json *item = j_obj(), *keys = j_arr();
      j_set(item, "level", j_num(level));
      j_set(item, "keys", keys);
      SkipNode *n = x->head.next[level];
      int shown = 0;
      for (; n && shown < 30; n = n->next[level], shown++)
        j_add(keys, j_num(n->key));
      j_set(item, "truncated", j_bool(n != NULL));
      j_add(levels, item);
    }
    return out;
  }
  if (!strcmp(kind, "bloom")) {
    Json *bits = j_arr(), *positions = j_arr();
    j_set(out, "bitCount", j_num(BLOOM_BITS));
    j_set(out, "hashes", j_num(3));
    j_set(out, "setBits", j_num((double)x->stats.bloom_bits_set));
    j_set(out, "falsePositiveEstimate",
          j_num(pow(1 - exp(-3.0 * x->count / BLOOM_BITS), 3)));
    for (size_t i = 0; i < 256; i++)
      j_add(bits, j_bool(x->bloom[i / 8] & (1u << (i % 8))));
    j_set(out, "bits", bits);
    j_set(out, "positions", positions);
    if (input && *input) {
      DbxValue value = x->type == DBX_STRING ? dbx_text(input)
                                             : dbx_int(strtod(input, NULL));
      uint32_t hash = dbx_hash_value(value);
      int maybe = 1;
      for (unsigned h = 0; h < 3; h++) {
        size_t bit = bloom_bit(hash, h);
        j_add(positions, j_num((double)bit));
        if (!(x->bloom[bit / 8] & (1u << (bit % 8))))
          maybe = 0;
      }
      j_set(out, "maybe", j_bool(maybe));
    } else
      j_set(out, "maybe", j_null());
    return out;
  }
  if (!strcmp(kind, "heap") && x->root) {
    DbxIds top = {0};
    if (k < 1)
      k = 5;
    if (k > 15)
      k = 15;
    dbx_top_k(x->rows, x->count, x->col, (size_t)k, &top);
    Json *nodes = j_arr(), *values = j_arr();
    for (size_t i = 0; i < top.count; i++) {
      size_t row = top.items[i];
      Json *v = j_obj(), *record = j_arr();
      j_set(v, "key", j_num(x->rows[row].values[x->col].number));
      j_set(v, "row",
            j_num((double)row)); /* Records are attached by the bridge, which
                                    knows column count. */
      j_set(v, "record", record);
      j_add(values, v);
    } /* Sorted ascending order is also a valid min heap. */
    for (size_t i = top.count; i > 0; i--) {
      Json *v = j_obj();
      j_set(v, "key", j_num(x->rows[top.items[i - 1]].values[x->col].number));
      j_set(v, "row", j_num((double)top.items[i - 1]));
      j_add(nodes, v);
    }
    j_set(out, "nodes", nodes);
    j_set(out, "top", values);
    j_set(out, "recordsScanned", j_num((double)x->count));
    dbx_ids_free(&top);
    return out;
  }
  j_set(out, "ok", j_bool(0));
  j_set(out, "error", j_str("Choose a compatible column for this structure."));
  return out;
}
#endif
