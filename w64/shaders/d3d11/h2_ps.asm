ps_5_0
; h2_ps - the pixel half of the phase test: pass the interpolated colour through.
dcl_input_ps linear v0.xyzw  ; pixel COLOR float4
dcl_temps 1
dcl_output o0.xyzw           ; COLOR
mul o0.xyzw, v0.xyzw, l(1,1,1,1)
ret
