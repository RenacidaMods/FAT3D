/* FAT3D: modern smoke and fire.
 *
 * Draws each smoke or fire puff procedurally instead of with its 1995 tile:
 * churning noise shaped into a fireball, a flame or a smoke cloud, with a
 * colour ramp from white-hot through orange to dark smoke as the puff ages.
 * The game still decides where each puff is, how big and how old; the quad
 * colour carries what it is:
 *   color.r = kind / 4  (0 explosion, 1 flame, 2 smoke, 3 thin smoke)
 *   color.g = age 0..1  (from the tile the game picked)
 *   color.b = seed 0..1 (so no two puffs look alike)
 *   color.a = opacity   (0.5 for the game's see-through puffs)
 *
 * Soft particles: the puff fades where the scene's depth (the copy taken
 * after the opaque passes) comes close in front of it, instead of being cut
 * off in a straight line by the road. Fire is drawn mostly additively
 * (premultiplied alpha), so it brightens what's behind it; smoke covers. */
Texture2D<float> depthCopy    : register(t0, space2);
SamplerState     depthSampler : register(s0, space2); // required binding; Load() is used

cbuffer FireUniforms : register(b0, space3)
{
    float4 params;   /* x = time in seconds, y = near, z = far, w = soft fade distance */
};

struct PixelInput
{
    float4 position : SV_Position;
    float2 uv       : TEXCOORD0;
    float4 color    : TEXCOORD1;
};

float hash31(float3 p)
{
    p = frac(p * 0.1031);
    p += dot(p, p.zyx + 31.32);
    return frac((p.x + p.y) * p.z);
}

float vnoise(float3 p)
{
    float3 i = floor(p);
    float3 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    float n000 = hash31(i);
    float n100 = hash31(i + float3(1, 0, 0));
    float n010 = hash31(i + float3(0, 1, 0));
    float n110 = hash31(i + float3(1, 1, 0));
    float n001 = hash31(i + float3(0, 0, 1));
    float n101 = hash31(i + float3(1, 0, 1));
    float n011 = hash31(i + float3(0, 1, 1));
    float n111 = hash31(i + float3(1, 1, 1));
    float nx00 = lerp(n000, n100, f.x);
    float nx10 = lerp(n010, n110, f.x);
    float nx01 = lerp(n001, n101, f.x);
    float nx11 = lerp(n011, n111, f.x);
    return lerp(lerp(nx00, nx10, f.y), lerp(nx01, nx11, f.y), f.z);
}

/* 4 octaves, about 0..1 with a mean of 0.47. */
float fbm(float3 p)
{
    float s = 0.0;
    float a = 0.5;
    [unroll] for (int k = 0; k < 4; k++) {
        s += a * vnoise(p);
        p = p * 2.03 + float3(17.1, 5.3, 11.7);
        a *= 0.5;
    }
    return s / 0.9375;
}

float linear_depth(float z)
{
    float n = params.y, f = params.z;
    return n * f / max(f - z * (f - n), 1e-3);
}

/* Hot white core, yellow, orange, deep red, then soot. */
float3 fire_ramp(float heat)
{
    float3 c = float3(0.30, 0.25, 0.22);
    c = lerp(c, float3(0.58, 0.16, 0.05), smoothstep(0.08, 0.30, heat));
    c = lerp(c, float3(1.00, 0.42, 0.08), smoothstep(0.25, 0.55, heat));
    c = lerp(c, float3(1.00, 0.78, 0.30), smoothstep(0.50, 0.80, heat));
    c = lerp(c, float3(1.00, 0.97, 0.85), smoothstep(0.78, 1.00, heat));
    return c;
}

float4 main(PixelInput input) : SV_Target
{
    float  kind    = input.color.r * 4.0;
    float  age     = input.color.g;
    float  seed    = input.color.b * 61.0;
    float  opacity = input.color.a;
    float  t       = params.x;
    float2 p       = input.uv * 2.0 - 1.0;          /* -1..1, y down */
    float  r       = length(p);
    float  edge    = saturate((1.0 - r) * 5.0);     /* nothing reaches the quad's edge */

    float3 col;
    float  alpha;
    float  emit;            /* 1 = adds light like fire, 0 = covers like smoke */
    float  halo = 0.0;

    if (kind < 0.5) {
        /* Explosion: a billowing fireball that cools and darkens with age. */
        float n1 = fbm(float3(p * 2.2 + seed, t * 0.9 + seed));
        float n2 = fbm(float3(p * 5.1 - seed, t * 1.7 + seed * 0.5));
        float size = 0.62 + 0.25 * age;
        float d = (size - r) * 1.7 + (n1 - 0.47) * 1.5 + (n2 - 0.47) * 0.4;
        d = saturate(d) * edge;
        float heat = saturate(d * 1.45 - age * 1.0 + (n2 - 0.47) * 0.7 + 0.15);
        col   = fire_ramp(heat);
        /* Cooler, sooty edges are thinner than the hot core. */
        alpha = smoothstep(0.02, 0.35, d) * lerp(0.55, 1.0, smoothstep(0.10, 0.40, heat));
        emit  = smoothstep(0.15, 0.55, heat);
        halo  = exp(-r * r * 2.5) * (1.0 - age) * 0.30 * saturate(1.0 - r);
    } else if (kind < 1.5) {
        /* Flame: licks rising from the base, hottest at the bottom. */
        /* Ragged, flickering tongues: two noise layers rising at different
         * speeds bend and tear the edges, and the tip breaks up and fades. */
        float y  = 1.0 - input.uv.y;                    /* 0 bottom .. 1 top */
        float n1 = fbm(float3(p.x * 2.5 + seed, y * 2.0 - t * 3.5, seed + t * 0.4));
        float n2 = fbm(float3(p.x * 6.0 - seed, y * 5.0 - t * 6.0, seed));
        float width = (1.0 - y) * 0.85 + 0.10;
        float sway  = (n1 - 0.47) * 0.8 * y;
        float d = 1.0 - abs(p.x + sway) / width;
        d = saturate(d * 1.2 + (n1 - 0.47) * 1.4 + (n2 - 0.47) * 0.6)
          * saturate((1.0 - y) * 1.4 + (n1 - 0.47) * 0.8);
        d *= saturate((1.0 - abs(p.x)) * 5.0) * saturate(input.uv.y * 8.0);   /* off the quad's edges */
        float heat = saturate(d * 1.2 - y * 0.6 - age * 0.25 + 0.05);
        col   = fire_ramp(heat);
        alpha = smoothstep(0.03, 0.4, d) * saturate(1.15 - y);
        emit  = 1.0;
        halo  = exp(-r * r * 3.0) * 0.18 * saturate(1.0 - r);
    } else {
        /* Smoke: a soft grey cloud, lighter on top, slowly churning. */
        float n1 = fbm(float3(p * 1.9 + seed, t * 0.35 + seed));
        float n2 = fbm(float3(p * 4.3 - seed, t * 0.6));
        float d = (0.72 - r) * 1.6 + (n1 - 0.47) * 1.7 + (n2 - 0.47) * 0.4;
        d = saturate(d) * edge;
        float shade = 0.34 + 0.22 * saturate(0.5 - p.y * 0.5) + (n2 - 0.47) * 0.35 - age * 0.06;
        col   = shade * float3(1.0, 0.98, 0.95);
        alpha = smoothstep(0.02, 0.55, d) * (kind > 2.5 ? 0.45 : 0.80);
        emit  = 0.0;
    }
    alpha *= opacity;
    halo  *= opacity;

    /* Soft particles: fade where the scene comes close in front. */
    float sceneZ = linear_depth(depthCopy.Load(int3((int2)input.position.xy, 0)));
    float puffZ  = linear_depth(input.position.z);
    float soft   = saturate((sceneZ - puffZ) / params.w + 0.25);
    alpha *= soft;
    halo  *= soft;

    /* Premultiplied: fire covers most of what's behind it and adds a little
     * light on top (so it glows without turning see-through); smoke covers. */
    float3 rgb  = col * alpha + float3(1.0, 0.45, 0.12) * halo;
    float  outA = alpha * (1.0 - 0.3 * emit);
    return float4(rgb, outA);
}
