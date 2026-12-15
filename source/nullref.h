/* nullref.h -- managed null references become exceptions. See nullref.c.
 * MIT license; see LICENSE. */

#ifndef __NULLREF_H__
#define __NULLREF_H__

#include <stdint.h>

typedef struct { uintptr_t start, end; } NullRefRange;
extern NullRefRange sts2_nullref_range;   // start == 0: off

// [start, end) is libsts2.so as loaded.
void sts2_nullref_enable(uintptr_t start, uintptr_t end);

#endif
