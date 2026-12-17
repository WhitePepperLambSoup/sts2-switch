/* armhost.c -- runs the real sts2.elf on a PC, under ARM64 Linux emulation.
 *
 * WHY. Three of the first five hardware failures of v0.115.0 were in the seam
 * between the game's ARM64 binaries and this wrapper: an import that skipped its
 * shim, an errno with another number, an ioctl that claimed success. The Windows
 * smoke test cannot see any of them, because it runs neither side of that seam.
 *
 * WHAT. A freestanding Linux/arm64 program that maps sts2.elf unmodified, points
 * the Horizon system calls in it at the implementations below, and jumps to its
 * _start. From there on everything is the real thing: libnx's startup, newlib,
 * the module loader, every shim, libgodot_android.so and libsts2.so. Threads,
 * mutex hand-over, code memory, the process exception entry and the SD card's
 * rules (rename refuses to overwrite, inode 0, newlib errno numbers) behave like
 * the console's.
 *
 * WHAT NOT. No audible sound, no input, and time passes at emulator speed.
 * Without --gpu the engine runs with --headless.
 *
 * --gpu: the real Vulkan driver (NVK, linked into sts2.elf) on top of a stand-in
 * for the kernel's GPU driver. Memory, address spaces, channels and the window
 * exist; command buffers are accepted and only their semaphore releases are
 * carried out, so nothing is drawn. But every shader goes through the same
 * compiler into the same GM20B code, which is what tools/armhost/warm.sh uses to
 * fill the shader caches that ship with the game.
 *
 * Build and run with tools/armhost/run.sh inside the devkitA64 container.
 *
 * MIT license; see LICENSE. */

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <reent.h>
#include <sys/iosupport.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <switch/nvidia/ioctl.h>

typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int32_t s32; typedef int64_t s64;
typedef u32 Result, Handle;

// ---------------------------------------------------------------------------
// Linux
// ---------------------------------------------------------------------------

static inline long sys6(long n, long a, long b, long c, long d, long e, long f) {
  register long x8 __asm__("x8") = n;
  register long x0 __asm__("x0") = a; register long x1 __asm__("x1") = b;
  register long x2 __asm__("x2") = c; register long x3 __asm__("x3") = d;
  register long x4 __asm__("x4") = e; register long x5 __asm__("x5") = f;
  __asm__ volatile("svc 0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5) : "memory", "cc");
  return x0;
}
#define SC(n, ...) SC_(n, ##__VA_ARGS__, 0, 0, 0, 0, 0, 0)
#define SC_(n, a, b, c, d, e, f, ...) sys6(n, (long)(a), (long)(b), (long)(c), (long)(d), (long)(e), (long)(f))

enum {
  NR_getcwd = 17, NR_mkdirat = 34, NR_unlinkat = 35, NR_renameat = 38, NR_ftruncate = 46,
  NR_openat = 56, NR_close = 57, NR_getdents64 = 61, NR_lseek = 62, NR_read = 63, NR_write = 64, NR_pread64 = 67,
  NR_fstatat = 79, NR_fstat = 80, NR_fsync = 82, NR_exit = 93, NR_exit_group = 94,
  NR_futex = 98, NR_nanosleep = 101, NR_clock_gettime = 113, NR_sched_yield = 124,
  NR_tgkill = 131, NR_sigaltstack = 132, NR_rt_sigaction = 134, NR_rt_sigreturn = 139, NR_getpid = 172,
  NR_gettid = 178, NR_munmap = 215, NR_clone = 220, NR_mmap = 222, NR_mprotect = 226, NR_getrandom = 278,
};
#define AT_FDCWD_L -100

struct lstat { u64 dev, ino; u32 mode, nlink, uid, gid; u64 rdev, pad1; s64 size; s32 blksize, pad2; s64 blocks;
               s64 at, atn, mt, mtn, ct, ctn; u32 un[2]; };
struct lts { s64 s, n; };

void *memcpy(void *d, const void *s, size_t n) { u8 *a = d; const u8 *b = s;
  while (n >= 8) { *(u64 *)a = *(const u64 *)b; a += 8; b += 8; n -= 8; } while (n--) *a++ = *b++; return d; }
void *memset(void *d, int c, size_t n) { u8 *a = d; while (n--) { *a++ = (u8)c; __asm__ volatile(""); } return d; }
static size_t slen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
static int seq(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static int sstarts(const char *s, const char *p) { while (*p) if (*s++ != *p++) return 0; return 1; }

// One write per line, so threads do not interleave.
static void vsay(const char *f, va_list ap) {
  char b[1200]; size_t n = 0;
  #define PUT(c) do { if (n < sizeof(b) - 1) b[n++] = (c); } while (0)
  for (; *f; f++) {
    if (*f != '%') { PUT(*f); continue; }
    f++;
    if (*f == 's') { const char *s = va_arg(ap, const char *); if (!s) s = "(null)"; while (*s) PUT(*s++); }
    else if (*f == 'x') { u64 v = va_arg(ap, u64); char t[17]; int i = 0; do { t[i++] = "0123456789abcdef"[v & 15]; v >>= 4; } while (v); PUT('0'); PUT('x'); while (i) PUT(t[--i]); }
    else if (*f == 'd') { s64 v = va_arg(ap, s64); if (v < 0) { PUT('-'); v = -v; } char t[24]; int i = 0; do { t[i++] = '0' + v % 10; v /= 10; } while (v); while (i) PUT(t[--i]); }
    else PUT(*f);
  }
  SC(NR_write, 2, b, n);
}
static void say(const char *f, ...) { va_list ap; va_start(ap, f); vsay(f, ap); va_end(ap); }  // %s %x %d, all 64-bit
#define S(x) ((s64)(x))
#define X(x) ((u64)(uintptr_t)(x))
static void die(const char *why) { say("[host] FATAL: %s\n", why); SC(NR_exit_group, 99); for (;;); }

static void *map_at(void *at, size_t len, int prot, int fixed) {
  long r = SC(NR_mmap, at, len, prot, 0x4022 /* PRIVATE|ANON|NORESERVE */ | (fixed ? 0x100000 : 0), -1, 0);
  if (r < 0 && r > -4096) return NULL;
  return (void *)r;
}
static void protect(const void *a, size_t len, int prot) {
  long r = SC(NR_mprotect, (uintptr_t)a & ~0xfffull, ((uintptr_t)a & 0xfff) + len, prot);
  if (r) say("[host] mprotect(%x, %x, %d) = %d\n", X(a), (u64)len, S(prot), S(r));
}
static long futex(void *a, int op, u32 v, const struct lts *t, u32 v3) { return SC(NR_futex, a, op | 128, v, t, 0, v3); }

// --slow N: the program sees time pass N times slower than it does, which makes
// up for the emulator being slower than the console. Every wait is stretched to
// match, so timeouts keep their meaning.
static u64 s_slow = 1;
static u64 now_ns(void) { struct lts t; SC(NR_clock_gettime, 1, &t); return (u64)t.s * 1000000000ull + (u64)t.n; }

// ---------------------------------------------------------------------------
// Threads
// ---------------------------------------------------------------------------

typedef struct { u64 x[9], lr, sp, pc; u32 pstate, afsr0, afsr1, esr; u64 far; } ExcFrame;

#define MAX_THREADS 256
typedef struct Thr {
  u32 handle, used, started, exited, tid;
  void *entry, *arg, *stack_top;
  u8 *tls;
  ExcFrame exc;
  u8 *exc_stack;        // what Horizon's exception entry runs on
  u8 *sig_stack;        // what our Linux signal handler runs on
  // kernel synchronisation: at most one thing at a time
  struct Thr *next; u32 *wait_addr; u32 *wait_mutex; u32 wait_tag; u32 woken, timed_out;
} Thr;
static Thr s_thr[MAX_THREADS];

static inline Thr *self(void) { u64 t; __asm__("mrs %0, s3_3_c13_c0_5" : "=r"(t)); return *(Thr **)(t + 0x200); }
static inline void set_tls(void *t) { __asm__ volatile("msr s3_3_c13_c0_5, %0" : : "r"(t)); }

static u32 s_klock;
static void klock(void) { u32 e = 0; int spin = 0;
  while (!__atomic_compare_exchange_n(&s_klock, &e, 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) { e = 0; if (++spin > 50) SC(NR_sched_yield); } }
static void kunlock(void) { __atomic_store_n(&s_klock, 0, __ATOMIC_RELEASE); }

static Thr *s_mutex_waiters, *s_cv_waiters;
static void enqueue(Thr **q, Thr *t) { t->next = NULL; while (*q) q = &(*q)->next; *q = t; }
static int unqueue(Thr **q, Thr *t) { for (; *q; q = &(*q)->next) if (*q == t) { *q = t->next; return 1; } return 0; }
static void wake(Thr *t) { __atomic_store_n(&t->woken, 1, __ATOMIC_RELEASE); futex(&t->woken, 1, 1, NULL, 0); }
static void sleep_until_woken(Thr *t) { while (!__atomic_load_n(&t->woken, __ATOMIC_ACQUIRE)) futex(&t->woken, 0, 0, NULL, 0); }

#define WAITERS 0x40000000u
static void mutex_release_locked(u32 *m) {
  Thr *n = NULL; int more = 0;
  for (Thr *t = s_mutex_waiters; t; t = t->next) if (t->wait_addr == m) { if (!n) n = t; else { more = 1; break; } }
  if (!n) { __atomic_store_n(m, 0, __ATOMIC_RELEASE); return; }
  unqueue(&s_mutex_waiters, n);
  __atomic_store_n(m, n->wait_tag | (more ? WAITERS : 0), __ATOMIC_RELEASE);
  wake(n);
}
static Result h_svcArbitrateLock(u32 owner, u32 *m, u32 me) {
  Thr *t = self();
  klock();
  if (__atomic_load_n(m, __ATOMIC_ACQUIRE) != (owner | WAITERS)) { kunlock(); return 0; }
  t->wait_addr = m; t->wait_tag = me; t->woken = 0;
  enqueue(&s_mutex_waiters, t);
  kunlock();
  sleep_until_woken(t);
  return 0;
}
static Result h_svcArbitrateUnlock(u32 *m) { klock(); mutex_release_locked(m); kunlock(); return 0; }

static Result h_svcWaitProcessWideKeyAtomic(u32 *m, u32 *key, u32 me, u64 timeout) {
  Thr *t = self();
  klock();
  t->wait_addr = key; t->wait_mutex = m; t->wait_tag = me; t->woken = 0;
  enqueue(&s_cv_waiters, t);
  __atomic_store_n(key, 1, __ATOMIC_RELEASE);
  mutex_release_locked(m);
  kunlock();
  if ((s64)timeout < 0) { sleep_until_woken(t); return 0; }
  const u64 end = now_ns() + timeout * s_slow;
  while (!__atomic_load_n(&t->woken, __ATOMIC_ACQUIRE)) {
    const u64 n = now_ns();
    if (n >= end) {
      klock();
      const int was = unqueue(&s_cv_waiters, t);
      kunlock();
      if (was) return 0xEA01;          // timed out; the caller re-locks the mutex
      sleep_until_woken(t);            // signalled just now: we are owed the mutex
      return 0;
    }
    struct lts d = { (s64)((end - n) / 1000000000ull), (s64)((end - n) % 1000000000ull) };
    futex(&t->woken, 0, 0, &d, 0);
  }
  return 0;
}
static void h_svcSignalProcessWideKey(u32 *key, s32 count) {
  klock();
  while (count != 0) {
    Thr *t = s_cv_waiters;
    while (t && t->wait_addr != key) t = t->next;
    if (!t) break;
    unqueue(&s_cv_waiters, t);
    if (count > 0) count--;
    // The woken thread leaves the kernel owning the mutex.
    u32 *m = t->wait_mutex, v = __atomic_load_n(m, __ATOMIC_ACQUIRE);
    for (;;) {
      const u32 nv = v ? (v | WAITERS) : t->wait_tag;
      if (__atomic_compare_exchange_n(m, &v, nv, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) break;
    }
    if (v == 0) wake(t);
    else { t->wait_addr = m; enqueue(&s_mutex_waiters, t); }
  }
  int left = 0;
  for (Thr *t = s_cv_waiters; t; t = t->next) if (t->wait_addr == key) left = 1;
  if (!left) __atomic_store_n(key, 0, __ATOMIC_RELEASE);
  kunlock();
}

static Result h_svcWaitForAddress(u32 *a, u32 type, s64 value, s64 timeout) {
  const s32 cur = (s32)__atomic_load_n(a, __ATOMIC_ACQUIRE);
  if (type == 2) { if (cur != (s32)value) return 0xFA01; }
  else {
    if (!(cur < (s32)value)) return 0xFA01;
    if (type == 1) __atomic_sub_fetch(a, 1, __ATOMIC_ACQ_REL);
  }
  const u32 expect = type == 1 ? (u32)cur - 1 : (u32)cur;
  if (timeout == 0) return 0xEA01;
  if (timeout > 0) timeout *= (s64)s_slow;
  struct lts d = { timeout / 1000000000, timeout % 1000000000 };
  const long r = futex(a, 0, expect, timeout < 0 ? NULL : &d, 0);
  return r == -110 ? 0xEA01 : 0;
}
static Result h_svcSignalToAddress(u32 *a, u32 type, s32 value, s32 count) {
  if (type == 1) { u32 e = (u32)value; if (!__atomic_compare_exchange_n(a, &e, e + 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return 0xFA01; }
  else if (type == 2) say("[host] SignalToAddress type 2 is approximated\n");
  futex(a, 1, count <= 0 ? 0x7fffffff : (u32)count, NULL, 0);
  return 0;
}

static void thread_prepare(Thr *t) {
  t->tls = map_at(NULL, 0x1000, 3, 0);
  *(Thr **)(t->tls + 0x200) = t;
  t->exc_stack = map_at(NULL, 0x10000, 3, 0);
  // Aligned and labelled: the kernel clears TPIDR2_EL0 on the way into a signal
  // handler, so self() means nothing there and the stack has to say whose it is.
  t->sig_stack = (u8 *)((X(map_at(NULL, 0x20000, 3, 0)) + 0xffff) & ~0xffffull);
  *(Thr **)t->sig_stack = t;
}
static Thr *self_in_signal(void) {
  Thr *t = *(Thr **)(X(__builtin_frame_address(0)) & ~0xffffull);
  set_tls(t->tls);
  return t;
}
static void use_sig_stack(Thr *t) {
  struct { void *sp; s32 flags; size_t size; } ss = { t->sig_stack, 0, 0x10000 };
  SC(NR_sigaltstack, &ss, 0);
}

static Result h_svcCreateThread(Handle *out, void *entry, void *arg, void *stack_top, int prio, int cpu) {
  (void)prio; (void)cpu;
  klock();
  Thr *t = NULL;
  for (int i = 1; i < MAX_THREADS; i++) if (!s_thr[i].used) { t = &s_thr[i]; t->used = 1; t->handle = 0x100 + (u32)i; break; }
  kunlock();
  if (!t) die("out of thread slots");
  t->entry = entry; t->arg = arg; t->stack_top = stack_top; t->started = t->exited = 0;
  if (!t->tls) thread_prepare(t);
  else { memset(t->tls, 0, 0x1000); *(Thr **)(t->tls + 0x200) = t; }
  *out = t->handle;
  return 0;
}
static Thr *thr_of(Handle h) { const u32 i = h - 0x100; return i < MAX_THREADS && s_thr[i].used ? &s_thr[i] : NULL; }

__attribute__((used)) static void child_main(Thr *t) {
  set_tls(t->tls);
  __asm__ volatile("msr tpidr_el0, xzr");
  use_sig_stack(t);
  __atomic_store_n(&t->tid, (u32)SC(NR_gettid), __ATOMIC_RELEASE);
  ((void (*)(void *))t->entry)(t->arg);
  die("a thread entry returned");
}
// clone into child_main(t) on the thread's own stack
long start_thread_raw(long flags, void *sp, Thr *t);
__asm__(
  ".global start_thread_raw\nstart_thread_raw:\n"
  "  mov x9, x2\n  mov x2, #0\n  mov x3, #0\n  mov x4, #0\n  mov x8, #220\n  svc #0\n"
  "  cbz x0, 1f\n  ret\n"
  "1: mov x0, x9\n  mov x29, #0\n  mov x30, #0\n  bl child_main\n");

static Result h_svcStartThread(Handle h) {
  Thr *t = thr_of(h);
  if (!t) return 0xE401;
  t->started = 1;
  const long r = start_thread_raw(0x50f00 /* VM|FS|FILES|SIGHAND|THREAD|SYSVSEM */, t->stack_top, t);
  if (r < 0) { say("[host] clone = %d\n", S(r)); die("clone"); }
  return 0;
}
static void h_svcExitThread(void) {
  Thr *t = self();
  // No stack from here on: whoever waits for us unmaps it.
  register long x0 __asm__("x0") = (long)&t->exited;
  __asm__ volatile("mov w1, #1\n stlr w1, [x0]\n mov x1, #129\n mov w2, #0x7fffffff\n mov x3, #0\n"
                   "mov x8, #98\n svc #0\n mov x0, #0\n mov x8, #93\n svc #0\n" : : "r"(x0) : "x1", "x2", "x3", "x8");
  __builtin_unreachable();
}

static Result h_svcWaitSynchronization(s32 *idx, const Handle *hs, s32 n, u64 timeout) {
  const u64 start = now_ns();
  for (;;) {
    for (s32 i = 0; i < n; i++) {
      Thr *t = thr_of(hs[i]);
      if (t && __atomic_load_n(&t->exited, __ATOMIC_ACQUIRE)) { if (idx) *idx = i; return 0; }
    }
    if ((s64)timeout >= 0 && now_ns() - start >= timeout * s_slow) return 0xEA01;
    struct lts d = { 0, 1000000 };
    SC(NR_nanosleep, &d, 0);
  }
}
static Result h_svcCloseHandle(Handle h) {
  Thr *t = thr_of(h);
  if (t) {
    // A thread that is marked exited may still be between its last two syscalls.
    if (t->exited) { struct lts d = { 0, 2000000 }; SC(NR_nanosleep, &d, 0); }
    t->tid = 0;
    __atomic_store_n(&t->used, 0, __ATOMIC_RELEASE);
  }
  return 0;
}
static void h_svcSleepThread(s64 ns) {
  if (ns <= 0) { SC(NR_sched_yield); return; }
  ns *= (s64)s_slow;
  struct lts d = { ns / 1000000000, ns % 1000000000 };
  while (SC(NR_nanosleep, &d, &d) == -4) {}
}
static Result h_svcGetThreadId(u64 *out, Handle h) {
  Thr *t = h == 0xFFFF8000u ? self() : thr_of(h);
  if (!t) return 0xE401;
  *out = 1000 + (u64)(t - s_thr);
  return 0;
}

// ---------------------------------------------------------------------------
// Memory
// ---------------------------------------------------------------------------

typedef struct { u64 start, end; u32 perm, type; const char *what; } Region;
static Region s_reg[512]; static int s_nreg;
static void region(const void *a, size_t len, u32 perm, u32 type, const char *what) {
  klock();
  int i = 0;
  while (i < s_nreg && s_reg[i].start != X(a)) i++;
  if (i == s_nreg) { if (s_nreg == 512) { kunlock(); die("region table"); } s_nreg++; }
  s_reg[i] = (Region){ X(a), X(a) + len, perm, type, what };
  kunlock();
}
static Region *region_of(u64 a) { for (int i = 0; i < s_nreg; i++) if (a >= s_reg[i].start && a < s_reg[i].end) return &s_reg[i]; return NULL; }

#define HEAP_AT 0x5A00000000ull
#define TOTAL_MEM 0xCD500000ull       // what a Switch application gets: 3285 MB
static u64 s_heap_size, s_image_size;

static Result h_svcSetHeapSize(void **out, u64 size) {
  if (!s_heap_size && !map_at((void *)HEAP_AT, size, 3, 1)) die("heap");
  s_heap_size = size;
  region((void *)HEAP_AT, size, 3, 5, "heap");
  *out = (void *)HEAP_AT;
  return 0;
}
static void *h_virtmemFind(size_t size, size_t guard) { (void)guard;
  // A guard page either side, as on the console.
  u8 *p = map_at(NULL, size + 0x2000, 0, 0);
  return p ? p + 0x1000 : NULL;
}
static void *h_virtmemAddReservation(void *m, size_t s) { (void)s; return m; }

static Result h_svcMapMemory(void *dst, void *src, u64 size) {
  protect(dst, size, 3); memcpy(dst, src, size); protect(src, size, 0);
  region(dst, size, 3, 11, "stack");
  return 0;
}
static Result h_svcUnmapMemory(void *dst, void *src, u64 size) {
  if ((s64)(uintptr_t)dst < 0) return 0xD401;
  protect(src, size, 3); memcpy(src, dst, size);
  region(dst, 0, 0, 0, "gone");
  SC(NR_munmap, (u8 *)dst - 0x1000, size + 0x2000);
  return 0;
}
// --poke offset=old:new replaces one instruction of libsts2.so in memory. For
// reaching parts of the game that a release build keeps off (run.sh, AUTOSLAY).
static struct { u64 off; u32 old, val; } s_patch[16]; static int s_npatch;

static Result h_svcMapProcessCodeMemory(Handle p, u64 dst, u64 src, u64 size) { (void)p;
  protect((void *)dst, size, 3); memcpy((void *)dst, (void *)src, size);
  if (size > 0x6000000) for (int i = 0; i < s_npatch; i++) {
    u32 *at = (u32 *)(dst + s_patch[i].off);
    if (*at != s_patch[i].old) { say("[host] +%x holds %x, not %x\n", s_patch[i].off, (u64)*at, (u64)s_patch[i].old); die("--poke is for another build"); }
    *at = s_patch[i].val;
  }
  protect((void *)src, size, 0);
  region((void *)dst, size, 5, 9, "module");
  say("[host] module mapped at %x + %x\n", dst, size);
  return 0;
}
static Result h_svcUnmapProcessCodeMemory(Handle p, u64 dst, u64 src, u64 size) { (void)p;
  protect((void *)dst, size, 3); protect((void *)src, size, 3); memcpy((void *)src, (void *)dst, size); protect((void *)dst, size, 0);
  region((void *)dst, 0, 0, 0, "gone");
  return 0;
}
static Result h_svcSetProcessMemoryPermission(Handle p, u64 a, u64 size, u32 perm) { (void)p; protect((void *)a, size, (int)perm); return 0; }
static Result h_svcSetMemoryPermission(void *a, u64 size, u32 perm) {
  if (X(a) & 0xfff || size & 0xfff) { say("[host] SetMemoryPermission(%x, %x): not page aligned\n", X(a), size); return 0xCC01; }
  protect(a, size, (int)perm); return 0;
}

typedef struct { u64 addr, size; u32 type, attr, perm, ipc, dev, pad; } MemoryInfo;
static Result h_svcQueryMemory(MemoryInfo *mi, u32 *pi, u64 a) {
  if (pi) *pi = 0;
  memset(mi, 0, sizeof(*mi));
  klock();
  Region *r = region_of(a);
  if (r) { mi->addr = r->start; mi->size = r->end - r->start; mi->type = r->type; mi->perm = r->perm; }
  else {
    u64 lo = 0, hi = 1ull << 39;
    for (int i = 0; i < s_nreg; i++) { if (s_reg[i].end <= a && s_reg[i].end > lo) lo = s_reg[i].end; if (s_reg[i].start > a && s_reg[i].start < hi) hi = s_reg[i].start; }
    mi->addr = lo; mi->size = hi - lo;
  }
  kunlock();
  return 0;
}
static Result h_svcGetInfo(u64 *out, u32 id, Handle h, u64 sub) { (void)h; (void)sub;
  switch (id) {
    case 6: case 21: *out = TOTAL_MEM; return 0;
    case 7: case 22: *out = s_image_size + s_heap_size + 0x800000; return 0;
    case 0: *out = 7; return 0;             // cores 0..2
    case 1: *out = 0xFFFFFFFF0000000ull; return 0;
    case 8: *out = 0; return 0;             // no debugger
    case 11: SC(NR_getrandom, out, 8, 0); return 0;
    case 4: *out = HEAP_AT; return 0;
    case 5: *out = 0x200000000ull; return 0;
    case 12: *out = 0x8000000ull; return 0;
    case 13: *out = 0x7FF8000000ull; return 0;
    case 14: *out = 0x7000000000ull; return 0;
    case 15: *out = 0x80000000ull; return 0;
    case 65000: *out = 0; return 0;         // Atmosphere's own: "this is a real console"
    default: say("[host] GetInfo(%d) refused\n", S(id)); return 0xF001;
  }
}

// ---------------------------------------------------------------------------
// The SD card, as newlib sees it through libnx's fsdev
// ---------------------------------------------------------------------------

static const char *s_root = "/sd";
static char s_cwd[512] = "/";
static int s_trace_fs;

static int err_out(struct _reent *r, long e) {
  int v = (int)-e;                         // Linux -> newlib; equal below 35
  switch (v) { case 39: v = 90; break; case 36: v = 91; break; case 40: v = 92; break; case 38: v = 88; break; case 95: v = 134; break; }
  r->_errno = v;
  return -1;
}
static const char *real_path(const char *p, char *out, size_t cap) {
  for (const char *c = p; *c; c++) if (*c == ':') { p = c + 1; break; }
  size_t n = 0;
  #define ADD(str) for (const char *q = (str); *q; q++) { if (n < cap - 1 && !(*q == '/' && n && out[n - 1] == '/')) out[n++] = *q; }
  ADD(s_root);
  if (*p != '/') { ADD("/"); ADD(s_cwd); }
  ADD("/"); ADD(p);
  out[n] = 0;
  return out;
}

typedef struct { s32 fd; s32 wr; s32 slot; } HFile;
static struct { char path[300]; s32 rd, wr; } s_open[256];
static u32 s_open_lock;

static void note_open(HFile *f, const char *p, int wr) {
  while (__atomic_exchange_n(&s_open_lock, 1, __ATOMIC_ACQUIRE)) {}
  int slot = -1;
  for (int i = 0; i < 256; i++) { if (s_open[i].rd + s_open[i].wr == 0) { if (slot < 0) slot = i; } else if (seq(s_open[i].path, p)) { slot = i; break; } }
  f->slot = slot; f->wr = wr;
  int conflict = 0;
  if (slot >= 0) {
    if (s_open[slot].rd + s_open[slot].wr == 0) { size_t i = 0; while (p[i] && i < 299) { s_open[slot].path[i] = p[i]; i++; } s_open[slot].path[i] = 0; }
    conflict = s_open[slot].wr || (wr && s_open[slot].rd);
    if (wr) s_open[slot].wr++; else s_open[slot].rd++;
  }
  __atomic_store_n(&s_open_lock, 0, __ATOMIC_RELEASE);
  // The console's file system refuses this; Linux does not, so it is only said.
  if (conflict) say("[host] SHARING: %s opened for %s while already open\n", p, wr ? "writing" : "reading");
}
static void note_close(HFile *f) {
  if (f->slot < 0) return;
  while (__atomic_exchange_n(&s_open_lock, 1, __ATOMIC_ACQUIRE)) {}
  if (f->wr) s_open[f->slot].wr--; else s_open[f->slot].rd--;
  __atomic_store_n(&s_open_lock, 0, __ATOMIC_RELEASE);
}
static int is_open(const char *p) { for (int i = 0; i < 256; i++) if (s_open[i].rd + s_open[i].wr && seq(s_open[i].path, p)) return 1; return 0; }

static int fs_open(struct _reent *r, void *fs, const char *path, int flags, int mode) { (void)mode;
  char p[1024]; real_path(path, p, sizeof(p));
  int lf = flags & 3;
  if (flags & 0x0008) lf |= 0x400;
  if (flags & 0x0200) lf |= 0x40;
  if (flags & 0x0400) lf |= 0x200;
  if (flags & 0x0800) lf |= 0x80;
  struct lstat st;
  if (SC(NR_fstatat, AT_FDCWD_L, p, &st, 0) == 0 && (st.mode & 0170000) == 0040000) return err_out(r, -21);
  long fd = SC(NR_openat, AT_FDCWD_L, p, lf, 0644);
  if (s_trace_fs) say("[fs] open %s %x = %d\n", p, (u64)flags, S(fd));
  if (fd < 0) return err_out(r, fd);
  HFile *f = fs; f->fd = (s32)fd;
  note_open(f, p, lf & 3);
  return 0;
}
static int fs_close(struct _reent *r, void *fs) { (void)r; HFile *f = fs; note_close(f); SC(NR_close, f->fd); return 0; }
static ssize_t fs_write(struct _reent *r, void *fs, const char *b, size_t n) { long k = SC(NR_write, ((HFile *)fs)->fd, b, n); return k < 0 ? err_out(r, k) : k; }
static ssize_t fs_read(struct _reent *r, void *fs, char *b, size_t n) {
  size_t got = 0;                          // fsdev fills the buffer unless at the end
  while (got < n) { long k = SC(NR_read, ((HFile *)fs)->fd, b + got, n - got); if (k < 0) return got ? (ssize_t)got : err_out(r, k); if (!k) break; got += (size_t)k; }
  return (ssize_t)got;
}
static off_t fs_seek(struct _reent *r, void *fs, off_t o, int w) { long k = SC(NR_lseek, ((HFile *)fs)->fd, o, w); return k < 0 ? err_out(r, k) : k; }
static int give_stat(struct stat *o, const struct lstat *s) {
  memset(o, 0, sizeof(*o));
  const int dir = (s->mode & 0170000) == 0040000;
  o->st_nlink = 1; o->st_mode = dir ? (S_IFDIR | 0777) : (S_IFREG | 0666);
  o->st_size = dir ? 0 : s->size;
  o->st_atim.tv_sec = s->at; o->st_mtim.tv_sec = s->mt; o->st_ctim.tv_sec = s->ct;
  return 0;                                // st_ino and st_dev stay 0, as with libnx
}
static int fs_fstat(struct _reent *r, void *fs, struct stat *o) { struct lstat s; long k = SC(NR_fstat, ((HFile *)fs)->fd, &s); return k < 0 ? err_out(r, k) : give_stat(o, &s); }
static int fs_stat(struct _reent *r, const char *path, struct stat *o) {
  char p[1024]; struct lstat s;
  long k = SC(NR_fstatat, AT_FDCWD_L, real_path(path, p, sizeof(p)), &s, 0);
  if (s_trace_fs) say("[fs] stat %s = %d\n", p, S(k));
  return k < 0 ? err_out(r, k) : give_stat(o, &s);
}
static int fs_link(struct _reent *r, const char *a, const char *b) { (void)a; (void)b; return err_out(r, -38); }
static int fs_unlink(struct _reent *r, const char *path) {
  char p[1024]; real_path(path, p, sizeof(p));
  if (is_open(p)) say("[host] SHARING: %s deleted while open\n", p);
  long k = SC(NR_unlinkat, AT_FDCWD_L, p, 0);
  if (s_trace_fs) say("[fs] unlink %s = %d\n", p, S(k));
  return k < 0 ? err_out(r, k) : 0;
}
static int fs_chdir(struct _reent *r, const char *path) {
  char p[1024]; struct lstat s;
  long k = SC(NR_fstatat, AT_FDCWD_L, real_path(path, p, sizeof(p)), &s, 0);
  if (k < 0) return err_out(r, k);
  if ((s.mode & 0170000) != 0040000) return err_out(r, -20);
  const char *c = p + slen(s_root); size_t i = 0;
  while (c[i] && i < sizeof(s_cwd) - 1) { s_cwd[i] = c[i]; i++; }
  s_cwd[i] = 0;
  return 0;
}
static int fs_rename(struct _reent *r, const char *a, const char *b) {
  char p[1024], q[1024]; struct lstat s;
  real_path(a, p, sizeof(p)); real_path(b, q, sizeof(q));
  long k = SC(NR_fstatat, AT_FDCWD_L, p, &s, 0);
  if (k < 0) return err_out(r, k);
  if (SC(NR_fstatat, AT_FDCWD_L, q, &s, 0) == 0) return err_out(r, -17);   // never overwrites
  if (is_open(p)) say("[host] SHARING: %s renamed while open\n", p);
  k = SC(NR_renameat, AT_FDCWD_L, p, AT_FDCWD_L, q);
  if (s_trace_fs) say("[fs] rename %s -> %s = %d\n", p, q, S(k));
  return k < 0 ? err_out(r, k) : 0;
}
static int fs_mkdir(struct _reent *r, const char *path, int mode) { (void)mode;
  char p[1024]; real_path(path, p, sizeof(p));
  size_t n = slen(p); while (n > 1 && p[n - 1] == '/') p[--n] = 0;
  long k = SC(NR_mkdirat, AT_FDCWD_L, p, 0777);
  return k < 0 ? err_out(r, k) : 0;
}
static int fs_rmdir(struct _reent *r, const char *path) { char p[1024]; long k = SC(NR_unlinkat, AT_FDCWD_L, real_path(path, p, sizeof(p)), 0x200); return k < 0 ? err_out(r, k) : 0; }
typedef struct { s32 fd; u32 pos, len; char path[600]; u8 buf[2048] __attribute__((aligned(8))); } HDir;
static DIR_ITER *fs_diropen(struct _reent *r, DIR_ITER *st, const char *path) {
  HDir *d = st->dirStruct;
  long fd = SC(NR_openat, AT_FDCWD_L, real_path(path, d->path, sizeof(d->path)), 0x4000, 0);
  if (fd < 0) { err_out(r, fd); return NULL; }
  d->fd = (s32)fd; d->pos = d->len = 0;
  return st;
}
static int fs_dirreset(struct _reent *r, DIR_ITER *st) { (void)r; HDir *d = st->dirStruct; SC(NR_lseek, d->fd, 0, 0); d->pos = d->len = 0; return 0; }
static int fs_dirnext(struct _reent *r, DIR_ITER *st, char *name, struct stat *o) {
  HDir *d = st->dirStruct;
  for (;;) {
    if (d->pos >= d->len) {
      long k = SC(NR_getdents64, d->fd, d->buf, sizeof(d->buf));
      if (k <= 0) return err_out(r, k < 0 ? k : -2);       // end of directory is ENOENT
      d->len = (u32)k; d->pos = 0;
    }
    u8 *e = d->buf + d->pos; d->pos += *(u16 *)(e + 16);
    const char *nm = (const char *)e + 19;
    if (nm[0] == '.' && (!nm[1] || (nm[1] == '.' && !nm[2]))) continue;   // libnx lists neither
    size_t i = 0; while (nm[i] && i < 255) { name[i] = nm[i]; i++; } name[i] = 0;
    if (o) {
      char p[1024]; size_t n = 0; for (const char *q = d->path; *q; q++) p[n++] = *q; p[n++] = '/'; for (i = 0; name[i]; i++) p[n++] = name[i]; p[n] = 0;
      struct lstat s; if (SC(NR_fstatat, AT_FDCWD_L, p, &s, 0) == 0) give_stat(o, &s); else memset(o, 0, sizeof(*o));
    }
    return 0;
  }
}
static int fs_dirclose(struct _reent *r, DIR_ITER *st) { (void)r; SC(NR_close, ((HDir *)st->dirStruct)->fd); return 0; }
static int fs_statvfs(struct _reent *r, const char *p, struct statvfs *b) { (void)r; (void)p; memset(b, 0, sizeof(*b)); b->f_bsize = b->f_frsize = 0x8000; b->f_blocks = 1 << 20; b->f_bfree = b->f_bavail = 1 << 19; b->f_namemax = 255; return 0; }
static int fs_ftruncate(struct _reent *r, void *fs, off_t n) { long k = SC(NR_ftruncate, ((HFile *)fs)->fd, n); return k < 0 ? err_out(r, k) : 0; }
static int fs_fsync(struct _reent *r, void *fs) { (void)r; (void)fs; return 0; }

static devoptab_t s_dev = {
  .name = "sdmc", .structSize = sizeof(HFile), .open_r = fs_open, .close_r = fs_close, .write_r = fs_write, .read_r = fs_read,
  .seek_r = fs_seek, .fstat_r = fs_fstat, .stat_r = fs_stat, .lstat_r = fs_stat, .link_r = fs_link, .unlink_r = fs_unlink, .chdir_r = fs_chdir,
  .rename_r = fs_rename, .mkdir_r = fs_mkdir, .rmdir_r = fs_rmdir, .dirStateSize = sizeof(HDir), .diropen_r = fs_diropen, .dirreset_r = fs_dirreset,
  .dirnext_r = fs_dirnext, .dirclose_r = fs_dirclose, .statvfs_r = fs_statvfs, .ftruncate_r = fs_ftruncate, .fsync_r = fs_fsync,
};

// The same card through the file system service, for source/pack_io.c.
typedef struct { struct { Handle session; u32 own, object; u16 pbuf; } s; } FsFile;   // as in libnx fs.h
static void *h_fsdevGetDeviceFileSystem(const char *name) { (void)name; return s_root[0] ? (void *)s_root : NULL; }
static Result h_fsFsOpenFile(void *fs, const char *path, u32 mode, FsFile *out) { (void)fs;
  char p[1024]; real_path(path, p, sizeof(p));
  if (mode != 1) return 0x202;
  long fd = SC(NR_openat, AT_FDCWD_L, p, 0, 0);
  if (fd < 0) return 0x202;                // path not found
  memset(out, 0, sizeof(*out)); out->s.session = (Handle)fd;
  HFile f; note_open(&f, p, 0);
  return 0;
}
static Result h_fsFileGetSize(FsFile *f, s64 *out) { struct lstat s; if (SC(NR_fstat, f->s.session, &s) < 0) return 0x202; *out = s.size; return 0; }
static Result h_fsFileRead(FsFile *f, s64 off, void *buf, u64 n, u32 opt, u64 *out) { (void)opt;
  u64 got = 0;
  while (got < n) { long k = SC(NR_pread64, f->s.session, (u8 *)buf + got, n - got, off + (s64)got); if (k < 0) return 0x202; if (!k) break; got += (u64)k; }
  *out = got; return 0;
}

// ---------------------------------------------------------------------------
// Exceptions: Linux signal in, Horizon's exception entry out
// ---------------------------------------------------------------------------

typedef struct { u64 flags, link, stack[3]; u8 mask[128]; u64 pad, fault; u64 x[31], sp, pc, pstate; } UCtx;
_Static_assert(offsetof(UCtx, x) == 0xb8, "ucontext");

static u8 *s_base;                         // sts2.elf
static u32 s_exceptions;
void h_svcReturnFromException(Result r);   // only ever traps, see below
__asm__(".global h_svcReturnFromException\nh_svcReturnFromException:\n  udf #0x77\n");

static const char *where(u64 a, u64 *off) { Region *r = region_of(a); if (r) { *off = a - r->start; return r->what; } *off = a; return "?"; }
static void say_pc(const char *tag, u64 a) { u64 o; const char *w = where(a, &o); say("[host]   %s %x  %s+%x\n", tag, a, w, o); }

static void show_thread(Thr *t, UCtx *c) {
  say("[host] thread %d\n", S(t - s_thr)); say_pc("pc", c->pc); say_pc("lr", c->x[30]);
  u64 fp = c->x[29];
  for (int i = 0; i < 24 && fp && !(fp & 7) && region_of(fp); i++) { const u64 *f = (const u64 *)fp; say_pc("  ", f[1]); if (f[0] <= fp) break; fp = f[0]; }
}
static void on_signal(int sig, u8 *info, UCtx *c) {
  Thr *t = self_in_signal();
  if (sig == 4 && c->pc == X(h_svcReturnFromException)) {
    if (c->x[0]) { say("[host] exception not handled (svcReturnFromException(%x))\n", c->x[0]); SC(NR_exit_group, 97); }
    ExcFrame *f = &t->exc;
    for (int i = 0; i < 9; i++) c->x[i] = f->x[i];
    c->x[30] = f->lr; c->sp = f->sp; c->pc = f->pc; c->pstate = f->pstate;
    return;
  }
  if (sig == 10) { show_thread(t, c); return; }    // SIGUSR1: show where this thread is
  const u64 far = *(u64 *)(info + 16);
  const u32 n = __atomic_add_fetch(&s_exceptions, 1, __ATOMIC_RELAXED);
  if (n <= 30) { say("[host] exception #%d: signal %d, address %x, thread %d\n", S(n), S(sig), far, S(t - s_thr)); say_pc("pc", c->pc); say_pc("lr", c->x[30]); }
  if (n > 100000) die("too many exceptions");
  ExcFrame *f = &t->exc;
  for (int i = 0; i < 9; i++) f->x[i] = c->x[i];
  f->lr = c->x[30]; f->sp = c->sp; f->pc = c->pc; f->pstate = (u32)c->pstate;
  f->afsr0 = f->afsr1 = 0; f->far = far;
  const int fetch = sig == 11 && far == c->pc;
  f->esr = sig == 11 || sig == 7 ? (fetch ? 0x82000007u : 0x92000007u) : sig == 5 ? 0xF2000000u : 0x02000000u;
  c->x[0] = sig == 4 ? 0x100 : fetch ? 0x100 : 0x101;
  if (sig == 5) c->x[0] = 0x106;
  c->x[1] = X(f);
  c->sp = X(t->exc_stack + 0x10000);
  c->pc = X(s_base);                       // the process entry, as on the console
}
void sig_restore(void);
__asm__(".global sig_restore\nsig_restore:\n  mov x8, #139\n  svc #0\n");
static void on_dump_all(int sig, u8 *info, UCtx *c) { (void)sig; (void)info;
  Thr *me = self_in_signal();
  show_thread(me, c);
  const long pid = SC(NR_getpid);
  for (int i = 0; i < MAX_THREADS; i++) if (&s_thr[i] != me && s_thr[i].used && s_thr[i].tid && !s_thr[i].exited) {
    SC(NR_tgkill, pid, s_thr[i].tid, 10);
    struct lts d = { 0, 30000000 }; SC(NR_nanosleep, &d, 0);
  }
}
static void catch_signal(int sig, void *fn) {
  struct { void *h; u64 flags; void *rest; u64 mask; } sa = { fn, 0x4 | 0x08000000 | 0x40000000 | 0x04000000, (void *)sig_restore, 0 };
  SC(NR_rt_sigaction, sig, &sa, 0, 8);
}

// --profile FILE: where every thread is, the game thread every 20 ms and the
// others every 160 ms. profile.py turns the file into a list of functions. Records are
// u32 milliseconds, thread, depth, then that many u64 addresses, innermost first.
static long s_prof_fd; static u64 s_prof_t0;
static void on_profile(int sig, u8 *info, UCtx *c) { (void)sig; (void)info;
  Thr *t = self_in_signal();
  struct { u32 ms, thr, n, pad; u64 pc[48]; } r;
  r.ms = (u32)((now_ns() - s_prof_t0) / 1000000); r.thr = (u32)(t - s_thr); r.pad = 0;
  r.pc[0] = c->pc; r.pc[1] = c->x[30]; r.n = 2;
  u64 fp = c->x[29];
  while (r.n < 48 && fp && !(fp & 7) && region_of(fp)) { const u64 *f = (const u64 *)fp; r.pc[r.n++] = f[1]; if (f[0] <= fp) break; fp = f[0]; }
  SC(NR_write, s_prof_fd, &r, 16 + r.n * 8);
}
static void prof_main(void *arg) { (void)arg;
  const long pid = SC(NR_getpid);
  for (u32 tick = 0;; tick++) {
    struct lts d = { 0, 20000000 }; SC(NR_nanosleep, &d, 0);
    for (int i = 0; i < (tick % 8 ? 2 : MAX_THREADS); i++) {
      const u32 tid = __atomic_load_n(&s_thr[i].tid, __ATOMIC_ACQUIRE);
      if (s_thr[i].used && s_thr[i].started && tid && !__atomic_load_n(&s_thr[i].exited, __ATOMIC_ACQUIRE)) SC(NR_tgkill, pid, tid, 27);
    }
  }
}
static void prof_start(const char *path) {
  s_prof_fd = SC(NR_openat, AT_FDCWD_L, path, 01 | 0100 | 01000 | 02000, 0644);
  if (s_prof_fd < 0) die("cannot write the profile");
  s_prof_t0 = now_ns();
  struct { void *h; u64 flags; void *rest; u64 mask; } sa = { on_profile, 0x4 | 0x08000000 | 0x10000000 | 0x04000000, (void *)sig_restore, 0 };
  SC(NR_rt_sigaction, 27, &sa, 0, 8);
  static Thr me; me.entry = prof_main; thread_prepare(&me);
  start_thread_raw(0x50f00, (u8 *)map_at(NULL, 0x10000, 3, 0) + 0x10000, &me);
}

static void h_svcBreak(u32 reason, u64 a, u64 size) {
  Thr *t = self();
  say("[host] svcBreak(%x, %x, %x) on thread %d\n", (u64)reason, a, size, S(t - s_thr));
  u64 fp; __asm__("mov %0, x29" : "=r"(fp));
  for (int i = 0; i < 24 && fp && !(fp & 7) && region_of(fp); i++) { const u64 *f = (const u64 *)fp; say_pc("  ", f[1]); if (f[0] <= fp) break; fp = f[0]; }
  SC(NR_exit_group, 98);
}
static void h_svcExitProcess(void) { say("[host] svcExitProcess after %d exception(s)\n", S(s_exceptions)); SC(NR_exit_group, 0); }
static void h_svcOutputDebugString(const char *s, u64 n) { SC(NR_write, 2, s, n); SC(NR_write, 2, "\n", 1); }
static void h_diagAbort(u32 rc) { say("[host] diagAbortWithResult(%x)\n", (u64)rc); h_svcBreak(0, rc, 0); }

// ---------------------------------------------------------------------------
// Services
// ---------------------------------------------------------------------------

static u64 h_ret0(void) { return 0; }
static u64 h_ret1(void) { return 1; }
static u64 h_fail(void) { return 0xE401; }          // invalid handle
static Handle h_own_process(void) { return 0x7777; }
static u8 s_window[0x1000] __attribute__((aligned(16)));
static void *h_nwindowGetDefault(void) { return s_window; }
static Result h_nwindowGetDimensions(void *w, u32 *x, u32 *y) { (void)w; *x = 1280; *y = 720; return 0; }
// --touch "SECOND:X,Y[>X2,Y2][xFRAMES][+] ...": a scripted finger, in panel pixels,
// SECOND counted from the first poll (= the first frames of the game). With a
// second point it is a drag. The default is a 6-frame tap. With + a second finger
// joins halfway.
// --touch-file FILE: the same, read from FILE whenever it appears; it is deleted
// then. With probe.gd this is a finger moved by hand while the game runs. A file
// with "pMASK" presses those HidNpadButtons for 6 frames instead (decimal).
typedef struct { u64 dt; u32 attr, finger_id, x, y, dx, dy, angle, pad; } HidTouchState;   // as in libnx hid.h
typedef struct { u64 n; s32 count; u32 pad; HidTouchState touches[16]; } HidTouchScreenState;
static const char *s_touch_script, *s_touch_file;
static u64 s_pad_buttons; static int s_pad_frames;
// The software keyboard types "strike" at once.
static u64 h_swkbdShow(void *cfg, char *out, u64 size) {
  (void)cfg; if (size >= 7) memcpy(out, "strike", 7); else if (size) out[0] = 0;
  return 0;
}
// ---- the network ----
// The nxnet_ functions of source/net_shim.c on Linux sockets. What arrives here must
// already be BSD's: the numbers are written out, so that a wrong translation in the
// wrapper fails here as it would on the console. Two of these programs, or one and a
// PC, can play against each other.
typedef struct { u8 len, family; u16 port; u32 addr; u8 zero[8]; } BsdAddr;
typedef struct { u16 family, port; u32 addr; u8 zero[8]; } LinuxAddr;
static void *find(const char *name);
static const char *s_player = "armhost"; static u32 s_net_ip, s_net_mask;
#define NET_FD 512                         // apart from the files' numbers
static int net_errno(s64 r) { if (r >= 0) return 0; int *(*e)(void) = find("__errno"); *e() = r == -11 ? 11 : r == -98 ? 112 : 5; return -1; }
static LinuxAddr net_addr(const BsdAddr *a) {
  if (a->len != 16 || a->family != 2) die("a socket address that is not BSD's");
  LinuxAddr l = { 2, a->port, a->addr, {0} }; return l;
}
static void net_addr_back(const LinuxAddr *l, BsdAddr *a) { a->len = 16; a->family = (u8)l->family; a->port = l->port; a->addr = l->addr; }
static int h_net_up(void) { say("[host] network up\n"); return 1; }
static int h_net_socket(void) { const long r = SC(198, 2, 2, 0); return net_errno(r) ? -1 : (int)r + NET_FD; }
static int h_net_close(int fd) { return net_errno(SC(57, fd - NET_FD)); }
static int h_net_bind(int fd, const BsdAddr *a) { const LinuxAddr l = net_addr(a); return net_errno(SC(200, fd - NET_FD, &l, 16)); }
static int h_net_connect(int fd, const BsdAddr *a) { const LinuxAddr l = net_addr(a); return net_errno(SC(203, fd - NET_FD, &l, 16)); }
static int h_net_getsockname(int fd, BsdAddr *a) { LinuxAddr l; u32 n = 16; const s64 r = SC(204, fd - NET_FD, &l, &n); if (r >= 0) net_addr_back(&l, a); return net_errno(r); }
static int net_flags(int f) { if (f & ~(2 | 0x80)) die("a socket flag that is not BSD's"); return (f & 2) | (f & 0x80 ? 0x40 : 0); }
static s64 h_net_sendto(int fd, const void *p, u64 n, int flags, const BsdAddr *a) {
  LinuxAddr l; if (a) l = net_addr(a);
  const s64 r = SC(206, fd - NET_FD, p, n, net_flags(flags), a ? &l : 0, a ? 16 : 0); return net_errno(r) ? -1 : r;
}
static s64 h_net_recvfrom(int fd, void *p, u64 n, int flags, BsdAddr *a) {
  LinuxAddr l; u32 len = 16; const s64 r = SC(207, fd - NET_FD, p, n, net_flags(flags), &l, &len);
  if (r >= 0) net_addr_back(&l, a);
  return net_errno(r) ? -1 : r;
}
static int net_option(int level, int name) {
  if (level != 0xffff) die("a socket option level that is not BSD's");
  switch (name) { case 4: return 2; case 0x20: return 6; case 0x1001: return 7; case 0x1002: return 8; case 0x1007: return 4; }
  die("a socket option that is not BSD's"); return 0;
}
static int h_net_setsockopt(int fd, int level, int name, const void *v, u32 n) { return net_errno(SC(208, fd - NET_FD, 1, net_option(level, name), v, n)); }
static int h_net_getsockopt(int fd, int level, int name, void *v, u32 *n) { return net_errno(SC(209, fd - NET_FD, 1, net_option(level, name), v, n)); }
static int h_net_blocking(int fd, int blocking) { return net_errno(SC(25, fd - NET_FD, 4, blocking ? 2 : 2 | 0x800)); }
static int h_net_pending(int fd, int *n) { return net_errno(SC(29, fd - NET_FD, 0x541B, n)); }
typedef struct { int fd; short events, revents; } PollFd;
static int h_net_poll(PollFd *p, u32 n, int timeout) {
  struct lts t = { timeout / 1000, (s64)(timeout % 1000) * 1000000 };
  for (u32 i = 0; i < n; i++) p[i].fd -= NET_FD;
  const s64 r = SC(73, p, n, timeout < 0 ? 0 : &t, 0, 0);
  for (u32 i = 0; i < n; i++) p[i].fd += NET_FD;
  return net_errno(r) ? -1 : (int)r;
}
static int h_net_address(u32 *ip, u32 *mask) { *ip = s_net_ip; *mask = s_net_mask; return s_net_ip != 0; }
static int h_net_player_name(char *out, u64 size) { u64 i = 0; for (; s_player[i] && i + 1 < size; i++) out[i] = s_player[i]; out[i] = 0; return 1; }
static u64 h_net_device(void) { u64 v = 1469598103934665603ull; for (const char *p = s_player; *p; p++) v = (v ^ (u8)*p) * 1099511628211ull; return v >> 1; }
// "172.17.0.2/16"
static void net_parse(const char *s) {
  u32 v = 0, part = 0, shift = 0, bits = 0;
  for (; *s && *s != '/'; s++) if (*s == '.') { v |= part << shift; shift += 8; part = 0; } else part = part * 10 + (u32)(*s - '0');
  s_net_ip = v | part << shift;
  if (*s == '/') for (s++; *s; s++) bits = bits * 10 + (u32)(*s - '0');
  s_net_mask = bits ? __builtin_bswap32(~0u << (32 - bits)) : 0x00ffffff;
}

static u64 h_padUpdate(u8 *pad) {   // PadState: buttons_cur at 16, buttons_old at 24
  *(u64 *)(pad + 24) = *(u64 *)(pad + 16);
  *(u64 *)(pad + 16) = s_pad_frames > 0 ? (s_pad_frames--, s_pad_buttons) : 0;
  return 0;
}
static u64 touch_num(const char **p) { u64 v = 0; while (**p >= '0' && **p <= '9') v = v * 10 + (u64)(*(*p)++ - '0'); return v; }
static u64 h_touch(HidTouchScreenState *out, u64 count) { (void)count;
  static u64 t0; static u32 frame, finger; static int x0, y0, x1, y1; static u32 len; static u64 at; static int have, two;
  static char from_file[256];
  memset(out, 0, sizeof(*out));
  if (!have && s_touch_file) {
    long fd = SC(NR_openat, AT_FDCWD_L, s_touch_file, 0, 0);
    if (fd >= 0) {
      long n = SC(NR_read, fd, from_file, sizeof(from_file) - 1); SC(NR_close, fd);
      while (n > 0 && from_file[n - 1] <= ' ') n--;
      from_file[n > 0 ? n : 0] = 0;
      SC(NR_unlinkat, AT_FDCWD_L, s_touch_file, 0);
      s_touch_script = from_file;
      if (from_file[0] == 'p') {
        const char *q = from_file + 1; s_pad_buttons = touch_num(&q); s_pad_frames = 6;
        s_touch_script = 0;
      }
    }
  }
  if (!s_touch_script) return 1;
  const u64 now = now_ns() / 1000000000u;
  if (!t0) t0 = now;
  if (!have) {
    const char *p = s_touch_script; while (*p == ' ') p++;
    if (!*p) return 1;
    at = touch_num(&p); if (*p == ':') p++;
    x0 = (int)touch_num(&p); if (*p == ',') p++; y0 = (int)touch_num(&p); x1 = x0; y1 = y0; len = 6;
    if (*p == '>') { p++; x1 = (int)touch_num(&p); if (*p == ',') p++; y1 = (int)touch_num(&p); len = 30; }
    if (*p == 'x') { p++; len = (u32)touch_num(&p); }
    two = 0;
    while (*p && *p != ' ') two |= *p++ == '+';
    s_touch_script = p; have = 1; frame = 0; finger++;
  }
  if (now - t0 < at) return 1;
  if (frame == 0) say("[host] touch %d: %d,%d -> %d,%d, %d frames\n", S(finger), S(x0), S(y0), S(x1), S(y1), S(len));
  if (frame >= len) { have = 0; return 1; }
  out->count = 1; out->touches[0].finger_id = finger;
  out->touches[0].x = (u32)(x0 + (x1 - x0) * (int)frame / (int)(len > 1 ? len - 1 : 1));
  out->touches[0].y = (u32)(y0 + (y1 - y0) * (int)frame / (int)(len > 1 ? len - 1 : 1));
  if (two && frame >= len / 2) { out->count = 2; out->touches[1] = out->touches[0]; out->touches[1].finger_id = finger + 1000; out->touches[1].x = 1200; out->touches[1].y = 60; }
  frame++;
  return 1;
}
static u32 h_rate(void) { return 48000; }
static u32 h_chan(void) { return 2; }
static Result h_errorShow(void *cfg) { (void)cfg; say("[host] >>> the console would show the error dialog now\n"); return 0; }

static const char *s_lang = "zh-Hans";
static Result h_setGetSystemLanguage(u64 *out) { *out = 0; u8 *o = (u8 *)out; for (int i = 0; i < 8 && s_lang[i]; i++) o[i] = (u8)s_lang[i]; return 0; }

// audout: buffers come back in order, in real time.
typedef struct { void *next; void *buffer; u64 size, data_size, off; } AudBuf;
static AudBuf *s_aud[16]; static u32 s_aud_r, s_aud_w;
static Result h_audAppend(AudBuf *b) { s_aud[s_aud_w % 16] = b; __atomic_add_fetch(&s_aud_w, 1, __ATOMIC_RELEASE); return 0; }
static Result h_audWait(AudBuf **out, u32 *count, u64 timeout) { (void)timeout;
  if (s_aud_r == __atomic_load_n(&s_aud_w, __ATOMIC_ACQUIRE)) { h_svcSleepThread(1000000); *out = NULL; if (count) *count = 0; return 0; }
  AudBuf *b = s_aud[s_aud_r++ % 16];
  h_svcSleepThread((s64)(b->data_size * 1000000000ull / (48000 * 4)));
  *out = b; if (count) *count = 1;
  return 0;
}

// ---------------------------------------------------------------------------
// The GPU (--gpu): nvdrv and the window, minus the drawing
// ---------------------------------------------------------------------------

static int s_gpu;
static u32 s_nv_fd = 16;
static struct { u8 *p; u32 size, kind; } s_nvmap[1 << 16]; static u32 s_nnvmap = 1;
static struct { u64 va, size; u8 *p; } s_gmap[1 << 16]; static u32 s_ngmap;
static u64 s_va_small = 0x100000000ull, s_va_big = 0x800000000ull;   // far from what NVK picks itself
static u64 s_submits, s_releases, s_presents;
static u32 s_big_page = 0x10000;

static Result h_nvOpen(u32 *fd, const char *path) { *fd = __atomic_add_fetch(&s_nv_fd, 1, __ATOMIC_RELAXED); say("[gpu] open %s = %d\n", path, S(*fd)); return 0; }
typedef struct { Handle r, w; bool autoclear; } NxEvent;
static Result h_nvQueryEvent(u32 fd, u32 id, NxEvent *e) { (void)fd; (void)id; e->r = 0x9000; e->w = 0; e->autoclear = 1; return 0; }

static Result h_characteristics(u32 fd, nvioctl_gpu_characteristics *o) { (void)fd;
  *o = (nvioctl_gpu_characteristics){
    .arch = 0x120, .impl = 0xB, .rev = 0xA1, .num_gpc = 1, .L2_cache_size = 0x40000, .num_tpc_per_gpc = 2, .bus_type = 0x20,
    .big_page_size = 0x20000, .compression_page_size = 0x20000, .pde_coverage_bit_count = 0x1B, .available_big_page_sizes = 0x30000, .gpc_mask = 1,
    .sm_arch_sm_version = 0x503, .sm_arch_spa_version = 0x503, .sm_arch_warp_count = 0x80, .gpu_va_bit_count = 0x28, .flags = 0x55,
    .twod_class = 0x902D, .threed_class = 0xB197, .compute_class = 0xB1C0, .gpfifo_class = 0xB06F, .inline_to_memory_class = 0xA140, .dma_copy_class = 0xB0B5,
    .max_fbps_count = 1, .max_ltc_per_fbp = 2, .max_lts_per_ltc = 1, .max_gpc_count = 1, .rop_l2_en_mask_0 = 0x21D70, .chipname = 0x6230326D67ull };
  return 0;
}
static Result h_tpc_masks(u32 fd, u32 *buf, size_t n) { (void)fd; if (n >= 4) buf[0] = 3; return 0; }
static Result h_zbc_mask(u32 fd, nvioctl_zbc_slot_mask *o) { (void)fd; o->slot = 7; o->mask = 0; return 0; }
static Result h_zcull_size(u32 fd, u32 *o) { (void)fd; *o = 0x1E00; return 0; }
static Result h_zcull_info(u32 fd, nvioctl_zcull_info *o) { (void)fd; *o = (nvioctl_zcull_info){ 0x20, 0x20, 0x400, 0x800, 0x20, 0x20, 0xC0, 0x20, 0x40, 0x10 }; return 0; }
static Result h_gpu_time(u32 fd, nvioctl_gpu_time *o) { (void)fd; o->timestamp = now_ns(); o->reserved = 0; return 0; }

static Result h_nvmap_create(u32 fd, u32 size, u32 *h) { (void)fd;
  klock(); const u32 n = s_nnvmap++; kunlock();
  if (n >= 1 << 16) die("out of nvmap handles");
  s_nvmap[n].size = size; *h = n; return 0; }
static Result h_nvmap_alloc(u32 fd, u32 h, u32 heap, u32 flags, u32 align, u8 kind, void *p) { (void)fd; (void)heap; (void)flags; (void)align; s_nvmap[h].p = p; s_nvmap[h].kind = kind; if (!p) die("nvmap without memory"); return 0; }
static Result h_nvmap_id(u32 fd, u32 h, u32 *id) { (void)fd; *id = h; return 0; }
static Result h_nvmap_from_id(u32 fd, u32 id, u32 *h) { (void)fd; *h = id; return 0; }
static Result h_nvmap_param(u32 fd, u32 h, u32 which, u32 *o) { (void)fd; *o = which == 1 ? s_nvmap[h].size : which == 2 ? 0x1000 : which == 5 ? s_nvmap[h].kind : which == 4 ? 0x40000000 : 0; return 0; }

static Result h_as_init(u32 fd, u32 flags, u32 big) { (void)fd; (void)flags; if (big) s_big_page = big; return 0; }
static Result h_as_regions(u32 fd, nvioctl_va_region r[2]) { (void)fd;
  r[0] = (nvioctl_va_region){ 0x4000000, 0x1000, 0, 0x3FBFFF };
  r[1] = (nvioctl_va_region){ 0x400000000ull, s_big_page, 0, (0x2000000000ull - 0x400000000ull) / s_big_page };
  return 0; }
static u64 va_take(u64 size, u64 align, int big) {
  klock(); u64 *at = big ? &s_va_big : &s_va_small; if (align < s_big_page) align = s_big_page;
  *at = (*at + align - 1) & ~(align - 1); const u64 r = *at; *at += size; kunlock(); return r; }
static Result h_as_alloc(u32 fd, u32 pages, u32 page, u32 flags, u64 align, u64 *off) { (void)fd; const u64 va = flags & 1 ? align : va_take((u64)pages * page, align, page > 0x1000); if (off) *off = va; return 0; }
static Result h_as_map(u32 fd, u32 flags, u32 kind, u32 h, u32 page, u64 boff, u64 size, u64 at, u64 *off) { (void)fd; (void)kind;
  if (flags & 0x100) { if (off) *off = at; return 0; }
  if (!size) size = s_nvmap[h].size - boff;
  const u64 va = flags & 1 ? at : va_take(size, page, page > 0x1000);
  klock();
  u32 i = 0; while (i < s_ngmap && s_gmap[i].size) i++;
  if (i == 1 << 16) { kunlock(); die("out of GPU mappings"); }
  s_gmap[i].va = va; s_gmap[i].p = s_nvmap[h].p + boff; s_gmap[i].size = size;
  if (i == s_ngmap) s_ngmap++;
  kunlock();
  if (off) *off = va;
  return 0; }
static Result h_as_unmap(u32 fd, u64 va) { (void)fd; klock(); for (u32 i = 0; i < s_ngmap; i++) if (s_gmap[i].size && s_gmap[i].va == va) { s_gmap[i].size = 0; break; } kunlock(); return 0; }
static u8 *gpu_ptr(u64 va, u64 len) {                  // newest mapping wins; caller holds the lock
  for (u32 i = s_ngmap; i--; ) if (s_gmap[i].size && va >= s_gmap[i].va && va + len <= s_gmap[i].va + s_gmap[i].size) return s_gmap[i].p + (va - s_gmap[i].va);
  return NULL; }

static void gpu_release(u64 va, u32 payload, int words4) {
  u8 *p = gpu_ptr(va, words4 ? 16 : 4);
  if (!p) { static int told; if (told++ < 10) say("[gpu] release to unmapped %x\n", va); return; }
  if (words4) { const u64 t = now_ns(); *(u64 *)(p + 8) = t; ((u32 *)p)[1] = 0; }
  __atomic_store_n((u32 *)p, payload, __ATOMIC_RELEASE);
  s_releases++;
}
static void gpu_method(u32 *host, u32 *rep, u32 *dma, u32 subc, u32 m, u32 d) {
  if (m >= 0x10 && m <= 0x1c) {                        // any subchannel: the channel's own semaphore
    host[(m - 0x10) / 4] = d;
    if (m == 0x1c && (d & 7) == 2) gpu_release((u64)(host[0] & 0xff) << 32 | host[1], host[2], !(d >> 24 & 1));
  } else if (subc != 4 && m >= 0x1b00 && m <= 0x1b0c) { // 3D and compute: SET_REPORT_SEMAPHORE
    rep[(m - 0x1b00) / 4] = d;
    if (m == 0x1b0c && ((d & 3) == 0 || (d & 3) == 2)) gpu_release((u64)(rep[0] & 0xff) << 32 | rep[1], rep[2], !(d >> 28 & 1));
  } else if (subc == 4) {                              // DMA copy
    if (m >= 0x240 && m <= 0x248) dma[(m - 0x240) / 4] = d;
    else if (m == 0x300 && (d >> 3 & 3)) gpu_release((u64)(dma[0] & 0xff) << 32 | dma[1], dma[2], (d >> 3 & 3) == 2);
  }
}
static Result h_kickoff(u32 fd, nvioctl_gpfifo_entry *e, u32 n, u32 flags, nvioctl_fence *f) {
  static u32 count[4096];
  klock();
  u32 host[4] = { 0 }, rep[4] = { 0 }, dma[3] = { 0 };
  for (u32 k = 0; k < n; k++) {
    const u64 va = e[k].desc & 0xFFFFFFFFFCull; const u32 words = e[k].desc >> 42 & 0x1FFFFF;
    const u32 *p = (const u32 *)gpu_ptr(va, words * 4ull);
    if (!p) { static int told; if (told++ < 10) say("[gpu] commands at unmapped %x + %x\n", va, (u64)words * 4); continue; }
    for (u32 i = 0; i < words; ) {
      const u32 h = p[i++], op = h >> 29, c = h >> 16 & 0x1fff, s = h >> 13 & 7, m = (h & 0x1fff) << 2;
      if (op == 4) gpu_method(host, rep, dma, s, m, c);
      else if (op == 1 || op == 3 || op == 5) for (u32 j = 0; j < c && i < words; j++) gpu_method(host, rep, dma, s, op == 1 ? m + j * 4 : op == 5 && j ? m + 4 : m, p[i++]);
    }
  }
  s_submits++;
  u32 *v = &count[fd & 4095];
  if (flags & 0x100) *v += f->value;
  f->id = fd & 127; f->value = *v;
  kunlock();
  return 0;
}
static Result h_gpfifo(u32 fd, u32 n, u32 flags, u32 a, u32 b, u32 c, u32 d, nvioctl_fence *f) { (void)n; (void)flags; (void)a; (void)b; (void)c; (void)d; f->id = fd & 127; f->value = 0; return 0; }
static Result h_objctx(u32 fd, u32 cls, u32 flags, u64 *id) { (void)fd; (void)flags; if (id) *id = cls; return 0; }
static Result h_err_info(u32 fd, NvError *e) { (void)fd; memset(e, 0, sizeof(*e)); return 0; }
static Result h_err_note(u32 fd, NvNotification *e) { (void)fd; memset(e, 0, sizeof(*e)); return 0; }

static u32 s_win_slots, s_win_next;
// The driver's swapchain code reads the NWindow itself (slots_configured at 48,
// slots_requested at 56, cur_slot at 64) and dequeues with bqDequeueBuffer.
static Result h_win_configure(void *w, s32 slot, void *buf) { (void)buf; s_win_slots |= 1u << slot;
  *(u64 *)((u8 *)w + 48) = *(u64 *)((u8 *)w + 56) = s_win_slots; *(s32 *)((u8 *)w + 64) = -1; return 0; }
typedef struct { u32 n; nvioctl_fence f[4]; } NxMultiFence;
static Result h_win_dequeue(void *w, s32 *slot, NxMultiFence *mf) { (void)w;
  if (!s_win_slots) return 0xE401;
  do s_win_next = (s_win_next + 1) & 31; while (!(s_win_slots >> s_win_next & 1));
  *slot = (s32)s_win_next; if (mf) mf->n = 0; return 0; }
static Result h_bq_dequeue(void *bq, bool async, u32 x, u32 y, s32 fmt, u32 usage, s32 *slot, NxMultiFence *mf) { (void)async; (void)x; (void)y; (void)fmt; (void)usage; return h_win_dequeue(bq, slot, mf); }
static Result h_win_queue(void *w) { *(s32 *)((u8 *)w + 64) = -1; if (++s_presents % 600 == 1) say("[gpu] frame %d, %d submits, %d releases, %d buffers, %d mappings\n", S(s_presents), S(s_submits), S(s_releases), S(s_nnvmap - 1), S(s_ngmap)); return 0; }
static Result h_win_release(void *w) { s_win_slots = 0; *(u64 *)((u8 *)w + 48) = *(u64 *)((u8 *)w + 56) = 0; return 0; }
static Result h_win_cancel(void *w) { *(s32 *)((u8 *)w + 64) = -1; return 0; }

// ---------------------------------------------------------------------------
// sts2.elf
// ---------------------------------------------------------------------------

typedef struct { u8 ident[16]; u16 type, machine; u32 version; u64 entry, phoff, shoff; u32 flags; u16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx; } Ehdr;
typedef struct { u32 type, flags; u64 offset, vaddr, paddr, filesz, memsz, align; } Phdr;
typedef struct { u32 name, type; u64 flags, addr, offset, size; u32 link, info; u64 addralign, entsize; } Shdr;
typedef struct { u32 name; u8 info, other; u16 shndx; u64 value, size; } Sym;

static const Sym *s_syms; static size_t s_nsyms; static const char *s_strs;
static void *find(const char *name) {
  for (size_t i = 0; i < s_nsyms; i++) if (s_syms[i].shndx && seq(s_strs + s_syms[i].name, name)) return s_base + s_syms[i].value;
  return NULL;
}
static u32 *s_pool;                        // branch islands, right behind the image
static u32 b_to(const void *from, const void *to) { const s64 d = ((s64)X(to) - (s64)X(from)) >> 2; return 0x14000000u | ((u32)d & 0x3ffffff); }

// Sends `name` to fn. Returns a way to call the original.
static void *hook(const char *name, void *fn) {
  u32 *at = find(name);
  if (!at) { say("[host] no symbol %s (not linked in)\n", name); return NULL; }
  u32 *orig = s_pool;                      // original first instruction, then back
  *s_pool++ = at[0]; *s_pool = b_to(s_pool, at + 1); s_pool++;
  *at = b_to(at, s_pool);
  *s_pool++ = 0x58000050; *s_pool++ = 0xd61f0200;      // ldr x16, #8 ; br x16
  *(u64 *)s_pool = X(fn); s_pool += 2;
  return orig;
}

static const char **s_extra; static int s_nextra;
static void *(*s_new_string_array)(int, const char **);
static void *h_new_string_array(int n, const char **v) {
  if (n < 2 || !v || !(sstarts(v[0], "--rendering") || s_gpu)) return s_new_string_array(n, v);
  const char *out[40]; int k = 0;
  for (int i = 0; i < n && k < 40; i++) {  // the GPU options mean nothing without one
    if (!s_gpu) if (sstarts(v[i], "--rendering-") || seq(v[i], "--render-thread")) { i++; continue; }
    out[k++] = v[i];
  }
  for (int i = 0; i < s_nextra && k < 40; i++) out[k++] = s_extra[i];
  for (int i = 0; i < k; i++) say("[host] engine argument: %s\n", out[i]);
  return s_new_string_array(k, out);
}

static s64 h_fail_errno(void) { return -1; }

static u64 parse_hex(const char **s) {
  u64 v = 0; const char *p = *s;
  if (p[0] == '0' && p[1] == 'x') p += 2;
  for (;; p++) { if (*p >= '0' && *p <= '9') v = v << 4 | (u64)(*p - '0'); else if (*p >= 'a' && *p <= 'f') v = v << 4 | (u64)(*p - 'a' + 10); else break; }
  *s = p; return v;
}

static void h_appInit(void) {
  int (*add)(const devoptab_t *) = find("AddDevice");
  int (*setdef)(int) = find("setDefaultDevice");
  int (*cd)(const char *) = find("chdir");
  setdef(add(&s_dev));
  if (cd("sdmc:/switch/sts2_nx") != 0) say("[host] no /switch/sts2_nx under %s\n", s_root);
  // The test console's clock says January 2025.
  u64 *boot = find("__boottime");
  if (boot) *boot = 1735689600ull - now_ns() / 1000000000ull;
  void (*user)(void) = find("userAppInit");
  if (user) user();
}

static const struct { const char *name; void *fn; } k_hooks[] = {
  { "__appInit", h_appInit }, { "virtmemSetup", h_ret0 }, { "virtmemFindAslr", h_virtmemFind }, { "virtmemFindStack", h_virtmemFind },
  { "virtmemFindCodeMemory", h_virtmemFind }, { "virtmemAddReservation", h_virtmemAddReservation }, { "virtmemRemoveReservation", h_ret0 },
  { "diagAbortWithResult", h_diagAbort },
  { "svcSetHeapSize", h_svcSetHeapSize }, { "svcSetMemoryPermission", h_svcSetMemoryPermission }, { "svcSetMemoryAttribute", h_ret0 },
  { "svcMapMemory", h_svcMapMemory }, { "svcUnmapMemory", h_svcUnmapMemory }, { "svcQueryMemory", h_svcQueryMemory },
  { "svcExitProcess", h_svcExitProcess }, { "svcCreateThread", h_svcCreateThread }, { "svcStartThread", h_svcStartThread },
  { "svcExitThread", h_svcExitThread }, { "svcSleepThread", h_svcSleepThread }, { "svcSetThreadCoreMask", h_ret0 },
  { "svcGetCurrentProcessorNumber", h_ret0 }, { "svcClearEvent", h_ret0 }, { "svcMapSharedMemory", h_fail }, { "svcUnmapSharedMemory", h_ret0 },
  { "svcCreateTransferMemory", h_fail }, { "svcCloseHandle", h_svcCloseHandle }, { "svcResetSignal", h_ret0 },
  { "svcWaitSynchronization", h_svcWaitSynchronization }, { "svcArbitrateLock", h_svcArbitrateLock }, { "svcArbitrateUnlock", h_svcArbitrateUnlock },
  { "svcWaitProcessWideKeyAtomic", h_svcWaitProcessWideKeyAtomic }, { "svcSignalProcessWideKey", h_svcSignalProcessWideKey },
  { "svcConnectToNamedPort", h_fail }, { "svcSendSyncRequest", h_fail }, { "svcGetThreadId", h_svcGetThreadId }, { "svcBreak", h_svcBreak },
  { "svcOutputDebugString", h_svcOutputDebugString }, { "svcReturnFromException", h_svcReturnFromException }, { "svcGetInfo", h_svcGetInfo },
  { "svcSetThreadActivity", h_fail }, { "svcGetThreadContext3", h_fail }, { "svcWaitForAddress", h_svcWaitForAddress },
  { "svcSignalToAddress", h_svcSignalToAddress }, { "svcCreateSession", h_fail }, { "svcReplyAndReceive", h_fail }, { "svcCreateCodeMemory", h_fail },
  { "svcControlCodeMemory", h_fail }, { "svcUnmapTransferMemory", h_ret0 }, { "svcInvalidateProcessDataCache", h_ret0 },
  { "svcSetProcessMemoryPermission", h_svcSetProcessMemoryPermission }, { "svcMapProcessCodeMemory", h_svcMapProcessCodeMemory },
  { "svcUnmapProcessCodeMemory", h_svcUnmapProcessCodeMemory },
  { "sts2_own_process_handle", h_own_process }, { "sts2_own_process_handle.part.0", h_own_process }, { "sts2_is_emulator", h_ret0 }, { "vulkan_shim_probe", h_ret1 },
  { "appletMainLoop", h_ret1 }, { "appletGetFocusState", h_ret1 }, { "appletGetOperationMode", h_ret0 }, { "appletGetAppletType", h_ret0 },
  { "appletGetServiceSession_SelfController", h_ret0 }, { "appletSetCpuBoostMode", h_ret0 }, { "errorApplicationShow", h_errorShow },
  { "padConfigureInput", h_ret0 }, { "padInitializeWithMask", h_ret0 }, { "padUpdate", h_padUpdate },
  { "swkbdShow", h_swkbdShow },
  { "nxnet_up", h_net_up }, { "nxnet_socket", h_net_socket }, { "nxnet_close", h_net_close }, { "nxnet_bind", h_net_bind },
  { "nxnet_connect", h_net_connect }, { "nxnet_getsockname", h_net_getsockname }, { "nxnet_sendto", h_net_sendto }, { "nxnet_recvfrom", h_net_recvfrom },
  { "nxnet_setsockopt", h_net_setsockopt }, { "nxnet_getsockopt", h_net_getsockopt }, { "nxnet_blocking", h_net_blocking },
  { "nxnet_pending", h_net_pending }, { "nxnet_poll", h_net_poll }, { "nxnet_address", h_net_address },
  { "nxnet_player_name", h_net_player_name }, { "nxnet_device", h_net_device }, { "nxnet_stay_awake", h_ret0 },
  { "hidGetMouseStates", h_ret0 }, { "hidGetTouchScreenStates", h_touch }, { "hidInitializeMouse", h_ret0 }, { "hidInitializeTouchScreen", h_ret0 },
  { "fsdevGetDeviceFileSystem", h_fsdevGetDeviceFileSystem }, { "fsFsOpenFile", h_fsFsOpenFile }, { "fsFileGetSize", h_fsFileGetSize }, { "fsFileRead", h_fsFileRead },
  { "hidGetSixAxisSensorHandles", h_fail }, { "hidGetSixAxisSensorStates", h_ret0 }, { "hidStartSixAxisSensor", h_fail },
  { "hidInitializeVibrationDevices", h_fail }, { "hidSendVibrationValues", h_ret0 }, { "hidGetNpadStyleSet", h_ret0 },
  { "nwindowGetDefault", h_nwindowGetDefault }, { "nwindowGetDimensions", h_nwindowGetDimensions }, { "nwindowSetDimensions", h_ret0 },
  { "nwindowSetCrop", h_ret0 }, { "nwindowSetSwapInterval", h_ret0 }, { "romfsMountSelf", h_fail }, { "socketInitialize", h_fail }, { "socketExit", h_ret0 },
  { "setInitialize", h_ret0 }, { "setExit", h_ret0 }, { "setGetSystemLanguage", h_setGetSystemLanguage },
  { "audoutInitialize", h_ret0 }, { "audoutExit", h_ret0 }, { "audoutStartAudioOut", h_ret0 }, { "audoutStopAudioOut", h_ret0 },
  { "audoutGetSampleRate", h_rate }, { "audoutGetChannelCount", h_chan }, { "audoutAppendAudioOutBuffer", h_audAppend }, { "audoutWaitPlayFinish", h_audWait },
};

static const struct { const char *name; void *fn; } k_gpu_hooks[] = {
  { "nvInitialize", h_ret0 }, { "nvExit", h_ret0 }, { "nvOpen", h_nvOpen }, { "nvClose", h_ret0 }, { "nvQueryEvent", h_nvQueryEvent },
  { "nvFenceInit", h_ret0 }, { "nvFenceExit", h_ret0 }, { "nvFenceWait", h_ret0 }, { "nvMultiFenceWait", h_ret0 },
  { "nvioctlNvhostCtrlGpu_GetCharacteristics", h_characteristics }, { "nvioctlNvhostCtrlGpu_GetTpcMasks", h_tpc_masks },
  { "nvioctlNvhostCtrlGpu_ZbcGetActiveSlotMask", h_zbc_mask }, { "nvioctlNvhostCtrlGpu_ZCullGetCtxSize", h_zcull_size },
  { "nvioctlNvhostCtrlGpu_ZCullGetInfo", h_zcull_info }, { "nvioctlNvhostCtrlGpu_GetGpuTime", h_gpu_time },
  { "nvioctlNvmap_Create", h_nvmap_create }, { "nvioctlNvmap_Alloc", h_nvmap_alloc }, { "nvioctlNvmap_Free", h_ret0 },
  { "nvioctlNvmap_GetId", h_nvmap_id }, { "nvioctlNvmap_FromId", h_nvmap_from_id }, { "nvioctlNvmap_Param", h_nvmap_param },
  { "nvioctlNvhostAsGpu_InitializeEx", h_as_init }, { "nvioctlNvhostAsGpu_GetVARegions", h_as_regions }, { "nvioctlNvhostAsGpu_BindChannel", h_ret0 },
  { "nvioctlNvhostAsGpu_AllocSpace", h_as_alloc }, { "nvioctlNvhostAsGpu_FreeSpace", h_ret0 }, { "nvioctlNvhostAsGpu_MapBufferEx", h_as_map },
  { "nvioctlNvhostAsGpu_UnmapBuffer", h_as_unmap },
  { "nvioctlChannel_SetNvmapFd", h_ret0 }, { "nvioctlChannel_SetPriority", h_ret0 }, { "nvioctlChannel_SetErrorNotifier", h_ret0 },
  { "nvioctlChannel_ZCullBind", h_ret0 }, { "nvioctlChannel_AllocGpfifoEx2", h_gpfifo }, { "nvioctlChannel_AllocObjCtx", h_objctx },
  { "nvioctlChannel_SubmitGpfifo", h_kickoff }, { "nvioctlChannel_KickoffPb", h_kickoff },
  { "nvioctlChannel_GetErrorInfo", h_err_info }, { "nvioctlChannel_GetErrorNotification", h_err_note },
  { "nwindowIsValid", h_ret1 }, { "nwindowConfigureBuffer", h_win_configure }, { "nwindowDequeueBuffer", h_win_dequeue },
  { "nwindowQueueBuffer", h_win_queue }, { "nwindowCancelBuffer", h_win_cancel }, { "bqDequeueBuffer", h_bq_dequeue }, { "nwindowReleaseBuffers", h_win_release },
};

// mrs xN, cntpct_el0 -> the console's 19.2 MHz counter, from Linux's virtual one.
static void patch_counter(u32 *at, u64 freq) {
  const u32 n = *at & 31, t = n == 9 ? 10 : 9;
  u32 *isl = s_pool;
  *s_pool++ = 0xf81f0fe0u | t;                        // str xT, [sp, #-16]!
  *s_pool++ = 0xd53be040u | n;                        // mrs xN, cntvct_el0
  u64 num = 19200000 / 100000, den = freq / 100000 * s_slow;
  for (u64 k = 2; k <= num; ) if (num % k == 0 && den % k == 0) { num /= k; den /= k; } else k++;
  if (den > 0xffff) die("--slow is too large");
  *s_pool++ = 0xd2800000u | (u32)num << 5 | t;        // mov xT, #num
  *s_pool++ = 0x9b007c00u | t << 16 | n << 5 | n;     // mul xN, xN, xT
  *s_pool++ = 0xd2800000u | (u32)den << 5 | t;        // mov xT, #den
  *s_pool++ = 0x9ac00800u | t << 16 | n << 5 | n;     // udiv xN, xN, xT
  *s_pool++ = 0xf84107e0u | t;                        // ldr xT, [sp], #16
  *s_pool = b_to(s_pool, at + 1); s_pool++;
  *at = b_to(at, isl);
}

__attribute__((used)) static void host_main(long *sp) {
  const int argc = (int)sp[0]; const char **argv = (const char **)(sp + 1);
  int a = 1;
  const char *broken = NULL, *prof = NULL;
  for (; a < argc; a++) {
    if (seq(argv[a], "--root") && a + 1 < argc) s_root = argv[++a];
    else if (seq(argv[a], "--touch") && a + 1 < argc) s_touch_script = argv[++a];
    else if (seq(argv[a], "--touch-file") && a + 1 < argc) s_touch_file = argv[++a];
    else if (seq(argv[a], "--profile") && a + 1 < argc) prof = argv[++a];
    else if (seq(argv[a], "--trace-fs")) s_trace_fs = 1;
    else if (seq(argv[a], "--net") && a + 1 < argc) net_parse(argv[++a]);          // this console's address; none without it
    else if (seq(argv[a], "--player") && a + 1 < argc) s_player = argv[++a];
    else if (seq(argv[a], "--gpu")) s_gpu = 1;
    else if (seq(argv[a], "--slow") && a + 1 < argc) { s_slow = 0; for (const char *q = argv[++a]; *q; q++) s_slow = s_slow * 10 + (u64)(*q - '0'); if (!s_slow) s_slow = 1; }
    else if (seq(argv[a], "--lang") && a + 1 < argc) s_lang = argv[++a];
    else if (seq(argv[a], "--poke") && a + 1 < argc && s_npatch < 16) {
      const char *q = argv[++a];
      s_patch[s_npatch].off = parse_hex(&q); q++;
      s_patch[s_npatch].old = (u32)parse_hex(&q); q++;
      s_patch[s_npatch++].val = (u32)parse_hex(&q);
    }
    else if (seq(argv[a], "--break") && a + 1 < argc) broken = argv[++a];   // this wrapper function now returns -1
    else break;
  }
  if (a >= argc) die("usage: armhost [--root dir] [--net ip/bits] [--player name] [--gpu] [--trace-fs] [--profile file] [--slow 1..100] [--lang zh-Hans] [--poke off=old:new] [--break function] sts2.elf [engine arguments]");
  const char *elf = argv[a++];
  s_extra = argv + a; s_nextra = argc - a;

  const long fd = SC(NR_openat, AT_FDCWD_L, elf, 0, 0);
  struct lstat st;
  if (fd < 0 || SC(NR_fstat, fd, &st)) die("cannot open the elf");
  const u8 *f = (const u8 *)SC(NR_mmap, 0, st.size, 1, 2, fd, 0);
  if ((s64)(uintptr_t)f < 0) die("cannot map the elf");

  const Ehdr *eh = (const Ehdr *)f; const Phdr *ph = (const Phdr *)(f + eh->phoff); const Shdr *sh = (const Shdr *)(f + eh->shoff);
  u64 top = 0;
  for (int i = 0; i < eh->phnum; i++) if (ph[i].type == 1 && ph[i].vaddr + ph[i].memsz > top) top = ph[i].vaddr + ph[i].memsz;
  top = (top + 0xffff) & ~0xffffull;
  s_base = map_at((void *)0x7100000000ull, top + 0x10000, 7, 1);
  if (!s_base) die("cannot place the elf");
  s_image_size = top;
  for (int i = 0; i < eh->phnum; i++) if (ph[i].type == 1) memcpy(s_base + ph[i].vaddr, f + ph[i].offset, ph[i].filesz);
  for (int i = 0; i < eh->shnum; i++) if (sh[i].type == 2) { s_syms = (const Sym *)(f + sh[i].offset); s_nsyms = sh[i].size / sizeof(Sym); s_strs = (const char *)(f + sh[sh[i].link].offset); }
  if (!s_syms) die("the elf has no symbol table");

  s_pool = (u32 *)(s_base + top);
  for (size_t i = 0; i < sizeof(k_hooks) / sizeof(*k_hooks); i++) if (!s_gpu || !seq(k_hooks[i].name, "vulkan_shim_probe")) hook(k_hooks[i].name, k_hooks[i].fn);
  if (s_gpu) for (size_t i = 0; i < sizeof(k_gpu_hooks) / sizeof(*k_gpu_hooks); i++) hook(k_gpu_hooks[i].name, k_gpu_hooks[i].fn);
  if (broken) { hook(broken, h_fail_errno); say("[host] %s is broken on purpose\n", broken); }
  s_new_string_array = hook("jni_new_string_array", h_new_string_array);

  // Horizon keeps the thread block in TPIDRRO_EL0, which Linux does not let a
  // program set. TPIDR2_EL0 is one bit away and free.
  u64 freq; __asm__("mrs %0, cntfrq_el0" : "=r"(freq));
  int tls = 0, cnt = 0;
  for (int i = 0; i < eh->phnum; i++) if (ph[i].type == 1 && ph[i].flags & 1)
    for (u64 o = 0; o + 4 <= ph[i].filesz; o += 4) {
      u32 *at = (u32 *)(s_base + ph[i].vaddr + o);
      if ((*at & ~31u) == 0xd53bd060u) { *at = 0xd53bd0a0u | (*at & 31); tls++; }
      else if ((*at & ~31u) == 0xd53be020u) { patch_counter(at, freq); cnt++; }
    }
  if ((u8 *)s_pool > s_base + top + 0x10000) die("island pool too small");
  say("[host] sts2.elf at %x, %d TLS reads and %d counter reads redirected, counter %d Hz\n", X(s_base), S(tls), S(cnt), S(freq));

  for (int i = 0; i < eh->phnum; i++) if (ph[i].type == 1) {
    const u32 pf = ph[i].flags, prot = (pf & 4 ? 1 : 0) | (pf & 2 ? 2 : 0) | (pf & 1 ? 4 : 0);
    protect(s_base + ph[i].vaddr, (ph[i].memsz + 0xfff) & ~0xfffull, (int)prot);
  }
  region(s_base, top + 0x10000, 5, 3, "sts2.elf");

  catch_signal(11, on_signal); catch_signal(7, on_signal); catch_signal(4, on_signal); catch_signal(5, on_signal);
  catch_signal(10, on_signal); catch_signal(12, on_dump_all);

  Thr *t = &s_thr[0];
  t->used = t->started = 1; t->handle = 0x100; t->tid = (u32)SC(NR_gettid);
  thread_prepare(t);
  set_tls(t->tls); use_sig_stack(t);
  if (prof) prof_start(prof);
  __asm__ volatile("msr tpidr_el0, xzr");
  u8 *stack = map_at(NULL, 0x1000000, 3, 0);
  region(stack, 0x1000000, 3, 11, "main stack");

  __asm__ volatile("mov sp, %0\n mov x0, #0\n mov x1, %1\n mov x30, #0\n mov x29, #0\n br %2\n"
                   : : "r"(stack + 0x1000000), "r"((u64)t->handle), "r"(s_base) : "x0", "x1");
  __builtin_unreachable();
}
__asm__(".global _start\n_start:\n  mov x29, #0\n  mov x0, sp\n  bl host_main\n");
