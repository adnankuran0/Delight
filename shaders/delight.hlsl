cbuffer LightParams : register(b0)
{
    float2 screenSize;
    float2 cursorPos;
    float2 patchOrigin;
    float  patchSize;
    float  radius;
    float  lightHeight;
    float  normalStrength;
    float  diffuseStrength;
    float  specStrength;
    float  roughness;
    float  ambientLevel;
    float  effectOpacity;
    float  invertHeight;
    float3 lightColor;
    float  shadowStrength;
    float  shadowLength;
    float  shadowSoftness;
    float  metallic;
    float  colorBlend;
    float4 ripples[3]; // xy: click position, z: progress, w: ripple scale
    uint rotation;
};

// Duplication exposes the unrotated surface. Only transform desktop reads.
float2 DesktopUV(float2 uv)
{
    if (rotation == 2) return float2(uv.y, 1.0 - uv.x);
    if (rotation == 3) return 1.0 - uv;
    if (rotation == 4) return float2(1.0 - uv.y, uv.x);
    return uv;
}

static const float PI = 3.14159265359;

float3 SRGBToLinear(float3 c)
{
    return pow(max(c, 0.0001), 2.2);
}

float3 LinearToSRGB(float3 c)
{
    return pow(max(c, 0.0), 1.0 / 2.2);
}

float3 SoftHighlightRolloff(float3 x)
{
    // Preserves normal desktop whites verbatim (0..0.92), softly compresses specular peaks above 0.92
    float3 excess = max(x - 0.92, 0.0);
    return min(x, 0.92) + 0.08 * (excess / (excess + 0.08));
}

float DistributionGGX(float ndoth, float r)
{
    float a = r * r;
    float a2 = a * a;
    float denom = (ndoth * ndoth * (a2 - 1.0) + 1.0);
    denom = PI * denom * denom;
    return a2 / max(denom, 0.0001);
}

float GeometrySchlickGGX(float ndotx, float r)
{
    float k = (r + 1.0) * (r + 1.0) / 8.0;
    return ndotx / max(ndotx * (1.0 - k) + k, 0.0001);
}

float GeometrySmith(float ndotv, float ndotl, float r)
{
    return GeometrySchlickGGX(ndotv, r) * GeometrySchlickGGX(ndotl, r);
}

float3 FresnelSchlick(float cosTheta, float3 F0)
{
    return F0 + (1.0 - F0) * pow(max(saturate(1.0 - cosTheta), 0.0001), 5.0);
}

Texture2D    sourceTex   : register(t0); // Pass 1 & 3: desktopTex, Pass 2: tempHeightTex
Texture2D    heightTex   : register(t1); // Pass 3: smoothed RGBA16F (fineH, softH, chromaU, chromaV)
SamplerState linearClamp : register(s0);

struct FullscreenVSOut
{
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};

struct VSOut
{
    float4 pos      : SV_Position;
    float2 pixelPos : TEXCOORD0;
    float2 uv       : TEXCOORD1;
};

FullscreenVSOut VSFullscreen(uint vid : SV_VertexID)
{
    FullscreenVSOut o;
    float2 uv = float2((vid << 1) & 2, vid & 2);
    o.uv  = uv;
    o.pos = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
    return o;
}

Texture2D filteredColor : register(t5);

// Run once per frame on a 1x1 target. Select the most common chromatic
// direction, favoring samples near the pointer over the surrounding desktop.
float4 PSColor(FullscreenVSOut input) : SV_Target
{
    float3 hues[9];
    float weights[9];
    [unroll]
    for (int i = 0; i < 9; ++i)
    {
        float2 offset = float2(i % 3 - 1, i / 3 - 1);
        float2 uv = (cursorPos + 0.5 + offset * 4.0) / screenSize;
        float3 rgb = sourceTex.SampleLevel(linearClamp, DesktopUV(uv), 0).rgb;
        float low = min(rgb.r, min(rgb.g, rgb.b));
        float chroma = max(rgb.r, max(rgb.g, rgb.b)) - low;
        hues[i] = (rgb - low) / max(chroma, 0.001);
        weights[i] = smoothstep(0.055, 0.38, chroma) * exp2(-dot(offset, offset));
    }

    float best = 0.0;
    float3 hue = 0.0;
    [loop]
    for (int j = 0; j < 9; ++j)
    {
        float score = 0.0;
        [unroll]
        for (int k = 0; k < 9; ++k)
        {
            float3 delta = hues[j] - hues[k];
            score += weights[k] * saturate(1.0 - dot(delta, delta));
        }
        if (weights[j] > 0.0 && score > best)
        {
            best = score;
            hue = hues[j];
        }
    }
    float3 target = lerp(lightColor, 0.74 + 0.26 * hue, smoothstep(0.2, 3.0, best));
    if (colorBlend >= 1.0)
        return float4(target, 1.0);
    float3 previous = heightTex.Load(int3(0, 0, 0)).rgb;
    return float4(lerp(previous, target, colorBlend), 1.0);
}

float ExtractSmartHeight(float3 rgb)
{
    float lum = dot(rgb, float3(0.299, 0.587, 0.114));
    // Gentle S-curve keeps flat backgrounds calm while separating UI/text cleanly
    float h = lerp(lum, smoothstep(0.06, 0.94, lum), 0.65);
    // Subtle saturation lift so colored buttons/icons carry gentle volume
    float maxC = max(rgb.r, max(rgb.g, rgb.b));
    float minC = min(rgb.r, min(rgb.g, rgb.b));
    float sat = maxC - minC;
    h = saturate(h + sat * 0.12);
    return (invertHeight > 0.5) ? (1.0 - h) : h;
}

cbuffer WaveStep : register(b1)
{
    float2 waveCenter;
    uint waveStep;
    float wavePadding;
};

Texture2D waveFields[3] : register(t2);
static const float waveSpan = 320.0;

float EdgeHeight(float2 pixel)
{
    return ExtractSmartHeight(sourceTex.SampleLevel(linearClamp, DesktopUV(pixel / screenSize), 0).rgb);
}

// Cache a robust background estimate once per click. A trimmed mean of
// bilinear samples rejects isolated ink and antialiasing without blurring the UI.
float TerrainHeight(float2 p)
{
    float low = 1.0, high = 0.0, sum = 0.0;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            float h = EdgeHeight(p + float2(x, y) * 2.25);
            low = min(low, h);
            high = max(high, h);
            sum += h;
        }
    }
    float mean = (sum - low - high) / 7.0;
    float coverage = (mean - low) / max(high - low, 0.001);
    return lerp(low, high, smoothstep(0.20, 0.80, coverage));
}

// Zero flux across a solid boundary reflects the arriving front locally.
float WaveFlux(float4 center, float4 neighbor)
{
    return (neighbor.r - center.r) * min(center.b, neighbor.b);
}

// Mid-tone icons can contrast strongly with the taskbar without reaching 0.7.
float BarrierConfidence(float h, float base)
{
    float side = smoothstep(0.63, 0.77, h);
    float source = smoothstep(0.63, 0.77, base);
    float contrast = abs(h - base);
    float contour = abs(side - source) * smoothstep(0.04, 0.14, contrast);
    return max(contour, smoothstep(0.22, 0.38, contrast));
}

// RG = displacement and velocity, B = open cell, A = smoothed inward energy fraction.
float4 PSWave(FullscreenVSOut input) : SV_Target
{
    float2 local = (input.uv - 0.5) * waveSpan;
    if (waveStep == 0)
    {
        return float4(TerrainHeight(waveCenter + local), 0, 0, 0);
    }
    if (waveStep == 1)
    {
        float base = heightTex.SampleLevel(linearClamp, float2(0.5, 0.5), 0).r;
        float terrain = heightTex.SampleLevel(linearClamp, input.uv, 0).r;
        // Test the current cell without expanding the obstacle.
        float boundary = BarrierConfidence(terrain, base);
        float permeability = 1.0 - step(0.5, boundary);
        // Clip the source footprint against thin walls before propagation.
        float pulse = 0.0;
        [branch] if (dot(local, local) < 625.0 && permeability > 0.0)
        {
            pulse = exp(-dot(local, local) / 80.0);
            [unroll]
            for (int j = 1; j < 16; ++j)
            {
                float2 uv = 0.5 + (local / waveSpan) * (j / 16.0);
                float h = heightTex.Load(int3(uv * 128.0, 0)).r;
                if (BarrierConfidence(h, base) >= 0.5)
                    pulse = 0.0;
            }
        }
        return float4(pulse * permeability, 0.0, permeability, 0.0);
    }

    int3 p = int3(input.pos.xy, 0);
    float4 state = heightTex.Load(p);
    float4 left = heightTex.Load(p, int2(-1, 0));
    float4 right = heightTex.Load(p, int2(1, 0));
    float4 up = heightTex.Load(p, int2(0, -1));
    float4 down = heightTex.Load(p, int2(0, 1));
    float flux = WaveFlux(state, left) + WaveFlux(state, right)
               + WaveFlux(state, up) + WaveFlux(state, down);
    // A diagonal link must not bypass either adjacent wall.
    float diagonal = WaveFlux(state, heightTex.Load(p, int2(-1, -1))) * min(left.b, up.b)
                   + WaveFlux(state, heightTex.Load(p, int2(1, -1))) * min(right.b, up.b)
                   + WaveFlux(state, heightTex.Load(p, int2(-1, 1))) * min(left.b, down.b)
                   + WaveFlux(state, heightTex.Load(p, int2(1, 1))) * min(right.b, down.b);
    flux = (4.0 * flux + diagonal) / 6.0;
    // Suppress grid-scale ringing without transferring velocity through walls.
    float viscosity = (left.g - state.g) * left.b + (right.g - state.g) * right.b
                    + (up.g - state.g) * up.b + (down.g - state.g) * down.b;
    float velocity = (state.g + 0.36 * flux + 0.035 * viscosity * state.b) * 0.996;
    float displacement = state.r + velocity;
    float absorb = 1.0 - smoothstep(135.0, 160.0, max(abs(local.x), abs(local.y)));
    // Energy flux is proportional to -velocity * gradient. Only amplify
    // motion returning toward the source, never a time-delayed copy.
    float2 gradient = 0.5 * float2(WaveFlux(state, right) - WaveFlux(state, left),
                                   WaveFlux(state, down) - WaveFlux(state, up));
    float2 radial = local * rsqrt(dot(local, local) + 64.0);
    float speed = 0.5 * (velocity + state.g);
    float energy = speed * speed + 0.36 * dot(gradient, gradient);
    float inward = saturate(1.2 * speed * dot(gradient, radial) / (energy + 0.000035));
    float reflection = lerp(state.a, inward, 0.24);
    return float4(displacement * absorb, velocity * absorb, state.b, reflection);
}

// Pass 1: Extract smart perceptual height + opponent chroma + horizontal dual-sigma Gaussian blur
// .r = fine blur height (calm, tactile normals)
// .g = wide blur height (creamy, spike-free soft shadows)
// .b = fine blur chromaU (R - G)
// .a = fine blur chromaV (B - 0.5*(R+G))
float4 PSExtractBlurH(FullscreenVSOut input) : SV_Target
{
    float2 centerPx = patchOrigin + input.uv * patchSize;

    float fineSum = 0.0;
    float uSum    = 0.0;
    float vSum    = 0.0;
    float fineW   = 0.0;
    float softSum = 0.0;
    float softW   = 0.0;

    [unroll]
    for (int k = -6; k <= 6; ++k)
    {
        float fk = float(k);

        float wf = exp(-0.5 * (fk * fk) / (1.7 * 1.7));
        float2 uvFine = (centerPx + float2(fk * 1.0, 0.0)) / screenSize;
        float3 rgbFine = sourceTex.SampleLevel(linearClamp, DesktopUV(uvFine), 0).rgb;
        float hFine = ExtractSmartHeight(rgbFine);
        float cU = rgbFine.r - rgbFine.g;
        float cV = rgbFine.b - 0.5 * (rgbFine.r + rgbFine.g);
        fineSum += hFine * wf;
        uSum    += cU * wf;
        vSum    += cV * wf;
        fineW   += wf;

        float ws = exp(-0.5 * (fk * 1.6) * (fk * 1.6) / (4.5 * 4.5));
        float2 uvSoft = (centerPx + float2(fk * 1.6, 0.0)) / screenSize;
        float hSoft = ExtractSmartHeight(sourceTex.SampleLevel(linearClamp, DesktopUV(uvSoft), 0).rgb);
        softSum += hSoft * ws;
        softW   += ws;
    }

    return float4(fineSum / fineW, softSum / softW, uSum / fineW, vSum / fineW);
}

float WaveDepth(Texture2D field, float2 pixel, float4 click)
{
    [branch] if (click.z >= 1.0)
        return 0.0;
    float2 uv = (pixel - click.xy) / waveSpan + 0.5;
    [branch] if (any(abs(uv - 0.5) >= 0.5))
        return 0.0;
    // Interpolate the two most recent steps for displays faster than 70 Hz.
    float4 state = field.SampleLevel(linearClamp, uv, 0);
    float wave = state.x - state.y * (1.0 - frac(click.z * click.w * 84.0));
    float fade = smoothstep(0.0, 0.075, click.z) * (1.0 - smoothstep(0.53, 1.0, click.z));
    // Smooth the zero crossing without clipping weak reflected crests.
    float crest = max(wave, 0.0);
    float depth = crest * crest / (crest + 0.006) * lerp(1.68, 2.65, state.a);
    return click.w * depth * rsqrt(1.0 + depth * depth / (0.32 * 0.32)) * fade;
}

// Pass 2: Vertical dual-sigma Gaussian blur on tempHeightTex
float4 PSBlurV(FullscreenVSOut input) : SV_Target
{
    float stepFine = 1.0 / patchSize;
    float stepSoft = 1.6 / patchSize;

    float fineSum = 0.0;
    float uSum    = 0.0;
    float vSum    = 0.0;
    float fineW   = 0.0;
    float softSum = 0.0;
    float softW   = 0.0;

    [unroll]
    for (int k = -6; k <= 6; ++k)
    {
        float fk = float(k);

        float wf = exp(-0.5 * (fk * fk) / (1.7 * 1.7));
        float2 uvFine = input.uv + float2(0.0, fk * stepFine);
        float4 tapFine = sourceTex.SampleLevel(linearClamp, uvFine, 0);
        fineSum += tapFine.r * wf;
        uSum    += tapFine.b * wf;
        vSum    += tapFine.a * wf;
        fineW   += wf;

        float ws = exp(-0.5 * (fk * 1.6) * (fk * 1.6) / (4.5 * 4.5));
        float2 uvSoft = input.uv + float2(0.0, fk * stepSoft);
        softSum += sourceTex.SampleLevel(linearClamp, uvSoft, 0).g * ws;
        softW   += ws;
    }

    float2 heights = float2(fineSum / fineW, softSum / softW);
    float2 pixel = patchOrigin + input.uv * patchSize;
    float depression = WaveDepth(waveFields[0], pixel, ripples[0])
             + WaveDepth(waveFields[1], pixel, ripples[1])
             + WaveDepth(waveFields[2], pixel, ripples[2]);
    // Limit excessive slopes where multiple clicks overlap.
    heights -= depression * rsqrt(1.0 + 2.0 * depression * depression);
    return float4(heights, uSum / fineW, vSum / fineW);
}

VSOut VSMain(uint vid : SV_VertexID)
{
    float2 corner = float2((vid & 1) ? 1.0 : -1.0, (vid & 2) ? 1.0 : -1.0);
    float2 pixelPos = cursorPos + corner * radius;

    float2 ndc;
    ndc.x = (pixelPos.x / screenSize.x) * 2.0 - 1.0;
    ndc.y = 1.0 - (pixelPos.y / screenSize.y) * 2.0;

    VSOut o;
    o.pos      = float4(ndc, 0.0, 1.0);
    o.pixelPos = pixelPos;
    o.uv       = pixelPos / screenSize;
    return o;
}

float2 ScharrGradChroma(float2 patchUV, float2 stepPatchUV)
{
    float4 tl = heightTex.SampleLevel(linearClamp, patchUV + float2(-stepPatchUV.x, -stepPatchUV.y), 0);
    float4 t  = heightTex.SampleLevel(linearClamp, patchUV + float2( 0.0,          -stepPatchUV.y), 0);
    float4 tr = heightTex.SampleLevel(linearClamp, patchUV + float2( stepPatchUV.x, -stepPatchUV.y), 0);

    float4 l  = heightTex.SampleLevel(linearClamp, patchUV + float2(-stepPatchUV.x,  0.0), 0);
    float4 r  = heightTex.SampleLevel(linearClamp, patchUV + float2( stepPatchUV.x,  0.0), 0);

    float4 bl = heightTex.SampleLevel(linearClamp, patchUV + float2(-stepPatchUV.x,  stepPatchUV.y), 0);
    float4 b  = heightTex.SampleLevel(linearClamp, patchUV + float2( 0.0,           stepPatchUV.y), 0);
    float4 br = heightTex.SampleLevel(linearClamp, patchUV + float2( stepPatchUV.x,  stepPatchUV.y), 0);

    float2 gradH = float2(
        (3.0 * tr.r + 10.0 * r.r + 3.0 * br.r - 3.0 * tl.r - 10.0 * l.r - 3.0 * bl.r) / 32.0,
        (3.0 * bl.r + 10.0 * b.r + 3.0 * br.r - 3.0 * tl.r - 10.0 * t.r - 3.0 * tr.r) / 32.0
    );
    float2 gradU = float2(
        (3.0 * tr.b + 10.0 * r.b + 3.0 * br.b - 3.0 * tl.b - 10.0 * l.b - 3.0 * bl.b) / 32.0,
        (3.0 * bl.b + 10.0 * b.b + 3.0 * br.b - 3.0 * tl.b - 10.0 * t.b - 3.0 * tr.b) / 32.0
    );
    float2 gradV = float2(
        (3.0 * tr.a + 10.0 * r.a + 3.0 * br.a - 3.0 * tl.a - 10.0 * l.a - 3.0 * bl.a) / 32.0,
        (3.0 * bl.a + 10.0 * b.a + 3.0 * br.a - 3.0 * tl.a - 10.0 * t.a - 3.0 * tr.a) / 32.0
    );

    float2 refDir = (dot(gradH, gradH) > 0.00001) ? gradH : gradU;
    float signU = (dot(gradU, refDir) >= 0.0) ? 1.0 : -1.0;
    float signV = (dot(gradV, refDir) >= 0.0) ? 1.0 : -1.0;
    return gradH + gradU * (signU * 0.35) + gradV * (signV * 0.30);
}

// Soft averaged horizon/drop shadow driven by the wide-blurred heightmap (.g)
// Completely decoupled from normalStrength so low relief still casts rich soft shadows
float ComputeSoftShadow(float2 patchUV, float2 pixelPos)
{
    if (shadowStrength <= 0.001)
    {
        return 1.0;
    }

    float2 toLight = cursorPos - pixelPos;
    float horizDist = length(toLight);
    if (horizDist < 2.0)
    {
        return 1.0;
    }

    float2 dir2D = toLight / horizDist;
    float zScale = saturate(220.0 / max(lightHeight, 60.0));
    float distRatio = saturate(horizDist / max(radius * 0.65, 1.0));
    float marchDist = min(horizDist, shadowLength * (0.25 + 0.75 * distRatio) * (0.65 + 0.55 * zScale));

    float h0 = heightTex.SampleLevel(linearClamp, patchUV, 0).g;
    float liftSlope = (0.22 + 0.16 * (lightHeight / 260.0)) * shadowSoftness;

    // Deterministic Interleaved Gradient Noise jitter eliminates banding without flicker
    float jitter = frac(52.9829189 * frac(dot(pixelPos, float2(0.06711056, 0.00583715))));

    const int NUM_STEPS = 16;
    float occSum = 0.0;
    float weightSum = 0.0;

    [unroll]
    for (int i = 1; i <= NUM_STEPS; ++i)
    {
        float u = (float(i) - 0.5 + jitter) / float(NUM_STEPS);
        float d = u * marchDist;
        float2 samplePatchUV = patchUV + (dir2D * d) / patchSize;
        float hSample = heightTex.SampleLevel(linearClamp, samplePatchUV, 0).g;

        float occ = smoothstep(0.035, 0.30, hSample - (h0 + u * liftSlope));
        float w = 1.0 - u * 0.65;
        occSum    += occ * w;
        weightSum += w;
    }

    float avgOcc = occSum / max(weightSum, 0.0001);
    float softOcc = 1.0 - exp(-avgOcc * 3.0);
    float centerFade = smoothstep(4.0, 26.0, horizDist);

    return 1.0 - softOcc * centerFade * shadowStrength;
}

float4 PSMain(VSOut input) : SV_Target
{
    float2 delta = input.pixelPos - cursorPos;
    float dist = length(delta);
    if (dist >= radius)
    {
        discard;
    }

    float2 patchUV = (input.pixelPos - patchOrigin) / patchSize;
    float2 stepPatch = float2(1.5 / patchSize, 1.5 / patchSize);
    float2 grad = ScharrGradChroma(patchUV, stepPatch);
    float2 hDual = heightTex.SampleLevel(linearClamp, patchUV, 0).rg;
    float hFine = hDual.r;
    float hSoft = hDual.g;

    float3 baseColor = sourceTex.SampleLevel(linearClamp, DesktopUV(input.uv), 0).rgb;
    float3 albedo = SRGBToLinear(baseColor);
    float sat = max(baseColor.r, max(baseColor.g, baseColor.b)) - min(baseColor.r, min(baseColor.g, baseColor.b));

    float3 N = normalize(float3(-grad.x * normalStrength, -grad.y * normalStrength, 1.0));

    float pixelZ = hFine * 26.0;
    float zDelta = max(lightHeight - pixelZ, 30.0);
    float3 Lvec = float3(cursorPos.x - input.pixelPos.x, cursorPos.y - input.pixelPos.y, zDelta);
    float lightDist = length(Lvec);
    float3 L = Lvec / lightDist;
    float3 V = float3(0.0, 0.0, 1.0);
    float3 H = normalize(L + V);

    float t = saturate(1.0 - dist / radius);
    float radialMask = t * t * (3.0 - 2.0 * t);

    // Normalized 3D inverse-square falloff keeps center comfortable and natural
    float atten3D = (lightHeight * lightHeight) / max(lightDist * lightDist, 1.0);
    float lightAtten = atten3D * radialMask;

    // Edge-adaptive roughness: calm satin on flat backgrounds, crisp sheen on UI edges
    float edgeFactor = saturate(length(grad) * 7.0 + sat * 0.40);
    float localRoughness = clamp(lerp(min(roughness + 0.32, 0.78), roughness, edgeFactor), 0.14, 0.85);

    // Free cavity ambient occlusion from existing dual-scale heightmap
    float cavity = saturate((hSoft - hFine) * 2.6);
    float ao = lerp(1.0, 1.0 - cavity * 0.28, radialMask);

    // Cook-Torrance GGX PBR BRDF
    float ndotl = max(dot(N, L), 0.0);
    float ndotv = max(dot(N, V), 0.001);
    float ndoth = max(dot(N, H), 0.0);
    float vdoth = max(dot(V, H), 0.0);

    float3 F0 = lerp(float3(0.04, 0.04, 0.04), albedo, metallic);
    float D = DistributionGGX(ndoth, localRoughness);
    float G = GeometrySmith(ndotv, ndotl, localRoughness);
    float3 F = FresnelSchlick(vdoth, F0);
    float3 specular = (D * G * F) / max(4.0 * ndotv * ndotl, 0.001);

    float3 kD = (1.0 - F) * (1.0 - metallic);
    float3 directDiffuse = kD * albedo * ndotl;

    // Dual-tone studio fill: cool soft shadow fill + warm key light
    float shadowVis = ComputeSoftShadow(patchUV, input.pixelPos);
    float shadowFactor = lerp(1.0, shadowVis, radialMask);
    float ambientShadow = lerp(0.56, 1.0, shadowFactor);
    float3 coolFill = lerp(float3(0.91, 0.96, 1.04), float3(1.0, 1.0, 1.0), shadowFactor);
    float3 tint = colorBlend < 0.0 ? lightColor : filteredColor.Load(int3(0, 0, 0)).rgb;
    float3 keyLightLinear = SRGBToLinear(tint);

    float3 ambientTerm = albedo * ambientLevel * ambientShadow * ao * coolFill;
    float3 directTerm = (directDiffuse * diffuseStrength + specular * specStrength * ndotl) *
                        keyLightLinear * lightAtten * shadowVis;

    float3 litSRGB = LinearToSRGB(SoftHighlightRolloff(ambientTerm + directTerm));

    // Premultiplied alpha for DirectComposition
    float alpha = radialMask * effectOpacity;
    return float4(litSRGB * alpha, alpha);
}
