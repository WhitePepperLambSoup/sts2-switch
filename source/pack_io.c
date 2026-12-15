/* pack_io.c -- the .pck files and sts2.glyphs, opened once and read by offset.
 *
 * Godot opens the pack again for every resource it loads out of it: fopen, a
 * 64 KB stdio buffer, seek, read, fclose, often three or four times for one
 * texture. On this console that is expensive twice over. Each open is a path
 * walk on the SD card, and a FAT32 card keeps the position of a file as a chain
 * of clusters: a fresh handle has to follow that chain from the start to reach
 * an offset 1.5 GB into the pack.
 *
 * So each pack is opened once, for good, and what the engine gets is a cursor
 * into it. Reads go straight to the file system service by offset, which also
 * means that:
 *
 *   - they take no newlib file descriptor. devkitPro's descriptor table is not
 *     safe against opens and closes on other threads, and that race has crashed
 *     this game before;
 *   - large reads land in the caller's buffer in one request instead of being
 *     copied out of a stdio buffer 64 KB at a time;
 *   - several threads can read at the same time.
 *
 * Small reads (headers, string tables) are served from a buffer that belongs to
 * the cursor and is kept for the next one.
 *
 * MIT license; see LICENSE. */
#include <stdlib.h>
#include <string.h>
#include <switch.h>

#include "pack_io.h"
#include "perf.h"
#include "util.h"

#define MAX_PACKS   8
#define MAX_CURSORS 48
#define BUF_SIZE    (64 * 1024)

typedef struct {
  char   path[256];
  FsFile file;
  s64    size;
} Pack;

typedef struct {
  int      used;
  Pack    *pack;
  int64_t  pos;
  int64_t  buf_at;    // pack offset of buf[0]
  size_t   buf_len;
  uint8_t *buf;       // allocated on first use, kept for the next owner
  uint8_t  eof, err;
} Cursor;

static Mutex  s_lock;
static Pack   s_packs[MAX_PACKS];
static int    s_pack_count;
static Cursor s_cur[MAX_CURSORS];

int pack_is(const void *f) {
  return (const uint8_t *)f >= (const uint8_t *)s_cur &&
         (const uint8_t *)f <  (const uint8_t *)(s_cur + MAX_CURSORS);
}

static Pack *find_pack(const char *path) {   // s_lock held
  for (int i = 0; i < s_pack_count; i++)
    if (!strcmp(s_packs[i].path, path)) return &s_packs[i];
  if (s_pack_count == MAX_PACKS) return NULL;

  // "sdmc:/switch/x.pck" or "/switch/x.pck". Any other device is left to stdio.
  const char *p = path;
  if (!strncmp(p, "sdmc:", 5)) p += 5;
  if (*p != '/' || !strncmp(p, "/romfs", 6)) return NULL;
  FsFileSystem *fs = fsdevGetDeviceFileSystem("sdmc");
  if (!fs) return NULL;

  static char fs_path[FS_MAX_PATH];
  strlcpy(fs_path, p, sizeof(fs_path));
  Pack *k = &s_packs[s_pack_count];
  if (R_FAILED(fsFsOpenFile(fs, fs_path, FsOpenMode_Read, &k->file))) return NULL;
  if (R_FAILED(fsFileGetSize(&k->file, &k->size)) || k->size <= 0) {
    fsFileClose(&k->file);
    return NULL;
  }
  strlcpy(k->path, path, sizeof(k->path));
  s_pack_count++;
  debugPrintf("[pack] %s: %lld MB, held open\n", path, (long long)(k->size >> 20));
  return k;
}

FILE *pack_open(const char *path, const char *mode) {
  const size_t n = path ? strlen(path) : 0;
  if (n < 8 || n >= sizeof(s_packs[0].path)) return NULL;
  if (strcmp(path + n - 4, ".pck") && strcmp(path + n - 7, ".glyphs")) return NULL;
  if (mode[0] != 'r' || strchr(mode, '+')) return NULL;

  Cursor *c = NULL;
  mutexLock(&s_lock);
  Pack *k = find_pack(path);
  if (k) {
    // Prefer a slot that already has its buffer.
    for (int i = 0; i < MAX_CURSORS; i++) {
      if (s_cur[i].used) continue;
      if (!c) c = &s_cur[i];
      if (s_cur[i].buf) { c = &s_cur[i]; break; }
    }
    if (c) c->used = 1;
  }
  mutexUnlock(&s_lock);
  if (!c) return NULL;

  c->pack = k;
  c->pos = 0;
  c->buf_at = 0;
  c->buf_len = 0;
  c->eof = c->err = 0;
  return (FILE *)c;
}

static size_t read_at(Cursor *c, int64_t at, void *dst, size_t len) {
  if (at >= c->pack->size) return 0;
  if ((int64_t)len > c->pack->size - at) len = (size_t)(c->pack->size - at);
  u64 got = 0;
  const uint64_t t = perf_begin();
  const Result rc = fsFileRead(&c->pack->file, at, dst, len, FsReadOption_None, &got);
  perf_end(PERF_READ, t, (size_t)got);
  if (R_FAILED(rc)) {
    static int told;
    if (told < 8) {
      told++;
      debugPrintf("[pack] read %zu at %lld failed: 0x%x\n", len, (long long)at, rc);
    }
    c->err = 1;
    return 0;
  }
  return (size_t)got;
}

size_t pack_read(FILE *f, void *dst, size_t len) {
  Cursor *c = (Cursor *)f;
  uint8_t *out = dst;
  size_t done = 0;
  while (done < len) {
    if (c->pos >= c->buf_at && c->pos < c->buf_at + (int64_t)c->buf_len) {
      const size_t off = (size_t)(c->pos - c->buf_at);
      size_t n = c->buf_len - off;
      if (n > len - done) n = len - done;
      memcpy(out + done, c->buf + off, n);
      done += n;
      c->pos += n;
      continue;
    }
    if (c->pos >= c->pack->size) { c->eof = 1; break; }

    const size_t want = len - done;
    if (!c->buf && want < BUF_SIZE) c->buf = malloc(BUF_SIZE);
    if (want >= BUF_SIZE || !c->buf) {
      const size_t n = read_at(c, c->pos, out + done, want);
      if (!n) break;
      done += n;
      c->pos += n;
      continue;
    }
    c->buf_len = 0;
    const size_t n = read_at(c, c->pos, c->buf, BUF_SIZE);
    if (!n) break;
    c->buf_at = c->pos;
    c->buf_len = n;
  }
  return done;
}

int pack_seek(FILE *f, int64_t off, int whence) {
  Cursor *c = (Cursor *)f;
  const int64_t base = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? c->pos : c->pack->size;
  if (base + off < 0) return -1;
  c->pos = base + off;
  c->eof = 0;
  return 0;
}

int64_t pack_tell(FILE *f)  { return ((Cursor *)f)->pos; }
int     pack_eof(FILE *f)   { return ((Cursor *)f)->eof; }
int     pack_error(FILE *f) { return ((Cursor *)f)->err; }

int pack_close(FILE *f) {
  Cursor *c = (Cursor *)f;
  mutexLock(&s_lock);
  c->used = 0;
  mutexUnlock(&s_lock);
  return 0;
}