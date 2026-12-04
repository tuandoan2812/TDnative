#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "vka_bind.h"
#include "include/nvn.h"

static int mock_rect(int tid, uint32_t *w, uint32_t *h) {
    if (tid == 10) { *w = 1920; *h = 1080; return 1; }
    if (tid == 11) { *w = 640; *h = 360; return 1; }
    if (tid == 12) { *w = 128; *h = 128; return 1; }
    return 0;
}

int main(void) {
    uint8_t buf[VKA_SUPPORT_SIZE];
    memset(buf, 0xAA, sizeof buf);
    vka_support_fill(buf, sizeof buf);

    for (size_t i = DMSH_VK_SUPPORT_RECT_OFF; i < DMSH_VK_SUPPORT_RECT_OFF + DMSH_VK_STAGE_BINDINGS * 8; i++) {
        assert(buf[i] == 0);
    }

    vka_res r[4];
    memset(r, 0, sizeof r);
    r[0].what = VKA_R_TEX; r[0].tid = 10; r[0].binding = 4 * DMSH_VK_STAGE_BINDINGS + 3;
    r[1].what = VKA_R_TEX; r[1].tid = 20; r[1].binding = 4 * DMSH_VK_STAGE_BINDINGS + 5;
    r[2].what = VKA_R_TEX; r[2].tid = 11; r[2].binding = 4 * DMSH_VK_STAGE_BINDINGS + 35;
    r[3].what = VKA_R_IMG; r[3].tid = 12; r[3].binding = 4 * DMSH_VK_STAGE_BINDINGS + 7;

    float scales[DMSH_VK_STAGE_BINDINGS * 2];
    uint64_t mask = vka_support_rect_scales(r, 4, 4, mock_rect, scales);
    assert(mask == ((1ull << 3) | (1ull << 35)));
    assert(scales[3 * 2 + 0] == (1.0f / 1920.0f - 1.0f));
    assert(scales[3 * 2 + 1] == (1.0f / 1080.0f - 1.0f));
    assert(scales[5 * 2 + 0] == 0.0f && scales[5 * 2 + 1] == 0.0f);
    assert(scales[35 * 2 + 0] == (1.0f / 640.0f - 1.0f));
    assert(scales[35 * 2 + 1] == (1.0f / 360.0f - 1.0f));
    assert(scales[7 * 2 + 0] == 0.0f && scales[7 * 2 + 1] == 0.0f);

    vka_res none[1];
    memset(none, 0, sizeof none);
    none[0].what = VKA_R_TEX; none[0].tid = 20; none[0].binding = 4 * DMSH_VK_STAGE_BINDINGS + 5;
    assert(vka_support_rect_scales(none, 1, 4, mock_rect, scales) == 0);
    printf("t_vk_rectcoord: ok\n");
    return 0;
}
