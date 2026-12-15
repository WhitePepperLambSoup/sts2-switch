/* pack_io.h -- reads from the game's .pck files without stdio. See pack_io.c.
 * MIT license; see LICENSE. */
#ifndef __PACK_IO_H__
#define __PACK_IO_H__

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>

// NULL when this path/mode is not a pack opened for reading, or the pack cannot
// be opened this way. The caller then uses the ordinary fopen().
FILE *pack_open(const char *path, const char *mode);

int     pack_is(const void *f);          // 1 = one of ours; use the calls below
size_t  pack_read(FILE *f, void *dst, size_t len);
int     pack_seek(FILE *f, int64_t off, int whence);
int64_t pack_tell(FILE *f);
int     pack_eof(FILE *f);
int     pack_error(FILE *f);
int     pack_close(FILE *f);

#endif