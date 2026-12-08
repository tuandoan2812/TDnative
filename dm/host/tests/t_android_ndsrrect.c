// The rectangle a replaced NDSR upscaler writes (dm/gfx/vk_android/vka_ndsr_rect.h; vka_draw.c): the whole image without the profile's ndsr_dst_crop (every other game:
// Donkey Kong Bananza's 768x432 -> 1536x864 network writes its whole 1536x864 image); with it, the output rectangle of the dispatch's push constants (words 4-7,
// inclusive corners; words 0-3 the input's) from 0,0 when the input rectangle is the whole input and the output starts at 0,0, lies inside the image and has the
// input's shape (Xenoblade Chronicles 3 - Nintendo Switch 2 Edition: 3072x1728 and 1920x1080 of a 3840x2160 window image), else the whole image
#include <stdio.h>
#include "../../gfx/vk_android/vka_ndsr_rect.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define RECT(k, want_k, ww, wh) ((k) == (want_k) && rw == (ww) && rh == (wh))
// The push words of a network that reads the whole iw x ih input and writes ow x oh from 0,0
#define PW(iw, ih, ow, oh) ((const uint32_t[8]){0, 0, (iw) - 1, (ih) - 1, 0, 0, (ow) - 1, (oh) - 1})

int main(void) {
    uint32_t rw, rh; int k;
    // without the key: the image, whatever the push words say (every other game, as before)
    k = ndsr_dst_rect(1536, 864, 768, 432, 0, PW(768, 432, 1536, 864), &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_IMAGE, 1536, 864), "DKB, no key: %d %ux%u", k, rw, rh);
    k = ndsr_dst_rect(3840, 2160, 1536, 864, 0, PW(1536, 864, 3072, 1728), &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_IMAGE, 3840, 2160), "XC3 rectangle, no key: %d %ux%u", k, rw, rh);
    // with the key, an output rectangle that is the whole image: the image (DKB-like)
    k = ndsr_dst_rect(1536, 864, 768, 432, 1, PW(768, 432, 1536, 864), &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_IMAGE, 1536, 864), "rectangle = image: %d %ux%u", k, rw, rh);
    // Xenoblade Chronicles 3: console 1536x864 -> 3072x1728, handheld 1280x720 -> 1920x1080, 1920x1080 -> 2880x1620, all in a 3840x2160 window image
    k = ndsr_dst_rect(3840, 2160, 1536, 864, 1, PW(1536, 864, 3072, 1728), &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_PUSH, 3072, 1728), "XC3 console: %d %ux%u", k, rw, rh);
    k = ndsr_dst_rect(3840, 2160, 1280, 720, 1, PW(1280, 720, 1920, 1080), &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_PUSH, 1920, 1080), "XC3 handheld: %d %ux%u", k, rw, rh);
    {   const uint32_t logged[8] = {0, 0, 0x77f, 0x437, 0, 0, 0xb3f, 0x653};   // the words as a log line prints them
        k = ndsr_dst_rect(3840, 2160, 1920, 1080, 1, logged, &rw, &rh);
        CHECK(RECT(k, NDSR_RECT_PUSH, 2880, 1620), "1920x1080 -> 2880x1620 from the logged words: %d %ux%u", k, rw, rh); }
    k = ndsr_dst_rect(3840, 2160, 2458, 1383, 1, PW(2458, 1383, 3072, 1728), &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_PUSH, 3072, 1728), "a dynamic-resolution input (2458x1383): %d %ux%u", k, rw, rh);
    // a pixel off the input's shape either way is the same shape; two is not
    k = ndsr_dst_rect(3840, 2160, 1536, 864, 1, PW(1536, 864, 3072, 1729), &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_PUSH, 3072, 1729), "one pixel taller: %d %ux%u", k, rw, rh);
    k = ndsr_dst_rect(3840, 2160, 1536, 864, 1, PW(1536, 864, 3073, 1728), &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_PUSH, 3073, 1728), "one pixel wider: %d %ux%u", k, rw, rh);
    k = ndsr_dst_rect(3840, 2160, 1536, 864, 1, PW(1536, 864, 3072, 1730), &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_SHAPE, 3840, 2160), "two pixels taller: %d %ux%u", k, rw, rh);
    k = ndsr_dst_rect(3840, 2160, 1536, 864, 1, PW(1536, 864, 3072, 1731), &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_SHAPE, 3840, 2160), "three pixels taller: %d %ux%u", k, rw, rh);
    k = ndsr_dst_rect(3840, 2160, 1536, 864, 1, PW(1536, 864, 2880, 2160), &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_SHAPE, 3840, 2160), "4:3 output of a 16:9 input: %d %ux%u", k, rw, rh);
    // the input rectangle must be the whole input: a part of it, a part away from 0,0, one past it, no input size
    k = ndsr_dst_rect(3840, 2160, 1536, 864, 1, ((const uint32_t[8]){0, 0, 1279, 719, 0, 0, 3071, 1727}), &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_INPUT, 3840, 2160), "a partial input: %d %ux%u", k, rw, rh);
    k = ndsr_dst_rect(3840, 2160, 1536, 864, 1, ((const uint32_t[8]){16, 0, 1535, 863, 0, 0, 3071, 1727}), &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_INPUT, 3840, 2160), "an input from x 16: %d %ux%u", k, rw, rh);
    k = ndsr_dst_rect(3840, 2160, 1536, 864, 1, ((const uint32_t[8]){0, 0, 1536, 863, 0, 0, 3071, 1727}), &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_INPUT, 3840, 2160), "an input rectangle past the input: %d %ux%u", k, rw, rh);
    k = ndsr_dst_rect(3840, 2160, 0, 0, 1, PW(1536, 864, 3072, 1728), &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_INPUT, 3840, 2160), "no input size: %d %ux%u", k, rw, rh);
    {   const uint32_t zero[8] = {0};
        k = ndsr_dst_rect(3840, 2160, 1536, 864, 1, zero, &rw, &rh);
        CHECK(RECT(k, NDSR_RECT_INPUT, 3840, 2160), "no push words: %d %ux%u", k, rw, rh); }
    // the output rectangle: away from 0,0, past the image's right or bottom edge
    k = ndsr_dst_rect(3840, 2160, 1536, 864, 1, ((const uint32_t[8]){0, 0, 1535, 863, 384, 216, 3455, 1943}), &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_ORIGIN, 3840, 2160), "a centred output: %d %ux%u", k, rw, rh);
    k = ndsr_dst_rect(3840, 2160, 1536, 864, 1, PW(1536, 864, 4096, 2304), &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_BOUNDS, 3840, 2160), "wider than the image: %d %ux%u", k, rw, rh);
    k = ndsr_dst_rect(3840, 2160, 1536, 864, 1, ((const uint32_t[8]){0, 0, 1535, 863, 0, 0, 3071, 2160}), &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_BOUNDS, 3840, 2160), "one row past the image: %d %ux%u", k, rw, rh);
    // an input made from the output by a ceil at a x3 ratio (854x480 for 2560x1440) is the output's shape too
    k = ndsr_dst_rect(3840, 2160, 854, 480, 1, PW(854, 480, 2560, 1440), &rw, &rh);
    CHECK(RECT(k, NDSR_RECT_PUSH, 2560, 1440), "a x3 input from a ceil: %d %ux%u", k, rw, rh);
    CHECK(ndsr_rect_why(NDSR_RECT_PUSH)[0] && ndsr_rect_why(NDSR_RECT_INPUT)[0] && ndsr_rect_why(NDSR_RECT_BOUNDS)[0] && ndsr_rect_why(NDSR_RECT_SHAPE)[0]
          && ndsr_rect_why(99)[0], "names");
    if (fails) { printf("%d failed\n", fails); return 1; }
    printf("t_android_ndsrrect: ok\n");
    return 0;
}
