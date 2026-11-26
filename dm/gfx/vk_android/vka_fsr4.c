// Clean-room C Vulkan integration for AMD FSR 4.1.1 INT8 + Qualcomm Hexagon HTP (NPU)
// zero-copy upscaling in DM_VK_DLSS=5. Falls back cleanly (returns 0) to FSR 3.1 when
// prerequisites are absent or for resolutions other than 1080p output.
#include "vka.h"
#include "vka_fsr4_qnn.h"
#include <float.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(__ANDROID__) && defined(NX_FSR4_NPU)

enum {
    F4_UW = 1920u,
    F4_UH = 1080u,
    F4_DESC_COUNT = 128u,
    F4_SCRATCH_BYTES = 20880256u,
    F4_CONST_BYTES = 2048u,
};

typedef struct {
    float inv_size[2];
    float scale[2];
    float inv_scale[2];
    float jitter[2];
    float mv_scale[2];
    float tex_size[2];
    float max_render_size[2];
    float motion_vector_jitter_cancellation[2];
    uint32_t width;
    uint32_t height;
    uint32_t reset;
    uint32_t width_lr;
    uint32_t height_lr;
    float pre_exposure;
    float previous_pre_exposure;
    uint32_t rcas_enabled;
    float rcas_sharpness;
    float padding;
} f4_consts;

typedef struct {
    uint32_t mips;
    uint32_t groups;
    uint32_t offset[2];
    float inverse_size[2];
    float pre_exposure;
    float pad;
} f4_spd;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(f4_consts) == 104, "f4_consts size");
_Static_assert(sizeof(f4_spd) == 32, "f4_spd size");
#endif

typedef struct {
    VkBuffer buf;
    VkDeviceMemory mem;
    VkDeviceAddress addr;
    void *mapped;
    VkDeviceSize size;
} f4_buf;

typedef struct {
    VkImage img;
    VkDeviceMemory mem;
    VkImageView view;
} f4_img;

typedef struct {
    int ready, failed;
    VkPipeline p_exp, p_pre, p_k2;
    f4_buf init_buf;
} f4_preset;

static struct {
    int state;   // 0 uninitialized, 1 ready, -1 permanently unavailable
    int imgs_inited;
    int last_preset;
    int last_preset_slot[2];
    char dir[512];

    vka_fsr4_qnn *qnn;
    f4_buf zc_buf;

    VkSampler sampler;
    VkDescriptorSetLayout dsl[4];
    VkPipelineLayout pipe_lay;
    VkPhysicalDeviceDescriptorBufferPropertiesEXT db_props;
    VkDeviceSize dsl_sizes[3], dsl_offs[3], mut_stride;
    VkFence fence;

    f4_buf desc_buf[2][3];
    f4_buf const_buf[2];
    f4_buf scratch_buf;

    f4_img img_hist, img_reproj, img_recurrent, img_out;
    f4_img img_exp_out, img_exp_at, img_exp_mip;

    f4_preset presets[2];

    uint64_t frame_idx;
    float prev_pre_exp;
    struct timespec last_ts;
    double htp_sum_ms, tot_sum_ms;
    uint64_t stat_n;
} F;

static uint32_t round_up(uint32_t v, uint32_t m) { return (v + m - 1u) / m * m; }
static uint32_t div_up(uint32_t v, uint32_t d) { return (v + d - 1u) / d; }

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e3 + (double)ts.tv_nsec * 1e-6;
}

static uint8_t *load_file_bytes(const char *path, size_t *out_sz) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long len = ftell(f);
    if (len <= 0 || len > 64L * 1024L * 1024L || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    uint8_t *p = malloc((size_t)len);
    if (!p) { fclose(f); return NULL; }
    size_t got = fread(p, 1, (size_t)len, f);
    fclose(f);
    if (got != (size_t)len) { free(p); return NULL; }
    *out_sz = (size_t)len;
    return p;
}

static uint32_t mem_type_pick(uint32_t bits, VkMemoryPropertyFlags want) {
    uint32_t mt = vka_mem_type(bits, want, 0);
    if (mt != UINT32_MAX) return mt;
    for (uint32_t i = 0; i < V.memp.memoryTypeCount; i++) {
        if (bits & (1u << i)) return i;
    }
    return UINT32_MAX;
}

static int buf_make(VkDeviceSize sz, VkBufferUsageFlags usage, VkMemoryPropertyFlags props, int bda, int map, f4_buf *out) {
    memset(out, 0, sizeof *out);
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = sz, .usage = usage | (bda ? VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT : 0), .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
    if (vk.vkCreateBuffer(V.dev, &bi, NULL, &out->buf) != VK_SUCCESS) return 0;
    VkMemoryRequirements mr;
    vk.vkGetBufferMemoryRequirements(V.dev, out->buf, &mr);
    uint32_t mt = vka_mem_type(mr.memoryTypeBits, props, 0);
    if (mt == UINT32_MAX) { vk.vkDestroyBuffer(V.dev, out->buf, NULL); out->buf = VK_NULL_HANDLE; return 0; }
    VkMemoryAllocateFlagsInfo afi = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, .flags = bda ? VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT : 0};
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = bda ? &afi : NULL, .allocationSize = mr.size, .memoryTypeIndex = mt};
    if (vk.vkAllocateMemory(V.dev, &ai, NULL, &out->mem) != VK_SUCCESS ||
        vk.vkBindBufferMemory(V.dev, out->buf, out->mem, 0) != VK_SUCCESS) {
        if (out->mem) vk.vkFreeMemory(V.dev, out->mem, NULL);
        vk.vkDestroyBuffer(V.dev, out->buf, NULL);
        memset(out, 0, sizeof *out);
        return 0;
    }
    if (map && vk.vkMapMemory(V.dev, out->mem, 0, sz, 0, &out->mapped) != VK_SUCCESS) {
        vk.vkFreeMemory(V.dev, out->mem, NULL);
        vk.vkDestroyBuffer(V.dev, out->buf, NULL);
        memset(out, 0, sizeof *out);
        return 0;
    }
    if (bda) {
        VkBufferDeviceAddressInfo bdi = {VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .buffer = out->buf};
        out->addr = vk.vkGetBufferDeviceAddress(V.dev, &bdi);
    }
    out->size = sz;
    return 1;
}

static void buf_free(f4_buf *b) {
    if (!b->buf && !b->mem) return;
    if (b->mapped && b->mem) vk.vkUnmapMemory(V.dev, b->mem);
    if (b->buf) vk.vkDestroyBuffer(V.dev, b->buf, NULL);
    if (b->mem) vk.vkFreeMemory(V.dev, b->mem, NULL);
    memset(b, 0, sizeof *b);
}

static int img_make(uint32_t w, uint32_t h, VkFormat fmt, VkImageUsageFlags usage, f4_img *out) {
    memset(out, 0, sizeof *out);
    VkImageCreateInfo ici = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = fmt, .extent = {w, h, 1}, .mipLevels = 1,
                             .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage,
                             .sharingMode = VK_SHARING_MODE_EXCLUSIVE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    if (vk.vkCreateImage(V.dev, &ici, NULL, &out->img) != VK_SUCCESS) return 0;
    VkMemoryRequirements mr;
    vk.vkGetImageMemoryRequirements(V.dev, out->img, &mr);
    uint32_t mt = vka_mem_type(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
    if (mt == UINT32_MAX) { vk.vkDestroyImage(V.dev, out->img, NULL); out->img = VK_NULL_HANDLE; return 0; }
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size, .memoryTypeIndex = mt};
    if (vk.vkAllocateMemory(V.dev, &ai, NULL, &out->mem) != VK_SUCCESS ||
        vk.vkBindImageMemory(V.dev, out->img, out->mem, 0) != VK_SUCCESS) {
        if (out->mem) vk.vkFreeMemory(V.dev, out->mem, NULL);
        vk.vkDestroyImage(V.dev, out->img, NULL);
        memset(out, 0, sizeof *out);
        return 0;
    }
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = out->img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt,
                                .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vk.vkCreateImageView(V.dev, &vi, NULL, &out->view) != VK_SUCCESS) {
        vk.vkFreeMemory(V.dev, out->mem, NULL);
        vk.vkDestroyImage(V.dev, out->img, NULL);
        memset(out, 0, sizeof *out);
        return 0;
    }
    return 1;
}

static void img_free(f4_img *im) {
    if (im->view) vk.vkDestroyImageView(V.dev, im->view, NULL);
    if (im->img) vk.vkDestroyImage(V.dev, im->img, NULL);
    if (im->mem) vk.vkFreeMemory(V.dev, im->mem, NULL);
    memset(im, 0, sizeof *im);
}

static VkPipeline make_compute_pipe(const char *path, int pin_w64) {
    size_t sz = 0;
    uint8_t *bytes = load_file_bytes(path, &sz);
    if (!bytes || (sz & 3u)) { free(bytes); VRED_ONCE("FSR4 NPU: cannot load SPIR-V %s", path); return VK_NULL_HANDLE; }

    PFN_vkCreateShaderModule raw_csm = (PFN_vkCreateShaderModule)vk.vkGetDeviceProcAddr(V.dev, "vkCreateShaderModule");
    PFN_vkDestroyShaderModule raw_dsm = (PFN_vkDestroyShaderModule)vk.vkGetDeviceProcAddr(V.dev, "vkDestroyShaderModule");
    if (!raw_csm) raw_csm = vk.vkCreateShaderModule;
    if (!raw_dsm) raw_dsm = vk.vkDestroyShaderModule;

    VkShaderModuleCreateInfo smi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = sz, .pCode = (const uint32_t *)bytes};
    VkShaderModule mod = VK_NULL_HANDLE;
    uint64_t fp = vka_fp_host(NULL);
    VkResult r = raw_csm(V.dev, &smi, NULL, &mod);
    vka_fp_back(fp);
    free(bytes);
    if (r != VK_SUCCESS || !mod) { VRED_ONCE("FSR4 NPU: vkCreateShaderModule(%s) %d", path, r); return VK_NULL_HANDLE; }

    int use_w64 = pin_w64 && (V.subgroup_req_stages & VK_SHADER_STAGE_COMPUTE_BIT) && V.subgroup_min <= 64u && V.subgroup_max >= 64u;
    VkPipelineShaderStageRequiredSubgroupSizeCreateInfo w64 = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_REQUIRED_SUBGROUP_SIZE_CREATE_INFO, .requiredSubgroupSize = 64u};
    VkComputePipelineCreateInfo ci = {
        VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .flags = VK_PIPELINE_CREATE_DESCRIPTOR_BUFFER_BIT_EXT,
        .stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, use_w64 ? &w64 : NULL, 0, VK_SHADER_STAGE_COMPUTE_BIT, mod, "main", NULL},
        .layout = F.pipe_lay,
    };
    VkPipeline pipe = VK_NULL_HANDLE;
    r = vk.vkCreateComputePipelines(V.dev, VK_NULL_HANDLE, 1, &ci, NULL, &pipe);
    raw_dsm(V.dev, mod, NULL);
    if (r != VK_SUCCESS) { VRED_ONCE("FSR4 NPU: vkCreateComputePipelines(%s) %d", path, r); return VK_NULL_HANDLE; }
    return pipe;
}

static void write_buf_desc(int slot, uint32_t idx, const f4_buf *b) {
    VkDescriptorAddressInfoEXT ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_ADDRESS_INFO_EXT, .address = b->addr, .range = b->size};
    VkDescriptorGetInfoEXT di = {VK_STRUCTURE_TYPE_DESCRIPTOR_GET_INFO_EXT, .type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .data = {.pStorageBuffer = &ai}};
    VkDeviceSize off = F.dsl_offs[2] + (VkDeviceSize)idx * F.mut_stride;
    vk.vkGetDescriptorEXT(V.dev, &di, F.db_props.storageBufferDescriptorSize, (uint8_t *)F.desc_buf[slot][2].mapped + off);
}

static void write_img_desc(int slot, uint32_t idx, VkDescriptorType type, VkImageView view) {
    VkDescriptorImageInfo ii = {.imageView = view, .imageLayout = type == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorGetInfoEXT di = {VK_STRUCTURE_TYPE_DESCRIPTOR_GET_INFO_EXT, .type = type};
    size_t sz = type == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE ? F.db_props.sampledImageDescriptorSize : F.db_props.storageImageDescriptorSize;
    if (type == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE) di.data.pSampledImage = &ii;
    else di.data.pStorageImage = &ii;
    VkDeviceSize off = F.dsl_offs[1] + (VkDeviceSize)idx * F.mut_stride;
    vk.vkGetDescriptorEXT(V.dev, &di, sz, (uint8_t *)F.desc_buf[slot][1].mapped + off);
}

static void img_bar2(VkCommandBuffer cb, VkImage img, VkImageAspectFlags asp, VkImageLayout old_l, VkImageLayout new_l,
                     VkPipelineStageFlags2 src_s, VkAccessFlags2 src_a, VkPipelineStageFlags2 dst_s, VkAccessFlags2 dst_a) {
    VkImageMemoryBarrier2 b = {
        VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask = src_s, .srcAccessMask = src_a,
        .dstStageMask = dst_s, .dstAccessMask = dst_a,
        .oldLayout = old_l, .newLayout = new_l,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = img,
        .subresourceRange = {asp, 0, 1, 0, 1},
    };
    VkDependencyInfo dep = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b};
    vk.vkCmdPipelineBarrier2(cb, &dep);
}

static void mem_bar2(VkCommandBuffer cb, VkPipelineStageFlags2 src_s, VkAccessFlags2 src_a, VkPipelineStageFlags2 dst_s, VkAccessFlags2 dst_a) {
    VkMemoryBarrier2 b = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, .srcStageMask = src_s, .srcAccessMask = src_a, .dstStageMask = dst_s, .dstAccessMask = dst_a};
    VkDependencyInfo dep = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1, .pMemoryBarriers = &b};
    vk.vkCmdPipelineBarrier2(cb, &dep);
}

static void buf_foreign_bar2(VkCommandBuffer cb, VkBuffer buf, VkDeviceSize sz, uint32_t src_qf, uint32_t dst_qf,
                             VkPipelineStageFlags2 src_s, VkAccessFlags2 src_a, VkPipelineStageFlags2 dst_s, VkAccessFlags2 dst_a) {
    VkBufferMemoryBarrier2 b = {
        VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
        .srcStageMask = src_s, .srcAccessMask = src_a,
        .dstStageMask = dst_s, .dstAccessMask = dst_a,
        .srcQueueFamilyIndex = src_qf, .dstQueueFamilyIndex = dst_qf,
        .buffer = buf, .offset = 0, .size = sz,
    };
    VkDependencyInfo dep = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .bufferMemoryBarrierCount = 1, .pBufferMemoryBarriers = &b};
    vk.vkCmdPipelineBarrier2(cb, &dep);
}

static int ensure_preset(int preset) {
    f4_preset *p = &F.presets[preset];
    if (p->ready) return 1;
    if (p->failed) return 0;

    if (!vka_fsr4_qnn_load_preset(F.qnn, preset)) { p->failed = 1; return 0; }

    const char *sub = (preset == VKA_FSR4_PRESET_ULTRAPERF) ? "ultraperf" : "performance";
    char path[600];
    snprintf(path, sizeof path, "%s/1080/%s/initializers.bin", F.dir, sub);
    size_t isz = 0;
    uint8_t *ib = load_file_bytes(path, &isz);
    if (!ib || !buf_make(isz, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 1, 1, &p->init_buf)) {
        free(ib);
        VRED_ONCE("FSR4 NPU: initializers buffer failed (%s)", path);
        p->failed = 1;
        return 0;
    }
    memcpy(p->init_buf.mapped, ib, isz);
    free(ib);

    snprintf(path, sizeof path, "%s/1080/%s/pass-00.spv", F.dir, sub);
    p->p_exp = make_compute_pipe(path, 0);
    snprintf(path, sizeof path, "%s/1080/%s/pass-01-npu.spv", F.dir, sub);
    p->p_pre = make_compute_pipe(path, 1);
    snprintf(path, sizeof path, "%s/1080/%s/pass-28.spv", F.dir, sub);
    p->p_k2 = make_compute_pipe(path, 0);
    if (!p->p_exp || !p->p_pre || !p->p_k2) {
        if (p->p_exp) vk.vkDestroyPipeline(V.dev, p->p_exp, NULL);
        if (p->p_pre) vk.vkDestroyPipeline(V.dev, p->p_pre, NULL);
        if (p->p_k2) vk.vkDestroyPipeline(V.dev, p->p_k2, NULL);
        p->p_exp = p->p_pre = p->p_k2 = VK_NULL_HANDLE;
        buf_free(&p->init_buf);
        p->failed = 1;
        return 0;
    }

    p->ready = 1;
    VLOG("FSR4 NPU: Vulkan preset %s compiled (3 compute pipelines, init=%zu B)", sub, isz);
    return 1;
}

static void f4_cleanup(void) {
    for (int i = 0; i < 2; i++) {
        if (F.presets[i].p_exp) vk.vkDestroyPipeline(V.dev, F.presets[i].p_exp, NULL);
        if (F.presets[i].p_pre) vk.vkDestroyPipeline(V.dev, F.presets[i].p_pre, NULL);
        if (F.presets[i].p_k2) vk.vkDestroyPipeline(V.dev, F.presets[i].p_k2, NULL);
        buf_free(&F.presets[i].init_buf);
        memset(&F.presets[i], 0, sizeof F.presets[i]);
    }
    img_free(&F.img_hist);
    img_free(&F.img_reproj);
    img_free(&F.img_recurrent);
    img_free(&F.img_out);
    img_free(&F.img_exp_out);
    img_free(&F.img_exp_at);
    img_free(&F.img_exp_mip);
    for (int s = 0; s < 2; s++) {
        for (int b = 0; b < 3; b++) buf_free(&F.desc_buf[s][b]);
        buf_free(&F.const_buf[s]);
        F.last_preset_slot[s] = -1;
    }
    F.imgs_inited = 0;
    F.last_preset = -1;
    buf_free(&F.scratch_buf);
    if (F.fence) { vk.vkDestroyFence(V.dev, F.fence, NULL); F.fence = VK_NULL_HANDLE; }
    if (F.pipe_lay) { vk.vkDestroyPipelineLayout(V.dev, F.pipe_lay, NULL); F.pipe_lay = VK_NULL_HANDLE; }
    for (int i = 0; i < 4; i++) {
        if (F.dsl[i]) { vk.vkDestroyDescriptorSetLayout(V.dev, F.dsl[i], NULL); F.dsl[i] = VK_NULL_HANDLE; }
    }
    if (F.sampler) { vk.vkDestroySampler(V.dev, F.sampler, NULL); F.sampler = VK_NULL_HANDLE; }
    buf_free(&F.zc_buf);
    if (F.qnn) { vka_fsr4_qnn_free(F.qnn); F.qnn = NULL; }
}

static int f4_ready(int initial_preset) {
    if (F.state > 0) return ensure_preset(initial_preset);
    if (F.state < 0) return 0;

    if (!V.desc_buf || !V.mut_desc || !V.ext_ahb || !V.bda || !V.f16 || !V.int_dot || !V.sync2 ||
        !vk.vkCmdBindDescriptorBuffersEXT || !vk.vkCmdSetDescriptorBufferOffsetsEXT ||
        !vk.vkCmdBindDescriptorBufferEmbeddedSamplersEXT || !vk.vkGetDescriptorSetLayoutSizeEXT ||
        !vk.vkGetDescriptorSetLayoutBindingOffsetEXT || !vk.vkGetDescriptorEXT ||
        !vk.vkGetAndroidHardwareBufferPropertiesANDROID || !vk.vkCmdPipelineBarrier2) {
        VLOG("FSR4 NPU: Vulkan extensions/features unavailable (db=%d mut=%d ahb=%d bda=%d f16=%d dot=%d sync2=%d); falling back to FSR 3.1",
             V.desc_buf, V.mut_desc, V.ext_ahb, V.bda, V.f16, V.int_dot, V.sync2);
        F.state = -1;
        return 0;
    }
    F.last_preset = -1;

    const char *dir = getenv("DM_FSR4_DIR");
    if (!dir || !*dir) {
        VLOG("FSR4 NPU: DM_FSR4_DIR is not set; falling back to FSR 3.1");
        F.state = -1;
        return 0;
    }
    snprintf(F.dir, sizeof F.dir, "%s", dir);

    char pwr[32] = "turbo";
    vka_env_str("DM_VK_FSR4_POWER", pwr, sizeof pwr);
    F.qnn = vka_fsr4_qnn_init(F.dir, initial_preset, pwr);
    if (!F.qnn) { F.state = -1; return 0; }

    struct AHardwareBuffer *ahb = (struct AHardwareBuffer *)vka_fsr4_qnn_ahb(F.qnn);
    VkAndroidHardwareBufferPropertiesANDROID ap = {VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID};
    if (!ahb || vk.vkGetAndroidHardwareBufferPropertiesANDROID(V.dev, ahb, &ap) != VK_SUCCESS) {
        VRED_ONCE("FSR4 NPU: vkGetAndroidHardwareBufferPropertiesANDROID failed");
        f4_cleanup(); F.state = -1; return 0;
    }

    VkExternalMemoryBufferCreateInfo emb = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO, .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID};
    VkBufferCreateInfo zbi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .pNext = &emb, .size = VKA_FSR4_AHB_BYTES,
                              .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                              .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
    if (vk.vkCreateBuffer(V.dev, &zbi, NULL, &F.zc_buf.buf) != VK_SUCCESS) {
        VRED_ONCE("FSR4 NPU: zero-copy VkBuffer create failed");
        f4_cleanup(); F.state = -1; return 0;
    }
    VkMemoryRequirements mr;
    vk.vkGetBufferMemoryRequirements(V.dev, F.zc_buf.buf, &mr);
    uint32_t bits = ap.memoryTypeBits & mr.memoryTypeBits;
    if (!bits) bits = ap.memoryTypeBits;
    uint32_t mt = mem_type_pick(bits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkMemoryDedicatedAllocateInfo dai = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, .buffer = F.zc_buf.buf};
    VkImportAndroidHardwareBufferInfoANDROID ia = {VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID, .pNext = &dai, .buffer = ahb};
    VkMemoryAllocateFlagsInfo afi = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, .pNext = &ia, .flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT};
    VkMemoryAllocateInfo mai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = &afi, .allocationSize = ap.allocationSize, .memoryTypeIndex = mt};
    if (mt == UINT32_MAX || vk.vkAllocateMemory(V.dev, &mai, NULL, &F.zc_buf.mem) != VK_SUCCESS ||
        vk.vkBindBufferMemory(V.dev, F.zc_buf.buf, F.zc_buf.mem, 0) != VK_SUCCESS) {
        VRED_ONCE("FSR4 NPU: zero-copy AHB import/bind failed");
        f4_cleanup(); F.state = -1; return 0;
    }
    VkBufferDeviceAddressInfo bdi = {VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .buffer = F.zc_buf.buf};
    F.zc_buf.addr = vk.vkGetBufferDeviceAddress(V.dev, &bdi);
    F.zc_buf.size = VKA_FSR4_AHB_BYTES;

    VkSamplerCreateInfo si = {
        VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR, .mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .maxAnisotropy = 16.0f, .compareOp = VK_COMPARE_OP_NEVER, .maxLod = FLT_MAX, .borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK,
    };
    if (vk.vkCreateSampler(V.dev, &si, NULL, &F.sampler) != VK_SUCCESS) {
        f4_cleanup(); F.state = -1; return 0;
    }

    static const VkDescriptorType mut_types[6] = {
        VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER,
        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER,
    };
    const VkMutableDescriptorTypeListEXT mut_list = {6, mut_types};
    const VkDescriptorBindingFlags var_flag = VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT;

    {
        VkDescriptorSetLayoutBinding b0 = {0, VK_DESCRIPTOR_TYPE_SAMPLER, F4_DESC_COUNT, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
        VkDescriptorSetLayoutBindingFlagsCreateInfo bf = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO, .bindingCount = 1, .pBindingFlags = &var_flag};
        VkDescriptorSetLayoutCreateInfo dci = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .pNext = &bf, .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_DESCRIPTOR_BUFFER_BIT_EXT, .bindingCount = 1, .pBindings = &b0};
        if (vk.vkCreateDescriptorSetLayout(V.dev, &dci, NULL, &F.dsl[0]) != VK_SUCCESS) { f4_cleanup(); F.state = -1; return 0; }
    }
    {
        VkDescriptorSetLayoutBinding bs[2] = {
            {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
            {1, VK_DESCRIPTOR_TYPE_MUTABLE_EXT, F4_DESC_COUNT, VK_SHADER_STAGE_COMPUTE_BIT, NULL},
        };
        VkDescriptorBindingFlags fls[2] = {0, var_flag};
        VkMutableDescriptorTypeListEXT lists[2] = {{0, NULL}, mut_list};
        VkMutableDescriptorTypeCreateInfoEXT mtc = {VK_STRUCTURE_TYPE_MUTABLE_DESCRIPTOR_TYPE_CREATE_INFO_EXT, .mutableDescriptorTypeListCount = 2, .pMutableDescriptorTypeLists = lists};
        VkDescriptorSetLayoutBindingFlagsCreateInfo bf = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO, .pNext = &mtc, .bindingCount = 2, .pBindingFlags = fls};
        VkDescriptorSetLayoutCreateInfo dci = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .pNext = &bf, .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_DESCRIPTOR_BUFFER_BIT_EXT, .bindingCount = 2, .pBindings = bs};
        if (vk.vkCreateDescriptorSetLayout(V.dev, &dci, NULL, &F.dsl[1]) != VK_SUCCESS) { f4_cleanup(); F.state = -1; return 0; }
    }
    {
        VkDescriptorSetLayoutBinding b0 = {0, VK_DESCRIPTOR_TYPE_MUTABLE_EXT, F4_DESC_COUNT, VK_SHADER_STAGE_COMPUTE_BIT, NULL};
        VkMutableDescriptorTypeCreateInfoEXT mtc = {VK_STRUCTURE_TYPE_MUTABLE_DESCRIPTOR_TYPE_CREATE_INFO_EXT, .mutableDescriptorTypeListCount = 1, .pMutableDescriptorTypeLists = &mut_list};
        VkDescriptorSetLayoutBindingFlagsCreateInfo bf = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO, .pNext = &mtc, .bindingCount = 1, .pBindingFlags = &var_flag};
        VkDescriptorSetLayoutCreateInfo dci = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .pNext = &bf, .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_DESCRIPTOR_BUFFER_BIT_EXT, .bindingCount = 1, .pBindings = &b0};
        if (vk.vkCreateDescriptorSetLayout(V.dev, &dci, NULL, &F.dsl[2]) != VK_SUCCESS) { f4_cleanup(); F.state = -1; return 0; }
    }
    {
        VkDescriptorSetLayoutBinding b0 = {0, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, &F.sampler};
        VkDescriptorSetLayoutCreateInfo dci = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                               .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_DESCRIPTOR_BUFFER_BIT_EXT | VK_DESCRIPTOR_SET_LAYOUT_CREATE_EMBEDDED_IMMUTABLE_SAMPLERS_BIT_EXT,
                                               .bindingCount = 1, .pBindings = &b0};
        if (vk.vkCreateDescriptorSetLayout(V.dev, &dci, NULL, &F.dsl[3]) != VK_SUCCESS) { f4_cleanup(); F.state = -1; return 0; }
    }
    {
        VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 24};
        VkPipelineLayoutCreateInfo pli = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 4, .pSetLayouts = F.dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr};
        if (vk.vkCreatePipelineLayout(V.dev, &pli, NULL, &F.pipe_lay) != VK_SUCCESS) { f4_cleanup(); F.state = -1; return 0; }
    }

    F.db_props = (VkPhysicalDeviceDescriptorBufferPropertiesEXT){VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_BUFFER_PROPERTIES_EXT};
    VkPhysicalDeviceProperties2 p2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &F.db_props};
    vk.vkGetPhysicalDeviceProperties2(V.pd, &p2);
    static const uint32_t db_bind[3] = {0, 1, 0};
    for (int i = 0; i < 3; i++) {
        vk.vkGetDescriptorSetLayoutSizeEXT(V.dev, F.dsl[i], &F.dsl_sizes[i]);
        vk.vkGetDescriptorSetLayoutBindingOffsetEXT(V.dev, F.dsl[i], db_bind[i], &F.dsl_offs[i]);
    }
    VkDeviceSize m = F.db_props.uniformBufferDescriptorSize;
    if (F.db_props.storageBufferDescriptorSize > m) m = F.db_props.storageBufferDescriptorSize;
    if (F.db_props.sampledImageDescriptorSize > m) m = F.db_props.sampledImageDescriptorSize;
    if (F.db_props.storageImageDescriptorSize > m) m = F.db_props.storageImageDescriptorSize;
    if (F.db_props.uniformTexelBufferDescriptorSize > m) m = F.db_props.uniformTexelBufferDescriptorSize;
    if (F.db_props.storageTexelBufferDescriptorSize > m) m = F.db_props.storageTexelBufferDescriptorSize;
    F.mut_stride = m;

    const VkMemoryPropertyFlags hvc = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    for (int s = 0; s < 2; s++) {
        for (int b = 0; b < 3; b++) {
            VkBufferUsageFlags u = b == 0 ? VK_BUFFER_USAGE_SAMPLER_DESCRIPTOR_BUFFER_BIT_EXT : VK_BUFFER_USAGE_RESOURCE_DESCRIPTOR_BUFFER_BIT_EXT;
            if (!buf_make(F.dsl_sizes[b], u, hvc, 1, 1, &F.desc_buf[s][b])) { f4_cleanup(); F.state = -1; return 0; }
            memset(F.desc_buf[s][b].mapped, 0, F.dsl_sizes[b]);
        }
        if (!buf_make(F4_CONST_BYTES, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, hvc, 1, 1, &F.const_buf[s])) {
            f4_cleanup(); F.state = -1; return 0;
        }
        F.last_preset_slot[s] = -1;
    }
    if (!buf_make(F4_SCRATCH_BYTES, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                  VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 1, 0, &F.scratch_buf)) {
        f4_cleanup(); F.state = -1; return 0;
    }
    for (int s = 0; s < 2; s++) {
        write_buf_desc(s, 11u, &F.scratch_buf);
        write_buf_desc(s, 62u, &F.scratch_buf);
    }

    VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (vk.vkCreateFence(V.dev, &fci, NULL, &F.fence) != VK_SUCCESS) { f4_cleanup(); F.state = -1; return 0; }

    const VkImageUsageFlags rw = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (!img_make(F4_UW, F4_UH, VK_FORMAT_R16G16B16A16_SFLOAT, rw, &F.img_hist) ||
        !img_make(F4_UW, F4_UH, VK_FORMAT_R16G16B16A16_SFLOAT, rw, &F.img_reproj) ||
        !img_make(F4_UW, F4_UH, VK_FORMAT_R8G8B8A8_UNORM, rw, &F.img_recurrent) ||
        !img_make(F4_UW, F4_UH, VK_FORMAT_R16G16B16A16_SFLOAT, rw, &F.img_out) ||
        !img_make(2u, 1u, VK_FORMAT_R32_SFLOAT, rw, &F.img_exp_out) ||
        !img_make(1u, 1u, VK_FORMAT_R32_UINT, rw, &F.img_exp_at) ||
        !img_make(div_up(F4_UW, 16u), div_up(F4_UH, 16u), VK_FORMAT_R32_SFLOAT, rw, &F.img_exp_mip)) {
        f4_cleanup(); F.state = -1; return 0;
    }

    if (!ensure_preset(initial_preset)) { f4_cleanup(); F.state = -1; return 0; }

    F.state = 1;
    VLOG("FSR4 NPU: ready (zc=0x%llx, desc_buf, qf_foreign=%d)", (unsigned long long)F.zc_buf.addr, V.qf_foreign);
    return 1;
}

static void bind_descs(VkCommandBuffer cb, int slot) {
    VkDescriptorBufferBindingInfoEXT b[3];
    for (int i = 0; i < 3; i++) {
        b[i] = (VkDescriptorBufferBindingInfoEXT){
            VK_STRUCTURE_TYPE_DESCRIPTOR_BUFFER_BINDING_INFO_EXT,
            .address = F.desc_buf[slot][i].addr,
            .usage = i == 0 ? VK_BUFFER_USAGE_SAMPLER_DESCRIPTOR_BUFFER_BIT_EXT : VK_BUFFER_USAGE_RESOURCE_DESCRIPTOR_BUFFER_BIT_EXT,
        };
    }
    vk.vkCmdBindDescriptorBuffersEXT(cb, 3, b);
    static const uint32_t idx[3] = {0, 1, 2};
    static const VkDeviceSize offs[3] = {0, 0, 0};
    vk.vkCmdSetDescriptorBufferOffsetsEXT(cb, VK_PIPELINE_BIND_POINT_COMPUTE, F.pipe_lay, 0, 3, idx, offs);
    vk.vkCmdBindDescriptorBufferEmbeddedSamplersEXT(cb, VK_PIPELINE_BIND_POINT_COMPUTE, F.pipe_lay, 3);
}

int vka_dlss_fsr4(VkCommandBuffer *cbp, vka_img *src, VkFormat sfmt, vka_img *dst, int enc, vka_img *depth, vka_img *motion, const p_dlss_t2t *o, float pre_exposure) {
    if (!cbp || !*cbp || !src || !dst || !depth || !motion || src == dst || !vka_dlss_ready()) return 0;
    const p_copy_t2t *c = &o->c;
    const NVNcopyRegion *s = &c->sr, *d = &c->dr;
    uint32_t rw = (uint32_t)s->width, rh = (uint32_t)s->height, ow = (uint32_t)d->width, oh = (uint32_t)d->height;
    if (ow != F4_UW || oh != F4_UH) return 0;
    if (s->xoffset || s->yoffset || rw != src->w || rh != src->h || depth->w != rw || depth->h != rh || motion->w != rw || motion->h != rh ||
        rw < 320u || rh < 180u || rw > F4_UW || rh > F4_UH ||
        src->aspect != VK_IMAGE_ASPECT_COLOR_BIT || dst->aspect != VK_IMAGE_ASPECT_COLOR_BIT || !(depth->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ||
        src->samples != 1 || dst->samples != 1 || depth->samples != 1 || src->base || dst->base ||
        d->xoffset < 0 || d->yoffset < 0 || (uint32_t)d->xoffset + ow > dst->w || (uint32_t)d->yoffset + oh > dst->h ||
        !(dst->usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) {
        return 0;
    }

    char penv[32] = "auto";
    vka_env_str("DM_VK_FSR4_PRESET", penv, sizeof penv);
    int preset = VKA_FSR4_PRESET_PERF;
    if (!strcmp(penv, "ultraperf")) preset = VKA_FSR4_PRESET_ULTRAPERF;
    else if (strcmp(penv, "performance") != 0 && (F4_UW * 10u >= rw * 25u)) preset = VKA_FSR4_PRESET_ULTRAPERF;

    if (!f4_ready(preset)) return 0;

    VkImageView vcol = vka_view(src, sfmt ? sfmt : src->f.view ? src->f.view : src->f.vk, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1, NULL);
    VkImageView vdep = vka_view(depth, depth->f.vk, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1, NULL);
    VkImageView vmv = vka_view(motion, motion->f.vk, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1, NULL);
    if (!vcol || !vdep || !vmv) return 0;

    f4_preset *P = &F.presets[preset];
    int slot = (int)(F.frame_idx & 1u);
    if (F.last_preset_slot[slot] != preset) {
        write_buf_desc(slot, 30u, &P->init_buf);
        F.last_preset_slot[slot] = preset;
    }

    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    float dt_ms = F.last_ts.tv_sec ? (float)((now.tv_sec - F.last_ts.tv_sec) * 1e3 + (now.tv_nsec - F.last_ts.tv_nsec) / 1e6) : 1000.f / 30.f;
    F.last_ts = now;
    int first_imgs = !F.imgs_inited;
    int reset = first_imgs || o->reset || (F.last_preset >= 0 && F.last_preset != preset) || dt_ms > 250.f || VKA_ENV("DM_VK_FSR4_RESET", 0);
    float pe = (isfinite(pre_exposure) && pre_exposure > 0.f) ? pre_exposure : 1.f;
    float jx = o->jitter[0] * (float)VKA_ENVF("DM_VK_FSR4_JX", 1.0);
    float jy = o->jitter[1] * (float)VKA_ENVF("DM_VK_FSR4_JY", 1.0);
    float mx = o->mv[0] * (float)VKA_ENVF("DM_VK_FSR4_MX", 1.0) / (float)rw;
    float my = o->mv[1] * (float)VKA_ENVF("DM_VK_FSR4_MY", 1.0) / (float)rh;

    f4_consts k;
    memset(&k, 0, sizeof k);
    k.inv_size[0] = 1.f / F4_UW; k.inv_size[1] = 1.f / F4_UH;
    k.scale[0] = (float)F4_UW / (float)rw; k.scale[1] = (float)F4_UH / (float)rh;
    k.inv_scale[0] = 1.f / k.scale[0]; k.inv_scale[1] = 1.f / k.scale[1];
    k.jitter[0] = jx; k.jitter[1] = jy;
    k.mv_scale[0] = mx; k.mv_scale[1] = my;
    k.tex_size[0] = (float)F4_UW; k.tex_size[1] = (float)F4_UH;
    k.max_render_size[0] = (float)rw; k.max_render_size[1] = (float)rh;
    k.width = F4_UW; k.height = F4_UH;
    k.reset = reset ? 1u : 0u;
    k.width_lr = rw; k.height_lr = rh;
    k.pre_exposure = pe;
    k.previous_pre_exposure = (first_imgs || reset || F.prev_pre_exp <= 0.f) ? pe : F.prev_pre_exp;
    F.prev_pre_exp = pe;

    uint32_t mips = 0;
    for (uint32_t sz = rw > rh ? rw : rh; sz > 1u; sz >>= 1u) mips++;
    if (mips > 12u) mips = 12u;
    f4_spd spd = {mips, div_up(rw, 64u) * div_up(rh, 64u), {0, 0}, {1.f / (float)rw, 1.f / (float)rh}, pe, 0.f};

    static const uint32_t k_div[17] = {2, 1, 2, 2, 4, 4, 4, 8, 8, 8, 4, 4, 2, 2, 1, 1, 1};
    uint32_t tensors[17][4];
    memset(tensors, 0, sizeof tensors);
    for (int i = 0; i < 17; i++) {
        tensors[i][0] = round_up(F4_UW, 8u) / k_div[i];
        tensors[i][1] = round_up(F4_UH, 8u) / k_div[i];
    }

    uint8_t *cm = (uint8_t *)F.const_buf[slot].mapped;
    memset(cm, 0, F4_CONST_BYTES);
    memcpy(cm, &k, sizeof k);
    memcpy(cm + 512, &spd, sizeof spd);
    memcpy(cm + 1024, tensors, sizeof tensors);

    write_img_desc(slot, 12u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, F.img_hist.view);
    write_img_desc(slot, 13u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, vmv);
    write_img_desc(slot, 14u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, vdep);
    write_img_desc(slot, 15u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, vcol);
    write_img_desc(slot, 16u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, F.img_recurrent.view);
    write_img_desc(slot, 29u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, F.img_exp_out.view);
    write_img_desc(slot, 3u,  VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, F.img_reproj.view);

    write_img_desc(slot, 66u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, vcol);
    write_img_desc(slot, 72u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, F.img_reproj.view);
    write_img_desc(slot, 80u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, F.img_exp_out.view);
    write_img_desc(slot, 52u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, F.img_hist.view);
    write_img_desc(slot, 53u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, F.img_out.view);
    write_img_desc(slot, 57u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, F.img_recurrent.view);

    write_img_desc(slot, 90u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, F.img_exp_at.view);
    write_img_desc(slot, 91u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, F.img_exp_mip.view);
    write_img_desc(slot, 92u, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, F.img_exp_out.view);
    write_img_desc(slot, 93u, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, vcol);

    double t_frame0 = now_ms();
    VkCommandBuffer cb = *cbp;
    vka_gbar_settle(cb);
    int enc_was = vka_enc_on();
    vka_enc_stop();
    vka_barrier(cb);

    if (first_imgs) {
        VkClearColorValue zclr;
        memset(&zclr, 0, sizeof zclr);
        VkImageSubresourceRange rng = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImage all_clr[7] = {F.img_hist.img, F.img_reproj.img, F.img_recurrent.img, F.img_out.img, F.img_exp_out.img, F.img_exp_at.img, F.img_exp_mip.img};
        for (int i = 0; i < 7; i++) {
            img_bar2(cb, all_clr[i], VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                     VK_PIPELINE_STAGE_2_NONE, 0, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
            vk.vkCmdClearColorImage(cb, all_clr[i], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zclr, 1, &rng);
        }
        img_bar2(cb, F.img_hist.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                 VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        img_bar2(cb, F.img_recurrent.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                 VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        img_bar2(cb, F.img_reproj.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                 VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        img_bar2(cb, F.img_exp_out.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                 VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        img_bar2(cb, F.img_exp_at.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                 VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        img_bar2(cb, F.img_exp_mip.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                 VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        img_bar2(cb, F.img_out.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                 VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        vk.vkCmdFillBuffer(cb, F.scratch_buf.buf, 0, VK_WHOLE_SIZE, 0u);
        mem_bar2(cb, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                 VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
        F.imgs_inited = 1;
    } else {
        img_bar2(cb, F.img_exp_out.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                 VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        img_bar2(cb, F.img_hist.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                 VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        img_bar2(cb, F.img_recurrent.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                 VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        img_bar2(cb, F.img_reproj.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                 VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    }

    img_bar2(cb, src->img, src->aspect, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
             VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    img_bar2(cb, depth->img, depth->aspect, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
             VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    img_bar2(cb, motion->img, motion->aspect, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
             VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

    bind_descs(cb, slot);

    VkDeviceAddress spd_addr = F.const_buf[slot].addr + 512u;
    uint32_t push_exp[4] = {(uint32_t)spd_addr, (uint32_t)(spd_addr >> 32), 90u, 93u};
    vk.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, P->p_exp);
    vk.vkCmdPushConstants(cb, F.pipe_lay, VK_SHADER_STAGE_COMPUTE_BIT, 0, 16, push_exp);
    vk.vkCmdDispatch(cb, div_up(rw, 64u), div_up(rh, 64u), 1u);
    img_bar2(cb, F.img_exp_out.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
             VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

    VkDeviceAddress const_addr = F.const_buf[slot].addr;
    VkDeviceAddress in_addr = F.zc_buf.addr + (VkDeviceSize)slot * VKA_FSR4_TENSOR_BYTES;
    uint32_t push_pre[6] = {(uint32_t)const_addr, (uint32_t)(const_addr >> 32), 0u, 12u, (uint32_t)in_addr, (uint32_t)(in_addr >> 32)};
    vk.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, P->p_pre);
    vk.vkCmdPushConstants(cb, F.pipe_lay, VK_SHADER_STAGE_COMPUTE_BIT, 0, 24, push_pre);
    vk.vkCmdDispatch(cb, div_up(F4_UW, 16u), div_up(F4_UH, 16u), 1u);

    if (V.qf_foreign) {
        buf_foreign_bar2(cb, F.zc_buf.buf, VKA_FSR4_AHB_BYTES, V.qf, VK_QUEUE_FAMILY_FOREIGN_EXT,
                         VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_NONE, 0);
    } else {
        mem_bar2(cb, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                 VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    }

    if (!vka_part_split_sync(F.fence)) {
        VRED_ONCE("FSR4 NPU: vka_part_split_sync failed");
        F.state = -1;
        return 0;
    }
    cb = *cbp;

    double htp_ms = 0.0;
    if (!vka_fsr4_qnn_exec(F.qnn, preset, slot, &htp_ms)) {
        img_bar2(cb, src->img, src->aspect, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                 VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
        img_bar2(cb, depth->img, depth->aspect, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                 VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
        img_bar2(cb, motion->img, motion->aspect, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                 VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
        if (enc_was) vka_enc_start(cb);
        f4_cleanup();
        F.state = -1;
        return 0;
    }
    F.last_preset = preset;

    if (V.qf_foreign) {
        buf_foreign_bar2(cb, F.zc_buf.buf, VKA_FSR4_AHB_BYTES, VK_QUEUE_FAMILY_FOREIGN_EXT, V.qf,
                         VK_PIPELINE_STAGE_2_NONE, 0, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    } else {
        mem_bar2(cb, VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_WRITE_BIT,
                 VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    }

    img_bar2(cb, F.img_hist.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
             VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    img_bar2(cb, F.img_recurrent.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
             VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    img_bar2(cb, F.img_reproj.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
             VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

    bind_descs(cb, slot);
    VkDeviceAddress out_addr = F.zc_buf.addr + (VkDeviceSize)(2 + slot) * VKA_FSR4_TENSOR_BYTES;
    uint32_t push_k2[6] = {(uint32_t)const_addr, (uint32_t)(const_addr >> 32), 51u, 63u, (uint32_t)out_addr, (uint32_t)(out_addr >> 32)};
    vk.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, P->p_k2);
    vk.vkCmdPushConstants(cb, F.pipe_lay, VK_SHADER_STAGE_COMPUTE_BIT, 0, 24, push_k2);
    vk.vkCmdDispatch(cb, div_up(F4_UW, 32u), div_up(F4_UH, 32u), 1u);

    img_bar2(cb, src->img, src->aspect, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
             VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    img_bar2(cb, depth->img, depth->aspect, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
             VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    img_bar2(cb, motion->img, motion->aspect, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
             VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    vka_barrier(cb);

    if (!vka_dlss_scale_alpha(cb, F.img_out.view, 0, 0, (int)F4_UW, (int)F4_UH, F4_UW, F4_UH,
                              vcol, jx, jy, (int)rw, (int)rh, rw, rh,
                              dst, 0, d->xoffset, d->yoffset, (int)ow, (int)oh, enc)) {
        if (enc_was) vka_enc_start(cb);
        return 0;
    }
    vka_barrier(cb);
    if (enc_was) vka_enc_start(cb);

    F.frame_idx++;
    F.htp_sum_ms += htp_ms;
    F.tot_sum_ms += now_ms() - t_frame0;
    F.stat_n++;
    if (F.frame_idx == 1u || VKA_ENV("DM_VK_FSR4_LOG", 0) || (F.frame_idx % 120u) == 0u) {
        VLOG("FSR4 NPU: %ux%u -> %ux%u preset=%s slot=%d htp=%.2f ms (avg %.2f ms, total=%.2f ms)%s",
             rw, rh, F4_UW, F4_UH, preset == VKA_FSR4_PRESET_ULTRAPERF ? "ultraperf" : "perf",
             slot, htp_ms, F.htp_sum_ms / (double)F.stat_n, F.tot_sum_ms / (double)F.stat_n,
             enc ? " (sRGB-encoded)" : "");
    }
    return 1;
}

#else

int vka_dlss_fsr4(VkCommandBuffer *cbp, vka_img *src, VkFormat sfmt, vka_img *dst, int enc, vka_img *depth, vka_img *motion, const p_dlss_t2t *o, float pre_exposure) {
    (void)cbp; (void)src; (void)sfmt; (void)dst; (void)enc; (void)depth; (void)motion; (void)o; (void)pre_exposure;
    static _Atomic int noted;
    if (!atomic_exchange(&noted, 1)) VLOG("FSR4 NPU: not in this build (NX_FSR4_NPU=OFF); falling back to FSR 3.1");
    return 0;
}

#endif
