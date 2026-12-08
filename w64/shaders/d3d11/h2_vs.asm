vs_5_0
; h2_vs - the second D3D11 phase test: one triangle, position plus colour.
; The comment after a dcl names the semantic that goes into the signature chunk; the mask
; gives the component count, so v0.xyz is a float3 and v1.xyzw a float4.
dcl_input v0.xyz             ; vertex POSITION float3
dcl_input v1.xyzw            ; vertex COLOR float4
dcl_temps 2
dcl_output_siv o0.xyzw, position
dcl_output o1.xyzw           ; COLOR
mov r0.xyz, v0.xyz
mov o0.xy, r0.xy
mov o0.z, l(0,0,0,0)
mov o0.w, l(1,1,1,1)
mov o1.xyzw, v1.xyzw
ret
