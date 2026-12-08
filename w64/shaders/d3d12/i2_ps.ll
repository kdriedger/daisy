; i2_ps.dxil, hand-written: the DXIL module for i2's pixel stage.
;
; The colour the vertex stage interpolated goes to the single render target, which is what
; i2.frag says in GLSL and what the baked SPIR-V does. Assembled with llvm-as; see the note in
; i2_vs.ll and tools/d12v_bake.py.
target triple = "dxilv1.0-pc-shadermodel6.0-pixel"
target datalayout = "e-m:e-p:32:32-i64:64-a:0:32-n32"

define <4 x float> @main(<4 x float> %vcol) {
entry:
  ret <4 x float> %vcol
}
