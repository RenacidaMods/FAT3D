/* FAT3D: modern smoke and fire. Same screen-space quad as the textured
 * particles (NDC position + UV + colour); compiled together with
 * game_fire_pixel so Direct3D 12 sees a matching pair. */
struct VertexInput
{
    float3 position : TEXCOORD0;
    float2 uv       : TEXCOORD1;
    float4 color    : TEXCOORD2;
};

struct VertexOutput
{
    float4 position : SV_Position;
    float2 uv       : TEXCOORD0;
    float4 color    : TEXCOORD1;
};

VertexOutput main(VertexInput input)
{
    VertexOutput output;
    output.position = float4(input.position, 1.0);
    output.uv       = input.uv;
    output.color    = input.color;
    return output;
}
