; the f3 cube's pixel shader: sample s0 at the interpolated coordinate and tint it by c0.
ps_2_0
dcl_2d s0
dcl t0.xy
texld r0, t0, s0
mul r0, r0, c0
mov oC0, r0
