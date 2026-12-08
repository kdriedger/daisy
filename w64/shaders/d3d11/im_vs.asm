vs_5_0
; im_vs - Dear ImGui v1.93.1's example_win32_directx11 vertex half, transcribed from the HLSL that
; imgui_impl_dx11.cpp passes to D3DCompile (vs_4_0, entry main):
;
;   cbuffer vertexBuffer : register(b0) { float4x4 ProjectionMatrix; };
;   PS_INPUT main(VS_INPUT input) {
;       output.pos = mul(ProjectionMatrix, float4(input.pos.xy, 0.0f, 1.0f));
;       output.col = input.col;  output.uv = input.uv;
;
; A row-major float4x4 in cb0 is four rows of four, and a matrix-times-vector is four dot
; products, so no matrix instruction is needed and none is added to the translation subset.
dcl_constant_buffer cb0[4]
dcl_input v0.xy             ; POSITION float2
dcl_input v1.xyzw           ; COLOR float4
dcl_input v2.xy             ; TEXCOORD float2
dcl_temps 2
dcl_output_siv o0.xyzw, position
dcl_output o1.xyzw          ; COLOR
dcl_output o2.xy            ; TEXCOORD
mov r0.xy, v0.xy
mov r0.z, l(0,0,0,0)
mov r0.w, l(1,1,1,1)
dp4 r1.x, r0.xyzw, cb0[0].xyzw
dp4 r1.y, r0.xyzw, cb0[1].xyzw
dp4 r1.z, r0.xyzw, cb0[2].xyzw
dp4 r1.w, r0.xyzw, cb0[3].xyzw
mov o0.xyzw, r1.xyzw
mov o1.xyzw, v1.xyzw
mov o2.xy, v2.xy
ret
