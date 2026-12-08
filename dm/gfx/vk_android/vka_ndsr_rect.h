// The rectangle a replaced NDSR upscaler writes (vka_draw.c, DM_VK_NDSR): the whole output image, or with the profile's ndsr_dst_crop the output rectangle of the
// dispatch's own push constants from the image's origin. A game whose upscaler writes only the top-left part of a larger image and presents that part (Xenoblade
// Chronicles 3 - Nintendo Switch 2 Edition: 1536x864 to 3072x1728 of a 3840x2160 window image in console mode, 1280x720 to 1920x1080 in handheld mode) otherwise gets
// the picture stretched over the whole image and shown zoomed from the top-left corner. The network's push constants hold its two rectangles as inclusive pixel
// corners: words 0-3 the input (x0, y0, x1, y1), words 4-7 the output. The output rectangle is taken only when the input rectangle is the whole input, the output
// starts at 0,0, lies inside the image and has the input's shape (to a pixel either way). Pure arithmetic, no Vulkan (dm/host/tests/t_android_ndsrrect.c)
#pragma once
#include <stdint.h>

enum { NDSR_RECT_IMAGE, NDSR_RECT_PUSH, NDSR_RECT_INPUT, NDSR_RECT_ORIGIN, NDSR_RECT_BOUNDS, NDSR_RECT_SHAPE };   // what the rectangle is and why
static inline const char *ndsr_rect_why(int k) {
    return k == NDSR_RECT_PUSH ? "the dispatch's output rectangle (push constants)" : k == NDSR_RECT_INPUT ? "the whole image (the input rectangle is not the whole input)"
         : k == NDSR_RECT_ORIGIN ? "the whole image (the output rectangle is not at 0,0)" : k == NDSR_RECT_BOUNDS ? "the whole image (the output rectangle is outside the image)"
         : k == NDSR_RECT_SHAPE ? "the whole image (the output rectangle's shape is not the input's)" : "the whole image";
}
// img: the output image's size; in: the input's; pw: push constant words 0-7 of the dispatch (the input, then the output rectangle, inclusive corners); on: the
// profile's key. *rw x *rh: the rectangle from 0,0
static inline int ndsr_dst_rect(uint32_t img_w, uint32_t img_h, uint32_t in_w, uint32_t in_h, int on, const uint32_t pw[8], uint32_t *rw, uint32_t *rh) {
    *rw = img_w; *rh = img_h;
    if (!on) return NDSR_RECT_IMAGE;
    if (!in_w || !in_h || pw[0] || pw[1] || pw[2] != in_w - 1 || pw[3] != in_h - 1) return NDSR_RECT_INPUT;
    if (pw[4] || pw[5]) return NDSR_RECT_ORIGIN;
    if (pw[6] >= img_w || pw[7] >= img_h) return NDSR_RECT_BOUNDS;
    uint32_t w = pw[6] + 1, h = pw[7] + 1;
    if (w == img_w && h == img_h) return NDSR_RECT_IMAGE;
    // the same shape as the input: an input made from the output by a ceil per side (in = out x r + e, 0 <= e < 1) gives |w x in_h - h x in_w| < max(w, h) at any
    // ratio (a bound of max(in_w, in_h) would refuse a x3 input such as 854x480 for 2560x1440); two or more output pixels off stays another shape
    int64_t d = (int64_t)w * in_h - (int64_t)h * in_w; if (d < 0) d = -d;
    if (d >= (int64_t)(w > h ? w : h)) return NDSR_RECT_SHAPE;
    *rw = w; *rh = h;
    return NDSR_RECT_PUSH;
}
