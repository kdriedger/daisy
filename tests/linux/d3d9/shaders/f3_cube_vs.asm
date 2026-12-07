; the f3 cube's vertex shader: transform by the program's world*view*proj, pass the texture
; coordinate through. vs_3_0 declares its outputs, so o0 is position and o1 is TEXCOORD0.
vs_3_0
dcl_position o0
dcl_texcoord0 o1
dcl_position v0
dcl_texcoord0 v1
m4x4 o0, v0, c0
mov o1.xy, v1.xy
