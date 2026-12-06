// The failed-pipeline dump (dm/gfx/vk_android/vka_psodump.h; vka_pso.c pd_after): a graphics pipeline create that a stub driver refuses gives one red line and one dump per
// (call, pipeline key) with the inputs the call consumed; a repeat gives none, a success or a cache-only miss gives none unless DM_VK_PSO_DUMP names one of its shaders, then
// once (a miss never). Each create goes through the hook vka_pso.c runs (vkpd_quiet, then vkpd_report with its mutex, counter and once-only set; only the context, which
// vka_pso.c fills from its shaders and key, is filled here). Ignored pointers (a library's other parts, a link's state, a mesh pipeline's vertex input, dynamic-rendering
// formats beside a render pass, a sample mask without storage named behind it) are never read: they point at address 1 here, which ASan would catch
#include <stdio.h>
#include <string.h>
#include <pthread.h>
#include <stdatomic.h>
#include "../../gfx/vk_android/vka_psodump.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define HAS(s, sub) CHECK(strstr(s, sub) != NULL, "missing \"%s\" in:\n%s", sub, s)
#define HASNT(s, sub) CHECK(strstr(s, sub) == NULL, "unexpected \"%s\" in:\n%s", sub, s)
#define BAD ((void *)(uintptr_t)1)

static VkResult g_stub_r;
static VkResult VKAPI_CALL stub_create(VkDevice d, VkPipelineCache c, uint32_t n, const VkGraphicsPipelineCreateInfo *ci, const VkAllocationCallbacks *a, VkPipeline *p) {
    (void)d; (void)c; (void)n; (void)ci; (void)a; *p = g_stub_r < 0 ? VK_NULL_HANDLE : (VkPipeline)(uintptr_t)0x1234; return g_stub_r;
}
static vkpd_set g_seen;
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER; static _Atomic unsigned g_id; static _Atomic int g_dev; static int g_devlines;
static char g_out[16384]; static size_t g_o;
static const vkpd_bounds B = {.stages = 5, .cb = 8, .cf = 8, .dyn = 24, .vb = 33, .va = 32, .spec_entries = 1, .spec_bytes = 4, .smask = 2};
static void sink(void *u, const char *line) { (void)u; int k = snprintf(g_out + g_o, sizeof g_out - g_o, "%s\n", line); if (k > 0) g_o += (size_t)k < sizeof g_out - g_o ? (size_t)k : sizeof g_out - g_o - 1; }
static void dev(void *u) { (void)u; g_devlines++; sink(NULL, "[vk] pipeline dumps: device"); }
// What vka_pso.c's pd_after does around each vkCreateGraphicsPipelines: the call, vkpd_quiet, then vkpd_report. 0: nothing logged; else VKPD_FAIL / VKPD_WANT /
// VKPD_FAIL_FULL as the red (or requested) line says
static int create(const VkGraphicsPipelineCreateInfo *ci, vkpd_ctx *c, const char *env) {
    VkPipeline p; VkResult r = stub_create(VK_NULL_HANDLE, c->cache ? (VkPipelineCache)(uintptr_t)1 : VK_NULL_HANDLE, 1, ci, NULL, &p);
    uint64_t want[VKPD_MAXWANT]; int nw = vkpd_parse(env, want, VKPD_MAXWANT);
    g_out[0] = 0; g_o = 0;
    if (vkpd_quiet(r, nw)) return 0;
    if (!vkpd_report(&g_seen, &g_mu, &g_id, want, nw, c, ci, r, sink, dev, &g_dev, NULL)) return 0;
    return strstr(g_out, "no more pipeline dumps") ? VKPD_FAIL_FULL : strstr(g_out, "[RED]") ? VKPD_FAIL : VKPD_WANT;
}
static void *race(void *a) {
    pthread_mutex_t *mu = a; vkpd_ctx c = {.call = VKPD_C_LINK, .pkey = 77, .path = "async"}; int n = 0;
    for (int i = 0; i < 100; i++) { pthread_mutex_lock(mu); n += vkpd_decide(&g_seen, VK_ERROR_UNKNOWN, 0, &c) == VKPD_FAIL; pthread_mutex_unlock(mu); }
    return (void *)(intptr_t)n;
}

int main(void) {
    VkSpecializationMapEntry me = {7, 0, 4}; uint32_t gl = 1; VkSpecializationInfo spec = {1, &me, 4, &gl};
    VkPipelineShaderStageRequiredSubgroupSizeCreateInfo rsg = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_REQUIRED_SUBGROUP_SIZE_CREATE_INFO, .requiredSubgroupSize = 64};
    VkPipelineShaderStageCreateInfo ss[2] = {
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = (VkShaderModule)(uintptr_t)0x10, .pName = "main", .pSpecializationInfo = &spec},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .pNext = &rsg, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = (VkShaderModule)(uintptr_t)0x20, .pName = "main"}};
    VkFormat cf[3] = {VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R32_UINT};
    VkPipelineRenderingCreateInfo ri = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = 3, .pColorAttachmentFormats = cf,
                                        .depthAttachmentFormat = VK_FORMAT_D32_SFLOAT, .stencilAttachmentFormat = VK_FORMAT_UNDEFINED};
    VkPipelineColorBlendAttachmentState cb[3] = {{VK_TRUE, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, VK_BLEND_OP_ADD, 0xf},
                                                 {.colorWriteMask = 0x7}, {.colorWriteMask = 0x1}};
    VkPipelineColorBlendStateCreateInfo bs = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 3, .pAttachments = cb};
    VkSampleMask smask = 0x5;
    VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_4_BIT, .alphaToCoverageEnable = VK_TRUE,
                                               .minSampleShading = 0.5f, .pSampleMask = &smask};
    VkVertexInputBindingDescription vb = {0, 16, VK_VERTEX_INPUT_RATE_VERTEX}; VkVertexInputAttributeDescription va = {1, 0, VK_FORMAT_R32G32B32_SFLOAT, 4};
    VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &vb,
                                               .vertexAttributeDescriptionCount = 1, .pVertexAttributeDescriptions = &va};
    VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .cullMode = VK_CULL_MODE_BACK_BIT, .lineWidth = 1};
    VkDynamicState dyn[3] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_CULL_MODE};
    VkPipelineDynamicStateCreateInfo dy = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 3, .pDynamicStates = dyn};
    VkGraphicsPipelineCreateInfo ci = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &ri, .flags = VK_PIPELINE_CREATE_DISABLE_OPTIMIZATION_BIT, .stageCount = 2, .pStages = ss,
                                       .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &bs, .pDynamicState = &dy,
                                       .layout = (VkPipelineLayout)(uintptr_t)0x30};
    vkpd_ctx c = {.call = VKPD_C_MONO, .path = "sync (frame path)", .pkey = 0x1111, .vs = 0xece45cb594b22fd4ull, .fs = 0xfb73c1514c810a47ull, .cache = 1, .ndesc = 12, .set0 = 1, .push = 1,
                  .ncolor = 3, .cfmt = {97, 37, 98}, .dfmt = 126, .samples = 4, .b = B};
    c.skey[VKPD_VS] = c.vs; c.skey[VKPD_FS] = c.fs;

    // A refused whole pipeline: a red line and every consumed input
    g_stub_r = VK_ERROR_UNKNOWN;
    CHECK(create(&ci, &c, NULL) == VKPD_FAIL, "a refused create is dumped");
    printf("%s", g_out);
    HAS(g_out, "[RED] vk: graphics pipeline create failed: monolithic -13 (sync (frame path)) vertex ece45cb594b22fd4 fragment fb73c1514c810a47 #1");
    HAS(g_out, "#1 cache=1 flags=0x1 pNext=[1000044002] parts=all layout=1 set0=1 descriptors=12 push=1");
    HAS(g_out, "#1 stage vertex ece45cb594b22fd4 main spec[7@0+4] data(4)=01000000");
    HAS(g_out, "#1 stage fragment fb73c1514c810a47 main pNext=[1000225001 size=64]");
    HAS(g_out, "colour=3[97,37,98] depth=126 stencil=0 view=0x0");
    HAS(g_out, "key-targets=3[97,37,98] depth=126 stencil=0 samples=4");
    HAS(g_out, "| samples=4 a2c=1 a2one=0 sample-shading=0 mask=[5]");
    CHECK(g_devlines == 1 && strstr(g_out, "pipeline dumps: device") < strstr(g_out, "[RED]"), "the device line once, before the first dump");
    HAS(g_out, "0:on 6,7,0/1,0,0 m=f"); HAS(g_out, "1:off m=7"); HAS(g_out, "2:off m=1");
    HAS(g_out, "vb=[0:16:0] va=[1:0:106:4]"); HAS(g_out, "topo=3"); HAS(g_out, "cull=d"); HAS(g_out, "dyn=[0,1,1000267000]");
    CHECK(create(&ci, &c, NULL) == 0 && !g_out[0], "the same call and pipeline again: no second dump");
    vkpd_ctx c2 = c; c2.pkey = 0x2222;   // the same shaders, other fixed state: its own dump
    CHECK(create(&ci, &c2, NULL) == VKPD_FAIL, "another pipeline key of the same shaders has its own dump");
    vkpd_ctx c3 = c; c3.call = VKPD_C_TRY; g_stub_r = VK_PIPELINE_COMPILE_REQUIRED;
    CHECK(create(&ci, &c3, NULL) == 0 && !g_out[0], "a cache-only miss is not a failure");
    CHECK(create(&ci, &c3, "ece45cb594b22fd4") == 0 && !g_out[0], "nor a requested success");

    // Ignored pointers: a fragment-output library reads no stage, vertex input or rasterization state
    g_stub_r = VK_ERROR_UNKNOWN;
    VkGraphicsPipelineLibraryCreateInfoEXT lfo = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_LIBRARY_CREATE_INFO_EXT, .pNext = &ri, .flags = VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_OUTPUT_INTERFACE_BIT_EXT};
    VkGraphicsPipelineCreateInfo cfo = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &lfo, .flags = VK_PIPELINE_CREATE_LIBRARY_BIT_KHR, .stageCount = 5, .pStages = BAD,
                                        .pVertexInputState = BAD, .pInputAssemblyState = BAD, .pRasterizationState = BAD, .pDepthStencilState = BAD, .pViewportState = BAD,
                                        .pMultisampleState = &ms, .pColorBlendState = &bs, .pDynamicState = &dy};
    vkpd_ctx cl = c; cl.call = VKPD_C_LIB_FO; cl.pkey = 0x3333;
    CHECK(create(&cfo, &cl, NULL) == VKPD_FAIL, "dumped"); HAS(g_out, "library fragment output -13"); HAS(g_out, "parts=0x8"); HASNT(g_out, "stage "); HASNT(g_out, "topo=");
    HAS(g_out, "colour=3[97,37,98]"); HAS(g_out, "parent-key-targets=3[");
    // The same library part under another parent pipeline (other shaders): the part's key alone picks its slot
    vkpd_ctx cl2 = cl; cl2.vs = cl2.skey[VKPD_VS] = 0x1234; cl2.fs = cl2.skey[VKPD_FS] = 0x5678;
    CHECK(create(&cfo, &cl2, NULL) == 0, "a library part is dumped once whatever pipeline it is made for");
    // A pre-rasterization library: no blend, multisample or formats (the view mask only)
    VkGraphicsPipelineLibraryCreateInfoEXT lpre = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_LIBRARY_CREATE_INFO_EXT, .pNext = &ri, .flags = VK_GRAPHICS_PIPELINE_LIBRARY_PRE_RASTERIZATION_SHADERS_BIT_EXT};
    VkGraphicsPipelineCreateInfo cpre = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &lpre, .stageCount = 1, .pStages = ss, .pRasterizationState = &rs, .pColorBlendState = BAD,
                                         .pMultisampleState = BAD, .pVertexInputState = BAD, .pDynamicState = &dy, .layout = (VkPipelineLayout)(uintptr_t)0x30};
    ri.pColorAttachmentFormats = BAD;
    vkpd_ctx cp = c; cp.call = VKPD_C_LIB_PRE; cp.pkey = 0x4444;
    CHECK(create(&cpre, &cp, NULL) == VKPD_FAIL, "dumped"); HAS(g_out, "stage vertex"); HASNT(g_out, "stage fragment"); HASNT(g_out, "blend"); HAS(g_out, "view=0x0"); HASNT(g_out, "colour="); HAS(g_out, "parent-key-targets=");
    // A link: the libraries, nothing of the state
    VkPipelineLibraryCreateInfoKHR libs = {VK_STRUCTURE_TYPE_PIPELINE_LIBRARY_CREATE_INFO_KHR, .libraryCount = 4, .pLibraries = BAD};
    VkGraphicsPipelineCreateInfo clk = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &libs, .stageCount = 2, .pStages = BAD, .pColorBlendState = BAD, .pMultisampleState = BAD,
                                        .pDynamicState = BAD, .pVertexInputState = BAD, .layout = (VkPipelineLayout)(uintptr_t)0x30};
    vkpd_ctx ck = c; ck.call = VKPD_C_LINK; ck.pkey = 0x5555; ck.nlib = 2; ck.lib[0] = 0xaa; ck.libpart[0] = 1; ck.lib[1] = 0xbb; ck.libpart[1] = 2; ck.cache = 0;
    CHECK(create(&clk, &ck, NULL) == VKPD_FAIL, "dumped"); HAS(g_out, "libraries=4"); HAS(g_out, "libs=[1:00000000000000aa,2:00000000000000bb]"); HASNT(g_out, "stage "); HAS(g_out, "cache=0");
    // A render pass: its key formats, never the dynamic-rendering ones beside it
    VkGraphicsPipelineCreateInfo crp = ci; crp.renderPass = (VkRenderPass)(uintptr_t)0x40; crp.subpass = 2;
    vkpd_ctx cr = c; cr.pkey = 0x6666;
    CHECK(create(&crp, &cr, NULL) == VKPD_FAIL, "dumped"); HAS(g_out, "renderpass=1 subpass=2"); HASNT(g_out, "colour=3["); HAS(g_out, " key-targets=3[97,37,98]"); HASNT(g_out, "parent-");
    ri.pColorAttachmentFormats = cf;
    // A mesh pipeline: vertex input and input assembly are ignored (never read), tessellation state without a tessellation stage too
    VkPipelineShaderStageCreateInfo sm[2] = {ss[1], ss[1]}; sm[0].stage = VK_SHADER_STAGE_MESH_BIT_EXT; sm[0].pNext = NULL;
    VkGraphicsPipelineCreateInfo cme = ci; cme.pStages = sm; cme.pVertexInputState = BAD; cme.pInputAssemblyState = BAD; cme.pTessellationState = BAD;
    vkpd_ctx cm = c; cm.pkey = 0x6767; cm.skey[VKPD_MESH] = 0xabc;
    CHECK(create(&cme, &cm, NULL) == VKPD_FAIL, "dumped"); HAS(g_out, "stage mesh 0000000000000abc main"); HAS(g_out, "vi=mesh"); HASNT(g_out, "topo="); HASNT(g_out, "patch=");
    // Dynamic values: printed "d", never the create info's
    VkDynamicState dyn2[] = {VK_DYNAMIC_STATE_VIEWPORT_WITH_COUNT, VK_DYNAMIC_STATE_SCISSOR_WITH_COUNT, VK_DYNAMIC_STATE_RASTERIZATION_SAMPLES_EXT, VK_DYNAMIC_STATE_ALPHA_TO_COVERAGE_ENABLE_EXT,
                             VK_DYNAMIC_STATE_ALPHA_TO_ONE_ENABLE_EXT, VK_DYNAMIC_STATE_SAMPLE_MASK_EXT, VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE};
    VkPipelineDynamicStateCreateInfo dy2 = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 7, .pDynamicStates = dyn2};
    VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 0, .scissorCount = 0};
    VkPipelineMultisampleStateCreateInfo msd = ms; msd.pSampleMask = BAD;
    VkPipelineDepthStencilStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, .depthTestEnable = 1, .depthCompareOp = VK_COMPARE_OP_LESS};
    VkGraphicsPipelineCreateInfo cdy = ci; cdy.pDynamicState = &dy2; cdy.pViewportState = &vp; cdy.pMultisampleState = &msd; cdy.pDepthStencilState = &ds;
    vkpd_ctx cd = c; cd.pkey = 0x6868;
    CHECK(create(&cdy, &cd, NULL) == VKPD_FAIL, "dumped"); HAS(g_out, "viewports=d/d"); HAS(g_out, "| samples=d a2c=d a2one=d"); HAS(g_out, "mask=d"); HAS(g_out, "depth=1/d/1");
    // A sample mask: read up to the words named behind it, else its length only
    VkPipelineMultisampleStateCreateInfo ms64 = ms; ms64.rasterizationSamples = VK_SAMPLE_COUNT_64_BIT; ms64.pSampleMask = BAD;
    VkGraphicsPipelineCreateInfo csm = ci; csm.pMultisampleState = &ms64; vkpd_ctx cs0 = c; cs0.pkey = 0x6969; cs0.b.smask = 0;
    CHECK(create(&csm, &cs0, NULL) == VKPD_FAIL, "dumped"); HAS(g_out, "mask=2>0");
    VkSampleMask m2[2] = {0xffffffffu, 0x1}; ms64.pSampleMask = m2; cs0.pkey = 0x6a6a; cs0.b.smask = 2;
    CHECK(create(&csm, &cs0, NULL) == VKPD_FAIL, "dumped"); HAS(g_out, "mask=[ffffffff,1]");
    // Rasterizer discard (static) on a whole pipeline: no viewport, multisample, depth or blend state read
    VkPipelineRasterizationStateCreateInfo rsd = rs; rsd.rasterizerDiscardEnable = VK_TRUE;
    VkPipelineDynamicStateCreateInfo dy0 = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    VkGraphicsPipelineCreateInfo cdi = ci; cdi.pRasterizationState = &rsd; cdi.pViewportState = BAD; cdi.pMultisampleState = BAD; cdi.pDepthStencilState = BAD; cdi.pColorBlendState = BAD; cdi.pDynamicState = &dy0;
    vkpd_ctx cdc = c; cdc.pkey = 0x6b6b;
    CHECK(create(&cdi, &cdc, NULL) == VKPD_FAIL, "dumped"); HAS(g_out, "| rasterizer discard"); HAS(g_out, "discard=1"); HASNT(g_out, "blend");
    // An entry-point name with a line break and control bytes: escaped, one line, at most 32 bytes
    VkPipelineShaderStageCreateInfo sn[2] = {ss[0], ss[1]}; sn[0].pName = "ma\nin\x01\\[RED] fake 0123456789abcdefghijklmnopqrstuvwxyz";
    VkGraphicsPipelineCreateInfo cnm = ci; cnm.pStages = sn; vkpd_ctx cnn = c; cnn.pkey = 0x6c6c;
    CHECK(create(&cnm, &cnn, NULL) == VKPD_FAIL, "dumped"); HAS(g_out, "ma\\x0ain\\x01\\x5c[RED]\\x20fake\\x200123456789abc");
    HAS(g_out, "0123456789abcd spec["); HASNT(g_out, "abcde"); CHECK(strstr(g_out, "\n[RED] fake") == NULL, "no forged line");
    // A cyclic chain ends
    VkBaseInStructure x1 = {VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO}, x2 = {VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO, &x1}; x1.pNext = &x2;
    VkGraphicsPipelineCreateInfo ccy = ci; ccy.pNext = &x1; vkpd_ctx cy = c; cy.pkey = 0x7777;
    CHECK(create(&ccy, &cy, NULL) == VKPD_FAIL, "dumped"); HAS(g_out, ",...]");
    // Declared counts beyond the storage: printed, not read
    VkGraphicsPipelineCreateInfo cbig = ci; VkPipelineColorBlendStateCreateInfo bs9 = bs; bs9.attachmentCount = 9; cbig.pColorBlendState = &bs9;
    VkSpecializationMapEntry me2[2] = {{7, 0, 4}, {8, 12, 4}}; uint8_t sd[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    VkSpecializationInfo sp2 = {2, me2, 200, sd}; VkPipelineShaderStageCreateInfo ss2[2] = {ss[0], ss[1]}; ss2[0].pSpecializationInfo = &sp2; cbig.pStages = ss2;
    vkpd_ctx cb_ = c; cb_.pkey = 0x8888; cb_.b.cb = 3; cb_.b.spec_entries = 2; cb_.b.spec_bytes = 8;
    CHECK(create(&cbig, &cb_, NULL) == VKPD_FAIL, "dumped"); HAS(g_out, "n=9>3"); HAS(g_out, "data(200>8)=0102030405060708"); HAS(g_out, "8@12+4!bad");
    CHECK(strlen(g_out) < 4096, "bounded: %zu", strlen(g_out));
    CHECK(g_devlines == 1, "the device line once: %d", g_devlines);

    // Requested successes: nothing without the switch; once with it
    g_stub_r = VK_SUCCESS; vkpd_ctx cw = c; cw.vs = cw.skey[VKPD_VS] = 0xaaaa; cw.pkey = 0x9999;
    CHECK(create(&ci, &cw, NULL) == 0, "a success is not dumped");
    CHECK(create(&ci, &cw, "fb73c1514c810a47") == VKPD_WANT, "DM_VK_PSO_DUMP=<fragment key> dumps a success");
    HAS(g_out, "[vk] pipeline dump #"); HAS(g_out, "(DM_VK_PSO_DUMP): monolithic 0"); HASNT(g_out, "[RED]"); HAS(g_out, "stage vertex");
    { int nl = 0; for (const char *q = g_out; *q; q++) nl += *q == '\n'; CHECK(nl >= 5 && nl <= 8, "the requested dump's lines: %d", nl); }
    CHECK(create(&ci, &cw, "fb73c1514c810a47") == 0 && !g_out[0], "once");
    vkpd_ctx cw2 = cw; cw2.call = VKPD_C_LINK;
    CHECK(create(&ci, &cw2, "0xAAAA,123") == VKPD_WANT, "a vertex key, 0x and upper case, in a list");
    uint64_t w[VKPD_MAXWANT]; CHECK(vkpd_parse("zz", w, VKPD_MAXWANT) == 0 && vkpd_parse("", w, VKPD_MAXWANT) == 0 && vkpd_parse(NULL, w, VKPD_MAXWANT) == 0, "nothing parsed from junk");

    // Concurrent duplicates (the caller's mutex): one dump among 8 threads
    { pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER; pthread_t t[8]; intptr_t n = 0;
      for (int i = 0; i < 8; i++) pthread_create(&t[i], NULL, race, &mu);
      for (int i = 0; i < 8; i++) { void *v; pthread_join(t[i], &v); n += (intptr_t)v; }
      CHECK(n == 1, "concurrent duplicates: %ld dumps", (long)n); }

    // Saturation: one notice, then nothing; requested successes keep their own room
    vkpd_set full = {0}; vkpd_ctx cs = c; int notices = 0, fulls = 0;
    for (unsigned i = 0; i < VKPD_SEEN_FAIL + 10; i++) { cs.pkey = 0x10000 + i; int d = vkpd_decide(&full, VK_ERROR_UNKNOWN, 0, &cs); fulls += d == VKPD_FAIL; notices += d == VKPD_FAIL_FULL; }
    CHECK(fulls == VKPD_SEEN_FAIL && notices == 1, "saturation: %d dumps, %d notices", fulls, notices);
    cs.pkey = 0x10000 + VKPD_SEEN_FAIL + 3; CHECK(vkpd_decide(&full, VK_ERROR_UNKNOWN, 0, &cs) == 0, "no notice again");
    cs.pkey = 0xbeef; CHECK(vkpd_decide(&full, VK_SUCCESS, 1, &cs) == VKPD_WANT, "a requested success still dumped after the failures filled theirs");
    { char red[256]; vkpd_ctx cn = c; cn.id = 9; vkpd_red(red, sizeof red, &cn, VK_ERROR_UNKNOWN, VKPD_FAIL_FULL); HAS(red, "[RED]"); HAS(red, "no more pipeline dumps"); }
    printf("%s\n", fails ? "t_android_psodump: FAILED" : "t_android_psodump: ok");
    return fails != 0;
}
