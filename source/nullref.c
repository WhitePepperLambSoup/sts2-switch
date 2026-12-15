/* nullref.c -- turn a managed null dereference into a NullReferenceException.
 *
 * NativeAOT does not check references for null before using them. On Linux its
 * runtime installs a SIGSEGV handler that recognises the fault and throws the
 * exception from there. Horizon has no signals, so sigaction() here could only
 * remember the handler, and every null reference in C# killed the process:
 *
 *     On a PC                             On Switch
 *     one caught or logged exception      Atmosphere's error screen
 *
 * That is worse than it sounds. Games throw and swallow the occasional
 * NullReferenceException without anybody noticing, and Godot reports one that
 * escapes a C# callback and carries on. v0.115.0's fifth hardware run ended that
 * way: the real problem was a failed random number read, but what closed the game
 * was a node whose _Ready had thrown being updated one frame later.
 *
 * So the fault is now delivered. nullref_entry.s catches it in the process entry,
 * before libnx, and calls sts2_nullref_deliver below as normal code on the same
 * thread and stack. That builds the siginfo and ucontext Linux would have passed,
 * calls the runtime's own handler, and resumes with whatever registers it left --
 * which is the runtime's throw helper.
 *
 * Everything else is left alone: a fault above the first page, outside
 * libsts2.so, or that the runtime does not recognise as its own still ends in
 * crash_handler.c with a full report.
 *
 * Tested on a PC, not only on the console: tools/armhost runs this file, the
 * assembly and the real libsts2.so under ARM64 emulation.
 *
 * MIT license; see LICENSE. */

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "libc_shim.h"
#include "nullref.h"
#include "util.h"

// Layout shared with nullref_entry.s.
typedef struct {
  uint64_t x[31];            // x0..x30
  uint64_t sp, pc, pstate;
  uint64_t far, esr;
  uint64_t fpcr, fpsr;
  uint8_t  q[32][16];
} NullRefCtx;

_Static_assert(offsetof(NullRefCtx, x[30]) == 0xf0, "lr");
_Static_assert(offsetof(NullRefCtx, sp) == 0xf8, "sp");
_Static_assert(offsetof(NullRefCtx, pc) == 0x100, "pc");
_Static_assert(offsetof(NullRefCtx, far) == 0x110, "far");
_Static_assert(offsetof(NullRefCtx, fpcr) == 0x120, "fpcr");
_Static_assert(offsetof(NullRefCtx, q) == 0x130, "q");
_Static_assert(sizeof(NullRefCtx) == 0x330, "size");

// bionic's siginfo_t and ucontext_t for arm64, as far as the runtime reads them.
// Checked against SIGSEGVHandler's own code in libsts2.so: si_addr at +0x10,
// x0 at +0xb8, fp/lr/sp/pc at +0x1a0..+0x1b8.
typedef struct {
  int32_t  si_signo, si_errno, si_code, _pad;
  uint64_t si_addr;
  uint8_t  _rest[104];
} BionicSigInfo;

typedef struct {
  uint64_t uc_flags, uc_link;
  uint64_t uc_stack[3];
  uint8_t  uc_sigmask[128];
  uint64_t _align;
  uint64_t fault_address;
  uint64_t regs[31];
  uint64_t sp, pc, pstate;
  uint64_t _align2;
  uint8_t  reserved[4096];   // FP state records; all zero = "none present"
} BionicUContext;

_Static_assert(sizeof(BionicSigInfo) == 128, "siginfo");
_Static_assert(offsetof(BionicSigInfo, si_addr) == 0x10, "si_addr");
_Static_assert(offsetof(BionicUContext, regs) == 0xb8, "regs");
_Static_assert(offsetof(BionicUContext, sp) == 0x1b0, "sp");
_Static_assert(offsetof(BionicUContext, pc) == 0x1b8, "pc");

NullRefRange sts2_nullref_range;   // read by nullref_entry.s

void sts2_nullref_enable(uintptr_t start, uintptr_t end) {
  sts2_nullref_range.end = end;
  __atomic_store_n(&sts2_nullref_range.start, start, __ATOMIC_RELEASE);
}

void sts2_nullref_deliver(NullRefCtx *c) {
  static unsigned count;
  const unsigned n = __atomic_add_fetch(&count, 1, __ATOMIC_RELAXED);
  const uintptr_t base = sts2_nullref_range.start;
  const int saved_errno = errno;
  void (*handler)(int, void *, void *) =
      (void (*)(int, void *, void *))sts2_recorded_signal_handler(11);

  const uint64_t pc = c->pc;
  if (handler) {
    BionicSigInfo si;
    BionicUContext uc;
    memset(&si, 0, sizeof(si));
    memset(&uc, 0, sizeof(uc));
    si.si_signo = 11;        // SIGSEGV
    si.si_code  = 1;         // SEGV_MAPERR
    si.si_addr  = c->far;
    uc.fault_address = c->far;
    memcpy(uc.regs, c->x, sizeof(uc.regs));
    uc.sp = c->sp;
    uc.pc = c->pc;
    uc.pstate = c->pstate;

    handler(11, &si, &uc);

    memcpy(c->x, uc.regs, sizeof(uc.regs));
    c->sp = uc.sp;
    c->pc = uc.pc;
  }

  if (c->pc == pc) {
    // Not the runtime's to handle. Switch off and go back to the same
    // instruction: it faults again and this time reaches the crash report.
    __atomic_store_n(&sts2_nullref_range.start, (uintptr_t)0, __ATOMIC_RELEASE);
    debugPrintf("[nullref] libsts2.so+0x%lx (address 0x%lx): %s -- leaving it to the crash handler\n",
                (unsigned long)(pc - base), (unsigned long)c->far,
                handler ? "the runtime did not take it" : "no handler registered yet");
    debugFlush();
  } else if (n <= 40 || (n % 1000) == 0) {
    // Resolve with llvm-addr2line -f -e dist/libsts2.so.dbg 0x<pc> 0x<lr>.
    debugPrintf("[nullref] #%u libsts2.so+0x%lx (lr +0x%lx, address 0x%lx) -> NullReferenceException\n",
                n, (unsigned long)(pc - base), (unsigned long)(c->x[30] - base),
                (unsigned long)c->far);
    if (n == 1) {
      char note[96];
      snprintf(note, sizeof(note), "managed null reference at libsts2.so+0x%lx, thrown as an exception",
               (unsigned long)(pc - base));
      sts2_stats_note(note);
    }
  }
  errno = saved_errno;
}
