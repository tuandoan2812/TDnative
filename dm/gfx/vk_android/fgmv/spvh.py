# SPDX-License-Identifier: MIT
import sys, struct
# The header of vka_fgmv.c's compute shaders. Run in fgmv/ after compiling each shader to <name>.spv with the NDK 25.2 glslc (shaderc v2022.1 ndk-r25b,
# spirv-tools v2022.2-dev, glslang ndk-r25b): glslc --target-env=vulkan1.1 -O <file>.comp [-D...] -o <name>.spv, where <name> is the file's own name except
#   stws16 = stws.comp -DTS=16, ucls = utile.comp -DUCLS, opt = op.comp -DOPTAB
# then python spvh.py op splat resolve atom fill2 uq4 utile ugrp uref resolve2 stws16 ucls opt usplit (that order keeps the header as it is).
out = ['// SPDX-License-Identifier: MIT', '// SPIR-V of the motion-vector frame generator compute shaders (vka_fgmv.c), made from fgmv/*.comp (with fgmv/key.glsl) by',
       '// glslc --target-env=vulkan1.1 -O (NDK 25.2 shader-tools: shaderc v2022.1 ndk-r25b) and fgmv/spvh.py. Each array is the file of its name, except three variants:',
       '// stws16 = stws.comp -DTS=16, ucls = utile.comp -DUCLS, opt = op.comp -DOPTAB. Regenerate after editing the GLSL (the commands are in fgmv/spvh.py).',
       '#pragma once', '#include <stdint.h>']
for n in sys.argv[1:]:
    b = open(n + '.spv', 'rb').read(); w = struct.unpack('<%dI' % (len(b) // 4), b)
    out.append('static const uint32_t vka_fgmv_%s_spv[%d] = {' % (n, len(w)))
    for i in range(0, len(w), 12): out.append('    ' + ', '.join('0x%08x' % x for x in w[i:i + 12]) + ',')
    out.append('};')
open('../vka_fgmv_spv.h', 'w', newline='\n').write('\n'.join(out) + '\n')
