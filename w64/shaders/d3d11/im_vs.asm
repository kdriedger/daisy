vs_5_0
; im_vs - Dear ImGui v1.93.1's example_win32_directx11 vertex half, transcribed from the HLSL that
; imgui_impl_dx11.cpp passes to D3DCompile (vs_4_0, entry main):
;
;   cbuffer vertexBuffer : register(b0) { float4x4 ProjectionMatrix; };
;   PS_INPUT main(VS_INPUT input) {
;       output.pos = mul(ProjectionMatrix, float4(input.pos.xy, 0.0f, 1.0f));
;       output.col = input.col;  output.uv = input.uv;
;
; mul(M, v) reads a cbuffer matrix column by column: register cb0[j] holds column j, so
; out.i = dot(v, (cb0[0].i, cb0[1].i, cb0[2].i, cb0[3].i)).  The program fills its own C array row
; by row and its fourth row carries the ortho translation, so those four registers are the
; transposed matrix and each clip-space component is one dot product across all four of them.
; A shader written the other way - mul(v, M) against a row-major matrix, one register per row -
; reads cb0[k] whole instead; h3's fixture is that shape and not this one.
dcl_constant_buffer cb0[4]
dcl_input v0.xy             ; POSITION float2
dcl_input v1.xyzw           ; COLOR float4
dcl_input v2.xy             ; TEXCOORD float2
dcl_temps 3
dcl_output_siv o0.xyzw, position
dcl_output o1.xyzw          ; COLOR
dcl_output o2.xy            ; TEXCOORD
mov r0.xy, v0.xy
mov r0.z, l(0,0,0,0)
mov r0.w, l(1,1,1,1)
mov r2.x, cb0[0].x
mov r2.y, cb0[1].x
mov r2.z, cb0[2].x
mov r2.w, cb0[3].x
dp4 r1.x, r0.xyzw, r2.xyzw
mov r2.x, cb0[0].y
mov r2.y, cb0[1].y
mov r2.z, cb0[2].y
mov r2.w, cb0[3].y
dp4 r1.y, r0.xyzw, r2.xyzw
mov r2.x, cb0[0].z
mov r2.y, cb0[1].z
mov r2.z, cb0[2].z
mov r2.w, cb0[3].z
dp4 r1.z, r0.xyzw, r2.xyzw
mov r2.x, cb0[0].w
mov r2.y, cb0[1].w
mov r2.z, cb0[2].w
mov r2.w, cb0[3].w
dp4 r1.w, r0.xyzw, r2.xyzw
mov o0.xyzw, r1.xyzw
mov o1.xyzw, v1.xyzw
mov o2.xy, v2.xy
ret
