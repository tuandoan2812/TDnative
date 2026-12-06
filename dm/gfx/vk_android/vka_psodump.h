// A graphics pipeline create that fails: what went into the Vulkan call (vka_pso.c pd_after). Free of the replay's state so the Mac's unit test (dm/host/tests/t_android_psodump.c) checks it.
// Only the state the call consumes is read: the parts of a graphics pipeline library (VkGraphicsPipelineLibraryCreateInfoEXT) or none for a link, no vertex input or input
// assembly with a mesh stage, no tessellation state without a tessellation stage, nothing a dynamic state replaces (printed "d"), no dynamic-rendering formats beside a render
// pass, no viewport, multisample, depth or blend state when a whole pipeline's rasterizer discard is on; every array is read up to the backing storage the caller names
// (vkpd_bounds; the sample mask too), a larger declared count printed as "<declared>><bound>"; the pNext chains are walked once, at most VKPD_CHAIN links (a cycle ends there).
// Public-log safety: no handle values (only whether one was passed), no paths; entry-point names escaped (\xHH for anything but printable ASCII) and cut at 32 bytes; at most
// 64 specialization bytes (vka_pso.c's are the host's own constants, 4 bytes: the clip-depth flag, an alpha-test function); shader keys are the hashes the other pipeline
// lines already log
#ifndef VKA_PSODUMP_H
#define VKA_PSODUMP_H
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <stdlib.h>
#include <pthread.h>
#include <stdatomic.h>
#include <vulkan/vulkan_core.h>

enum { VKPD_VS, VKPD_TCS, VKPD_TES, VKPD_GS, VKPD_FS, VKPD_TASK, VKPD_MESH, VKPD_NSTAGE };
enum { VKPD_FAIL = 1, VKPD_WANT = 2, VKPD_FAIL_FULL = 3 };   // vkpd_decide
enum { VKPD_SEEN_FAIL = 448, VKPD_SEEN_WANT = 64, VKPD_MAXWANT = 8, VKPD_CHAIN = 16 };
// The calls: each its own result and dump
enum { VKPD_C_MONO, VKPD_C_MONO_FB, VKPD_C_TRY, VKPD_C_LIB_VI, VKPD_C_LIB_PRE, VKPD_C_LIB_FS, VKPD_C_LIB_FO, VKPD_C_LIB_PREFS, VKPD_C_LINK, VKPD_C_N };
static inline const char *vkpd_call_name(int c) {
    static const char *const n[VKPD_C_N] = {"monolithic", "monolithic (after the libraries failed)", "cache-only try", "library vertex input", "library pre-rasterization",
                                            "library fragment shader", "library fragment output", "library pre-rasterization + fragment shader", "link"};
    return c >= 0 && c < VKPD_C_N ? n[c] : "?";
}
// The storage behind the create info's arrays (0: none there, nothing read)
typedef struct { uint32_t stages, cb, cf, dyn, vb, va, spec_entries, spec_bytes, smask; } vkpd_bounds;   // smask: sample mask words
typedef struct {
    int call; const char *path;   // which call; on which path (sync (frame path), async, prewarm, background optimize)
    uint64_t pkey;                // the pipeline's (or library part's) own key hash: the once-only set keys on (call, pkey)
    uint64_t vs, fs, skey[VKPD_NSTAGE];   // the vertex (or mesh) and fragment shader keys, every stage's: DM_VK_PSO_DUMP matches them
    int cache, set0, push; uint32_t ndesc;   // the pipeline cache passed; the layout's set 0, its descriptors and push constant
    uint32_t ncolor, cfmt[8], dfmt, sfmt, samples;   // the pipeline key's targets (what a render pass, when there is one, was made for)
    uint32_t nlib; uint64_t lib[5]; uint32_t libpart[5];   // a link: its libraries' keys and parts
    vkpd_bounds b; unsigned id;   // id: on each line, so concurrent dumps can be told apart
} vkpd_ctx;
typedef struct { uint64_t f[VKPD_SEEN_FAIL], w[VKPD_SEEN_WANT]; unsigned nf, nw; int full; } vkpd_set;   // the caller serializes it

// DM_VK_PSO_DUMP: shader keys in hex (0x optional), separated by commas; the count parsed
static inline int vkpd_parse(const char *env, uint64_t *out, int max) {
    int n = 0;
    while (env && *env && n < max) {
        while (*env == ',' || *env == ' ') env++;
        if (env[0] == '0' && (env[1] == 'x' || env[1] == 'X')) env += 2;
        uint64_t v = 0; int d = 0;
        for (;; env++, d++) {
            char ch = *env; int x = ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1;
            if (x < 0) break;
            v = v << 4 | (uint64_t)x;
        }
        if (d && d <= 16 && (!*env || *env == ',' || *env == ' ')) out[n++] = v;
        while (*env && *env != ',') env++;
    }
    return n;
}
// 1 when a key DM_VK_PSO_DUMP names is one of the pipeline's shaders
static inline int vkpd_wanted(const uint64_t *want, int nwant, const vkpd_ctx *c) {
    for (int i = 0; i < nwant; i++) {
        if (!want[i]) continue;
        if (want[i] == c->vs || want[i] == c->fs) return 1;
        for (int j = 0; j < VKPD_NSTAGE; j++) if (want[i] == c->skey[j]) return 1;
    }
    return 0;
}
// The once-only key: the call and the pipeline's (or library part's) own key, never the parent's shaders (a library part shared by several pipelines takes one slot)
static inline uint64_t vkpd_hash(const vkpd_ctx *c) {
    uint64_t h = 1469598103934665603ull, v[2] = {(uint64_t)c->call, c->pkey};
    for (int i = 0; i < 2; i++) for (int b = 0; b < 8; b++) h = (h ^ (uint8_t)(v[i] >> 8 * b)) * 1099511628211ull;
    return h ? h : 1;
}
// 0: nothing to log; VKPD_FAIL: a failed create (r < 0; VK_PIPELINE_COMPILE_REQUIRED is a cache-only try's miss) not yet dumped for this call and pipeline key;
// VKPD_FAIL_FULL: the first new failure once the failures' room is used (one notice; later ones are not logged here, the callers' own capped red lines still are);
// VKPD_WANT: a success that DM_VK_PSO_DUMP asked for (wanted), once per call and key, in a room of its own
static inline int vkpd_decide(vkpd_set *s, VkResult r, int wanted, const vkpd_ctx *c) {
    int fail = r < 0;
    if (!fail && !(r == VK_SUCCESS && wanted)) return 0;
    uint64_t h = vkpd_hash(c), *t = fail ? s->f : s->w; unsigned *n = fail ? &s->nf : &s->nw, cap = fail ? VKPD_SEEN_FAIL : VKPD_SEEN_WANT;
    for (unsigned i = 0; i < *n; i++) if (t[i] == h) return 0;
    if (*n >= cap) { if (fail && !s->full) { s->full = 1; return VKPD_FAIL_FULL; } return 0; }
    t[(*n)++] = h;
    return fail ? VKPD_FAIL : VKPD_WANT;
}
typedef struct { char *p; size_t n, o; } vkpd_buf;
__attribute__((format(printf, 2, 3))) static inline void vkpd_put(vkpd_buf *b, const char *f, ...) {
    if (!b->n || b->o + 1 >= b->n) return;
    va_list a; va_start(a, f); int k = vsnprintf(b->p + b->o, b->n - b->o, f, a); va_end(a);
    if (k > 0) b->o += (size_t)k < b->n - b->o ? (size_t)k : b->n - b->o - 1;
}
// The first line, written into the caller's buffer (no allocation: it is logged even when the dump cannot be)
static inline size_t vkpd_red(char *out, size_t n, const vkpd_ctx *c, VkResult r, int why) {
    vkpd_buf b = {out, n, 0}; if (n) out[0] = 0;
    const char *call = vkpd_call_name(c->call), *path = c->path ? c->path : "?";
    if (why == VKPD_WANT) vkpd_put(&b, "[vk] pipeline dump #%u (DM_VK_PSO_DUMP): %s %d (%s) vertex %016llx fragment %016llx", c->id, call, (int)r, path, (unsigned long long)c->vs, (unsigned long long)c->fs);
    else vkpd_put(&b, "[RED] vk: graphics pipeline create failed: %s %d (%s) vertex %016llx fragment %016llx #%u%s", call, (int)r, path, (unsigned long long)c->vs, (unsigned long long)c->fs, c->id,
                  why == VKPD_FAIL_FULL ? "; no more pipeline dumps this run (the table is full)" : "");
    return b.o;
}
static inline const char *vkpd_stage(VkShaderStageFlagBits s, int *slot, int *pre) {
    *pre = 1;
    switch (s) {
    case VK_SHADER_STAGE_VERTEX_BIT: *slot = VKPD_VS; return "vertex";
    case VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT: *slot = VKPD_TCS; return "tess-control";
    case VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT: *slot = VKPD_TES; return "tess-evaluation";
    case VK_SHADER_STAGE_GEOMETRY_BIT: *slot = VKPD_GS; return "geometry";
    case VK_SHADER_STAGE_TASK_BIT_EXT: *slot = VKPD_TASK; return "task";
    case VK_SHADER_STAGE_MESH_BIT_EXT: *slot = VKPD_MESH; return "mesh";
    case VK_SHADER_STAGE_FRAGMENT_BIT: *slot = VKPD_FS; *pre = 0; return "fragment";
    default: *slot = -1; *pre = 0; return "?";
    }
}
// An entry-point name: printable ASCII as is, anything else (a line break, a control character, a non-ASCII byte) and '\\' as \xHH; at most 32 bytes read
static inline void vkpd_name(vkpd_buf *b, const char *s) {
    if (!s) { vkpd_put(b, "(null)"); return; }
    int i = 0;
    for (; i < 32 && s[i]; i++) { unsigned char ch = (unsigned char)s[i]; if (ch > 0x20 && ch < 0x7f && ch != '\\') vkpd_put(b, "%c", ch); else vkpd_put(b, "\\x%02x", ch); }
}
// One walk of a pNext chain (at most VKPD_CHAIN links): its sTypes, with the values the refusals turned on, and the structures the dump reads further
typedef struct { const VkPipelineRenderingCreateInfo *ri; int gpl; VkGraphicsPipelineLibraryFlagsEXT parts; int link; } vkpd_chain_t;
static inline vkpd_chain_t vkpd_chain(vkpd_buf *b, const void *pn) {
    vkpd_chain_t o = {0};
    vkpd_put(b, "pNext=[");
    int i = 0; const VkBaseInStructure *s = (const VkBaseInStructure *)pn;
    for (; s && i < VKPD_CHAIN; s = s->pNext, i++) {
        vkpd_put(b, "%s%d", i ? "," : "", (int)s->sType);
        switch ((int)s->sType) {
        case VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_REQUIRED_SUBGROUP_SIZE_CREATE_INFO: vkpd_put(b, " size=%u", ((const VkPipelineShaderStageRequiredSubgroupSizeCreateInfo *)s)->requiredSubgroupSize); break;
        case VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_LIBRARY_CREATE_INFO_EXT: if (!o.gpl) { o.gpl = 1; o.parts = ((const VkGraphicsPipelineLibraryCreateInfoEXT *)s)->flags; } break;
        case VK_STRUCTURE_TYPE_PIPELINE_LIBRARY_CREATE_INFO_KHR: { uint32_t n = ((const VkPipelineLibraryCreateInfoKHR *)s)->libraryCount; vkpd_put(b, " libraries=%u", n); if (n) o.link = 1; break; }
        case VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO: if (!o.ri) o.ri = (const VkPipelineRenderingCreateInfo *)s; break;
        default: break;
        }
    }
    vkpd_put(b, "%s]", s ? ",..." : "");
    return o;
}
static inline int vkpd_isdyn(const VkPipelineDynamicStateCreateInfo *dy, uint32_t bound, VkDynamicState d) {
    if (!dy || !dy->pDynamicStates) return 0;
    for (uint32_t i = 0; i < dy->dynamicStateCount && i < bound; i++) if (dy->pDynamicStates[i] == d) return 1;
    return 0;
}
// "n" or "n>bound": a declared count against the storage behind it; the count to read
static inline uint32_t vkpd_count(vkpd_buf *b, uint32_t n, uint32_t bound) { if (n > bound) { vkpd_put(b, "%u>%u", n, bound); return bound; } vkpd_put(b, "%u", n); return n; }
#define VKPD_GPL_VI VK_GRAPHICS_PIPELINE_LIBRARY_VERTEX_INPUT_INTERFACE_BIT_EXT
#define VKPD_GPL_PRE VK_GRAPHICS_PIPELINE_LIBRARY_PRE_RASTERIZATION_SHADERS_BIT_EXT
#define VKPD_GPL_FS VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_SHADER_BIT_EXT
#define VKPD_GPL_FO VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_OUTPUT_INTERFACE_BIT_EXT
// The dump after the red line: lines ending in '\n', each "[vk]   #<id> ..."; at most n bytes
static inline size_t vkpd_describe(char *out, size_t n, const VkGraphicsPipelineCreateInfo *ci, const vkpd_ctx *c) {
    vkpd_buf b = {out, n, 0}; if (n) out[0] = 0;
    if (!ci) return 0;
    char pre[32]; snprintf(pre, sizeof pre, "[vk]   #%u ", c->id);
    vkpd_put(&b, "%scache=%d flags=0x%x ", pre, c->cache, (unsigned)ci->flags);
    vkpd_chain_t ch = vkpd_chain(&b, ci->pNext);
    // The parts this call consumes: a library's own, none of the state for a link (its libraries carry it), all for a whole pipeline
    unsigned parts = ch.gpl ? (unsigned)ch.parts : ch.link ? 0u : (unsigned)(VKPD_GPL_VI | VKPD_GPL_PRE | VKPD_GPL_FS | VKPD_GPL_FO);
    int vi_ = parts & VKPD_GPL_VI, pr = parts & VKPD_GPL_PRE, fs = parts & VKPD_GPL_FS, fo = parts & VKPD_GPL_FO;
    if (ch.gpl) vkpd_put(&b, " parts=0x%x", parts); else if (ch.link) vkpd_put(&b, " parts=link"); else vkpd_put(&b, " parts=all");
    if (pr || fs || ch.link) vkpd_put(&b, " layout=%d set0=%d descriptors=%u push=%d", ci->layout != VK_NULL_HANDLE, c->set0, c->ndesc, c->push);
    if (ch.link) {
        vkpd_put(&b, " libs=[");
        for (uint32_t i = 0; i < c->nlib && i < 5; i++) vkpd_put(&b, "%s%x:%016llx", i ? "," : "", c->libpart[i], (unsigned long long)c->lib[i]);
        vkpd_put(&b, "]");
    }
    vkpd_put(&b, "\n");
    const VkPipelineDynamicStateCreateInfo *dy = parts ? ci->pDynamicState : NULL;   // (a link takes them from its libraries)
#define VKPD_D(d) vkpd_isdyn(dy, c->b.dyn, d)
    // The stages this call consumes (the pre-rasterization ones with that part): a mesh stage drops the vertex input and input assembly, no tessellation stage the
    // tessellation state
    uint32_t ns = (pr || fs) && ci->pStages ? ci->stageCount : 0; if (ns > c->b.stages) ns = c->b.stages;
    int mesh = 0, tess = 0;
    for (uint32_t i = 0; i < ns && pr; i++) {
        VkShaderStageFlagBits st = ci->pStages[i].stage;
        mesh |= st == VK_SHADER_STAGE_MESH_BIT_EXT || st == VK_SHADER_STAGE_TASK_BIT_EXT;
        tess |= st == VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT || st == VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT;
    }
    // A whole pipeline with its rasterizer discard on (static): no viewport, multisample, depth-stencil or blend state is consumed
    const VkPipelineRasterizationStateCreateInfo *rs = pr ? ci->pRasterizationState : NULL;
    int discard = !ch.gpl && rs && !VKPD_D(VK_DYNAMIC_STATE_RASTERIZER_DISCARD_ENABLE) && rs->rasterizerDiscardEnable;
    // Stages: the pre-rasterization ones with that part, the fragment one with its own
    if ((pr || fs) && ci->pStages) {
        if (ci->stageCount > c->b.stages) vkpd_put(&b, "%sstages=%u>%u\n", pre, ci->stageCount, c->b.stages);
        for (uint32_t i = 0; i < ns; i++) {
            const VkPipelineShaderStageCreateInfo *s = &ci->pStages[i]; int slot, isp;
            const char *nm = vkpd_stage(s->stage, &slot, &isp);
            if (isp ? !pr : !fs) continue;
            vkpd_put(&b, "%sstage %s %016llx ", pre, nm, slot >= 0 ? (unsigned long long)c->skey[slot] : 0ull); vkpd_name(&b, s->pName);
            if (s->flags) vkpd_put(&b, " flags=0x%x", (unsigned)s->flags);
            if (!s->module) vkpd_put(&b, " module=0");
            if (s->pNext) { vkpd_put(&b, " "); vkpd_chain(&b, s->pNext); }
            const VkSpecializationInfo *sp = s->pSpecializationInfo;
            if (sp) {
                vkpd_put(&b, " spec[");
                uint32_t ne = sp->mapEntryCount < c->b.spec_entries ? sp->mapEntryCount : c->b.spec_entries;
                size_t lim = sp->dataSize < c->b.spec_bytes ? sp->dataSize : c->b.spec_bytes;   // (an entry past the data, or past the storage behind it: "!bad")
                for (uint32_t j = 0; j < ne && sp->pMapEntries; j++) {
                    const VkSpecializationMapEntry *e = &sp->pMapEntries[j];
                    vkpd_put(&b, "%s%u@%u+%zu%s", j ? "," : "", e->constantID, e->offset, e->size, e->offset >= lim || e->size > lim - e->offset ? "!bad" : "");
                }
                if (sp->mapEntryCount > ne) vkpd_put(&b, ",%u>%u", sp->mapEntryCount, ne);
                size_t nb = lim; if (nb > 64) nb = 64;
                if (sp->dataSize > c->b.spec_bytes) vkpd_put(&b, "] data(%zu>%u)=", sp->dataSize, c->b.spec_bytes); else vkpd_put(&b, "] data(%zu)=", sp->dataSize);
                const uint8_t *d = (const uint8_t *)sp->pData;
                for (size_t j = 0; d && j < nb; j++) vkpd_put(&b, "%02x", d[j]);
                if (sp->dataSize > nb && sp->dataSize <= c->b.spec_bytes) vkpd_put(&b, "...");
            }
            vkpd_put(&b, "\n");
        }
    }
    // Targets: a render pass, else dynamic rendering's formats with the fragment output part and its view mask with the shader parts. key-targets: the pipeline key's
    // (what a render pass was made for); for a library part they are its parent pipeline's, not an input of this call: "parent-key-targets"
    if (pr || fs || fo) {
        vkpd_put(&b, "%stargets: renderpass=%d subpass=%u", pre, ci->renderPass != VK_NULL_HANDLE, ci->subpass);
        if (!ci->renderPass && ch.ri) {
            if (fo) {
                vkpd_put(&b, " colour=");
                uint32_t nc = vkpd_count(&b, ch.ri->colorAttachmentCount, c->b.cf); vkpd_put(&b, "[");
                for (uint32_t i = 0; i < nc && ch.ri->pColorAttachmentFormats; i++) vkpd_put(&b, "%s%d", i ? "," : "", (int)ch.ri->pColorAttachmentFormats[i]);
                vkpd_put(&b, "] depth=%d stencil=%d", (int)ch.ri->depthAttachmentFormat, (int)ch.ri->stencilAttachmentFormat);
            }
            vkpd_put(&b, " view=0x%x", ch.ri->viewMask);
        }
        vkpd_put(&b, " %skey-targets=%u[", ch.gpl ? "parent-" : "", c->ncolor);
        for (uint32_t i = 0; i < c->ncolor && i < 8; i++) vkpd_put(&b, "%s%u", i ? "," : "", c->cfmt[i]);
        vkpd_put(&b, "] depth=%u stencil=%u samples=%u", c->dfmt, c->sfmt, c->samples);
        const VkPipelineMultisampleStateCreateInfo *ms = (fs || fo) && !discard ? ci->pMultisampleState : NULL;
        if (ms) {
            int dsamp = VKPD_D(VK_DYNAMIC_STATE_RASTERIZATION_SAMPLES_EXT);
            if (dsamp) vkpd_put(&b, " | samples=d"); else vkpd_put(&b, " | samples=%u", (unsigned)ms->rasterizationSamples);
            if (VKPD_D(VK_DYNAMIC_STATE_ALPHA_TO_COVERAGE_ENABLE_EXT)) vkpd_put(&b, " a2c=d"); else vkpd_put(&b, " a2c=%u", ms->alphaToCoverageEnable);
            if (VKPD_D(VK_DYNAMIC_STATE_ALPHA_TO_ONE_ENABLE_EXT)) vkpd_put(&b, " a2one=d"); else vkpd_put(&b, " a2one=%u", ms->alphaToOneEnable);
            vkpd_put(&b, " sample-shading=%u", ms->sampleShadingEnable);
            if (ms->sampleShadingEnable) vkpd_put(&b, "/%.2f", ms->minSampleShading);
            if (VKPD_D(VK_DYNAMIC_STATE_SAMPLE_MASK_EXT)) vkpd_put(&b, " mask=d");
            else if (!ms->pSampleMask) vkpd_put(&b, " mask=all");
            else if (dsamp) vkpd_put(&b, " mask=set");   // (its length follows the dynamic sample count: not read)
            else {
                uint32_t nw = ((unsigned)ms->rasterizationSamples + 31) / 32;
                if (nw > c->b.smask) vkpd_put(&b, " mask=%u>%u", nw, c->b.smask);   // (no storage named behind it: not read)
                else { vkpd_put(&b, " mask=["); for (uint32_t i = 0; i < nw; i++) vkpd_put(&b, "%s%x", i ? "," : "", ms->pSampleMask[i]); vkpd_put(&b, "]"); }
            }
        } else if (discard) vkpd_put(&b, " | rasterizer discard");
        vkpd_put(&b, "\n");
    }
    if (fo && !discard) {
        const VkPipelineColorBlendStateCreateInfo *bs = ci->pColorBlendState;
        if (bs) {
            vkpd_put(&b, "%sblend logic=", pre);
            if (VKPD_D(VK_DYNAMIC_STATE_LOGIC_OP_ENABLE_EXT)) vkpd_put(&b, "d"); else vkpd_put(&b, "%u", bs->logicOpEnable);
            if (VKPD_D(VK_DYNAMIC_STATE_LOGIC_OP_EXT)) vkpd_put(&b, "/d n="); else vkpd_put(&b, "/%u n=", (unsigned)bs->logicOp);
            uint32_t na = vkpd_count(&b, bs->attachmentCount, c->b.cb);
            if (!ci->renderPass && ch.ri && bs->attachmentCount != ch.ri->colorAttachmentCount) vkpd_put(&b, "!=%u", ch.ri->colorAttachmentCount);
            int dbl = VKPD_D(VK_DYNAMIC_STATE_COLOR_BLEND_ENABLE_EXT) || VKPD_D(VK_DYNAMIC_STATE_COLOR_BLEND_EQUATION_EXT) || VKPD_D(VK_DYNAMIC_STATE_COLOR_WRITE_MASK_EXT);
            if (dbl) vkpd_put(&b, " attachments=d");
            for (uint32_t i = 0; !dbl && i < na && bs->pAttachments; i++) {
                const VkPipelineColorBlendAttachmentState *a = &bs->pAttachments[i];
                if (a->blendEnable) vkpd_put(&b, " %u:on %u,%u,%u/%u,%u,%u m=%x", i, a->srcColorBlendFactor, a->dstColorBlendFactor, a->colorBlendOp, a->srcAlphaBlendFactor, a->dstAlphaBlendFactor, a->alphaBlendOp, a->colorWriteMask);
                else vkpd_put(&b, " %u:off m=%x", i, a->colorWriteMask);
            }
            vkpd_put(&b, "\n");
        } else vkpd_put(&b, "%sblend -\n", pre);
    }
    if (!parts) return b.o;
    vkpd_put(&b, "%sstate:", pre);
    if (vi_ && mesh) vkpd_put(&b, " vi=mesh");
    else if (vi_) {
        const VkPipelineVertexInputStateCreateInfo *vi = VKPD_D(VK_DYNAMIC_STATE_VERTEX_INPUT_EXT) ? NULL : ci->pVertexInputState;
        if (vi) {
            vkpd_put(&b, " vb=");
            uint32_t nb = vi->vertexBindingDescriptionCount; if (nb > c->b.vb) vkpd_put(&b, "%u>%u", nb, c->b.vb), nb = c->b.vb;
            vkpd_put(&b, "[");
            for (uint32_t i = 0; i < nb && vi->pVertexBindingDescriptions; i++) { const VkVertexInputBindingDescription *d = &vi->pVertexBindingDescriptions[i]; vkpd_put(&b, "%s%u:%u:%u", i ? "," : "", d->binding, d->stride, (unsigned)d->inputRate); }
            vkpd_put(&b, "] va=");
            uint32_t na = vi->vertexAttributeDescriptionCount; if (na > c->b.va) vkpd_put(&b, "%u>%u", na, c->b.va), na = c->b.va;
            vkpd_put(&b, "[");
            for (uint32_t i = 0; i < na && vi->pVertexAttributeDescriptions; i++) { const VkVertexInputAttributeDescription *d = &vi->pVertexAttributeDescriptions[i]; vkpd_put(&b, "%s%u:%u:%d:%u", i ? "," : "", d->location, d->binding, (int)d->format, d->offset); }
            vkpd_put(&b, "]");
        } else if (VKPD_D(VK_DYNAMIC_STATE_VERTEX_INPUT_EXT)) vkpd_put(&b, " vi=d");
        else vkpd_put(&b, " vi=-");
        const VkPipelineInputAssemblyStateCreateInfo *ia = ci->pInputAssemblyState;
        if (ia) {
            if (VKPD_D(VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY)) vkpd_put(&b, " topo=d(class %d)", (int)ia->topology); else vkpd_put(&b, " topo=%d", (int)ia->topology);
            if (VKPD_D(VK_DYNAMIC_STATE_PRIMITIVE_RESTART_ENABLE)) vkpd_put(&b, " restart=d"); else vkpd_put(&b, " restart=%u", ia->primitiveRestartEnable);
        }
    }
    if (pr) {
        if (tess && ci->pTessellationState) {
            if (VKPD_D(VK_DYNAMIC_STATE_PATCH_CONTROL_POINTS_EXT)) vkpd_put(&b, " patch=d"); else vkpd_put(&b, " patch=%u", ci->pTessellationState->patchControlPoints);
        }
        const VkPipelineViewportStateCreateInfo *vp = discard ? NULL : ci->pViewportState;
        if (vp) {
            vkpd_put(&b, " viewports=");
            if (VKPD_D(VK_DYNAMIC_STATE_VIEWPORT_WITH_COUNT)) vkpd_put(&b, "d"); else vkpd_put(&b, "%u", vp->viewportCount);
            if (VKPD_D(VK_DYNAMIC_STATE_SCISSOR_WITH_COUNT)) vkpd_put(&b, "/d"); else vkpd_put(&b, "/%u", vp->scissorCount);
        }
        if (rs) {
            if (VKPD_D(VK_DYNAMIC_STATE_DEPTH_CLAMP_ENABLE_EXT)) vkpd_put(&b, " clamp=d"); else vkpd_put(&b, " clamp=%u", rs->depthClampEnable);
            if (VKPD_D(VK_DYNAMIC_STATE_POLYGON_MODE_EXT)) vkpd_put(&b, " poly=d"); else vkpd_put(&b, " poly=%d", (int)rs->polygonMode);
            if (VKPD_D(VK_DYNAMIC_STATE_RASTERIZER_DISCARD_ENABLE)) vkpd_put(&b, " discard=d"); else vkpd_put(&b, " discard=%u", rs->rasterizerDiscardEnable);
            if (VKPD_D(VK_DYNAMIC_STATE_CULL_MODE)) vkpd_put(&b, " cull=d"); else vkpd_put(&b, " cull=%u", (unsigned)rs->cullMode);
            if (VKPD_D(VK_DYNAMIC_STATE_FRONT_FACE)) vkpd_put(&b, " front=d"); else vkpd_put(&b, " front=%d", (int)rs->frontFace);
            if (VKPD_D(VK_DYNAMIC_STATE_DEPTH_BIAS_ENABLE)) vkpd_put(&b, " bias=d"); else vkpd_put(&b, " bias=%u", rs->depthBiasEnable);
        }
    }
    if (fs && !discard) {
        const VkPipelineDepthStencilStateCreateInfo *ds = ci->pDepthStencilState;
        if (ds) {
            if (VKPD_D(VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE)) vkpd_put(&b, " depth=d"); else vkpd_put(&b, " depth=%u", ds->depthTestEnable);
            if (VKPD_D(VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE)) vkpd_put(&b, "/d"); else vkpd_put(&b, "/%u", ds->depthWriteEnable);
            if (VKPD_D(VK_DYNAMIC_STATE_DEPTH_COMPARE_OP)) vkpd_put(&b, "/d"); else vkpd_put(&b, "/%d", (int)ds->depthCompareOp);
            if (VKPD_D(VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE)) vkpd_put(&b, " stencil=d"); else vkpd_put(&b, " stencil=%u", ds->stencilTestEnable);
            if (VKPD_D(VK_DYNAMIC_STATE_DEPTH_BOUNDS_TEST_ENABLE)) vkpd_put(&b, " bounds=d"); else vkpd_put(&b, " bounds=%u", ds->depthBoundsTestEnable);
        }
    }
#undef VKPD_D
    if (dy && dy->pDynamicStates) {
        uint32_t nd = dy->dynamicStateCount; vkpd_put(&b, " dyn=");
        if (nd > c->b.dyn) { vkpd_put(&b, "%u>%u", nd, c->b.dyn); nd = c->b.dyn; }
        vkpd_put(&b, "[");
        for (uint32_t i = 0; i < nd; i++) vkpd_put(&b, "%s%d", i ? "," : "", (int)dy->pDynamicStates[i]);
        vkpd_put(&b, "]");
    }
    vkpd_put(&b, "\n");
    if (n > 2 && b.o + 1 >= n) { out[n - 2] = '\n'; out[n - 1] = 0; b.o = n - 1; }   // (cut: still ends a line)
    return b.o;
}
// The hook after each vkCreateGraphicsPipelines (vka_pso.c pd_after): 1 when the result needs no look (a success, or VK_PIPELINE_COMPILE_REQUIRED, a cache-only try's
// miss, with DM_VK_PSO_DUMP unset): the whole cost on the success path
static inline int vkpd_quiet(VkResult r, int nwant) { return r >= 0 && !nwant; }
// The rest of the hook, once the caller has filled c: decide under mu, then the red (or requested) line from a stack buffer (no allocation), then the dump, line by line,
// to log(u, line). first(u) runs before the first line of the run (the device line). The count of lines logged
typedef void (*vkpd_log_fn)(void *u, const char *line);
static inline int vkpd_report(vkpd_set *s, pthread_mutex_t *mu, _Atomic unsigned *id, const uint64_t *want, int nwant, vkpd_ctx *c, const VkGraphicsPipelineCreateInfo *ci,
                              VkResult r, vkpd_log_fn log, void (*first)(void *), _Atomic int *first_done, void *u) {
    if (vkpd_quiet(r, nwant)) return 0;
    int wanted = r >= 0 && vkpd_wanted(want, nwant, c);
    if (r >= 0 && !wanted) return 0;
    pthread_mutex_lock(mu); int why = vkpd_decide(s, r, wanted, c); pthread_mutex_unlock(mu);
    if (!why) return 0;
    c->id = atomic_fetch_add(id, 1) + 1;
    if (first && first_done && !atomic_exchange(first_done, 1)) first(u);
    char red[400]; vkpd_red(red, sizeof red, c, r, why); log(u, red);
    int lines = 1;
    if (why == VKPD_FAIL_FULL) return lines;
    enum { NB = 6144 };
    char *buf = (char *)malloc(NB);
    if (!buf) { snprintf(red, sizeof red, "[vk]   #%u (no memory for the dump)", c->id); log(u, red); return lines + 1; }
    vkpd_describe(buf, NB, ci, c);
    for (char *l = buf, *e; *l; l = e + 1) { e = strchr(l, '\n'); if (!e) { log(u, l); lines++; break; } *e = 0; log(u, l); lines++; }
    free(buf);
    return lines;
}
#endif
