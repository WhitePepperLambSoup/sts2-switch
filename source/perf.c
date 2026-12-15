/* perf.c -- always-on, nearly free accounting for boot_stats.txt.
 *
 * "stall 5296 ms frame 4711" says that something was slow and not what. The
 * first playable build needed a full log correlation to find out that it was
 * shader compilation. These counters put the answer on the stall line itself:
 * how much of the frame went into pipelines, shader modules, file reads and
 * waiting for the GPU. What is left over is engine and C# code.
 *
 * Work on other threads counts too, so the parts can add up to more than the
 * frame. That is intended: a main thread that waits for a worker which compiles
 * a pipeline is a pipeline stall.
 *
 * MIT license; see LICENSE. */
#include <stdio.h>
#include <string.h>
#include <vulkan/vulkan.h>

#include "config.h"
#include "perf.h"
#include "util.h"
#include "vk_validate.h"

uint64_t g_perf_ticks[PERF_KINDS];
uint64_t g_perf_count[PERF_KINDS];
uint64_t g_perf_bytes[PERF_KINDS];

static uint64_t s_t0[PERF_KINDS], s_c0[PERF_KINDS], s_b0[PERF_KINDS];

void perf_frame_begin(void) {
  for (int i = 0; i < PERF_KINDS; i++) {
    s_t0[i] = __atomic_load_n(&g_perf_ticks[i], __ATOMIC_RELAXED);
    s_c0[i] = __atomic_load_n(&g_perf_count[i], __ATOMIC_RELAXED);
    s_b0[i] = __atomic_load_n(&g_perf_bytes[i], __ATOMIC_RELAXED);
  }
}

static unsigned ms_since(int k) {
  return (unsigned)(armTicksToNs(
      __atomic_load_n(&g_perf_ticks[k], __ATOMIC_RELAXED) - s_t0[k]) / 1000000ull);
}
static unsigned count_since(int k) {
  return (unsigned)(__atomic_load_n(&g_perf_count[k], __ATOMIC_RELAXED) - s_c0[k]);
}
static unsigned kb_since(int k) {
  return (unsigned)((__atomic_load_n(&g_perf_bytes[k], __ATOMIC_RELAXED) - s_b0[k]) >> 10);
}

const char *perf_frame_describe(char *buf, size_t len) {
  snprintf(buf, len,
           "pipelines %ux %u ms, compute %ux %u ms, modules %ux %u ms, "
           "read %ux %u KB %u ms, write %u KB %u ms, gpu wait %ux %u ms, present %ux %u ms",
           count_since(PERF_PIPELINE), ms_since(PERF_PIPELINE),
           count_since(PERF_COMPUTE), ms_since(PERF_COMPUTE),
           count_since(PERF_MODULE), ms_since(PERF_MODULE),
           count_since(PERF_READ), kb_since(PERF_READ), ms_since(PERF_READ),
           kb_since(PERF_WRITE), ms_since(PERF_WRITE),
           count_since(PERF_WAIT), ms_since(PERF_WAIT),
           count_since(PERF_PRESENT), ms_since(PERF_PRESENT));
  return buf;
}

// ---------------------------------------------------------------------------
// Frame times. A histogram in half-millisecond buckets over WINDOW frames: exact
// enough for percentiles and constant in memory.
// ---------------------------------------------------------------------------
#define WINDOW  1800          // 30 s at 60 fps
#define BUCKETS 201           // 0 .. 100 ms, the last one is "more"

static uint16_t s_hist[BUCKETS];
static uint64_t s_sum_us, s_max_us, s_wait0, s_present0;
static int s_n;

static float percentile(int pct) {
  const int want = (s_n * pct + 99) / 100;
  int seen = 0;
  for (int i = 0; i < BUCKETS; i++) {
    seen += s_hist[i];
    if (seen >= want) return i * 0.5f;
  }
  return 100.0f;
}

int perf_frame_stat(uint64_t us, char *buf, size_t len) {
  if (s_n == 0) {
    s_wait0 = __atomic_load_n(&g_perf_ticks[PERF_WAIT], __ATOMIC_RELAXED);
    s_present0 = __atomic_load_n(&g_perf_ticks[PERF_PRESENT], __ATOMIC_RELAXED);
  }
  unsigned b = (unsigned)(us / 500);
  s_hist[b < BUCKETS ? b : BUCKETS - 1]++;
  s_sum_us += us;
  if (us > s_max_us) s_max_us = us;
  if (++s_n < WINDOW) return 0;

  const uint64_t wait = __atomic_load_n(&g_perf_ticks[PERF_WAIT], __ATOMIC_RELAXED) - s_wait0;
  const uint64_t pres = __atomic_load_n(&g_perf_ticks[PERF_PRESENT], __ATOMIC_RELAXED) - s_present0;
  snprintf(buf, len,
           "frames: avg %.1f ms, 50%% %.1f, 95%% %.1f, 99%% %.1f, max %.0f; "
           "of which waiting for the GPU %.1f, present %.1f",
           s_sum_us / 1000.0 / s_n, percentile(50), percentile(95), percentile(99),
           s_max_us / 1000.0,
           armTicksToNs(wait) / 1e6 / s_n, armTicksToNs(pres) / 1e6 / s_n);
  memset(s_hist, 0, sizeof(s_hist));
  s_sum_us = s_max_us = 0;
  s_n = 0;
  return 1;
}

// ---------------------------------------------------------------------------
// Vulkan entry points. Handed out by vulkan_shim_device_override(), the single
// place that decides what the engine gets for a name.
// ---------------------------------------------------------------------------
static VKAPI_ATTR VkResult VKAPI_CALL
perf_CreateGraphicsPipelines(VkDevice d, VkPipelineCache c, uint32_t n,
                             const VkGraphicsPipelineCreateInfo *ci,
                             const VkAllocationCallbacks *a, VkPipeline *out) {
  const uint64_t t = perf_begin();
  const VkResult r = vkCreateGraphicsPipelines(d, c, n, ci, a, out);
  perf_end(PERF_PIPELINE, t, 0);
  return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL
perf_CreateComputePipelines(VkDevice d, VkPipelineCache c, uint32_t n,
                            const VkComputePipelineCreateInfo *ci,
                            const VkAllocationCallbacks *a, VkPipeline *out) {
  const uint64_t t = perf_begin();
  const VkResult r = vkCreateComputePipelines(d, c, n, ci, a, out);
  perf_end(PERF_COMPUTE, t, 0);
  return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL
perf_CreateShaderModule(VkDevice d, const VkShaderModuleCreateInfo *ci,
                        const VkAllocationCallbacks *a, VkShaderModule *out) {
  const uint64_t t = perf_begin();
  const VkResult r = __wrap_vkCreateShaderModule(d, ci, a, out);
  perf_end(PERF_MODULE, t, ci ? ci->codeSize : 0);
  return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL
perf_WaitForFences(VkDevice d, uint32_t n, const VkFence *f, VkBool32 all, uint64_t to) {
  const uint64_t t = perf_begin();
  const VkResult r = vkWaitForFences(d, n, f, all, to);
  perf_end(PERF_WAIT, t, 0);
  return r;
}

// The swapchain is where a lost device or a wrong window shows first.
static void note_result(const char *what, VkResult r) {
  static int told;
  if (r == VK_SUCCESS || told >= 8) return;
  told++;
  debugPrintf("[vk] %s -> %d\n", what, (int)r);
}

static VKAPI_ATTR VkResult VKAPI_CALL
perf_AcquireNextImage(VkDevice d, VkSwapchainKHR s, uint64_t to, VkSemaphore sem,
                      VkFence f, uint32_t *idx) {
  const uint64_t t = perf_begin();
  const VkResult r = vkAcquireNextImageKHR(d, s, to, sem, f, idx);
  perf_end(PERF_WAIT, t, 0);
  note_result("vkAcquireNextImageKHR", r);
  return r;
}

static VKAPI_ATTR VkResult VKAPI_CALL
perf_QueuePresent(VkQueue q, const VkPresentInfoKHR *pi) {
  const uint64_t t = perf_begin();
  const VkResult r = vkQueuePresentKHR(q, pi);
  perf_end(PERF_PRESENT, t, 0);
  note_result("vkQueuePresentKHR", r);
  return r;
}

void *perf_vk_override(const char *name) {
  if (!strcmp(name, "vkCreateGraphicsPipelines")) return (void *)&perf_CreateGraphicsPipelines;
  if (!strcmp(name, "vkCreateComputePipelines"))  return (void *)&perf_CreateComputePipelines;
  if (!strcmp(name, "vkCreateShaderModule"))      return (void *)&perf_CreateShaderModule;
  if (!strcmp(name, "vkWaitForFences"))           return (void *)&perf_WaitForFences;
  if (!strcmp(name, "vkAcquireNextImageKHR"))     return (void *)&perf_AcquireNextImage;
  if (!strcmp(name, "vkQueuePresentKHR"))         return (void *)&perf_QueuePresent;
  return NULL;
}