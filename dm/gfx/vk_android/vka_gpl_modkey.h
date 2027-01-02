// A shader stage's identity in a graphics pipeline library key (vka_pso.c prekey, fskey): Vulkan-free, so the host test t_android_gpl_modkey.c runs it. A library
// keyed by the VkShaderModule handle misses after the module is released and made again (a new handle), and once released the driver may give its handle to another
// shader's module, whose pipelines would then link the first shader's library. The key takes the module's stable id instead (vka_mod_lease.h), and for a pixel module
// whether the pipeline took its twin without early depth tests (vka_shader_pfb_pick): both twins share one id and must not share a library. 0 = no id known (the
// pipeline is then made whole, never linked)
#ifndef VKA_GPL_MODKEY_H
#define VKA_GPL_MODKEY_H
#include <stdint.h>
static inline uint64_t vka_gpl_modkey(uint64_t id, int late) { return id ? id << 1 | (late != 0) : 0; }
#endif
