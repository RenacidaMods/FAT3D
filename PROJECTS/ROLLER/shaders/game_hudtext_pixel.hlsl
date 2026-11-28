/* FAT3D: modern race HUD letters (hud_hd.c): the atlas glyph, whose fill and
 * outline are baked in, times a per-vertex tint (white for the styled glyphs,
 * the game's text colour for the plain white ones). Vertex shader:
 * game_particle_tex_vertex (NDC position, UV, colour). */
Texture2D    g_tex     : register(t0, space2);
SamplerState g_sampler : register(s0, space2);

struct PixelInput
{
    float4 position : SV_Position;
    float2 uv       : TEXCOORD0;
    float4 color    : TEXCOORD1;
};

float4 main(PixelInput input) : SV_Target
{
    float4 tex = g_tex.Sample(g_sampler, input.uv);
    return float4(tex.rgb * input.color.rgb, tex.a * input.color.a);
}
