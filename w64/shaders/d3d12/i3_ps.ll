; i3_ps.dxil, hand-written: the DXIL module for i3's pixel stage.
;
; One sample of the texture the root signature's table names, at the interpolated coordinate - what
; i3_ps.frag says in GLSL and what the baked SPIR-V does.  The two handles are `undef` because a
; DXIL module carries no handle: the device supplies the resource and the sampler when the draw is
; issued, and the runtime pairs them through the root signature, exactly as it does on Windows.
;
; The operands after the handles are the coordinate in x and y, zero in z and w, three zero offsets,
; no clamp, and no level, so the sample is the one a point sampler at mip 0 reads.  The opcode is
; the intrinsic's own; nothing here decodes it - the blob exists so the container is DXIL and the
; hash the runtime looks up is a hash of real bitcode.  Assembled with llvm-as; see i3_vs.ll and
; tools/d12v_bake.py.
target triple = "dxilv1.0-pc-shadermodel6.0-pixel"
target datalayout = "e-m:e-p:32:32-i64:64-a:0:32-n32"

%dx.types.ResRet.f32 = type { float, float, float, float }

declare %dx.types.ResRet.f32 @dx.op.sample.f32(i32, <8 x i32>, <4 x i32>, float, float,
                                               float, float, i32, i32, i32, i32, float)

define <4 x float> @main(<2 x float> %uv) {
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
  %c0 = insertelement <4 x float> undef, float %sr0, i64 0
  %c1 = insertelement <4 x float> %c0, float %sr1, i64 1
  %c2 = insertelement <4 x float> %c1, float %sr2, i64 2
  %c3 = insertelement <4 x float> %c2, float %sr3, i64 3
  ret <4 x float> %c3
}
