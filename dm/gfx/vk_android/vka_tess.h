#ifndef VKA_TESS_H
#define VKA_TESS_H
#include <stdint.h>
#include <string.h>

// The value zero preserves NVN1's execution modes from the shader library.
enum { VKA_TESS_NV2 = 0x40, VKA_TESS_POINT = 0x20, VKA_TESS_CW = 0x08 };
enum { VKA_TESS_PRIMITIVE = 0x03, VKA_TESS_SPACING = 0x14 };

static inline unsigned vka_tess_mode(const uint8_t *domain, const uint8_t *hull) {
    if (!domain) return 0;
    uint32_t values[4] = {0x0004, 0x0202, 0, 0x0901};
    const uint8_t *controls[] = {hull, domain};
    for (unsigned stage = 0; stage < 2; ++stage) {
        if (!controls[stage]) continue;
        uint32_t record[8];
        memcpy(record, controls[stage] + 0x58, sizeof record);
        for (unsigned i = 0; i < 4; ++i)
            if (record[4 + i]) values[i] = record[i];
    }
    unsigned primitive = values[0] == 0x0007 ? 1 : values[0] == 0x8e7a ? 2 : 0;
    unsigned spacing = values[1] == 0x8e7c ? 4 : values[1] == 0x8e7b ? 16 : 0;
    return VKA_TESS_NV2 | primitive | spacing | (values[2] ? VKA_TESS_POINT : 0) | (values[3] == 0x0900 ? VKA_TESS_CW : 0);
}

static inline int vka_tess_mode_valid(unsigned mode) {
    return !mode || (mode >= VKA_TESS_NV2 && mode < 0x80 &&
        (mode & VKA_TESS_PRIMITIVE) <= 2 && (mode & VKA_TESS_SPACING) != VKA_TESS_SPACING);
}
#endif
