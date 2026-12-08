; i2_vs.dxil, hand-written: the DXIL module for i2's vertex stage.
;
; This file is the shader a Direct3D 12 program hands the device, in the only form DXIL has -
; LLVM bitcode - so it is assembled with `llvm-as`, not with a compiler. The dxil triple is what
; makes the container DXIL rather than plain bitcode; the function below is the same arithmetic
; the GLSL beside it (i2_vs.vert) states, and the SPIR-V the bake holds for it was produced from
; that GLSL at build time. Nothing translates DXIL while a program runs; see tools/d12v_bake.py.
target triple = "dxilv1.0-pc-shadermodel6.0-vertex"
target datalayout = "e-m:e-p:32:32-i64:64-a:0:32-n32"

%vtx = type { <3 x float>, <4 x float> }
%out = type { <4 x float>, <4 x float> }

define %out @main(%vtx %v) {
entry:
  %pos = extractvalue %vtx %v, 0
  %col = extractvalue %vtx %v, 1
  %z = insertelement <2 x float> zeroinitializer, float 0.0, i64 0
  %xy = shufflevector <3 x float> %pos, <3 x float> undef, <2 x i32> <i32 0, i32 1>
  %clip.xy = shufflevector <2 x float> %xy, <2 x float> %z, <4 x i32> <i32 0, i32 1, i32 2, i32 3>
  %clip = insertelement <4 x float> %clip.xy, float 1.0, i64 3
  %r0 = insertvalue %out undef, <4 x float> %clip, 0
  %r1 = insertvalue %out %r0, <4 x float> %col, 1
  ret %out %r1
}
