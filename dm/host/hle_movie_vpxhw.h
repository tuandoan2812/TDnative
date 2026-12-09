// VP8 / VP9 on the phone's hardware video decoder (Android MediaCodec, plat/movie_vpx_android.c) for the nn::codec decoders (hle_codec_video.c), which otherwise decode
// with libvpx on the CPU. Pictures come out as I420 vpx_image_t, as libvpx's copies do, so the rest of the codec path is unchanged
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "vpx/vpx_image.h"

typedef struct mvhw mvhw;
// A hardware decoder for this stream, or NULL: no hardware one (only Android's software decoders, which are libvpx too), none free now, or DM_CODEC_VPX_HW=0
mvhw *mvhw_open(int vp9, int w, int h);
void mvhw_free(mvhw *m);
void mvhw_flush(mvhw *m);   // Stop / Flush: pictures inside and queued are dropped, the next packet starts a stream
// One packet (a whole WebM block: a VP9 superframe goes in as it is) with its time in ns; 0, or -1 when the decoder failed (an error from MediaCodec, an output it cannot read,
// no input buffer for a second, or no picture for many packets): the caller decodes the stream on libvpx from then on
int mvhw_send(mvhw *m, const uint8_t *p, size_t n, int64_t ts_ns);
// The next picture in decode order with its packet's time: 1 = *img set (the caller frees it with vpx_img_free), 0 = none yet; with eos the decoder is drained first. -1: failed
int mvhw_take(mvhw *m, int eos, vpx_image_t **img, int64_t *ts_ns);
const char *mvhw_name(const mvhw *m);
