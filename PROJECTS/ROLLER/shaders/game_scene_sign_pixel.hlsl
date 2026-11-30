// Sign depth-check pixel shader.
// Replicates SW painter's-algorithm behaviour (buildings always over track)
// without COMPARE_ALWAYS far-side bleed-through: the pass is split after
// BUILDING draws, the depth buffer is copied to depthCopy, then signs render
// with COMPARE_ALWAYS + no depth write while this shader discards pixels where
// the sign is more than SIGN_MAX_OCCLUDE_DIST world units behind the snapshot depth.
// Linearising to view-space avoids NDC compression falsely passing distant skyline
// buildings (vZ=185k+) that are only ~0.0016 NDC behind foreground geometry.
Texture2D        sceneTexture : register(t0, space2);
SamplerState     sceneSampler : register(s0, space2);
Texture2D<float> depthCopy    : register(t1, space2);
SamplerState     depthSampler : register(s1, space2); // required binding; Load() is used, not Sample()

cbuffer ScenePixelUniforms : register(b0, space3)
{
    float  fogDensity;
    float  gamma;
    float  fogStart;
    float  saturation;
    float4 fogColor;
    float  contrast;
    float  brightness;
    float  carShine;   /* car*: game_car_pixel.hlsl only */
    float  carGlint;
    float  carDark;
    float  carSmooth;
    float  carBevel;
    float  carSun;
    float4 sunDir;     /* xyz: towards the sun (world); w: sun shading strength, 0 = off */
    float4 camPos;     /* camera position (world) */
};

struct PixelInput
{
    float4 position : SV_Position;
    float2 uv       : TEXCOORD0;
    float  fogDepth : TEXCOORD1;
    float3 worldPos : TEXCOORD2;
    float3 smoothN  : TEXCOORD3;   /* FAT3D: smoothed corner normal, 0 = flat face */
};

/* Sun shading: the smoothed corner normal blended across the face (so a
 * road's sections shade smoothly into each other), or, where there is none,
 * the flat face normal from how the world position changes across the
 * screen; turned towards the camera, lit half-Lambert from the sun and
 * measured against flat ground: level surfaces keep their exact colour,
 * faces turned away from the sun darken (by about half at full strength)
 * and faces towards it brighten a little.
 * Runs before any discard (it uses screen-space derivatives). */
float sunShade(float3 worldPos, float3 smoothN)
{
    if (sunDir.w <= 0.0)
        return 1.0;
    float3 F   = cross(ddx(worldPos), ddy(worldPos));
    float  len = length(F);
    float  sl  = length(smoothN);
    float3 N;
    if (sl > 0.5) {
        N = smoothN / sl;
    } else {
        if (len < 1e-12)
            return 1.0;
        N = F / len;
    }
    /* Turn it to the side of the face we see. Decided by the flat face
     * normal, not the smoothed one: near a grazing view the smoothed normal
     * (up to 35 degrees off the face) would flip pixel by pixel across one
     * face, giving light and dark patches (corkscrews, banked turns). */
    float3 Fs = len > 1e-12 ? F / len : N;
    if (dot(Fs, camPos.xyz - worldPos) < 0.0)
        Fs = -Fs;
    if (dot(N, Fs) < 0.0)
        N = -N;
    float k      = sunDir.w * 0.75;
    float wrap   = saturate(dot(N, sunDir.xyz) * 0.5 + 0.5);
    float wrapUp = saturate(sunDir.z * 0.5 + 0.5);   /* flat ground (up = +Z) */
    return (1.0 - k * (1.0 - wrap)) / (1.0 - k * (1.0 - wrapUp));
}


// Confirmed engine projection constants (near=80, far=20000000).
// NDC formula: z_ndc = far*(z-near)/(z*(far-near))
// Inverse:     z_view = zNear*zFar / (zFar - z_ndc*(zFar-zNear))
static const float Z_NEAR = 80.0f;
static const float Z_FAR  = 20000000.0f;
// Signs at most this many world units behind the pre-sign depth snapshot are shown.
// Must exceed the canyon-sign gap (wall vZ≈19189, sign vZ≈27253 → gap≈8064 units)
// while hiding skyline buildings (gap≈145000+ units).
static const float SIGN_MAX_OCCLUDE_DIST = 15000.0f;

float linearDepth(float ndcZ)
{
    return Z_NEAR * Z_FAR / (Z_FAR - ndcZ * (Z_FAR - Z_NEAR));
}

float4 main(PixelInput input) : SV_Target
{
    float shade       = sunShade(input.worldPos, input.smoothN) + (input.position.x + input.fogDepth + input.worldPos.x + input.smoothN.x) * 1e-30;
    float priorDepth  = depthCopy.Load(int3((int2)input.position.xy, 0));
    float signLinear  = linearDepth(input.position.z);
    float priorLinear = linearDepth(priorDepth);
    if (signLinear - priorLinear > SIGN_MAX_OCCLUDE_DIST)
        discard;

    float4 color = sceneTexture.Sample(sceneSampler, input.uv);
    if (color.a < 0.5) discard;

    color.rgb *= shade;
    color.rgb = pow(max(color.rgb, 0.00001), 1.0 / gamma);

    float fogDepthAdj = max(0.0, input.fogDepth - fogStart);
    float fogFactor   = saturate(1.0 - exp(-fogDensity * fogDensity * fogDepthAdj * fogDepthAdj));
    color.rgb = lerp(color.rgb, fogColor.rgb, fogFactor);

    float lum = dot(color.rgb, float3(0.2126, 0.7152, 0.0722));
    color.rgb = lerp(float3(lum, lum, lum), color.rgb, saturation);

    color.rgb = saturate((color.rgb - 0.5) * contrast + 0.5);
    color.rgb = saturate(color.rgb + brightness);

    return color;
}
