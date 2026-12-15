/* util.c -- misc utility functions
 *
 * Copyright (C) 2021 fgsfds, Andy Nguyen
 *
 * This software may be modified and distributed under the terms
 * of the MIT license.  See the LICENSE file for details.
 */

#include <switch.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>
#include <netinet/in.h>   // __nxlink_host

#include "util.h"
#include "config.h"
#include "jni_fake.h"
#include "app_paths.h"
#include "clocks.h"

#if DEBUG_LOG

static int s_nxlinkSock = -1;
static FILE *s_log = NULL; // persistent log handle, buffered (see debugFlush)

// 1 = flush after every line. Off unless config.txt says `eager_log 1`: each flush
// is a synchronous SD write, and the engine logs hundreds of lines while loading.
// The crash handler, sts2_die and sts2_terminate flush before the process ends,
// and stats_mark() flushes at every boot phase, so what is at risk is the last few
// lines before a power cut.
static int s_eager_flush = 0;

static void initNxLink(void) {
  // Started from the SD card there is no PC on the other end, and bringing up the
  // socket service just to find that out costs memory and time.
  if (__nxlink_host.s_addr == 0)
    return;
  if (R_FAILED(socketInitializeDefault()))
    return;
  s_nxlinkSock = nxlinkStdio();
  if (s_nxlinkSock < 0)
    socketExit();
}

// sdmc is mounted by the time userAppInit runs, so open the log once here
// instead of reopening it per line (the engine logs thousands of lines).
void userAppInit(void) {
  initNxLink();
  // Discovered, not compile-time: the app tree can be any directory under
  // /switch/. app_paths resolves from argv[0] / cwd / a scan, and caches.
  s_log = fopen(app_paths_log_file(), "w");
  if (!s_log) s_log = fopen(LOG_NAME, "w"); // fall back to the launch CWD
  if (s_log) {
    setvbuf(s_log, NULL, _IOFBF, 64 * 1024);
    fputs("== sts2 log open ==\n", s_log);
    fflush(s_log);
  }
}

#endif

// Ends the process the way the system expects an application to end.
//
// svcExitProcess() alone is not enough: an application that disappears without
// ISelfController::Exit (command 0) counts as crashed, and the console shows
// "The software was closed because an error occurred" even for an ordinary
// quit. libnx sends that command itself, but only from _appletCleanup in an
// NSO build or with __nx_applet_exit_mode == 1, so not for an NRO.
//
// After Exit the system terminates the process from outside. The sleep gives it
// time to; svcExitProcess() is the fallback if it never comes (or if this runs
// as the album applet, where Exit is a different command).
static void end_application(void) {
  clocks_restore();
  const AppletType type = appletGetAppletType();
  Service *self = appletGetServiceSession_SelfController();
  if ((type == AppletType_Application || type == AppletType_SystemApplication) &&
      self && serviceIsActive(self)) {
    const Result rc = serviceDispatch(self, 0);
    debugPrintf("[exit] ISelfController::Exit -> 0x%x\n", rc);
    debugFlush();
    if (R_SUCCEEDED(rc)) svcSleepThread(10ull * 1000 * 1000 * 1000);
  }
  svcExitProcess();
}

// Backstop for any exit()/abort() that has no hook of its own (newlib asserts
// in the wrapper, Mesa, a libc call from a module we did not intercept). libnx
// runs this from __libnx_exit, after the C/C++ destructors and before it would
// hand control back to hbloader. Handing it back is what turns every exit into
// a crash report (see sts2_terminate), so end the process here instead.
//
// No boot_stats line: newlib's exit cleanup may already have closed that FILE.
// debugPrintf/debugFlush on a closed FILE are refused by newlib, not a fault.
void userAppExit(void) {
  debugPrintf("== process exit via the libnx exit path (exit/abort without a hook) ==\n");
  debugFlush();
  end_application();
}

void sts2_terminate(const char *reason) {
  debugPrintf("== terminating: %s ==\n", reason ? reason : "(no reason)");
  debugFlush();
  sts2_stats_note(reason ? reason : "terminating (no reason)");
  // Not exit(): it runs atexit and static destructors (the engine's, FMOD's,
  // libc++'s) while other threads are still inside those objects, and then
  // returns to hbloader, which unmaps the code those threads are running.
  end_application();
  __builtin_unreachable();
}

void sts2_die(const char *reason) {
  if (!reason) reason = "(no reason)";
  debugPrintf("== FATAL: %s ==\n", reason);
  debugFlush();
  sts2_stats_note(reason);

  // One dialog per process. A second thread that fails while it is open (the
  // first failure often takes others down) must not end the process under it.
  static int s_claimed;
  if (__atomic_exchange_n(&s_claimed, 1, __ATOMIC_SEQ_CST))
    for (;;) svcSleepThread(1000ull * 1000 * 1000);

  // Say why on screen, so a failure can be read (or photographed) without
  // taking the SD card out. Everything is already in the logs by now, so it
  // does not matter if the dialog itself cannot be shown.
  const AppletType type = appletGetAppletType();
  if (type == AppletType_Application || type == AppletType_SystemApplication) {
    static ErrorApplicationConfig cfg;  // 4 KB, too much for a worker's stack
    static char text[640];
    snprintf(text, sizeof(text),
             "Slay the Spire 2 已停止 / has stopped\n\n%s\n\n"
             "sts2_debug.log, boot_stats.txt", reason);
    Result rc = errorApplicationCreate(&cfg, text, NULL);
    if (R_SUCCEEDED(rc)) rc = errorApplicationShow(&cfg);
    debugPrintf("[exit] error dialog -> 0x%x\n", rc);
  }
  sts2_terminate("after a fatal error");
}

int debugPrintf(char *text, ...) {
#if DEBUG_LOG
  va_list list;

  if (s_log) {
    va_start(list, text);
    vfprintf(s_log, text, list);
    va_end(list);
    if (s_eager_flush) fflush(s_log);

    // NOT flushed per line anymore (03/ago): with the game actually
    // booting and running now, asset loading alone emits hundreds of
    // these (VERBOSE_IO's whole point), each one a synchronous SD-card
    // write -- confirmed as the dominant cause of "loading is slow" on
    // hardware. A real crash is still covered: debugFlush() (below) is
    // called from the abort/exit/RaiseFailFastException hooks
    // (nativeaot_shim.c) right before they actually terminate, and
    // userAppExit()'s fclose() flushes on any clean exit. Only an
    // unhandled hardware fault (Data Abort etc, which Atmosphère's own
    // crash report already covers with full register/stack state) can
    // lose the last buffered lines now.
  }

  if (s_nxlinkSock >= 0) {
    va_start(list, text);
    vprintf(text, list);
    va_end(list);
  }
#endif
  return 0;
}

void debugSetEagerFlush(int on) {
#if DEBUG_LOG
  /* INSIDE the guard, with the variable it writes.
   *
   * s_eager_flush is declared under #if DEBUG_LOG, and this assignment was
   * outside it -- so the file compiled only while logging was ON. Flipping
   * DEBUG_LOG to 0, which the comment above its definition explicitly tells
   * you to do once the game is playable, broke the build:
   *
   *     util.c:114: error: 's_eager_flush' undeclared
   *
   * A switch that cannot be switched is not a switch. */
  s_eager_flush = on ? 1 : 0;
  if (s_log) {
    fflush(s_log);
    fprintf(s_log, "== per-line log flushing %s ==\n", on ? "ON" : "OFF");
    fflush(s_log);
  }
#else
  (void)on;
#endif
}

void debugFlush(void) {
#if DEBUG_LOG
  if (s_log) fflush(s_log);
#endif
}

// Shared TLS block for the engine stack-protector guard at tpidr_el0 + 0x28.
static uint8_t s_tls_block[0x1000] __attribute__((aligned(16)));

void tls_setup_guard(void) {
  *(uint64_t *)(s_tls_block + 0x28) = 0x0123456789ABCDEFull;
  armSetTlsRw(s_tls_block);
}

// ApmCpuBoostMode_FastLoad raises CPU to 1785 MHz but hard-throttles the
// Tegra X1 GPU down to 76.8 MHz, which starves Godot's Vulkan renderer during
// both boot and gameplay. Only activate when explicitly enabled (`boost 1`).
void cpu_boost(int on) {
  if (on && !config.boost)
    return;
  appletSetCpuBoostMode(on ? ApmCpuBoostMode_FastLoad : ApmCpuBoostMode_Normal);
}

int ret0(void) { return 0; }

int retm1(void) { return -1; }


// ---------------------------------------------------------------------------
// Logging from managed code.
//
// STS2Switch.SwitchLog P/Invokes this so patched game code lands in the same
// log as the wrapper. Interleaving the two is what makes a boot failure
// readable -- a managed error next to the native call that caused it.
//
// Exported (not static) so the NativeAOT payload's "__Internal" DllImport
// resolves it: the payload is loaded into this process image, so the dynamic
// linker finds it without a real shared library.
// ---------------------------------------------------------------------------

void sts2_managed_log(int level, const char *message) {
  if (!message) return;
  debugPrintf("[managed%s] %s\n", level ? " ERROR" : "", message);
}

// ---------------------------------------------------------------------------
// Native side of patches/STS2Switch/LifecyclePatches.cs.
//
// sts2_set_game_background tells the wrapper the GAME has entered its own
// background mode. That is not the same as applet focus loss: the game can
// background itself (a modal, an alt-tab equivalent) while the console is
// still focused. main.c already pauses the mixer on focus loss; this is the
// other direction and the two are deliberately independent.
// ---------------------------------------------------------------------------

static volatile int s_game_background = 0;

void sts2_set_game_background(int background) {
  s_game_background = background ? 1 : 0;
}

int sts2_game_is_background(void) { return s_game_background; }

// NGame.Quit routes here rather than calling OS.Kill, so the frame loop can
// unwind normally: saves flush, GDExtensions get their teardown, and
// nx_input_shutdown writes pointer.cfg. Reuses jni_quit_requested, which
// main.c already polls, instead of adding a second quit path that could
// disagree with it.
void sts2_request_quit(void) {
  debugPrintf("[quit] NGame.Quit -> sts2_request_quit\n");
  sts2_stats_note("quit requested: NGame.Quit (sts2_request_quit)");
  jni_quit_requested = 1;
}


// ---------------------------------------------------------------------------
// The wrapper's own load base.
//
// log_code_addr and the crash handler both need to turn a wrapper address into
// an offset usable with `addr2line -e sts2.elf`. The existing anchor is
//
//     ((uintptr_t)&main) & ~0xFFFFF
//
// which is main's address rounded down to 1 MB -- not the module base, so
// every "sts2+0x..." the watchdog has printed resolves to the wrong symbol.
// Run 11's hang dump showed the consequence: one thread's stack read as
// _eglFindDisplay, execute_cfa_program_generic and __ssvfscanf_r together,
// which is not a call chain any program has.
//
// hbloader maps the NRO with its header at the module base, and that header
// carries "NRO0" at offset 0x10. Scanning back a page at a time from a known
// code address finds it exactly. Reads are svcQueryMemory-guarded, because
// walking off the front of the mapping is otherwise a fault inside the very
// code meant to explain faults.
// ---------------------------------------------------------------------------

#define NRO_MAGIC 0x304F524E   /* "NRO0" */

uintptr_t sts2_wrapper_base(void) {
  static uintptr_t cached;
  if (cached) return cached;

  if (envIsNso()) {
    MemoryInfo mi;
    u32 pi;
    if (R_SUCCEEDED(svcQueryMemory(&mi, &pi, (u64)(uintptr_t)&sts2_wrapper_base))) {
      cached = (uintptr_t)mi.addr;
      return cached;
    }
  }

  uintptr_t p = ((uintptr_t)&sts2_wrapper_base) & ~0xFFFULL;
  for (int i = 0; i < 8192; i++, p -= 0x1000) {   // up to 32 MB back
    MemoryInfo mi;
    u32 pi;
    if (R_FAILED(svcQueryMemory(&mi, &pi, p))) break;
    if (mi.type == MemType_Unmapped || !(mi.perm & Perm_R)) break;
    if (*(const volatile uint32_t *)(p + 0x10) == NRO_MAGIC) {
      cached = p;
      return cached;
    }
  }

  // Fall back to the old anchor rather than returning nothing. It is wrong,
  // but it is wrong the way every previous log was wrong, which is better than
  // a zero that makes every address look like a module offset.
  cached = ((uintptr_t)&sts2_wrapper_base) & ~0xFFFFFULL;
  debugPrintf("[base] NRO header not found; falling back to the 1MB anchor "
              "(%p) -- wrapper offsets will NOT match sts2.elf\n", (void *)cached);
  return cached;
}
