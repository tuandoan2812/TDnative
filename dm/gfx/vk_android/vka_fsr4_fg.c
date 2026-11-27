// SPDX-License-Identifier: MIT
// Clean-room Vulkan + Qualcomm QNN HTP v81 integration for AMD FSR 4.0.2 ML Frame Generation (2x).
// Runs independently of NX_LSFG (zero GPL-3.0 dependencies) and shares the process-wide QNN HTP v81
// runtime with FSR 4.1.1 Super Resolution (vka_fsr4_qnn.c).
//
// Pipeline per game frame (present thread, single queue V.q, overlapped GPU Stage 2 || NPU Stage 1):
//   CB1:      copy current frame (or pre-UI snapshot) into in_img[cur] -> s1_pre (240x144x6 fp16) -> FOREIGN release -> wait f1
//   CB_s2 ||  (if GameMV available) s2_dilate + 2-pass atomicMax splat (960x540) submitted asynchronously on V.q
//   NPU S1:   QnnGraph_execute(v81/mlfi_s1.bin) -> 240x144x4 fp16 optical flow
//   CB2:      FOREIGN acquire -> s1_unpack -> barrier -> s3_pre (480x272x24 fp16) -> FOREIGN release -> wait f2
//   NPU S3:   QnnGraph_execute(v81/mlfi_s3.bin) -> 480x272x5 fp16 softmax fusion weights
//   CB3[s]:   FOREIGN acquire -> s3_unpack -> s3_blend (1080p) -> optional vka_fgui_post (cut guard + crisp HUD composite)
#if defined(__ANDROID__)
#include "vka.h"
#include "vka_fsr4_fg.h"
#include "vka_fsr4_qnn.h"
#include "vka_fsr4_fg_spv.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(NX_FSR4_NPU)

enum {
    F4FG_W8 = 240u, F4FG_H8 = 135u, F4FG_H8_PAD = 144u,
    F4FG_W4 = 480u, F4FG_H4 = 270u, F4FG_H4_PAD = 272u,
    F4FG_S2_W = 960u, F4FG_S2_H = 540u,
    F4FG_DEPTH_BYTES = F4FG_S2_W * F4FG_S2_H * 4u,   // 2,073,600 B per uint32 depth buffer
};

enum {
    P_S1_PRE = 0,
    P_S1_UNPACK,
    P_S2_DILATE,
    P_S2_SPLAT_D,
    P_S2_SPLAT_M,
    P_S3_PRE,
    P_S3_UNPACK,
    P_S3_BLEND,
    P_COUNT
};

typedef struct {
    VkImage img;
    VkDeviceMemory mem;
    VkImageView view;
    uint32_t w, h;
    VkFormat fmt;
} f4fg_img;

typedef struct {
    VkBuffer buf;
    VkDeviceMemory mem;
    VkDeviceSize size;
} f4fg_buf;

typedef struct {
    VkDescriptorSetLayout dsl;
    VkPipelineLayout lay;
    VkPipeline pipe;
} f4fg_pipe;

static struct {
    int state;   // 0 uninitialized, 1 ready, -1 permanently unavailable
    char unavail_reason[256];
    int fixed_inited;

    vka_fsr4_qnn_fg *qnn;
    f4fg_buf zc_buf;

    VkSampler lin, near;
    f4fg_pipe p[P_COUNT];

    // Fixed-size intermediate images and 32-bit atomic depth buffers
    f4fg_img flow_img;                           // 240x135 RGBA16F
    f4fg_img dil_mv, mv_0to1, mv_0to05, mv_1to05; // 960x540 RGBA16F
    f4fg_img w_img;                              // 480x270 RGBA16F
    f4fg_img dummy_img;                          // 1x1 RGBA16F
    f4fg_buf dil_d, f0_d, mid0_d, mid1_d;        // 960*540 uint32

    // Resolution-dependent inputs (ping-pong) and outputs (ping-pong)
    VkExtent2D ext;
    f4fg_img in_img[2];
    vka_img *out[2];
    VkImageView out_view[2];

    // Command pool, buffers, fences
    VkCommandPool pool;
    VkCommandBuffer cb1, cb_s2, cb2, cb3[2];
    VkFence f1, f_s2, f2, f3[2];

    // Frame state, UI/MV transition tracking, pacing and refresh-cap hysteresis
    uint64_t count;
    int in_pre[2], in_mv[2];
    double last_t, smoothed_interval, out_period, longer_since;
    size_t fit_held, fit_pending;
    double fit_since;
    int fit_set;

    // Telemetry accumulators
    double sum_s1, sum_s3, sum_wall;
    uint64_t stat_n, total_gen;
    int first_logged;
} G;

static double mono_s(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}

static uint32_t div_up(uint32_t v, uint32_t d) { return (v + d - 1u) / d; }

static uint32_t mem_type_pick(uint32_t bits, VkMemoryPropertyFlags want) {
    uint32_t mt = vka_mem_type(bits, want, 0);
    if (mt != UINT32_MAX) return mt;
    for (uint32_t i = 0; i < V.memp.memoryTypeCount; i++) {
        if (bits & (1u << i)) return i;
    }
    return UINT32_MAX;
}

static int img_make(uint32_t w, uint32_t h, VkFormat fmt, f4fg_img *o) {
    memset(o, 0, sizeof *o);
    VkImageUsageFlags usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                              VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VkImageCreateInfo ci = {
        VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = fmt,
        .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage, .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    if (vk.vkCreateImage(V.dev, &ci, NULL, &o->img) != VK_SUCCESS) return 0;
    VkMemoryRequirements mr;
    vk.vkGetImageMemoryRequirements(V.dev, o->img, &mr);
    uint32_t mt = vka_mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
    if (mt == UINT32_MAX) { vk.vkDestroyImage(V.dev, o->img, NULL); memset(o, 0, sizeof *o); return 0; }
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = mt};
    if (vk.vkAllocateMemory(V.dev, &ai, NULL, &o->mem) != VK_SUCCESS ||
        vk.vkBindImageMemory(V.dev, o->img, o->mem, 0) != VK_SUCCESS) {
        if (o->mem) vk.vkFreeMemory(V.dev, o->mem, NULL);
        vk.vkDestroyImage(V.dev, o->img, NULL);
        memset(o, 0, sizeof *o);
        return 0;
    }
    VkImageViewCreateInfo vi = {
        VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = o->img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = fmt, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
    };
    if (vk.vkCreateImageView(V.dev, &vi, NULL, &o->view) != VK_SUCCESS) {
        vk.vkFreeMemory(V.dev, o->mem, NULL);
        vk.vkDestroyImage(V.dev, o->img, NULL);
        memset(o, 0, sizeof *o);
        return 0;
    }
    o->w = w; o->h = h; o->fmt = fmt;
    return 1;
}

static void img_free(f4fg_img *o) {
    if (o->view) vk.vkDestroyImageView(V.dev, o->view, NULL);
    if (o->img) vk.vkDestroyImage(V.dev, o->img, NULL);
    if (o->mem) vk.vkFreeMemory(V.dev, o->mem, NULL);
    memset(o, 0, sizeof *o);
}

static int buf_make(VkDeviceSize sz, VkBufferUsageFlags usage, f4fg_buf *o) {
    memset(o, 0, sizeof *o);
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = sz, .usage = usage, .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
    if (vk.vkCreateBuffer(V.dev, &bi, NULL, &o->buf) != VK_SUCCESS) return 0;
    VkMemoryRequirements mr;
    vk.vkGetBufferMemoryRequirements(V.dev, o->buf, &mr);
    uint32_t mt = vka_mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
    if (mt == UINT32_MAX) { vk.vkDestroyBuffer(V.dev, o->buf, NULL); memset(o, 0, sizeof *o); return 0; }
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = mt};
    if (vk.vkAllocateMemory(V.dev, &ai, NULL, &o->mem) != VK_SUCCESS ||
        vk.vkBindBufferMemory(V.dev, o->buf, o->mem, 0) != VK_SUCCESS) {
        if (o->mem) vk.vkFreeMemory(V.dev, o->mem, NULL);
        vk.vkDestroyBuffer(V.dev, o->buf, NULL);
        memset(o, 0, sizeof *o);
        return 0;
    }
    o->size = sz;
    return 1;
}

static void buf_free(f4fg_buf *o) {
    if (o->buf) vk.vkDestroyBuffer(V.dev, o->buf, NULL);
    if (o->mem) vk.vkFreeMemory(V.dev, o->mem, NULL);
    memset(o, 0, sizeof *o);
}

static vka_img *out_new(VkExtent2D e, int idx, VkImageView *view) {
    vka_img *im = calloc(1, sizeof *im);
    if (!im) return NULL;
    im->serial = 0xF6480000ull + (uint64_t)idx;
    im->refs = 1; im->inited = 1; im->gpu_owned = 1;
    im->f = (vka_fmt){VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM, 0, 0, 4, 1, 1};
    im->d.target = NVN_TEXTURE_TARGET_2D;
    im->d.width = e.width; im->d.height = e.height; im->d.gob_order = vka_gob_order();
    im->usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    im->aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    im->w = e.width; im->h = e.height;
    im->depth = im->layers = im->levels = im->samples = 1;
    VkImageCreateInfo ci = {
        VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = im->f.vk,
        .extent = {e.width, e.height, 1}, .mipLevels = 1, .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = im->usage,
    };
    VkResult r = vk.vkCreateImage(V.dev, &ci, NULL, &im->img);
    VkMemoryRequirements mr = {0};
    if (!r) vk.vkGetImageMemoryRequirements(V.dev, im->img, &mr);
    VkMemoryAllocateInfo ai = {
        VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size,
        .memoryTypeIndex = vka_mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0),
    };
    if (!r && ai.memoryTypeIndex == UINT32_MAX) r = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    if (!r) r = vk.vkAllocateMemory(V.dev, &ai, NULL, &im->m.dm);
    if (!r) r = vk.vkBindImageMemory(V.dev, im->img, im->m.dm, 0);
    VkImageViewCreateInfo vi = {
        VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = im->img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = im->f.vk, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
    };
    if (!r) r = vk.vkCreateImageView(V.dev, &vi, NULL, view);
    if (r) { VRED("FSR4 FG: output image %ux%u: %d", e.width, e.height, r); *view = VK_NULL_HANDLE; vka_tex_drop(im); return NULL; }
    return im;
}

static int pipe_make(f4fg_pipe *p, const uint32_t *code, size_t code_bytes,
                     const VkDescriptorType *types, uint32_t nbind, uint32_t push_bytes) {
    memset(p, 0, sizeof *p);
    VkDescriptorSetLayoutBinding b[8];
    for (uint32_t i = 0; i < nbind; i++) {
        b[i] = (VkDescriptorSetLayoutBinding){i, types[i], 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
    }
    VkDescriptorSetLayoutCreateInfo dl = {
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
        .bindingCount = nbind, .pBindings = b,
    };
    VkPushConstantRange pc = {VK_SHADER_STAGE_COMPUTE_BIT, 0, push_bytes};
    VkResult r = vk.vkCreateDescriptorSetLayout(V.dev, &dl, NULL, &p->dsl);
    VkPipelineLayoutCreateInfo li = {
        VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1, .pSetLayouts = &p->dsl,
        .pushConstantRangeCount = push_bytes ? 1u : 0u, .pPushConstantRanges = push_bytes ? &pc : NULL,
    };
    if (!r) r = vk.vkCreatePipelineLayout(V.dev, &li, NULL, &p->lay);
    VkShaderModuleCreateInfo mi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = code_bytes, .pCode = code};
    VkShaderModule mod = VK_NULL_HANDLE;
    if (!r) r = vk.vkCreateShaderModule(V.dev, &mi, NULL, &mod);
    VkComputePipelineCreateInfo ci = {
        VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = mod, .pName = "main"},
        .layout = p->lay,
    };
    if (!r) r = vk.vkCreateComputePipelines(V.dev, VK_NULL_HANDLE, 1, &ci, NULL, &p->pipe);
    if (mod) vk.vkDestroyShaderModule(V.dev, mod, NULL);
    return r == VK_SUCCESS;
}

static void pipe_free(f4fg_pipe *p) {
    if (p->pipe) vk.vkDestroyPipeline(V.dev, p->pipe, NULL);
    if (p->lay) vk.vkDestroyPipelineLayout(V.dev, p->lay, NULL);
    if (p->dsl) vk.vkDestroyDescriptorSetLayout(V.dev, p->dsl, NULL);
    memset(p, 0, sizeof *p);
}

static void img_to_general(VkCommandBuffer cb, VkImage img) {
    VkImageMemoryBarrier b = {
        VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = 0, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = img, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
    };
    vk.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}

static void zc_release(VkCommandBuffer cb) {
    if (V.qf_foreign) {
        VkBufferMemoryBarrier2 b = {
            VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
            .srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_2_NONE, .dstAccessMask = 0,
            .srcQueueFamilyIndex = V.qf, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT,
            .buffer = G.zc_buf.buf, .offset = 0, .size = VKA_FSR4_FG_AHB_BYTES,
        };
        VkDependencyInfo dep = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .bufferMemoryBarrierCount = 1, .pBufferMemoryBarriers = &b};
        vk.vkCmdPipelineBarrier2(cb, &dep);
    } else {
        VkMemoryBarrier2 b = {
            VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
            .srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
        };
        VkDependencyInfo dep = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &b};
        vk.vkCmdPipelineBarrier2(cb, &dep);
    }
}

static void zc_acquire(VkCommandBuffer cb) {
    if (V.qf_foreign) {
        VkBufferMemoryBarrier2 b = {
            VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
            .srcStageMask = VK_PIPELINE_STAGE_2_NONE, .srcAccessMask = 0,
            .dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT, .dstQueueFamilyIndex = V.qf,
            .buffer = G.zc_buf.buf, .offset = 0, .size = VKA_FSR4_FG_AHB_BYTES,
        };
        VkDependencyInfo dep = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .bufferMemoryBarrierCount = 1, .pBufferMemoryBarriers = &b};
        vk.vkCmdPipelineBarrier2(cb, &dep);
    } else {
        VkMemoryBarrier2 b = {
            VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
            .srcStageMask = VK_PIPELINE_STAGE_2_HOST_BIT, .srcAccessMask = VK_ACCESS_2_HOST_WRITE_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT,
        };
        VkDependencyInfo dep = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &b};
        vk.vkCmdPipelineBarrier2(cb, &dep);
    }
}

static void size_free(void) {
    if (!G.in_img[0].img && !G.out[0]) return;
    vka_queue_idle();
    for (int i = 0; i < 2; i++) {
        img_free(&G.in_img[i]);
        if (G.out_view[i]) { vk.vkDestroyImageView(V.dev, G.out_view[i], NULL); G.out_view[i] = VK_NULL_HANDLE; }
        if (G.out[i]) { vka_tex_drop(G.out[i]); G.out[i] = NULL; }
    }
    G.ext = (VkExtent2D){0, 0};
    G.count = 0;
    memset(G.in_pre, 0, sizeof G.in_pre);
    memset(G.in_mv, 0, sizeof G.in_mv);
    G.last_t = 0; G.smoothed_interval = 0; G.out_period = 0; G.longer_since = 0;
    G.fit_set = 0; G.fit_since = 0;
    vka_fgui_post_reset();
}

static void all_cleanup(void) {
    size_free();
    if (G.f1) { vk.vkDestroyFence(V.dev, G.f1, NULL); G.f1 = VK_NULL_HANDLE; }
    if (G.f_s2) { vk.vkDestroyFence(V.dev, G.f_s2, NULL); G.f_s2 = VK_NULL_HANDLE; }
    if (G.f2) { vk.vkDestroyFence(V.dev, G.f2, NULL); G.f2 = VK_NULL_HANDLE; }
    for (int i = 0; i < 2; i++) {
        if (G.f3[i]) { vk.vkDestroyFence(V.dev, G.f3[i], NULL); G.f3[i] = VK_NULL_HANDLE; }
    }
    if (G.pool) { vk.vkDestroyCommandPool(V.dev, G.pool, NULL); G.pool = VK_NULL_HANDLE; }
    G.cb1 = G.cb_s2 = G.cb2 = G.cb3[0] = G.cb3[1] = VK_NULL_HANDLE;
    buf_free(&G.dil_d); buf_free(&G.f0_d); buf_free(&G.mid0_d); buf_free(&G.mid1_d);
    img_free(&G.flow_img); img_free(&G.dil_mv); img_free(&G.mv_0to1); img_free(&G.mv_0to05);
    img_free(&G.mv_1to05); img_free(&G.w_img); img_free(&G.dummy_img);
    for (int i = 0; i < P_COUNT; i++) pipe_free(&G.p[i]);
    if (G.lin) { vk.vkDestroySampler(V.dev, G.lin, NULL); G.lin = VK_NULL_HANDLE; }
    if (G.near) { vk.vkDestroySampler(V.dev, G.near, NULL); G.near = VK_NULL_HANDLE; }
    buf_free(&G.zc_buf);
    if (G.qnn) { vka_fsr4_qnn_fg_free(G.qnn); G.qnn = NULL; }
    G.fixed_inited = 0;
}

void vka_fsr4_fg_teardown(void) {
    if (!G.qnn && !G.in_img[0].img && !G.out[0]) return;
    vka_gate_host_stall(1);
    size_free();
    vka_gate_host_stall(0);
}

static int init_now(void) {
    if (!V.ext_ahb || !V.push_desc || !V.sync2 || !vk.vkCmdPushDescriptorSetKHR ||
        !vk.vkGetAndroidHardwareBufferPropertiesANDROID || !vk.vkCmdPipelineBarrier2) {
        snprintf(G.unavail_reason, sizeof G.unavail_reason, "Vulkan extensions missing (ahb=%d push=%d sync2=%d)",
                 V.ext_ahb, V.push_desc, V.sync2);
        return 0;
    }
    VkFormat fmts[2] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R16G16B16A16_SFLOAT};
    for (int i = 0; i < 2; i++) {
        VkFormatProperties fp;
        vk.vkGetPhysicalDeviceFormatProperties(V.pd, fmts[i], &fp);
        if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) ||
            !(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)) {
            snprintf(G.unavail_reason, sizeof G.unavail_reason, "GPU lacks RGBA8 or RGBA16F storage/linear format support");
            return 0;
        }
    }
    const char *dir = getenv("DM_FSR4_DIR");
    if (!dir || !*dir) {
        snprintf(G.unavail_reason, sizeof G.unavail_reason, "DM_FSR4_DIR is not set");
        return 0;
    }
    char pwr[32] = "turbo";
    vka_env_str("DM_VK_FSR4_POWER", pwr, sizeof pwr);
    G.qnn = vka_fsr4_qnn_fg_init(dir, pwr);
    if (!G.qnn) {
        snprintf(G.unavail_reason, sizeof G.unavail_reason, "FSR 4 FG models (v81/mlfi_s1.bin, v81/mlfi_s3.bin) or QNN HTP v81 unavailable");
        return 0;
    }

    struct AHardwareBuffer *ahb = (struct AHardwareBuffer *)vka_fsr4_qnn_fg_ahb(G.qnn);
    VkAndroidHardwareBufferPropertiesANDROID ap = {VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID};
    if (!ahb || vk.vkGetAndroidHardwareBufferPropertiesANDROID(V.dev, ahb, &ap) != VK_SUCCESS) {
        snprintf(G.unavail_reason, sizeof G.unavail_reason, "vkGetAndroidHardwareBufferPropertiesANDROID failed");
        all_cleanup(); return 0;
    }
    VkExternalMemoryBufferCreateInfo emb = {
        VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO,
        .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID,
    };
    VkBufferCreateInfo zbi = {
        VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .pNext = &emb, .size = VKA_FSR4_FG_AHB_BYTES,
        .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    if (vk.vkCreateBuffer(V.dev, &zbi, NULL, &G.zc_buf.buf) != VK_SUCCESS) {
        snprintf(G.unavail_reason, sizeof G.unavail_reason, "zero-copy VkBuffer create failed");
        all_cleanup(); return 0;
    }
    VkMemoryRequirements mr;
    vk.vkGetBufferMemoryRequirements(V.dev, G.zc_buf.buf, &mr);
    uint32_t bits = ap.memoryTypeBits & mr.memoryTypeBits;
    if (!bits) bits = ap.memoryTypeBits;
    uint32_t mt = mem_type_pick(bits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkMemoryDedicatedAllocateInfo dai = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, .buffer = G.zc_buf.buf};
    VkImportAndroidHardwareBufferInfoANDROID ia = {VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID, .pNext = &dai, .buffer = ahb};
    VkMemoryAllocateInfo mai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = &ia, .allocationSize = ap.allocationSize, .memoryTypeIndex = mt};
    if (mt == UINT32_MAX || vk.vkAllocateMemory(V.dev, &mai, NULL, &G.zc_buf.mem) != VK_SUCCESS ||
        vk.vkBindBufferMemory(V.dev, G.zc_buf.buf, G.zc_buf.mem, 0) != VK_SUCCESS) {
        snprintf(G.unavail_reason, sizeof G.unavail_reason, "zero-copy AHB import/bind failed");
        all_cleanup(); return 0;
    }
    G.zc_buf.size = VKA_FSR4_FG_AHB_BYTES;

    VkSamplerCreateInfo sli = {
        VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR, .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxAnisotropy = 1.0f,
    };
    VkSamplerCreateInfo sni = sli;
    sni.magFilter = VK_FILTER_NEAREST; sni.minFilter = VK_FILTER_NEAREST;
    if (vk.vkCreateSampler(V.dev, &sli, NULL, &G.lin) != VK_SUCCESS ||
        vk.vkCreateSampler(V.dev, &sni, NULL, &G.near) != VK_SUCCESS) {
        snprintf(G.unavail_reason, sizeof G.unavail_reason, "sampler create failed");
        all_cleanup(); return 0;
    }

    static const VkDescriptorType t_s1_pre[]   = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
    static const VkDescriptorType t_s1_unp[]   = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE};
    static const VkDescriptorType t_s2_dil[]   = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
    static const VkDescriptorType t_s2_sd[]    = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
    static const VkDescriptorType t_s2_sm[]    = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE};
    static const VkDescriptorType t_s3_pre[]   = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                                  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
    static const VkDescriptorType t_s3_unp[]   = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE};
    static const VkDescriptorType t_s3_blend[] = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                                  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                                  VK_DESCRIPTOR_TYPE_STORAGE_IMAGE};

    int pok = pipe_make(&G.p[P_S1_PRE],     vka_fsr4_fg_s1_pre_spv,         sizeof vka_fsr4_fg_s1_pre_spv,         t_s1_pre,   3, 0) &&
              pipe_make(&G.p[P_S1_UNPACK],  vka_fsr4_fg_s1_unpack_spv,      sizeof vka_fsr4_fg_s1_unpack_spv,      t_s1_unp,   2, 0) &&
              pipe_make(&G.p[P_S2_DILATE],  vka_fsr4_fg_s2_dilate_spv,      sizeof vka_fsr4_fg_s2_dilate_spv,      t_s2_dil,   4, 32) &&
              pipe_make(&G.p[P_S2_SPLAT_D], vka_fsr4_fg_s2_splat_depth_spv, sizeof vka_fsr4_fg_s2_splat_depth_spv, t_s2_sd,    3, 8) &&
              pipe_make(&G.p[P_S2_SPLAT_M], vka_fsr4_fg_s2_splat_mv_spv,    sizeof vka_fsr4_fg_s2_splat_mv_spv,    t_s2_sm,    4, 8) &&
              pipe_make(&G.p[P_S3_PRE],     vka_fsr4_fg_s3_pre_spv,         sizeof vka_fsr4_fg_s3_pre_spv,         t_s3_pre,   6, 4) &&
              pipe_make(&G.p[P_S3_UNPACK],  vka_fsr4_fg_s3_unpack_spv,      sizeof vka_fsr4_fg_s3_unpack_spv,      t_s3_unp,   2, 0) &&
              pipe_make(&G.p[P_S3_BLEND],   vka_fsr4_fg_s3_blend_spv,       sizeof vka_fsr4_fg_s3_blend_spv,       t_s3_blend, 7, 12);
    if (!pok) {
        snprintf(G.unavail_reason, sizeof G.unavail_reason, "compute pipeline creation failed");
        all_cleanup(); return 0;
    }

    int rok = img_make(F4FG_W8, F4FG_H8, VK_FORMAT_R16G16B16A16_SFLOAT, &G.flow_img) &&
              img_make(F4FG_S2_W, F4FG_S2_H, VK_FORMAT_R16G16B16A16_SFLOAT, &G.dil_mv) &&
              img_make(F4FG_S2_W, F4FG_S2_H, VK_FORMAT_R16G16B16A16_SFLOAT, &G.mv_0to1) &&
              img_make(F4FG_S2_W, F4FG_S2_H, VK_FORMAT_R16G16B16A16_SFLOAT, &G.mv_0to05) &&
              img_make(F4FG_S2_W, F4FG_S2_H, VK_FORMAT_R16G16B16A16_SFLOAT, &G.mv_1to05) &&
              img_make(F4FG_W4, F4FG_H4, VK_FORMAT_R16G16B16A16_SFLOAT, &G.w_img) &&
              img_make(1, 1, VK_FORMAT_R16G16B16A16_SFLOAT, &G.dummy_img) &&
              buf_make(F4FG_DEPTH_BYTES, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, &G.dil_d) &&
              buf_make(F4FG_DEPTH_BYTES, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, &G.f0_d) &&
              buf_make(F4FG_DEPTH_BYTES, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, &G.mid0_d) &&
              buf_make(F4FG_DEPTH_BYTES, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, &G.mid1_d);
    if (!rok) {
        snprintf(G.unavail_reason, sizeof G.unavail_reason, "working image/buffer allocation failed");
        all_cleanup(); return 0;
    }

    VkCommandPoolCreateInfo pi = {
        VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = V.qf,
    };
    VkCommandBuffer cbs[5] = {0};
    VkResult r = vk.vkCreateCommandPool(V.dev, &pi, NULL, &G.pool);
    VkCommandBufferAllocateInfo cai = {
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = G.pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 5,
    };
    if (!r) r = vk.vkAllocateCommandBuffers(V.dev, &cai, cbs);
    G.cb1 = cbs[0]; G.cb_s2 = cbs[1]; G.cb2 = cbs[2]; G.cb3[0] = cbs[3]; G.cb3[1] = cbs[4];

    VkFenceCreateInfo fu = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFenceCreateInfo fs = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .flags = VK_FENCE_CREATE_SIGNALED_BIT};
    if (!r) r = vk.vkCreateFence(V.dev, &fu, NULL, &G.f1);
    if (!r) r = vk.vkCreateFence(V.dev, &fs, NULL, &G.f_s2);
    if (!r) r = vk.vkCreateFence(V.dev, &fu, NULL, &G.f2);
    if (!r) r = vk.vkCreateFence(V.dev, &fs, NULL, &G.f3[0]);
    if (!r) r = vk.vkCreateFence(V.dev, &fs, NULL, &G.f3[1]);
    if (r) {
        snprintf(G.unavail_reason, sizeof G.unavail_reason, "command buffer/fence creation failed (%d)", r);
        all_cleanup(); return 0;
    }

    G.fixed_inited = 0;
    VLOG("FSR4 FG: initialized (HTP v81 W8A16, ahb=%u B, zero-copy)", VKA_FSR4_FG_AHB_BYTES);
    return 1;
}

static int ensure_ready(void) {
    if (G.state) return G.state > 0;
    vka_gate_host_stall(1);
    int ok = init_now();
    vka_gate_host_stall(0);
    G.state = ok ? 1 : -1;
    if (!ok) VRED("FSR4 FG unavailable: %s", G.unavail_reason);
    return ok;
}

static int ensure_size(VkExtent2D e) {
    if (G.in_img[0].img && G.ext.width == e.width && G.ext.height == e.height) return 1;
    vka_gate_host_stall(1);
    size_free();
    int ok = img_make(e.width, e.height, VK_FORMAT_R8G8B8A8_UNORM, &G.in_img[0]) &&
             img_make(e.width, e.height, VK_FORMAT_R8G8B8A8_UNORM, &G.in_img[1]) &&
             (G.out[0] = out_new(e, 0, &G.out_view[0])) != NULL &&
             (G.out[1] = out_new(e, 1, &G.out_view[1])) != NULL;
    if (!ok) { size_free(); }
    else { G.ext = e; G.fixed_inited = 0; VLOG("FSR4 FG: chain ready for %ux%u (2x ML interpolation)", e.width, e.height); }
    vka_gate_host_stall(0);
    return ok;
}

static VkFormat raw_unorm_twin(VkFormat f) {
    switch (f) {
    case VK_FORMAT_R8G8B8A8_SRGB: return VK_FORMAT_R8G8B8A8_UNORM;
    case VK_FORMAT_B8G8R8A8_SRGB: return VK_FORMAT_B8G8R8A8_UNORM;
    case VK_FORMAT_A8B8G8R8_SRGB_PACK32: return VK_FORMAT_A8B8G8R8_UNORM_PACK32;
    default: return f;
    }
}

static VkFormat own_fmt(const vka_img *im, int format) {
    VkFormat own = raw_unorm_twin(im->f.vk); vka_fmt wf;
    if (!format || !VKA_ENV("DM_VK_FG_OWNFMT", 1) || !vka_fmt_of(format, &wf)) return VK_FORMAT_UNDEFINED;
    VkFormat w = raw_unorm_twin(wf.vk);
    if (w == own || !(vkfl_has(&im->fl, im->f.vk, w) || vkfl_has(&im->fl, im->f.vk, wf.vk))) return VK_FORMAT_UNDEFINED;
    return w;
}

static int wait_fence_bounded(VkFence f) {
    for (;;) {
        if (vka_hung()) return 0;
        VkResult w = vk.vkWaitForFences(V.dev, 1, &f, VK_TRUE, 100000000ull);
        if (w == VK_SUCCESS) return 1;
        if (w != VK_TIMEOUT) return 0;
    }
}

static int submit_sync(VkCommandBuffer cb, VkFence f, uint64_t tl_wait) {
    VkPipelineStageFlags st = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkTimelineSemaphoreSubmitInfo ti = {VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO, .waitSemaphoreValueCount = 1, .pWaitSemaphoreValues = &tl_wait};
    VkSubmitInfo si = {
        VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .pNext = tl_wait ? &ti : NULL,
        .waitSemaphoreCount = tl_wait ? 1u : 0u,
        .pWaitSemaphores = tl_wait ? &V.tl : NULL,
        .pWaitDstStageMask = tl_wait ? &st : NULL,
        .commandBufferCount = 1, .pCommandBuffers = &cb,
    };
    if (tl_wait && !vka_hung() && VKA_ENV("DM_VK_PRESENT_PREWAIT", 1)) {
        VkResult vka_tl_wait(VkSemaphore s, uint64_t v, uint64_t timeout_ns);
        if (tl_wait <= __atomic_load_n(&V.tl_queued, __ATOMIC_ACQUIRE)) vka_tl_wait(V.tl, tl_wait, vka_hang_ns());
    }
    vk.vkResetFences(V.dev, 1, &f);
    pthread_mutex_lock(&V.qmu);
    if (tl_wait && tl_wait > V.tl_queued) tl_wait = V.tl_queued;
    VkResult r = vka_hung() ? VK_ERROR_DEVICE_LOST : vk.vkQueueSubmit(V.q, 1, &si, f);
    pthread_mutex_unlock(&V.qmu);
    if (r != VK_SUCCESS) {
        VRED_ONCE("FSR4 FG: vkQueueSubmit failed (%d)", r);
        return 0;
    }
    return wait_fence_bounded(f);
}

static void record_splat(VkCommandBuffer cb, VkImageView src_mv, VkBuffer src_d, VkBuffer dst_d, VkImageView dst_mv,
                         float pos_scale, float val_scale, int pass) {
    float pc[2] = {pos_scale, val_scale};
    VkDescriptorImageInfo im0 = {G.near, src_mv, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorBufferInfo b1 = {src_d, 0, F4FG_DEPTH_BYTES};
    VkDescriptorBufferInfo b2 = {dst_d, 0, F4FG_DEPTH_BYTES};
    if (pass == 0) {
        VkWriteDescriptorSet wr[3] = {
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &im0},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &b1},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &b2},
        };
        vk.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.p[P_S2_SPLAT_D].pipe);
        vk.vkCmdPushDescriptorSetKHR(cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.p[P_S2_SPLAT_D].lay, 0, 3, wr);
        vk.vkCmdPushConstants(cb, G.p[P_S2_SPLAT_D].lay, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
    } else {
        VkDescriptorImageInfo im3 = {VK_NULL_HANDLE, dst_mv, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet wr[4] = {
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &im0},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &b1},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &b2},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 3, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &im3},
        };
        vk.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.p[P_S2_SPLAT_M].pipe);
        vk.vkCmdPushDescriptorSetKHR(cb, VK_PIPELINE_BIND_POINT_COMPUTE, G.p[P_S2_SPLAT_M].lay, 0, 4, wr);
        vk.vkCmdPushConstants(cb, G.p[P_S2_SPLAT_M].lay, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, pc);
    }
    vk.vkCmdDispatch(cb, div_up(F4FG_S2_W, 16u), div_up(F4FG_S2_H, 16u), 1u);
}

static float half_f(uint16_t h) {
    uint32_t s = h >> 15, e = (h >> 10) & 31u, m = h & 1023u;
    float v = e == 0 ? m / 16777216.0f : e == 31 ? 65504.0f : (1.0f + m / 1024.0f) * (float)(1u << e) / 32768.0f;
    return s ? -v : v;
}

// DM_VK_FSR4_FG_DUMP=<n>: dumps in0, in1, gen0, flow, w PNGs into DM_CTL directory for inspection
static void fsr4_fg_dump(unsigned slot, int prev_i, int cur_i, uint64_t count) {
    struct { VkImage img; uint32_t w, h; VkFormat fmt; const char *name; } im[5] = {
        {G.in_img[prev_i].img, G.ext.width, G.ext.height, VK_FORMAT_R8G8B8A8_UNORM, "in0"},
        {G.in_img[cur_i].img,  G.ext.width, G.ext.height, VK_FORMAT_R8G8B8A8_UNORM, "in1"},
        {G.out[slot]->img,     G.ext.width, G.ext.height, VK_FORMAT_R8G8B8A8_UNORM, "gen0"},
        {G.flow_img.img,       F4FG_W8,     F4FG_H8,      VK_FORMAT_R16G16B16A16_SFLOAT, "flow"},
        {G.w_img.img,          F4FG_W4,     F4FG_H4,      VK_FORMAT_R16G16B16A16_SFLOAT, "w"},
    };
    VkDeviceSize off[5], tot = 0;
    for (int i = 0; i < 5; i++) {
        uint32_t bpp = im[i].fmt == VK_FORMAT_R16G16B16A16_SFLOAT ? 8u : 4u;
        off[i] = tot;
        tot += ((VkDeviceSize)im[i].w * im[i].h * bpp + 255u) & ~(VkDeviceSize)255u;
    }
    wait_fence_bounded(G.f3[slot]);
    VkBuffer buf = VK_NULL_HANDLE; VkDeviceMemory mem = VK_NULL_HANDLE; void *map = NULL;
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = tot, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VkResult r = vk.vkCreateBuffer(V.dev, &bi, NULL, &buf);
    VkMemoryRequirements mr = {0};
    if (!r) vk.vkGetBufferMemoryRequirements(V.dev, buf, &mr);
    uint32_t mt = r ? UINT32_MAX : vka_mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = mt};
    if (!r && mt == UINT32_MAX) r = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    if (!r) r = vk.vkAllocateMemory(V.dev, &ai, NULL, &mem);
    if (!r) r = vk.vkBindBufferMemory(V.dev, buf, mem, 0);
    if (!r) r = vk.vkMapMemory(V.dev, mem, 0, VK_WHOLE_SIZE, 0, &map);
    if (!r) {
        vk.vkResetCommandBuffer(G.cb2, 0);
        VkCommandBufferBeginInfo cbi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        vk.vkBeginCommandBuffer(G.cb2, &cbi);
        vka_barrier(G.cb2);
        for (int i = 0; i < 5; i++) {
            VkBufferImageCopy c = {off[i], 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {im[i].w, im[i].h, 1}};
            vk.vkCmdCopyImageToBuffer(G.cb2, im[i].img, VK_IMAGE_LAYOUT_GENERAL, buf, 1, &c);
        }
        VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
        vk.vkCmdPipelineBarrier(G.cb2, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
        vk.vkEndCommandBuffer(G.cb2);
        if (!submit_sync(G.cb2, G.f2, 0)) r = VK_ERROR_DEVICE_LOST;
    }
    char line[512];
    int o = snprintf(line, sizeof line, "FSR4 FG: dump frame %llu:", (unsigned long long)count);
    for (int i = 0; !r && i < 5; i++) {
        int w = (int)im[i].w, h = (int)im[i].h;
        uint8_t *rgb = malloc((size_t)w * (size_t)h * 3u);
        if (!rgb) break;
        const uint8_t *s = (const uint8_t *)map + off[i];
        if (im[i].fmt == VK_FORMAT_R16G16B16A16_SFLOAT) {
            const uint16_t *p = (const uint16_t *)s;
            float mx[3] = {0, 0, 0};
            for (size_t q = 0; q < (size_t)w * (size_t)h; q++)
                for (int c = 0; c < 3; c++) { float v = fabsf(half_f(p[4 * q + c])); if (v > mx[c] && v < 65504.0f) mx[c] = v; }
            for (size_t q = 0; q < (size_t)w * (size_t)h; q++)
                for (int c = 0; c < 3; c++) {
                    float v = mx[c] > 0 ? half_f(p[4 * q + c]) / mx[c] : 0;
                    if (i == 4) { v = half_f(p[4 * q + c]); if (v < 0) v = 0; if (v > 1) v = 1; rgb[3 * q + c] = (uint8_t)(v * 255.0f); }
                    else { if (v > 1) v = 1; if (v < -1) v = -1; rgb[3 * q + c] = (uint8_t)(128.0f + v * 127.0f); }
                }
        } else {
            for (size_t q = 0; q < (size_t)w * (size_t)h; q++) {
                rgb[3 * q + 0] = s[4 * q + 0]; rgb[3 * q + 1] = s[4 * q + 1]; rgb[3 * q + 2] = s[4 * q + 2];
            }
        }
        char path[1024];
        snprintf(path, sizeof path, "%s/fsr4fg-%llu-%s.png", vka_ctl_dir(), (unsigned long long)count, im[i].name);
        int ok = vka_png_rgb(path, rgb, w, h);
        free(rgb);
        if (o < (int)sizeof line) o += snprintf(line + o, sizeof line - (size_t)o, " %s%s", im[i].name, ok ? "" : "(err)");
    }
    if (!r) VLOG("%s", line);
    if (buf) vk.vkDestroyBuffer(V.dev, buf, NULL);
    if (mem) vk.vkFreeMemory(V.dev, mem, NULL);
}

int vka_fsr4_fg_frame(uint64_t serial, const int *crop, double period, uint64_t fence, int format,
                      int mult, int target, vka_img **gen, double *hold, double *out_period, double game_t,
                      int *out_state, char *out_reason, size_t out_reason_n) {
    (void)mult; (void)target;
    *hold = 0; *out_period = 0;
    if (vka_hung()) return 0;
    if (!ensure_ready()) {
        *out_state = -1;
        snprintf(out_reason, out_reason_n, "%s", G.unavail_reason);
        return 0;
    }

    int nxhost_fps_limit_get(void) __attribute__((weak));
    { int lim = &nxhost_fps_limit_get ? nxhost_fps_limit_get() : 0; if (lim > 0 && period < 1.0 / lim) period = 1.0 / lim; }

    double tnow = mono_s();
    double tmeas = (game_t > 0 && VKA_ENV("DM_LSFG_PACE_GAME", 1)) ? game_t : tnow;
    if (G.last_t > 0) {
        double dt = tmeas - G.last_t;
        if (dt >= 0.002 && dt <= 0.100) {
            G.smoothed_interval = G.smoothed_interval > 0 ? G.smoothed_interval + (dt - G.smoothed_interval) * 0.12 : dt;
        }
    }
    G.last_t = tmeas;

    // FSR 4 ML FG always targets 2x output rate (with 2 s hysteresis against LTPO mode flapping)
    double want = period > 0 ? period * 0.5 : (G.smoothed_interval > 0 ? G.smoothed_interval * 0.5 : 1.0 / 60.0);
    if (G.out_period <= 0 || want < G.out_period - 1e-4) { G.out_period = want; G.longer_since = 0; }
    else if (want > G.out_period + 1e-4) {
        if (!G.longer_since) G.longer_since = tnow;
        else if (tnow - G.longer_since >= 2.0) { G.out_period = want; G.longer_since = 0; }
    } else G.longer_since = 0;
    *out_period = G.out_period;

    vka_img *im = vka_tex_acquire(serial);
    if (!im) return 0;
    vka_fgui_note_present(serial);

    int cx = 0, cy = 0, cw = (int)im->w, ch = (int)im->h;
    if (crop && crop[2] > 0 && crop[3] > 0) { cx = crop[0]; cy = crop[1]; cw = crop[2]; ch = crop[3]; }
    VkFormatProperties fp = {0};
    vk.vkGetPhysicalDeviceFormatProperties(V.pd, im->f.vk, &fp);
    if (!im->inited || im->aspect != VK_IMAGE_ASPECT_COLOR_BIT || im->f.kind || im->samples != 1 ||
        !(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT) || cw <= 0 || ch <= 0) {
        VRED_ONCE("FSR4 FG: window texture serial %llu (format %#x) cannot be copied: not generating", (unsigned long long)im->serial, im->d.format);
        vka_tex_drop(im);
        *out_state = 2; snprintf(out_reason, out_reason_n, "on, unsupported window texture format");
        return 0;
    }
    VkFormat wv = own_fmt(im, format);
    if (wv && (wv != VK_FORMAT_R8G8B8A8_UNORM || !(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_TRANSFER_SRC_BIT) || !(im->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT))) {
        VRED_ONCE("FSR4 FG: window texture serial %llu shares incompatible format: not generating", (unsigned long long)serial);
        vka_tex_drop(im);
        *out_state = 2; snprintf(out_reason, out_reason_n, "on, unsupported shared window format");
        return 0;
    }

    // Keep full crop resolution (no downscale) so pre-UI / UI layer 1:1 matching always succeeds
    VkExtent2D e = {(uint32_t)cw, (uint32_t)ch};
    if (!ensure_size(e)) {
        vka_tex_drop(im);
        *out_state = -1; snprintf(out_reason, out_reason_n, "FSR 4 FG image allocation failed");
        return 0;
    }

    uint64_t count = G.count++;
    size_t ng = (count >= 1) ? 1u : 0u;

    // Panel refresh cap (never throttle a 60 fps game on a 60 Hz panel)
    uint64_t rns = VKA_ENV("DM_VK_FG_REFRESH_CAP", 1) ? vka_refresh_ns() : 0;
    int capped = 0;
    if (ng && rns && period > 0) {
        double gp = G.smoothed_interval > period ? G.smoothed_interval : period;
        double n = gp * 1e9 / (double)rns;
        size_t fit = n < 1.9 ? 0u : 1u;
        double hold_s = VKA_ENV("DM_LSFG_CAP_HOLD", 3000) / 1000.0;
        if (!G.fit_set || hold_s <= 0) { G.fit_set = 1; G.fit_held = G.fit_pending = fit; G.fit_since = 0; }
        else if (fit == G.fit_held) { G.fit_pending = fit; G.fit_since = 0; }
        else if (fit != G.fit_pending || !G.fit_since) { G.fit_pending = fit; G.fit_since = tnow; }
        else if (tnow - G.fit_since >= (fit < G.fit_held ? hold_s / 3.0 : hold_s)) { G.fit_held = fit; G.fit_since = 0; }
        if (ng > G.fit_held) { ng = G.fit_held; capped = 1; }
    }

    int cur_i = (int)(count & 1u);
    int prev_i = cur_i ^ 1;
    unsigned slot = (unsigned)cur_i;

    // Wait for CB3[slot] from 2 frames ago before reusing out[slot] or post-UI slot
    if (!wait_fence_bounded(G.f3[slot])) { vka_tex_drop(im); return 0; }
    vka_fgui_post_done(slot);

    vka_fgui_frame u;
    int ugot = vka_fgui_take(serial, &u);
    int use_pre = ugot && u.has_ui && vka_fgui_layer() && u.w == e.width && u.h == e.height && !cx && !cy;
    int cutg = vka_fgui_cut();
    int force = count >= 1 && G.in_pre[prev_i] != use_pre;
    int dch = count >= 1 && G.in_mv[prev_i] != u.has_mv;
    G.in_pre[cur_i] = use_pre;
    G.in_mv[cur_i] = u.has_mv;

    int use_gm = ng && ugot && u.has_mv && VKA_ENV("DM_VK_FSR4_FG_GAMEMV", 1);

    double t_frame0 = mono_s();

    // ==================== CB1: copy input (+ s1_pre if generating) ====================
    vk.vkResetCommandBuffer(G.cb1, 0);
    VkCommandBufferBeginInfo cbi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    vk.vkBeginCommandBuffer(G.cb1, &cbi);
    vka_barrier(G.cb1);

    if (!G.fixed_inited) {
        VkImage imgs[11] = {
            G.flow_img.img, G.dil_mv.img, G.mv_0to1.img, G.mv_0to05.img, G.mv_1to05.img,
            G.w_img.img, G.dummy_img.img, G.in_img[0].img, G.in_img[1].img, G.out[0]->img, G.out[1]->img,
        };
        for (int i = 0; i < 11; i++) img_to_general(G.cb1, imgs[i]);
        VkClearColorValue zclr = {{0}};
        VkImageSubresourceRange rng = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vk.vkCmdClearColorImage(G.cb1, G.dummy_img.img, VK_IMAGE_LAYOUT_GENERAL, &zclr, 1, &rng);
        vka_barrier(G.cb1);
        G.fixed_inited = 1;
    }

    if (use_pre) {
        VkImageCopy c = {{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {e.width, e.height, 1}};
        vk.vkCmdCopyImage(G.cb1, u.pre, VK_IMAGE_LAYOUT_GENERAL, G.in_img[cur_i].img, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
    } else if (wv) {
        VkImageCopy c = {{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {cx, cy, 0}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {e.width, e.height, 1}};
        vk.vkCmdCopyImage(G.cb1, im->img, VK_IMAGE_LAYOUT_GENERAL, G.in_img[cur_i].img, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
    } else {
        VkImageBlit b = {{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{cx, cy, 0}, {cx + cw, cy + ch, 1}},
                         {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {{0, 0, 0}, {(int32_t)e.width, (int32_t)e.height, 1}}};
        vk.vkCmdBlitImage(G.cb1, im->img, VK_IMAGE_LAYOUT_GENERAL, G.in_img[cur_i].img, VK_IMAGE_LAYOUT_GENERAL, 1, &b, VK_FILTER_NEAREST);
    }

    if (ng) {
        vka_barrier(G.cb1);
        VkDescriptorImageInfo im0 = {G.lin, G.in_img[prev_i].view, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo im1 = {G.lin, G.in_img[cur_i].view,  VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorBufferInfo b2 = {G.zc_buf.buf, VKA_FSR4_FG_S1_IN_OFF, VKA_FSR4_FG_S1_IN_BYTES};
        VkWriteDescriptorSet wr[3] = {
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &im0},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &im1},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &b2},
        };
        vk.vkCmdBindPipeline(G.cb1, VK_PIPELINE_BIND_POINT_COMPUTE, G.p[P_S1_PRE].pipe);
        vk.vkCmdPushDescriptorSetKHR(G.cb1, VK_PIPELINE_BIND_POINT_COMPUTE, G.p[P_S1_PRE].lay, 0, 3, wr);
        vk.vkCmdDispatch(G.cb1, div_up(F4FG_W8, 16u), div_up(F4FG_H8_PAD, 16u), 1u);
        zc_release(G.cb1);
    } else {
        vka_barrier(G.cb1);
    }
    vk.vkEndCommandBuffer(G.cb1);

    int ok1 = submit_sync(G.cb1, G.f1, fence);
    vka_tex_drop(im);   // CB1 finished on GPU; window texture no longer needed
    if (!ok1) {
        *out_state = 2; snprintf(out_reason, out_reason_n, "on, GPU submit error");
        return 0;
    }

    if (!ng) {
        *out_state = 2;
        if (capped) snprintf(out_reason, out_reason_n, "on, the display runs at %.0f Hz: no refresh left for a generated frame", rns ? 1e9 / (double)rns : 0.0);
        else snprintf(out_reason, out_reason_n, "on, warming up (FSR 4 NPU)");
        return 0;
    }

    // ==================== Overlapped GPU Stage 2 (GameMV splat) || NPU Stage 1 (Optical Flow) ====================
    if (use_gm) {
        if (!wait_fence_bounded(G.f_s2)) return 0;
        vk.vkResetFences(V.dev, 1, &G.f_s2);
        vk.vkResetCommandBuffer(G.cb_s2, 0);
        vk.vkBeginCommandBuffer(G.cb_s2, &cbi);

        // Clear depth SSBOs and MV output images (un-splatted holes -> valid = 0)
        VkClearColorValue zclr = {{0}};
        VkImageSubresourceRange rng = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vk.vkCmdFillBuffer(G.cb_s2, G.f0_d.buf, 0, F4FG_DEPTH_BYTES, 0u);
        vk.vkCmdFillBuffer(G.cb_s2, G.mid0_d.buf, 0, F4FG_DEPTH_BYTES, 0u);
        vk.vkCmdFillBuffer(G.cb_s2, G.mid1_d.buf, 0, F4FG_DEPTH_BYTES, 0u);
        vk.vkCmdClearColorImage(G.cb_s2, G.mv_0to1.img,  VK_IMAGE_LAYOUT_GENERAL, &zclr, 1, &rng);
        vk.vkCmdClearColorImage(G.cb_s2, G.mv_0to05.img, VK_IMAGE_LAYOUT_GENERAL, &zclr, 1, &rng);
        vk.vkCmdClearColorImage(G.cb_s2, G.mv_1to05.img, VK_IMAGE_LAYOUT_GENERAL, &zclr, 1, &rng);

        // 3x3 nearest-depth MV dilation -> dil_mv + dil_d
        VkDescriptorImageInfo dm0 = {G.near, u.mv_v, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo dm1 = {G.near, u.has_depth ? u.depth_v : G.dummy_img.view, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo dm2 = {VK_NULL_HANDLE, G.dil_mv.view, VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorBufferInfo db3 = {G.dil_d.buf, 0, F4FG_DEPTH_BYTES};
        VkWriteDescriptorSet dwr[4] = {
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &dm0},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &dm1},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 2, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &dm2},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 3, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &db3},
        };
        struct { uint32_t iw, ih, dw, dh; float mvx, mvy; uint32_t has_depth, depth_inv; } dpc = {
            u.mw ? u.mw : 1u, u.mh ? u.mh : 1u,
            u.has_depth && u.dw ? u.dw : 1u, u.has_depth && u.dh ? u.dh : 1u,
            u.mvs[0], u.mvs[1],
            u.has_depth ? 1u : 0u, u.depth_inv ? 1u : 0u,
        };
        vk.vkCmdBindPipeline(G.cb_s2, VK_PIPELINE_BIND_POINT_COMPUTE, G.p[P_S2_DILATE].pipe);
        vk.vkCmdPushDescriptorSetKHR(G.cb_s2, VK_PIPELINE_BIND_POINT_COMPUTE, G.p[P_S2_DILATE].lay, 0, 4, dwr);
        vk.vkCmdPushConstants(G.cb_s2, G.p[P_S2_DILATE].lay, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof dpc, &dpc);
        vk.vkCmdDispatch(G.cb_s2, div_up(F4FG_S2_W, 16u), div_up(F4FG_S2_H, 16u), 1u);
        vka_barrier(G.cb_s2);

        // Pass 2a: dil_mv (1->0) -> mv_0to1 (0->1)
        record_splat(G.cb_s2, G.dil_mv.view, G.dil_d.buf, G.f0_d.buf, G.mv_0to1.view, +1.0f, -1.0f, 0);
        vka_barrier(G.cb_s2);
        record_splat(G.cb_s2, G.dil_mv.view, G.dil_d.buf, G.f0_d.buf, G.mv_0to1.view, +1.0f, -1.0f, 1);
        vka_barrier(G.cb_s2);

        // Pass 2b (mv_0to1 -> mv_0to05) & Pass 2c (dil_mv -> mv_1to05) in parallel
        record_splat(G.cb_s2, G.mv_0to1.view, G.f0_d.buf,  G.mid0_d.buf, G.mv_0to05.view, +0.5f, +0.5f, 0);
        record_splat(G.cb_s2, G.dil_mv.view,  G.dil_d.buf, G.mid1_d.buf, G.mv_1to05.view, +0.5f, +0.5f, 0);
        vka_barrier(G.cb_s2);
        record_splat(G.cb_s2, G.mv_0to1.view, G.f0_d.buf,  G.mid0_d.buf, G.mv_0to05.view, +0.5f, +0.5f, 1);
        record_splat(G.cb_s2, G.dil_mv.view,  G.dil_d.buf, G.mid1_d.buf, G.mv_1to05.view, +0.5f, +0.5f, 1);
        vka_barrier(G.cb_s2);
        vk.vkEndCommandBuffer(G.cb_s2);

        VkSubmitInfo s2i = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &G.cb_s2};
        pthread_mutex_lock(&V.qmu);
        VkResult r2 = vka_hung() ? VK_ERROR_DEVICE_LOST : vk.vkQueueSubmit(V.q, 1, &s2i, G.f_s2);
        pthread_mutex_unlock(&V.qmu);
        if (r2 != VK_SUCCESS) {
            VRED_ONCE("FSR4 FG: Stage 2 submit failed (%d): continuing ML-only", r2);
            vk.vkDestroyFence(V.dev, G.f_s2, NULL);
            VkFenceCreateInfo sfi = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .flags = VK_FENCE_CREATE_SIGNALED_BIT};
            vk.vkCreateFence(V.dev, &sfi, NULL, &G.f_s2);
            use_gm = 0;
        }
    }

    double s1_ms = 0.0;
    if (!vka_fsr4_qnn_fg_exec(G.qnn, VKA_FSR4_FG_STAGE_FLOW, &s1_ms)) {
        *out_state = -1; snprintf(out_reason, out_reason_n, "FSR 4 FG Stage 1 HTP execution failed");
        G.state = -1;
        return 0;
    }

    // ==================== CB2: s1_unpack + s3_pre ====================
    vk.vkResetCommandBuffer(G.cb2, 0);
    vk.vkBeginCommandBuffer(G.cb2, &cbi);
    zc_acquire(G.cb2);
    {
        VkDescriptorBufferInfo b0 = {G.zc_buf.buf, VKA_FSR4_FG_S1_OUT_OFF, VKA_FSR4_FG_S1_OUT_BYTES};
        VkDescriptorImageInfo im1 = {VK_NULL_HANDLE, G.flow_img.view, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet wr[2] = {
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &b0},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &im1},
        };
        vk.vkCmdBindPipeline(G.cb2, VK_PIPELINE_BIND_POINT_COMPUTE, G.p[P_S1_UNPACK].pipe);
        vk.vkCmdPushDescriptorSetKHR(G.cb2, VK_PIPELINE_BIND_POINT_COMPUTE, G.p[P_S1_UNPACK].lay, 0, 2, wr);
        vk.vkCmdDispatch(G.cb2, div_up(F4FG_W8, 16u), div_up(F4FG_H8, 16u), 1u);
    }
    vka_barrier(G.cb2);   // orders after both s1_unpack and earlier cb_s2 on V.q
    {
        VkDescriptorImageInfo ii[5] = {
            {G.lin, G.in_img[prev_i].view, VK_IMAGE_LAYOUT_GENERAL},
            {G.lin, G.in_img[cur_i].view,  VK_IMAGE_LAYOUT_GENERAL},
            {G.lin, G.flow_img.view,       VK_IMAGE_LAYOUT_GENERAL},
            {G.lin, use_gm ? G.mv_0to05.view : G.dummy_img.view, VK_IMAGE_LAYOUT_GENERAL},
            {G.lin, use_gm ? G.mv_1to05.view : G.dummy_img.view, VK_IMAGE_LAYOUT_GENERAL},
        };
        VkDescriptorBufferInfo b5 = {G.zc_buf.buf, VKA_FSR4_FG_S3_IN_OFF, VKA_FSR4_FG_S3_IN_BYTES};
        VkWriteDescriptorSet wr[6];
        for (uint32_t i = 0; i < 5; i++) {
            wr[i] = (VkWriteDescriptorSet){VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = i, .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii[i]};
        }
        wr[5] = (VkWriteDescriptorSet){VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 5, .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &b5};
        uint32_t pc_gm = use_gm ? 1u : 0u;
        vk.vkCmdBindPipeline(G.cb2, VK_PIPELINE_BIND_POINT_COMPUTE, G.p[P_S3_PRE].pipe);
        vk.vkCmdPushDescriptorSetKHR(G.cb2, VK_PIPELINE_BIND_POINT_COMPUTE, G.p[P_S3_PRE].lay, 0, 6, wr);
        vk.vkCmdPushConstants(G.cb2, G.p[P_S3_PRE].lay, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc_gm, &pc_gm);
        vk.vkCmdDispatch(G.cb2, div_up(F4FG_W4, 16u), div_up(F4FG_H4_PAD, 16u), 1u);
    }
    zc_release(G.cb2);
    vk.vkEndCommandBuffer(G.cb2);

    if (!submit_sync(G.cb2, G.f2, 0)) {
        *out_state = 2; snprintf(out_reason, out_reason_n, "on, GPU Stage 3 prep submit error");
        return 0;
    }

    // ==================== NPU Stage 3: Fusion Weight Network ====================
    double s3_ms = 0.0;
    if (!vka_fsr4_qnn_fg_exec(G.qnn, VKA_FSR4_FG_STAGE_FUSE, &s3_ms)) {
        *out_state = -1; snprintf(out_reason, out_reason_n, "FSR 4 FG Stage 3 HTP execution failed");
        G.state = -1;
        return 0;
    }

    // ==================== CB3[slot]: s3_unpack + s3_blend + optional vka_fgui_post ====================
    VkCommandBuffer cb3 = G.cb3[slot];
    vk.vkResetFences(V.dev, 1, &G.f3[slot]);
    vk.vkResetCommandBuffer(cb3, 0);
    vk.vkBeginCommandBuffer(cb3, &cbi);
    zc_acquire(cb3);
    {
        VkDescriptorBufferInfo b0 = {G.zc_buf.buf, VKA_FSR4_FG_S3_OUT_OFF, VKA_FSR4_FG_S3_OUT_BYTES};
        VkDescriptorImageInfo im1 = {VK_NULL_HANDLE, G.w_img.view, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet wr[2] = {
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 0, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &b0},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 1, .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &im1},
        };
        vk.vkCmdBindPipeline(cb3, VK_PIPELINE_BIND_POINT_COMPUTE, G.p[P_S3_UNPACK].pipe);
        vk.vkCmdPushDescriptorSetKHR(cb3, VK_PIPELINE_BIND_POINT_COMPUTE, G.p[P_S3_UNPACK].lay, 0, 2, wr);
        vk.vkCmdDispatch(cb3, div_up(F4FG_W4, 16u), div_up(F4FG_H4, 16u), 1u);
    }
    vka_barrier(cb3);
    {
        VkDescriptorImageInfo ii[6] = {
            {G.lin, G.in_img[prev_i].view, VK_IMAGE_LAYOUT_GENERAL},
            {G.lin, G.in_img[cur_i].view,  VK_IMAGE_LAYOUT_GENERAL},
            {G.lin, G.flow_img.view,       VK_IMAGE_LAYOUT_GENERAL},
            {G.lin, use_gm ? G.mv_0to05.view : G.dummy_img.view, VK_IMAGE_LAYOUT_GENERAL},
            {G.lin, use_gm ? G.mv_1to05.view : G.dummy_img.view, VK_IMAGE_LAYOUT_GENERAL},
            {G.lin, G.w_img.view,          VK_IMAGE_LAYOUT_GENERAL},
        };
        VkDescriptorImageInfo out_ii = {VK_NULL_HANDLE, G.out_view[slot], VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet wr[7];
        for (uint32_t i = 0; i < 6; i++) {
            wr[i] = (VkWriteDescriptorSet){VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = i, .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii[i]};
        }
        wr[6] = (VkWriteDescriptorSet){VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstBinding = 6, .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &out_ii};
        uint32_t bpc[3] = {e.width, e.height, use_gm ? 1u : 0u};
        vk.vkCmdBindPipeline(cb3, VK_PIPELINE_BIND_POINT_COMPUTE, G.p[P_S3_BLEND].pipe);
        vk.vkCmdPushDescriptorSetKHR(cb3, VK_PIPELINE_BIND_POINT_COMPUTE, G.p[P_S3_BLEND].lay, 0, 7, wr);
        vk.vkCmdPushConstants(cb3, G.p[P_S3_BLEND].lay, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof bpc, bpc);
        vk.vkCmdDispatch(cb3, div_up(e.width, 16u), div_up(e.height, 16u), 1u);
    }
    vka_barrier(cb3);
    if (use_pre || cutg || force) {
        vka_fgui_post(cb3, slot, G.in_img[prev_i].img, G.in_img[cur_i].img, &G.out_view[slot], 1, e.width, e.height, &u, use_pre, force, dch, count);
    }
    vk.vkEndCommandBuffer(cb3);

    VkSubmitInfo s3i = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb3};
    pthread_mutex_lock(&V.qmu);
    VkResult r3 = vka_hung() ? VK_ERROR_DEVICE_LOST : vk.vkQueueSubmit(V.q, 1, &s3i, G.f3[slot]);
    pthread_mutex_unlock(&V.qmu);
    if (r3 != VK_SUCCESS) {
        VRED_ONCE("FSR4 FG: CB3 submit failed (%d)", r3);
        vk.vkDestroyFence(V.dev, G.f3[slot], NULL);
        VkFenceCreateInfo sfi = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .flags = VK_FENCE_CREATE_SIGNALED_BIT};
        vk.vkCreateFence(V.dev, &sfi, NULL, &G.f3[slot]);
        *out_state = 2; snprintf(out_reason, out_reason_n, "on, GPU blend submit error");
        return 0;
    }

    double wall_ms = (mono_s() - t_frame0) * 1e3;
    G.sum_s1 += s1_ms; G.sum_s3 += s3_ms; G.sum_wall += wall_ms;
    G.stat_n++; G.total_gen++;
    int log_every = VKA_ENV("DM_VK_FSR4_FG_LOG", 0) ? 30 : 300;
    if (!G.first_logged) {
        G.first_logged = 1;
        VLOG("FSR4 FG: first generated frame (%ux%u, S1 %.2f ms, S3 %.2f ms, wall %.2f ms, gamemv=%d, depth=%d, ui=%d, cut=%d)",
             e.width, e.height, s1_ms, s3_ms, wall_ms, use_gm, use_gm && u.has_depth, use_pre, cutg);
    } else if (G.stat_n >= (uint64_t)log_every) {
        VLOG("FSR4 FG: %llu frames mean: S1 %.2f ms, S3 %.2f ms, wall %.2f ms (gamemv=%d, ui=%d, cut=%d)",
             (unsigned long long)G.stat_n, G.sum_s1 / (double)G.stat_n, G.sum_s3 / (double)G.stat_n, G.sum_wall / (double)G.stat_n,
             use_gm, use_pre, cutg);
        G.sum_s1 = G.sum_s3 = G.sum_wall = 0.0;
        G.stat_n = 0;
    }

    {
        static int dlast, dleft;
        int d = VKA_ENV("DM_VK_FSR4_FG_DUMP", 0);
        if (d != dlast) { dlast = d; dleft = d > 0 ? d : 0; }
        if (dleft > 0) { dleft--; fsr4_fg_dump(slot, prev_i, cur_i, count); }
    }

    gen[0] = G.out[slot];
    double interval = (period > 0 && (!rns || period * 1e9 / (double)rns >= 1.9))
                          ? period
                          : (G.smoothed_interval > period ? G.smoothed_interval : period);
    if (interval <= 0) interval = 1.0 / 30.0;
    *hold = interval * 0.5;
    if (rns) {
        double rr = *hold * 1e9 / (double)rns, ww = floor(rr + 0.5);
        if (ww >= 1.0 && fabs(rr - ww) <= 0.15) *hold = ww * (double)rns / 1e9;
    }
    *out_state = 1;
    snprintf(out_reason, out_reason_n, "generating (FSR 4 NPU 2x)");
    return 1;
}

#else

int vka_fsr4_fg_frame(uint64_t serial, const int *crop, double period, uint64_t fence, int format,
                      int mult, int target, vka_img **gen, double *hold, double *out_period, double game_t,
                      int *out_state, char *out_reason, size_t out_reason_n) {
    (void)serial; (void)crop; (void)period; (void)fence; (void)format; (void)mult; (void)target; (void)gen; (void)game_t;
    *hold = 0; *out_period = 0;
    *out_state = -1;
    snprintf(out_reason, out_reason_n, "not in this build (built without NX_FSR4_NPU)");
    return 0;
}

void vka_fsr4_fg_teardown(void) {}

#endif
#endif
