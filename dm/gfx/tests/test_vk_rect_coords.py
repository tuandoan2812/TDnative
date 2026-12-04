"""Tests for NVN_TEXTURE_TARGET_RECTANGLE coordinate normalization (vk_android_spv.rect_coords and vka_support_rect_mask)."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[0] / 'tools'))
import vk_android_spv as spv  # noqa: E402

ASM_SAMPLE = '''
               OpCapability Shader
               OpMemoryModel Logical GLSL450
               OpEntryPoint Fragment %main "main" %uv %uv3 %out %t3 %t35 %sb
               OpExecutionMode %main OriginUpperLeft
               OpName %sb "support_buffer"
               OpDecorate %uv Location 0
               OpDecorate %uv3 Location 1
               OpDecorate %out Location 0
               OpDecorate %t3 DescriptorSet 0
               OpDecorate %t3 Binding 259
               OpDecorate %t35 DescriptorSet 0
               OpDecorate %t35 Binding 291
               OpDecorate %sb DescriptorSet 0
               OpDecorate %sb Binding 256
               OpDecorate %sb_s Block
               OpMemberDecorate %sb_s 0 Offset 0
               OpMemberDecorate %sb_s 1 Offset 16
               OpMemberDecorate %sb_s 2 Offset 144
               OpMemberDecorate %sb_s 3 Offset 160
               OpMemberDecorate %sb_s 4 Offset 176
               OpMemberDecorate %sb_s 5 Offset 192
               OpMemberDecorate %sb_s 6 Offset 1360
               OpMemberDecorate %sb_s 7 Offset 1376
               OpDecorate %arr_u32 ArrayStride 16
               OpDecorate %arr_f32 ArrayStride 16
       %void = OpTypeVoid
         %fn = OpTypeFunction %void
       %bool = OpTypeBool
      %float = OpTypeFloat 32
        %int = OpTypeInt 32 1
       %uint = OpTypeInt 32 0
        %v2f = OpTypeVector %float 2
        %v3f = OpTypeVector %float 3
        %v4f = OpTypeVector %float 4
        %v4i = OpTypeVector %int 4
        %v2i = OpTypeVector %int 2
         %c8 = OpConstant %uint 8
        %c73 = OpConstant %uint 73
    %arr_u32 = OpTypeArray %uint %c8
    %arr_f32 = OpTypeArray %float %c73
       %sb_s = OpTypeStruct %uint %arr_u32 %v4f %v4f %int %arr_f32 %v4i %int
       %psbs = OpTypePointer Uniform %sb_s
         %sb = OpVariable %psbs Uniform
        %img = OpTypeImage %float 2D 0 0 0 1 Unknown
         %si = OpTypeSampledImage %img
        %psi = OpTypePointer UniformConstant %si
       %pv2f = OpTypePointer Input %v2f
       %pv3f = OpTypePointer Input %v3f
       %pv4f = OpTypePointer Output %v4f
         %t3 = OpVariable %psi UniformConstant
        %t35 = OpVariable %psi UniformConstant
         %uv = OpVariable %pv2f Input
        %uv3 = OpVariable %pv3f Input
        %out = OpVariable %pv4f Output
         %f0 = OpConstant %float 0
         %i0 = OpConstant %int 0
       %true = OpConstantTrue %bool
     %v2i_0 = OpConstantComposite %v2i %i0 %i0
       %main = OpFunction %void None %fn
      %entry = OpLabel
          %c = OpLoad %v2f %uv
         %c3 = OpLoad %v3f %uv3
         %s3 = OpLoad %si %t3
        %s35 = OpLoad %si %t35
               OpSelectionMerge %merge None
               OpBranchConditional %true %b_then %b_else
     %b_then = OpLabel
         %a1 = OpImageSampleImplicitLod %v4f %s3 %c
               OpBranch %merge
     %b_else = OpLabel
         %a2 = OpImageSampleExplicitLod %v4f %s35 %c Lod %f0
               OpBranch %merge
      %merge = OpLabel
        %phi = OpPhi %v4f %a1 %b_then %a2 %b_else
         %p1 = OpImageSampleProjImplicitLod %v4f %s3 %c3
       %img3 = OpImage %img %s3
        %ftc = OpImageFetch %v4f %img3 %v2i_0
        %sum = OpFAdd %v4f %phi %p1
       %sum2 = OpFAdd %v4f %sum %ftc
               OpStore %out %sum2
               OpReturn
               OpFunctionEnd
'''

ASM_FETCH_ONLY = '''
               OpCapability Shader
               OpMemoryModel Logical GLSL450
               OpEntryPoint Fragment %main "main" %out %t3
               OpExecutionMode %main OriginUpperLeft
               OpDecorate %out Location 0
               OpDecorate %t3 DescriptorSet 0
               OpDecorate %t3 Binding 259
       %void = OpTypeVoid
         %fn = OpTypeFunction %void
      %float = OpTypeFloat 32
        %int = OpTypeInt 32 1
        %v4f = OpTypeVector %float 4
        %v2i = OpTypeVector %int 2
        %img = OpTypeImage %float 2D 0 0 0 1 Unknown
       %pimg = OpTypePointer UniformConstant %img
       %pv4f = OpTypePointer Output %v4f
         %t3 = OpVariable %pimg UniformConstant
        %out = OpVariable %pv4f Output
         %i0 = OpConstant %int 0
     %v2i_0 = OpConstantComposite %v2i %i0 %i0
       %main = OpFunction %void None %fn
      %entry = OpLabel
       %imv = OpLoad %img %t3
        %ftc = OpImageFetch %v4f %imv %v2i_0
               OpStore %out %ftc
               OpReturn
               OpFunctionEnd
'''


ASM_LOOP_HEADER = '''
               OpCapability Shader
               OpMemoryModel Logical GLSL450
               OpEntryPoint Fragment %main "main" %uv %out %t3 %sb
               OpExecutionMode %main OriginUpperLeft
               OpName %sb "support_buffer"
               OpDecorate %uv Location 0
               OpDecorate %out Location 0
               OpDecorate %t3 DescriptorSet 0
               OpDecorate %t3 Binding 259
               OpDecorate %sb DescriptorSet 0
               OpDecorate %sb Binding 256
               OpDecorate %sb_s Block
               OpMemberDecorate %sb_s 0 Offset 0
               OpMemberDecorate %sb_s 1 Offset 16
               OpMemberDecorate %sb_s 2 Offset 144
               OpMemberDecorate %sb_s 3 Offset 160
               OpMemberDecorate %sb_s 4 Offset 176
               OpMemberDecorate %sb_s 5 Offset 192
               OpMemberDecorate %sb_s 6 Offset 1360
               OpMemberDecorate %sb_s 7 Offset 1376
               OpDecorate %arr_u32 ArrayStride 16
               OpDecorate %arr_f32 ArrayStride 16
       %void = OpTypeVoid
         %fn = OpTypeFunction %void
       %bool = OpTypeBool
      %float = OpTypeFloat 32
        %int = OpTypeInt 32 1
       %uint = OpTypeInt 32 0
        %v2f = OpTypeVector %float 2
        %v4f = OpTypeVector %float 4
        %v4i = OpTypeVector %int 4
         %c8 = OpConstant %uint 8
        %c73 = OpConstant %uint 73
    %arr_u32 = OpTypeArray %uint %c8
    %arr_f32 = OpTypeArray %float %c73
       %sb_s = OpTypeStruct %uint %arr_u32 %v4f %v4f %int %arr_f32 %v4i %int
       %psbs = OpTypePointer Uniform %sb_s
         %sb = OpVariable %psbs Uniform
        %img = OpTypeImage %float 2D 0 0 0 1 Unknown
         %si = OpTypeSampledImage %img
        %psi = OpTypePointer UniformConstant %si
       %pv2f = OpTypePointer Input %v2f
       %pv4f = OpTypePointer Output %v4f
         %t3 = OpVariable %psi UniformConstant
         %uv = OpVariable %pv2f Input
        %out = OpVariable %pv4f Output
      %false = OpConstantFalse %bool
       %main = OpFunction %void None %fn
      %entry = OpLabel
          %c = OpLoad %v2f %uv
         %s3 = OpLoad %si %t3
               OpBranch %l_hdr
      %l_hdr = OpLabel
          %h = OpImageSampleImplicitLod %v4f %s3 %c
               OpLoopMerge %l_merge %l_cont None
               OpBranchConditional %false %l_body %l_merge
     %l_body = OpLabel
               OpBranch %l_cont
     %l_cont = OpLabel
               OpBranch %l_hdr
    %l_merge = OpLabel
               OpStore %out %h
               OpReturn
               OpFunctionEnd
'''

ASM_CONTINUE_TARGET = '''
               OpCapability Shader
               OpMemoryModel Logical GLSL450
               OpEntryPoint Fragment %main "main" %uv %out %t3 %sb
               OpExecutionMode %main OriginUpperLeft
               OpName %sb "support_buffer"
               OpDecorate %uv Location 0
               OpDecorate %out Location 0
               OpDecorate %t3 DescriptorSet 0
               OpDecorate %t3 Binding 259
               OpDecorate %sb DescriptorSet 0
               OpDecorate %sb Binding 256
               OpDecorate %sb_s Block
               OpMemberDecorate %sb_s 0 Offset 0
               OpMemberDecorate %sb_s 1 Offset 16
               OpMemberDecorate %sb_s 2 Offset 144
               OpMemberDecorate %sb_s 3 Offset 160
               OpMemberDecorate %sb_s 4 Offset 176
               OpMemberDecorate %sb_s 5 Offset 192
               OpMemberDecorate %sb_s 6 Offset 1360
               OpMemberDecorate %sb_s 7 Offset 1376
               OpDecorate %arr_u32 ArrayStride 16
               OpDecorate %arr_f32 ArrayStride 16
       %void = OpTypeVoid
         %fn = OpTypeFunction %void
       %bool = OpTypeBool
      %float = OpTypeFloat 32
        %int = OpTypeInt 32 1
       %uint = OpTypeInt 32 0
        %v2f = OpTypeVector %float 2
        %v4f = OpTypeVector %float 4
        %v4i = OpTypeVector %int 4
         %c8 = OpConstant %uint 8
        %c73 = OpConstant %uint 73
    %arr_u32 = OpTypeArray %uint %c8
    %arr_f32 = OpTypeArray %float %c73
       %sb_s = OpTypeStruct %uint %arr_u32 %v4f %v4f %int %arr_f32 %v4i %int
       %psbs = OpTypePointer Uniform %sb_s
         %sb = OpVariable %psbs Uniform
        %img = OpTypeImage %float 2D 0 0 0 1 Unknown
         %si = OpTypeSampledImage %img
        %psi = OpTypePointer UniformConstant %si
       %pv2f = OpTypePointer Input %v2f
       %pv4f = OpTypePointer Output %v4f
         %t3 = OpVariable %psi UniformConstant
         %uv = OpVariable %pv2f Input
        %out = OpVariable %pv4f Output
      %false = OpConstantFalse %bool
         %f0 = OpConstant %float 0
        %v4z = OpConstantComposite %v4f %f0 %f0 %f0 %f0
       %main = OpFunction %void None %fn
      %entry = OpLabel
          %c = OpLoad %v2f %uv
         %s3 = OpLoad %si %t3
               OpBranch %l_hdr
      %l_hdr = OpLabel
        %acc = OpPhi %v4f %v4z %entry %nxt %l_cont
               OpLoopMerge %l_merge %l_cont None
               OpBranchConditional %false %l_body %l_merge
     %l_body = OpLabel
               OpBranch %l_cont
     %l_cont = OpLabel
        %nxt = OpImageSampleImplicitLod %v4f %s3 %c
               OpBranch %l_hdr
    %l_merge = OpLabel
               OpStore %out %acc
               OpReturn
               OpFunctionEnd
'''


@unittest.skipUnless(shutil.which('spirv-as') and shutil.which('spirv-val'), 'needs SPIRV-Tools')
class RectCoordsTest(unittest.TestCase):
    def _run_pass(self, asm_text):
        with tempfile.TemporaryDirectory() as d:
            d = Path(d)
            (d / 'a.spvasm').write_text(asm_text)
            subprocess.run(['spirv-as', '--target-env', 'vulkan1.3', str(d / 'a.spvasm'), '-o', str(d / 'a.spv')], check=True)
            m = spv.Module((d / 'a.spv').read_bytes())
            labels_before = [x[1] for x in m.ins if x[0] & 0xffff == spv.OP_LABEL]
            sel_before = sum(1 for x in m.ins if x[0] & 0xffff == 247)
            n = spv.rect_coords(m)
            labels_after = [x[1] for x in m.ins if x[0] & 0xffff == spv.OP_LABEL]
            sel_after = sum(1 for x in m.ins if x[0] & 0xffff == 247)
            self.assertEqual(labels_after, labels_before)
            self.assertEqual(sel_after, sel_before)
            (d / 'b.spv').write_bytes(m.data())
            r = subprocess.run(['spirv-val', '--target-env', 'vulkan1.3', str(d / 'b.spv')], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            return m, n

    def test_rect_coords_spirv(self):
        m, n = self._run_pass(ASM_SAMPLE)
        self.assertEqual(n, 3)
        ops = [x[0] & 0xffff for x in m.ins]
        self.assertEqual(ops.count(103), 0)  # no OpImageQuerySizeLod
        self.assertEqual(ops.count(spv.OP_EXT_INST), 3)  # 3x GLSL.std.450 Fma

    def test_loop_header_sample(self):
        m, n = self._run_pass(ASM_LOOP_HEADER)
        self.assertEqual(n, 1)
        ops = [x[0] & 0xffff for x in m.ins]
        self.assertEqual(ops.count(spv.OP_EXT_INST), 1)

    def test_continue_target_sample(self):
        m, n = self._run_pass(ASM_CONTINUE_TARGET)
        self.assertEqual(n, 1)
        ops = [x[0] & 0xffff for x in m.ins]
        self.assertEqual(ops.count(spv.OP_EXT_INST), 1)

    def test_const_after_struct(self):
        asm = ASM_LOOP_HEADER.replace(
            '%false = OpConstantFalse %bool',
            '%false = OpConstantFalse %bool\n        %c32 = OpConstant %uint 32',
        )
        m, n = self._run_pass(asm)
        self.assertEqual(n, 1)

    def test_fetch_only_untouched(self):
        with tempfile.TemporaryDirectory() as d:
            d = Path(d)
            (d / 'f.spvasm').write_text(ASM_FETCH_ONLY)
            subprocess.run(['spirv-as', '--target-env', 'vulkan1.3', str(d / 'f.spvasm'), '-o', str(d / 'f.spv')], check=True)
            raw = (d / 'f.spv').read_bytes()
            m = spv.Module(raw)
            self.assertEqual(spv.rect_coords(m), 0)
            self.assertEqual(m.data(), raw)

    def test_host_c_rect_mask(self):
        gfx = HERE.parents[0]
        with tempfile.TemporaryDirectory() as d:
            exe = Path(d) / 't_vk_rectcoord'
            subprocess.run([
                'clang', '-O1', '-Wall', '-Werror',
                f'-I{gfx / "vk_android"}', f'-I{gfx / "nvn"}',
                '-o', str(exe),
                str(HERE / 't_vk_rectcoord.c'),
                str(gfx / 'vk_android' / 'vka_bind.c'),
            ], check=True)
            r = subprocess.run([str(exe)], capture_output=True, text=True, check=True)
            self.assertIn('t_vk_rectcoord: ok', r.stdout)


if __name__ == '__main__':
    unittest.main()
