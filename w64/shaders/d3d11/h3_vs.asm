vs_5_0
; h3_vs - the cube rung's vertex half: the world-view-projection matrix arrives in constant buffer
; slot 0, four rows of four, and every clip-space component is one dot product with one row.
; There is no shader-side transform state here, which is the point: the program owns the matrix
; and the frame moves because the program rewrote cb0, not because this blob changed.
dcl_constant_buffer cb0[4]
dcl_input v0.xyz             ; POSITION float3
dcl_input v1.xy              ; TEXCOORD float2
dcl_temps 2
dcl_output_siv o0.xyzw, position
dcl_output o1.xy             ; TEXCOORD
mov r0.xyz, v0.xyz
mov r0.w, l(1,1,1,1)
dp4 r1.x, r0.xyzw, cb0[0].xyzw
dp4 r1.y, r0.xyzw, cb0[1].xyzw
dp4 r1.z, r0.xyzw, cb0[2].xyzw
dp4 r1.w, r0.xyzw, cb0[3].xyzw
mov o0.xyzw, r1.xyzw
mov o1.xy, v1.xy
ret
