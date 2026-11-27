// SPDX-License-Identifier: MIT
// Clean-room Vulkan + QNN HTP v81 integration for AMD FSR 4.0.2 ML Frame Generation (2x).
#pragma once
#include "vka.h"

int  vka_fsr4_fg_frame(uint64_t serial, const int *crop, double period, uint64_t fence, int format,
                       int mult, int target, vka_img **gen, double *hold, double *out_period, double game_t,
                       int *out_state, char *out_reason, size_t out_reason_n);
void vka_fsr4_fg_teardown(void);
