/* clocks.h -- keep the console at its full handheld speed while the game runs.
 * See clocks.c. MIT license; see LICENSE. */
#ifndef __CLOCKS_H__
#define __CLOCKS_H__

void clocks_init(void);             // once, after config is read
void clocks_tick(int focused);      // about once a second, main thread
void clocks_restore(void);          // before the process ends

#endif