/* perf.h -- where a slow frame spent its time. See perf.c.
 * MIT license; see LICENSE. */
#ifndef __PERF_H__
#define __PERF_H__

#include <stdint.h>
#include <stddef.h>
#include <switch.h>

enum {
  PERF_PIPELINE,   // vkCreateGraphicsPipelines
  PERF_COMPUTE,    // vkCreateComputePipelines
  PERF_MODULE,     // vkCreateShaderModule
  PERF_READ,       // file reads
  PERF_WRITE,      // file writes
  PERF_WAIT,       // waiting for the GPU (fences, swapchain image)
  PERF_PRESENT,    // vkQueuePresentKHR
  PERF_KINDS
};

extern uint64_t g_perf_ticks[PERF_KINDS];
extern uint64_t g_perf_count[PERF_KINDS];
extern uint64_t g_perf_bytes[PERF_KINDS];

static inline uint64_t perf_begin(void) { return armGetSystemTick(); }
static inline void perf_end(int kind, uint64_t t0, size_t bytes) {
  __atomic_fetch_add(&g_perf_ticks[kind], armGetSystemTick() - t0, __ATOMIC_RELAXED);
  __atomic_fetch_add(&g_perf_count[kind], 1, __ATOMIC_RELAXED);
  __atomic_fetch_add(&g_perf_bytes[kind], bytes, __ATOMIC_RELAXED);
}

void perf_frame_begin(void);
// Describes what happened since perf_frame_begin(). Returns buf.
const char *perf_frame_describe(char *buf, size_t len);

// Frame-time statistics: feed every step, get one summary line per window.
// Returns 1 and fills buf when a window is complete.
int perf_frame_stat(uint64_t step_us, char *buf, size_t len);

// A timed stand-in for a Vulkan function, or NULL if it is not one we time.
void *perf_vk_override(const char *name);

#endif