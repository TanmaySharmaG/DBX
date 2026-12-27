#define _POSIX_C_SOURCE 200809L
#include "dbx.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <direct.h>
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

#define PAYLOAD (DBX_PAGE_SIZE - 16)
#define MAX_IMAGE (64u * 1024u * 1024u)
typedef struct {
  unsigned char *data;
  size_t size, cap, at;
  int ok;
} Bytes;
static void put32(unsigned char *p, uint32_t v) {
  for (int i = 0; i < 4; i++)
    p[i] = (unsigned char)(v >> (8 * i));
}
static void put64(unsigned char *p, uint64_t v) {
  for (int i = 0; i < 8; i++)
    p[i] = (unsigned char)(v >> (8 * i));
}
static uint32_t get32(const unsigned char *p) {
  uint32_t v = 0;
  for (int i = 0; i < 4; i++)
    v |= (uint32_t)p[i] << (8 * i);
  return v;
}
static uint64_t get64(const unsigned char *p) {
  uint64_t v = 0;
  for (int i = 0; i < 8; i++)
    v |= (uint64_t)p[i] << (8 * i);
  return v;
}
static uint32_t checksum(const unsigned char *p, size_t n) {
  uint32_t crc = ~0u;
  for (size_t i = 0; i < n; i++) {
    crc ^= p[i];
    for (int k = 0; k < 8; k++)
      crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
  }
  return ~crc;
}
static void add(Bytes *b, const void *p, size_t n) {
  if (!b->ok)
    return;
  if (n > MAX_IMAGE || b->size > MAX_IMAGE - n) {
    b->ok = 0;
    return;
  }
  if (b->size + n > b->cap) {
    size_t cap = b->cap ? b->cap * 2 : 4096;
    while (cap < b->size + n)
      cap *= 2;
    unsigned char *next = realloc(b->data, cap);
    if (!next) {
      b->ok = 0;
      return;
    }
    b->data = next;
    b->cap = cap;
  }
  memcpy(b->data + b->size, p, n);
  b->size += n;
}
static void u32(Bytes *b, uint32_t v) {
  unsigned char p[4];
  put32(p, v);
  add(b, p, 4);
}
static void u64(Bytes *b, uint64_t v) {
  unsigned char p[8];
  put64(p, v);
  add(b, p, 8);
}
static void string(Bytes *b, const char *s) {
  size_t n = strlen(s);
  u32(b, (uint32_t)n);
  add(b, s, n);
}
static void take(Bytes *b, void *p, size_t n) {
  if (!b->ok || n > b->size - b->at) {
    b->ok = 0;
    memset(p, 0, n);
    return;
  }
  memcpy(p, b->data + b->at, n);
  b->at += n;
}
static uint32_t r32(Bytes *b) {
  unsigned char p[4];
  take(b, p, 4);
  return get32(p);
}
static uint64_t r64(Bytes *b) {
  unsigned char p[8];
  take(b, p, 8);
  return get64(p);
}
static void rstring(Bytes *b, char *s, size_t cap) {
  size_t n = r32(b);
  if (n >= cap || n > b->size - b->at) {
    b->ok = 0;
    s[0] = 0;
    return;
  }
  take(b, s, n);
  s[n] = 0;
}
static Bytes encode(const DbxDatabase *d) {
  Bytes b = {0};
  b.ok = 1;
  add(&b, "DBXC17V2", 8);
  u64(&b, d->revision);
  u64(&b, d->next_id);
  u32(&b, (uint32_t)d->ntables);
  for (int ti = 0; ti < d->ntables; ti++) {
    const DbxTable *t = &d->tables[ti];
    string(&b, t->name);
    u32(&b, (uint32_t)t->ncols);
    u32(&b, (uint32_t)t->pk);
    for (int c = 0; c < t->ncols; c++) {
      string(&b, t->cols[c].name);
      u32(&b, (uint32_t)t->cols[c].type);
      u32(&b, (uint32_t)t->cols[c].primary);
      u32(&b, (uint32_t)t->cols[c].not_null);
    }
    u32(&b, (uint32_t)t->count);
    for (size_t r = 0; r < t->count; r++) {
      const DbxVersion *v = &t->versions[r];
      u64(&b, v->id);
      u64(&b, v->born);
      u64(&b, v->dead);
      for (int c = 0; c < t->ncols; c++) {
        u32(&b, (uint32_t)v->values[c].type);
        if (v->values[c].type == DBX_STRING)
          string(&b, v->values[c].text);
        else if (v->values[c].type != DBX_NULL) {
          uint64_t bits;
          memcpy(&bits, &v->values[c].number, 8);
          u64(&b, bits);
        }
      }
    }
  }
  return b;
}
static int identifier(const char *s) {
  if (!((*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z') || *s == '_'))
    return 0;
  for (; *s; s++)
    if (!((*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z') ||
          (*s >= '0' && *s <= '9') || *s == '_'))
      return 0;
  return 1;
}
static int decode(Bytes *b, DbxDatabase *d, char *err, size_t cap) {
  memset(d, 0, sizeof *d);
  char magic[8];
  take(b, magic, 8);
  if (memcmp(magic, "DBXC17V2", 8))
    goto invalid;
  d->revision = r64(b);
  d->next_id = r64(b);
  d->ntables = (int)r32(b);
  if (d->ntables < 0 || d->ntables > DBX_TABLES) {
    d->ntables = 0;
    goto invalid;
  }
  for (int ti = 0; ti < d->ntables; ti++) {
    DbxTable *t = &d->tables[ti];
    rstring(b, t->name, sizeof t->name);
    if (!identifier(t->name))
      goto invalid;
    for (int j = 0; j < ti; j++)
      if (dbx_equal_name(t->name, d->tables[j].name))
        goto invalid;
    t->ncols = (int)r32(b);
    t->pk = (int)r32(b);
    if (t->ncols < 1 || t->ncols > DBX_COLUMNS || t->pk < 0 ||
        t->pk >= t->ncols)
      goto invalid;
    int primary = 0;
    for (int c = 0; c < t->ncols; c++) {
      DbxColumn *col = &t->cols[c];
      rstring(b, col->name, sizeof col->name);
      col->type = (DbxType)r32(b);
      col->primary = (int)r32(b);
      col->not_null = (int)r32(b);
      if (!identifier(col->name) || col->type < DBX_INT ||
          col->type > DBX_STRING)
        goto invalid;
      for (int j = 0; j < c; j++)
        if (dbx_equal_name(col->name, t->cols[j].name))
          goto invalid;
      if (col->primary) {
        primary++;
        if (c != t->pk || col->type == DBX_REAL)
          goto invalid;
      }
    }
    if (primary != 1)
      goto invalid;
    t->count = t->capacity = r32(b);
    if (t->count > DBX_MAX_VERSIONS) {
      t->count = 0;
      goto invalid;
    }
    t->versions = dbx_alloc(t->count, sizeof *t->versions);
    if (!t->versions)
      goto invalid;
    for (size_t r = 0; r < t->count; r++) {
      DbxVersion *v = &t->versions[r];
      v->id = r64(b);
      v->born = r64(b);
      v->dead = r64(b);
      if (!v->id || v->id >= d->next_id || !v->born || v->born > d->revision ||
          (v->dead && (v->dead <= v->born || v->dead > d->revision)))
        goto invalid;
      for (int c = 0; c < t->ncols; c++) {
        v->values[c].type = (DbxType)r32(b);
        if (v->values[c].type < DBX_NULL || v->values[c].type > DBX_STRING)
          goto invalid;
        if (v->values[c].type == DBX_STRING)
          rstring(b, v->values[c].text, sizeof v->values[c].text);
        else if (v->values[c].type != DBX_NULL) {
          uint64_t bits = r64(b);
          memcpy(&v->values[c].number, &bits, 8);
        }
      }
      if (!dbx_validate(t, v->values, err, cap))
        goto invalid;
    }
  }
  if (!b->ok || b->at != b->size)
    goto invalid;
  return 1;
invalid:
  snprintf(
      err, cap,
      "Invalid/corrupt C database image; original files were not overwritten.");
  dbx_database_free(d);
  return 0;
}
static void filename(DbxEngine *e, char *out, const char *name) {
  snprintf(out, 640, "%s/%s", e->directory, name);
}
static int sync_file(FILE *f) {
  if (fflush(f))
    return 0;
#ifdef __EMSCRIPTEN__
  return 1; /* Browser host commits these bytes atomically to IndexedDB. */
#elif defined(_WIN32)
  return _commit(_fileno(f)) == 0;
#else
  return fsync(fileno(f)) == 0;
#endif
}
static int truncate_file(FILE *f, long length) {
#ifdef _WIN32
  return _chsize_s(_fileno(f), (size_t)length) == 0;
#else
  return ftruncate(fileno(f), (off_t)length) == 0;
#endif
}
static int lock_directory(DbxEngine *e) {
#ifdef __EMSCRIPTEN__
  (void)e; return 1; /* Web Locks enforce one worker per browser database. */
#else
  char name[640];
  filename(e, name, "dbx.lock");
#ifdef _WIN32
  HANDLE h = CreateFileA(name, GENERIC_READ | GENERIC_WRITE, 0, NULL,
                         OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
  if (h == INVALID_HANDLE_VALUE) {
    snprintf(e->error, sizeof e->error,
             "Data directory is in use or cannot be locked.");
    return 0;
  }
  e->lock_handle = h;
#else
  int fd = open(name, O_RDWR | O_CREAT, 0600);
  if (fd < 0 || flock(fd, LOCK_EX | LOCK_NB)) {
    if (fd >= 0)
      close(fd);
    snprintf(e->error, sizeof e->error,
             "Data directory is in use or cannot be locked.");
    return 0;
  }
  e->lock_handle = (void *)(intptr_t)(fd + 1);
#endif
  return 1;
#endif
}
void dbx_storage_close(DbxEngine *e) {
  if (!e->lock_handle)
    return;
#ifdef __EMSCRIPTEN__
  e->lock_handle = NULL;
#elif defined(_WIN32)
  CloseHandle((HANDLE)e->lock_handle);
#else
  int fd = (int)(intptr_t)e->lock_handle - 1;
  flock(fd, LOCK_UN);
  close(fd);
#endif
  e->lock_handle = NULL;
}
int dbx_buffer_read(DbxEngine *e, uint32_t page, unsigned char *out) {
  if (page > MAX_IMAGE / PAYLOAD + 1) {
    snprintf(e->error, sizeof e->error,
             "Page number exceeds the storage image limit.");
    return 0;
  }
  DbxBuffer *b = &e->buffer;
  for (int i = 0; i < DBX_BUFFER_SLOTS; i++)
    if (b->frames[i].valid && b->frames[i].page == page) {
      b->hits++;
      b->frames[i].used = ++b->clock;
      memcpy(out, b->frames[i].bytes, DBX_PAGE_SIZE);
      return 1;
    }
  b->misses++;
  int victim = 0;
  for (int i = 0; i < DBX_BUFFER_SLOTS; i++) {
    if (!b->frames[i].valid) {
      victim = i;
      break;
    }
    if (b->frames[i].used < b->frames[victim].used)
      victim = i;
  }
  char name[640];
  filename(e, name, "dbx.pages");
  FILE *f = fopen(name, "rb");
  if (!f) {
    snprintf(e->error, sizeof e->error,
             "No checkpoint yet. Run .checkpoint first.");
    return 0;
  }
  unsigned char bytes[DBX_PAGE_SIZE];
  int valid = fseek(f, (long)page * DBX_PAGE_SIZE, SEEK_SET) == 0 &&
              fread(bytes, 1, DBX_PAGE_SIZE, f) == DBX_PAGE_SIZE;
  fclose(f);
  b->reads++;
  if (!valid || memcmp(bytes, "DPG2", 4) || get32(bytes + 4) != page ||
      get32(bytes + 8) > PAYLOAD ||
      checksum(bytes + 16, get32(bytes + 8)) != get32(bytes + 12)) {
    snprintf(e->error, sizeof e->error,
             "Page %u is missing or failed its CRC32 check.", page);
    return 0;
  }
  if (b->frames[victim].valid)
    b->evictions++;
  DbxFrame *frame = &b->frames[victim];
  frame->valid = 1;
  frame->page = page;
  frame->used = ++b->clock;
  memcpy(frame->bytes, bytes, DBX_PAGE_SIZE);
  memcpy(out, bytes, DBX_PAGE_SIZE);
  return 1;
}
int dbx_storage_open(DbxEngine *e) {
#ifdef _WIN32
  if (_mkdir(e->directory) && errno != EEXIST) {
    snprintf(e->error, sizeof e->error, "Cannot create data directory.");
    return 0;
  }
#else
  if (mkdir(e->directory, 0700) && errno != EEXIST) {
    snprintf(e->error, sizeof e->error, "Cannot create data directory.");
    return 0;
  }
#endif
  if (!lock_directory(e))
    return 0;
  char name[640];
  filename(e, name, "dbx.pages");
  FILE *f = fopen(name, "rb");
  if (f) {
    if (fseek(f, 0, SEEK_END) || ftell(f) <= 0 || ftell(f) % DBX_PAGE_SIZE ||
        (uint64_t)ftell(f) > (MAX_IMAGE / PAYLOAD + 1u) * DBX_PAGE_SIZE) {
      fclose(f);
      snprintf(e->error, sizeof e->error, "Invalid checkpoint file size.");
      return 0;
    }
    long length = ftell(f);
    fclose(f);
    Bytes image = {0};
    image.ok = 1;
    for (uint32_t i = 0; i < (uint32_t)(length / DBX_PAGE_SIZE); i++) {
      unsigned char page[DBX_PAGE_SIZE];
      if (!dbx_buffer_read(e, i, page)) {
        free(image.data);
        return 0;
      }
      add(&image, page + 16, get32(page + 8));
    }
    if (!decode(&image, &e->db, e->error, sizeof e->error)) {
      free(image.data);
      return 0;
    }
    free(image.data);
    e->checkpoint_revision = e->db.revision;
  } else if (errno != ENOENT) {
    snprintf(e->error, sizeof e->error, "Cannot open checkpoint.");
    return 0;
  }
  filename(e, name, "dbx.wal");
  f = fopen(name, "r+b");
  if (!f) {
    if (errno == ENOENT)
      return 1;
    snprintf(e->error, sizeof e->error, "Cannot open WAL.");
    return 0;
  }
  long valid_end = 0;
  int incomplete = 0;
  uint64_t previous = 0;
  for (;;) {
    unsigned char header[32], trailer[16];
    size_t got = fread(header, 1, sizeof header, f);
    if (!got)
      break;
    if (got != sizeof header) {
      incomplete = 1;
      break;
    }
    if (memcmp(header, "DWALC2!!", 8)) {
      snprintf(e->error, sizeof e->error,
               "Corrupt WAL header; recovery stopped without replacing data.");
      fclose(f);
      return 0;
    }
    uint64_t rev = get64(header + 8), length = get64(header + 16);
    uint32_t crc = get32(header + 24);
    if (length > MAX_IMAGE || length < 28) {
      snprintf(e->error, sizeof e->error, "Invalid WAL image length.");
      fclose(f);
      return 0;
    }
    Bytes image = {0};
    image.ok = 1;
    image.size = (size_t)length;
    image.data = dbx_alloc(image.size, 1);
    if (!image.data) {
      fclose(f);
      return 0;
    }
    if (fread(image.data, 1, image.size, f) != image.size ||
        fread(trailer, 1, sizeof trailer, f) != sizeof trailer) {
      free(image.data);
      incomplete = 1;
      break;
    }
    if (memcmp(trailer, "COMMITC2", 8) || get64(trailer + 8) != rev ||
        checksum(image.data, image.size) != crc ||
        (previous && rev != previous + 1)) {
      free(image.data);
      snprintf(e->error, sizeof e->error,
               "Committed WAL record failed validation; recovery stopped.");
      fclose(f);
      return 0;
    }
    previous = rev;
    DbxDatabase next;
    if (!decode(&image, &next, e->error, sizeof e->error)) {
      free(image.data);
      fclose(f);
      return 0;
    }
    free(image.data);
    if (next.revision != rev) {
      dbx_database_free(&next);
      fclose(f);
      snprintf(e->error, sizeof e->error, "WAL revision mismatch.");
      return 0;
    }
    if (rev > e->db.revision) {
      if (rev != e->db.revision + 1) {
        dbx_database_free(&next);
        fclose(f);
        snprintf(e->error, sizeof e->error, "Missing committed WAL revision.");
        return 0;
      }
      dbx_database_free(&e->db);
      e->db = next;
      e->recovered++;
    } else
      dbx_database_free(&next);
    valid_end = ftell(f);
  }
  if (ferror(f)) {
    fclose(f);
    snprintf(e->error, sizeof e->error, "WAL read failure.");
    return 0;
  }
  if (incomplete && (!truncate_file(f, valid_end) || !sync_file(f))) {
    fclose(f);
    snprintf(e->error, sizeof e->error, "Cannot discard uncommitted WAL tail.");
    return 0;
  }
  e->wal_bytes = (uint64_t)valid_end;
  fclose(f);
  return 1;
}
int dbx_wal_commit(DbxEngine *e, const DbxDatabase *d) {
  Bytes image = encode(d);
  if (!image.ok) {
    free(image.data);
    snprintf(e->error, sizeof e->error,
             "Database image exceeds 64 MB or allocation failed.");
    return 0;
  }
  char name[640];
  filename(e, name, "dbx.wal");
  FILE *f = fopen(name, "ab");
  if (!f) {
    free(image.data);
    snprintf(e->error, sizeof e->error,
             "Cannot append WAL; no change committed.");
    return 0;
  }
  unsigned char head[32] = {0}, tail[16];
  memcpy(head, "DWALC2!!", 8);
  put64(head + 8, d->revision);
  put64(head + 16, image.size);
  put32(head + 24, checksum(image.data, image.size));
  memcpy(tail, "COMMITC2", 8);
  put64(tail + 8, d->revision);
  int ok = fwrite(head, 1, sizeof head, f) == sizeof head &&
           fwrite(image.data, 1, image.size, f) == image.size;
  if (e->crash_point == 1) {
    sync_file(f);
    _Exit(81);
  } /* Uncommitted full image, no marker. */
  ok = ok && fwrite(tail, 1, sizeof tail, f) == sizeof tail && sync_file(f);
  int close_ok = fclose(f) == 0;
  free(image.data);
  if (!ok || !close_ok) {
    e->poisoned = 1;
    snprintf(
        e->error, sizeof e->error,
        "WAL durability failed. Reopen DBX to determine the commit outcome.");
    return 0;
  }
  e->wal_bytes += 32 + image.size + 16;
  if (e->crash_point == 2)
    _Exit(82); /* Commit is durable, memory/checkpoint not updated. */
  return 1;
}
int dbx_storage_checkpoint(DbxEngine *e) {
  if (e->poisoned) {
    snprintf(e->error, sizeof e->error,
             "Reopen before checkpointing an uncertain commit.");
    return 0;
  }
  Bytes image = encode(&e->db);
  if (!image.ok) {
    free(image.data);
    return 0;
  }
  char temp[640], dest[640];
  filename(e, temp, "dbx.pages.tmp");
  filename(e, dest, "dbx.pages");
  FILE *f = fopen(temp, "wb");
  if (!f) {
    free(image.data);
    snprintf(e->error, sizeof e->error, "Cannot create checkpoint file.");
    return 0;
  }
  int ok = 1;
  for (size_t at = 0, page_id = 0; at < image.size; at += PAYLOAD, page_id++) {
    unsigned char page[DBX_PAGE_SIZE] = {0};
    size_t n = image.size - at;
    if (n > PAYLOAD)
      n = PAYLOAD;
    memcpy(page, "DPG2", 4);
    put32(page + 4, (uint32_t)page_id);
    put32(page + 8, (uint32_t)n);
    memcpy(page + 16, image.data + at, n);
    put32(page + 12, checksum(page + 16, n));
    if (fwrite(page, 1, sizeof page, f) != sizeof page) {
      ok = 0;
      break;
    }
    e->buffer.writes++;
  }
  ok = ok && sync_file(f);
  if (fclose(f))
    ok = 0;
  free(image.data);
  if (!ok) {
    snprintf(e->error, sizeof e->error,
             "Checkpoint failed; committed WAL retained.");
    return 0;
  }
#ifdef _WIN32
  if (!MoveFileExA(temp, dest,
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    snprintf(e->error, sizeof e->error,
             "Cannot install checkpoint; WAL retained.");
    return 0;
  }
#else
  if (rename(temp, dest)) {
    snprintf(e->error, sizeof e->error,
             "Cannot install checkpoint; WAL retained.");
    return 0;
  }
#ifndef __EMSCRIPTEN__
  int dir = open(e->directory, O_RDONLY);
  if (dir < 0 || fsync(dir)) {
    if (dir >= 0)
      close(dir);
    snprintf(e->error, sizeof e->error, "Directory sync failed; WAL retained.");
    return 0;
  }
  close(dir);
#endif
#endif
  for (int i = 0; i < DBX_BUFFER_SLOTS; i++)
    e->buffer.frames[i].valid = 0;
  e->checkpoint_revision = e->db.revision;
  filename(e, dest, "dbx.wal");
  f = fopen(dest, "wb");
  if (!f) {
    snprintf(e->error, sizeof e->error,
             "Checkpoint installed; WAL could not be reset (safe to reopen).");
    return 0;
  }
  ok = sync_file(f);
  if (fclose(f))
    ok = 0;
  if (!ok) {
    e->poisoned = 1;
    snprintf(e->error, sizeof e->error,
             "Checkpoint installed, WAL reset failed. Reopen DBX.");
    return 0;
  }
  e->wal_bytes = 0;
  return 1;
}
void dbx_pages(DbxEngine *e, FILE *out) {
  fprintf(out, "PAGE STORE | fixed %d-byte pages, %d-byte headers, CRC32\n",
          DBX_PAGE_SIZE, 16);
  char name[640];
  filename(e, name, "dbx.pages");
  FILE *f = fopen(name, "rb");
  if (!f) {
    fprintf(out,
            "No checkpoint yet. Committed writes remain durable in the WAL.\n");
    return;
  }
  fseek(f, 0, SEEK_END);
  long length = ftell(f);
  fclose(f);
  size_t n = (size_t)length / DBX_PAGE_SIZE;
  fprintf(out, "%zu pages | checkpoint revision %llu | WAL %llu bytes\n", n,
          (unsigned long long)e->checkpoint_revision,
          (unsigned long long)e->wal_bytes);
  for (size_t i = 0; i < n && i < 16; i++) {
    unsigned char page[DBX_PAGE_SIZE];
    if (!dbx_buffer_read(e, (uint32_t)i, page)) {
      fprintf(out, "ERROR %s\n", e->error);
      return;
    }
    fprintf(out, "Page %zu | used %u / %d | CRC32 %08x\n", i, get32(page + 8),
            PAYLOAD, get32(page + 12));
  }
  if (n > 16)
    fprintf(out, "... 16-page preview (use .readpage N for other pages)\n");
  fprintf(out,
          "Actual buffer I/O: hits=%llu misses=%llu reads=%llu evictions=%llu "
          "writes=%llu\n",
          (unsigned long long)e->buffer.hits,
          (unsigned long long)e->buffer.misses,
          (unsigned long long)e->buffer.reads,
          (unsigned long long)e->buffer.evictions,
          (unsigned long long)e->buffer.writes);
  for (int i = 0; i < DBX_BUFFER_SLOTS; i++)
    if (e->buffer.frames[i].valid)
      fprintf(out, "  frame %d -> page %u | LRU tick %llu\n", i,
              e->buffer.frames[i].page,
              (unsigned long long)e->buffer.frames[i].used);
  fprintf(out, "Pages store a portable MVCC image stream. Index nodes are "
               "currently rebuilt in memory, not stored as B+ disk pages.\n");
}
