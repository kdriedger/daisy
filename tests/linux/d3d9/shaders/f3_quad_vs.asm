; vs_2_0: oPos is an implicit output here, oT0 is TEXCOORD0.
vs_2_0
dcl_position v0
dcl_texcoord0 v1
m4x4 oPos, v0, c0
mov oT0.xy, v1.xy
