ps_5_0
; h3_ps - the cube rung's pixel half: one texture read at the interpolated coordinate.  D3D hands
; the texture and the sampler over as two objects; the bake records the pair so the runtime can
; present one combined descriptor to Vulkan.
dcl_temps 1
dcl_resource t0, texture2d, float4
dcl_sampler s0, default
dcl_input_ps linear v0.xy   ; TEXCOORD float2
dcl_output o0.xyzw          ; COLOR
sample r0.xyzw, v0.xyxx, t0.xyzw, s0
mov o0.xyzw, r0.xyzw
ret
