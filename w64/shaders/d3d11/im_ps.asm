ps_5_0
; im_ps - Dear ImGui v1.93.1's example_win32_directx11 pixel half, transcribed from the HLSL that
; imgui_impl_dx11.cpp passes to D3DCompile (ps_4_0, entry main):
;
;   sampler sampler0;  Texture2D texture0;
;   float4 main(PS_INPUT input) : SV_Target
;   { return input.col * texture0.Sample(sampler0, input.uv); }
;
; The atlas texel is one channel of white in a D3D11 A8B8G8R8 upload; the vertex colour scales it,
; so a frame whose vertex colour arrived in the wrong register is red where it should be neutral.
dcl_temps 2
dcl_resource t0, texture2d, float4
dcl_sampler s0, default
dcl_input_ps linear v0.xyzw  ; COLOR float4
dcl_input_ps linear v1.xy    ; TEXCOORD float2
dcl_output o0.xyzw           ; SV_Target
sample r0.xyzw, v1.xyxx, t0.xyzw, s0
mul r1.xyzw, v0.xyzw, r0.xyzw
mov o0.xyzw, r1.xyzw
ret
