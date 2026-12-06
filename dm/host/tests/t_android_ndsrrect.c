// The rectangle a replaced NDSR upscaler writes (dm/gfx/vk_android/vka_ndsr_rect.h; vka_draw.c): the whole image without the profile's ndsr_dst_crop (every other game:
// Donkey Kong Bananza's 768x432 -> 1536x864 network writes its whole 1536x864 image); with it, the window crop's size from 0,0 when the crop has the input's shape
// (Xenoblade Chronicles 3 - Nintendo Switch 2 Edition: 3072x1728 and 1920x1080 of a 3840x2160 window image), else the whole image
#include <stdio.h>
#include "../../gfx/vk_android/vka_ndsr_rect.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define RECT(k, want_k, ww, wh) ((k) == (want_k) && rw == (ww) && rh == (wh))

int main(void) {
    uint32_t rw, rh; int k;
    // without the key: the image, whatever the crop (every other game, as before)
    k = ndsr_dst_rect(1536, 864, 768, 432, 0, 0, 0, 0, 0, &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_IMAGE, 1536, 864), "DKB, no key: %d %ux%u", k, rw, rh);
    k = ndsr_dst_rect(3840, 2160, 1536, 864, 0, 0, 0, 3072, 1728, &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_IMAGE, 3840, 2160), "XC3 crop, no key: %d %ux%u", k, rw, rh);
    // with the key, an image the crop covers: the image (DKB-like: image = rect)
    k = ndsr_dst_rect(1536, 864, 768, 432, 1, 0, 0, 1536, 864, &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_IMAGE, 1536, 864), "image = crop: %d %ux%u", k, rw, rh);
    k = ndsr_dst_rect(1536, 864, 768, 432, 1, 0, 0, 1920, 1080, &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_IMAGE, 1536, 864), "crop larger than the image: %d %ux%u", k, rw, rh);
    // Xenoblade Chronicles 3: console 1536x864 -> 3072x1728, handheld 1280x720 -> 1920x1080, both in a 3840x2160 window image
    k = ndsr_dst_rect(3840, 2160, 1536, 864, 1, 0, 0, 3072, 1728, &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_CROP, 3072, 1728), "XC3 console: %d %ux%u", k, rw, rh);
    k = ndsr_dst_rect(3840, 2160, 1280, 720, 1, 0, 0, 1920, 1080, &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_CROP, 1920, 1080), "XC3 handheld: %d %ux%u", k, rw, rh);
    // a pixel off the input's shape either way is the same shape; two is not
    k = ndsr_dst_rect(3840, 2160, 1536, 864, 1, 0, 0, 3072, 1729, &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_CROP, 3072, 1729), "one pixel taller: %d %ux%u", k, rw, rh);
    k = ndsr_dst_rect(3840, 2160, 1536, 864, 1, 0, 0, 3073, 1728, &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_CROP, 3073, 1728), "one pixel wider: %d %ux%u", k, rw, rh);
    k = ndsr_dst_rect(3840, 2160, 1536, 864, 1, 0, 0, 3072, 1730, &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_SHAPE, 3840, 2160), "two pixels taller: %d %ux%u", k, rw, rh);
    k = ndsr_dst_rect(3840, 2160, 1536, 864, 1, 0, 0, 3072, 1731, &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_SHAPE, 3840, 2160), "three pixels taller: %d %ux%u", k, rw, rh);
    // fallbacks to the whole image: another shape (a 4:3 crop of a 16:9 input), no crop, a crop away from the origin, a crop wider than the image, no input size
    k = ndsr_dst_rect(3840, 2160, 1536, 864, 1, 0, 0, 2880, 2160, &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_SHAPE, 3840, 2160), "4:3 crop: %d %ux%u", k, rw, rh);
    k = ndsr_dst_rect(3840, 2160, 1536, 864, 1, 0, 0, 0, 0, &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_NO_CROP, 3840, 2160), "no crop: %d %ux%u", k, rw, rh);
    k = ndsr_dst_rect(3840, 2160, 1536, 864, 1, 0, 0, 3072, 0, &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_NO_CROP, 3840, 2160), "zero height: %d %ux%u", k, rw, rh);
    k = ndsr_dst_rect(3840, 2160, 1536, 864, 1, 0, 0, -3072, 1728, &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_NO_CROP, 3840, 2160), "negative width: %d %ux%u", k, rw, rh);
    k = ndsr_dst_rect(3840, 2160, 1536, 864, 1, 384, 216, 3072, 1728, &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_ORIGIN, 3840, 2160), "centred crop: %d %ux%u", k, rw, rh);
    k = ndsr_dst_rect(3840, 2160, 1536, 864, 1, 0, 0, 4096, 1728, &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_SHAPE, 3840, 2160), "clamped to another shape: %d %ux%u", k, rw, rh);
    k = ndsr_dst_rect(3840, 2160, 0, 0, 1, 0, 0, 3072, 1728, &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_NO_CROP, 3840, 2160), "no input size: %d %ux%u", k, rw, rh);
    // an input made from the crop by a ceil at a x3 ratio (4/12 at the 2560x1440 crop: 854x480) is the crop's shape too
    k = ndsr_dst_rect(3840, 2160, 854, 480, 1, 0, 0, 2560, 1440, &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_CROP, 2560, 1440), "a x3 input from a ceil: %d %ux%u", k, rw, rh);
    CHECK(ndsr_rect_why(NDSR_RECT_CROP)[0] && ndsr_rect_why(NDSR_RECT_SHAPE)[0] && ndsr_rect_why(99)[0], "names");
    if (fails) { printf("%d failed\n", fails); return 1; }
    printf("t_android_ndsrrect: ok\n");
    return 0;
}
