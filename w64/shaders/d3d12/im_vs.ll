; im_vs.dxil, hand-written: the DXIL module for Dear ImGui's DX12 vertex stage.
;
; This is the shader imgui_impl_dx12.cpp holds as HLSL text and hands to D3DCompile, in the only form
; DXIL has - LLVM bitcode - so it is assembled with `llvm-as`, not with a compiler.  The dxil triple
; is what makes the container DXIL rather than plain bitcode.  The arithmetic is the one im_vs.vert
; states in GLSL and the one the HLSL states in words: each clip component is the dot product of
; (x, y, 0, 1) with one COLUMN of the sixteen root constants in b0, because the HLSL multiplies the
; matrix by the vector.  The GLSL beside it then applies the one thing that is not arithmetic -
; Direct3D's clip-space z spans -w..w and Vulkan's spans 0..w - and the viewport carries the y flip.
; The SPIR-V the bake holds for these bytes was produced from that GLSL at build time; see
; tools/d12v_bake.py.  Nothing translates DXIL while a program runs.
target triple = "dxilv1.0-pc-shadermodel6.0-vertex"
target datalayout = "e-m:e-p:32:32-i64:64-a:0:32-n32"

%vtx = type { <2 x float>, <2 x float>, <4 x float> }
%out = type { <4 x float>, <4 x float>, <2 x float> }

define %out @main(%vtx %v, <16 x float> %b0) {
entry:
  %p = extractvalue %vtx %v, 0
  %uv = extractvalue %vtx %v, 1
  %col = extractvalue %vtx %v, 2
  %x = extractelement <2 x float> %p, i64 0
  %y = extractelement <2 x float> %p, i64 1

  %m0 = extractelement <16 x float> %b0, i64 0
  %m1 = extractelement <16 x float> %b0, i64 1
  %m2 = extractelement <16 x float> %b0, i64 2
  %m3 = extractelement <16 x float> %b0, i64 3
  %m4 = extractelement <16 x float> %b0, i64 4
  %m5 = extractelement <16 x float> %b0, i64 5
  %m6 = extractelement <16 x float> %b0, i64 6
  %m7 = extractelement <16 x float> %b0, i64 7
  %m8 = extractelement <16 x float> %b0, i64 8
  %m9 = extractelement <16 x float> %b0, i64 9
  %m10 = extractelement <16 x float> %b0, i64 10
  %m11 = extractelement <16 x float> %b0, i64 11
  %m12 = extractelement <16 x float> %b0, i64 12
  %m13 = extractelement <16 x float> %b0, i64 13
  %m14 = extractelement <16 x float> %b0, i64 14
  %m15 = extractelement <16 x float> %b0, i64 15

  ; column products: (x, y, 0, 1) times column 0 .. 3
  %ax = fmul float %x, %m0
  %by = fmul float %y, %m4
  %ab = fadd float %ax, %by
  %cx = fadd float %ab, %m12

  %ay = fmul float %x, %m1
  %by2 = fmul float %y, %m5
  %ab2 = fadd float %ay, %by2
  %cy = fadd float %ab2, %m13

  %az = fmul float %x, %m2
  %by3 = fmul float %y, %m6
  %ab3 = fadd float %az, %by3
  %cz = fadd float %ab3, %m14

  %aw = fmul float %x, %m3
  %by4 = fmul float %y, %m7
  %ab4 = fadd float %aw, %by4
  %cw = fadd float %ab4, %m15

  %c0 = insertelement <4 x float> undef, float %cx, i64 0
  %c1 = insertelement <4 x float> %c0, float %cy, i64 1
  %c2 = insertelement <4 x float> %c1, float %cz, i64 2
  %clip = insertelement <4 x float> %c2, float %cw, i64 3

  %r0 = insertvalue %out undef, <4 x float> %clip, 0
  %r1 = insertvalue %out %r0, <4 x float> %col, 1
  %r2 = insertvalue %out %r1, <2 x float> %uv, 2
  ret %out %r2
}
