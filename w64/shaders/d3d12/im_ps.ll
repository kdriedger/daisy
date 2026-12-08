; im_ps.dxil, hand-written: the DXIL module for Dear ImGui's DX12 pixel stage.
;
; One sample of the texture the root signature's table names, at the interpolated coordinate,
; multiplied by the interpolated vertex colour - what im_ps.frag says in GLSL and what the baked
; SPIR-V does.  The two handles are `undef` because a DXIL module carries no handle: the device
; supplies the resource and the sampler when the draw is issued, and the runtime pairs them through
; the root signature, exactly as it does on Windows.
;
; The operands after the handles are the coordinate in x and y, zero in z and w, three zero offsets,
; no clamp, and no level; the sampler is the program's bilinear one, so the sample is whatever the
; MIN_MAG_MIP_LINEAR static sampler in the root signature reads.  Assembled with llvm-as; see
; im_vs.ll and tools/d12v_bake.py.
target triple = "dxilv1.0-pc-shadermodel6.0-pixel"
target datalayout = "e-m:e-p:32:32-i64:64-a:0:32-n32"

%dx.types.ResRet.f32 = type { float, float, float, float }

declare %dx.types.ResRet.f32 @dx.op.sample.f32(i32, <8 x i32>, <4 x i32>, float, float,
                                               float, float, i32, i32, i32, i32, float)

define <4 x float> @main(<4 x float> %col, <2 x float> %uv) {
entry:
  %u = extractelement <2 x float> %uv, i64 0
  %v = extractelement <2 x float> %uv, i64 1
  %s = call %dx.types.ResRet.f32 @dx.op.sample.f32(
      i32 60, <8 x i32> undef, <4 x i32> undef, float %u, float %v,
      float 0.0, float 0.0, i32 0, i32 0, i32 0, i32 0, float 0.0)
  %sr0 = extractvalue %dx.types.ResRet.f32 %s, 0
  %sr1 = extractvalue %dx.types.ResRet.f32 %s, 1
  %sr2 = extractvalue %dx.types.ResRet.f32 %s, 2
  %sr3 = extractvalue %dx.types.ResRet.f32 %s, 3

  %k0 = extractelement <4 x float> %col, i64 0
  %k1 = extractelement <4 x float> %col, i64 1
  %k2 = extractelement <4 x float> %col, i64 2
  %k3 = extractelement <4 x float> %col, i64 3

  %r0v = fmul float %k0, %sr0
  %r1v = fmul float %k1, %sr1
  %r2v = fmul float %k2, %sr2
  %r3v = fmul float %k3, %sr3

  %c0 = insertelement <4 x float> undef, float %r0v, i64 0
  %c1 = insertelement <4 x float> %c0, float %r1v, i64 1
  %c2 = insertelement <4 x float> %c1, float %r2v, i64 2
  %c3 = insertelement <4 x float> %c2, float %r3v, i64 3
  ret <4 x float> %c3
}
