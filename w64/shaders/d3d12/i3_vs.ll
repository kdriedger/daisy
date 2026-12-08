; i3_vs.dxil, hand-written: the DXIL module for i3's vertex stage.
;
; This is the shader a Direct3D 12 program hands the device, in the only form DXIL has - LLVM
; bitcode - so it is assembled with `llvm-as`, not with a compiler.  The dxil triple is what makes
; the container DXIL rather than plain bitcode.  The arithmetic below is the one i3_vs.vert states
; in GLSL: each clip-space component is the dot product of (x,y,z,1) with one ROW of the sixteen
; root constants in b0, which is Direct3D's row-vector convention and the one a program that writes
; its own matrix expects.  The GLSL beside it then applies the one thing that is not arithmetic -
; Direct3D's clip-space z spans -w..w and Vulkan's spans 0..w - because that is a difference between
; the two APIs and not between the two shaders.  The SPIR-V the bake holds for these bytes was
; produced from that GLSL at build time; see tools/d12v_bake.py.  Nothing translates DXIL while a
; program runs.
target triple = "dxilv1.0-pc-shadermodel6.0-vertex"
target datalayout = "e-m:e-p:32:32-i64:64-a:0:32-n32"

%vtx = type { <3 x float>, <2 x float> }
%out = type { <4 x float>, <2 x float> }

define %out @main(%vtx %v, <16 x float> %b0) {
entry:
  %p = extractvalue %vtx %v, 0
  %uv = extractvalue %vtx %v, 1
  %x = extractelement <3 x float> %p, i64 0
  %y = extractelement <3 x float> %p, i64 1
  %z = extractelement <3 x float> %p, i64 2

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

  %ax = fmul float %x, %m0
  %by = fmul float %y, %m4
  %ab = fadd float %ax, %by
  %zz0 = fmul float %z, %m8
  %abc = fadd float %ab, %zz0
  %cx = fadd float %abc, %m12

  %ay = fmul float %x, %m1
  %by2 = fmul float %y, %m5
  %ab2 = fadd float %ay, %by2
  %zz1 = fmul float %z, %m9
  %abc2 = fadd float %ab2, %zz1
  %cy = fadd float %abc2, %m13

  %az = fmul float %x, %m2
  %by3 = fmul float %y, %m6
  %ab3 = fadd float %az, %by3
  %zz2 = fmul float %z, %m10
  %abc3 = fadd float %ab3, %zz2
  %cz = fadd float %abc3, %m14

  %aw = fmul float %x, %m3
  %by4 = fmul float %y, %m7
  %ab4 = fadd float %aw, %by4
  %zz3 = fmul float %z, %m11
  %abc4 = fadd float %ab4, %zz3
  %cw = fadd float %abc4, %m15

  %c0 = insertelement <4 x float> undef, float %cx, i64 0
  %c1 = insertelement <4 x float> %c0, float %cy, i64 1
  %c2 = insertelement <4 x float> %c1, float %cz, i64 2
  %clip = insertelement <4 x float> %c2, float %cw, i64 3

  %r0 = insertvalue %out undef, <4 x float> %clip, 0
  %r1 = insertvalue %out %r0, <2 x float> %uv, 1
  ret %out %r1
}
