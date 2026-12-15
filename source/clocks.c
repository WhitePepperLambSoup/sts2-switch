/* clocks.c -- CPU, GPU and memory clocks.
 *
 * In handheld mode the system gives an application 1020 MHz CPU, 307-460 MHz
 * GPU and 1331 MHz memory. This game is CPU-bound (one main thread that loads,
 * runs C# and records the Vulkan command lists), so the CPU clock is the single
 * biggest lever there is.
 *
 * The system's own boost (appletSetCpuBoostMode) is not usable for it: it raises
 * the CPU to 1785 MHz but drops the GPU to 76.8 MHz, which is fine behind a
 * loading screen and a slide show everywhere else. So the clocks are set through
 * the same service the system uses, to values the console itself uses in other
 * modes (1785 = its loading boost, 460.8 = its top handheld GPU clock, 1600 =
 * docked memory). Nothing here goes beyond those.
 *
 * Only ever raises. If something else (sys-clk) already runs a part faster than
 * asked, it is left alone. The original values come back when the game loses
 * focus (HOME) and when it ends; after sleep the system resets them and the next
 * tick raises them again.
 *
 * config.txt: cpu_mhz, gpu_mhz, mem_mhz. 0 = leave that clock to the system.
 */
#include <switch.h>
#include <string.h>

#include "clocks.h"
#include "config.h"
#include "util.h"

typedef struct {
  const char    *name;
  PcvModule      mod;
  PcvModuleId    id;
  ClkrstSession  session;
  int            open;
  u32            want;      // Hz, rounded down to a rate the hardware lists
  u32            original;  // Hz, as found before the first change
  int            raised;
  int            failures;
} Clock;

static Clock s_clk[3] = {
  { .name = "cpu", .mod = PcvModule_CpuBus, .id = PcvModuleId_CpuBus },
  { .name = "gpu", .mod = PcvModule_GPU,    .id = PcvModuleId_GPU },
  { .name = "mem", .mod = PcvModule_EMC,    .id = PcvModuleId_EMC },
};
static int s_ready, s_clkrst;

static Result clk_get(Clock *c, u32 *hz) {
  return s_clkrst ? clkrstGetClockRate(&c->session, hz) : pcvGetClockRate(c->mod, hz);
}

static Result clk_set(Clock *c, u32 hz) {
  return s_clkrst ? clkrstSetClockRate(&c->session, hz) : pcvSetClockRate(c->mod, hz);
}

// Largest listed rate not above the request. The lists are short and sorted, but
// sorting is not relied on.
static u32 clk_round(Clock *c, u32 hz) {
  u32 rates[64];
  s32 n = 0;
  PcvClockRatesListType type = PcvClockRatesListType_Invalid;
  const Result rc = s_clkrst
    ? clkrstGetPossibleClockRates(&c->session, rates, 64, &type, &n)
    : pcvGetPossibleClockRates(c->mod, rates, 64, &type, &n);
  if (R_FAILED(rc) || n <= 0 || n > 64) return hz;
  if (type == PcvClockRatesListType_Range) return hz;
  u32 best = 0;
  for (s32 i = 0; i < n; i++)
    if (rates[i] <= hz && rates[i] > best) best = rates[i];
  return best ? best : hz;
}

void clocks_init(void) {
  const int mhz[3] = { config.cpu_mhz, config.gpu_mhz, config.mem_mhz };
  if (mhz[0] <= 0 && mhz[1] <= 0 && mhz[2] <= 0) return;

  s_clkrst = hosversionAtLeast(8, 0, 0);
  Result rc = s_clkrst ? clkrstInitialize() : pcvInitialize();
  if (R_FAILED(rc)) {
    debugPrintf("[clk] clock service not available (0x%x); system clocks stay\n", rc);
    return;
  }
  for (int i = 0; i < 3; i++) {
    Clock *c = &s_clk[i];
    if (mhz[i] <= 0) continue;
    if (s_clkrst) {
      rc = clkrstOpenSession(&c->session, c->id, 3);
      if (R_FAILED(rc)) {
        debugPrintf("[clk] %s: cannot open (0x%x)\n", c->name, rc);
        continue;
      }
    }
    u32 now = 0;
    rc = clk_get(c, &now);
    if (R_FAILED(rc) || !now) {
      debugPrintf("[clk] %s: cannot read (0x%x)\n", c->name, rc);
      if (s_clkrst) clkrstCloseSession(&c->session);
      continue;
    }
    c->original = now;
    // +999999: "460" means the 460.8 MHz step, not the one below it.
    c->want = clk_round(c, (u32)mhz[i] * 1000000u + 999999u);
    c->open = 1;
    debugPrintf("[clk] %s: %u.%u MHz now, want %u.%u\n", c->name,
                now / 1000000, (now / 100000) % 10,
                c->want / 1000000, (c->want / 100000) % 10);
  }
  s_ready = 1;
  clocks_tick(1);
}

void clocks_tick(int focused) {
  if (!s_ready) return;
  if (!focused) { clocks_restore(); return; }
  for (int i = 0; i < 3; i++) {
    Clock *c = &s_clk[i];
    u32 now = 0;
    if (!c->open || c->failures >= 3) continue;
    if (R_FAILED(clk_get(c, &now)) || now >= c->want) continue;
    if (!c->raised) c->original = now;
    const Result rc = clk_set(c, c->want);
    if (R_FAILED(rc)) {
      c->failures++;
      debugPrintf("[clk] %s: set %u -> 0x%x\n", c->name, c->want, rc);
      continue;
    }
    c->raised = 1;
  }
}

void clocks_restore(void) {
  if (!s_ready) return;
  for (int i = 0; i < 3; i++) {
    Clock *c = &s_clk[i];
    if (!c->open || !c->raised) continue;
    c->raised = 0;
    clk_set(c, c->original);
  }
}