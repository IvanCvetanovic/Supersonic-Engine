#version 450

// The composite with the finishing a scene may ask for (card S21 B1; RenderSettings): a tone-map operator, the exact sRGB transfer, chromatic
// aberration, a parametric grade (HK6 stage A), a vignette, film grain and dithering. It runs only when NeedsFinishing (renderer/PostPlan.hpp) says the scene asks for one of them; otherwise
// bloom_composite.frag runs, which is not edited, so a scene that asks for nothing is drawn exactly as it was.
//
// The arithmetic's CPU twin is renderer/CompositeMath.hpp (CompositeFx and what it calls), and tests/test_gpupass.cpp holds the two together. The order is:
// aberration, plus bloom, exposure, operator (LinearHdr only), transfer (LinearHdr and LinearNoToneMap), grade, vignette, grain, dither, 5/6/5.

layout(location = 0) in vec2 fragUV;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D sceneColor;
layout(set = 0, binding = 1) uniform sampler2D bloomColor;

layout(push_constant) uniform Params {
    vec4 value;    // as bloom_composite.frag reads it: x bloom intensity, y exposure, z encoding, w 1 to quantise to 5/6/5
    vec4 effects;  // x operator (RenderSettings::ToneMap: 0 Reinhard, 1 Aces, 2 KhronosNeutral, 3 AgX), y transfer (OutputTransfer: 0 the 2.2 power,
                   // 1 sRGB), z aberration in pixels at a corner, w 1 to dither
    vec4 finish;   // x vignette strength, y vignette softness, z grain strength, w the grain's seed (a whole number below 2^24)
    vec4 lift;     // the grade (BloomPass::GradeValue): xyz lift, w saturation
    vec4 gamma;    // xyz gamma; w spare
    vec4 gain;     // xyz gain; w spare
} params;

// Chromatic aberration: red from one side of the pixel and blue from the other, away from the middle, z pixels apart from green at a corner. The same
// offset is used for the scene and for the bloom.
vec3 sampleSplit(sampler2D image) {
    if (params.effects.z <= 0.0) return texture(image, fragUV).rgb;
    vec2 offset = (fragUV - vec2(0.5)) * (2.0 * params.effects.z / length(vec2(textureSize(sceneColor, 0))));
    return vec3(texture(image, fragUV + offset).r, texture(image, fragUV).g, texture(image, fragUV - offset).b);
}

// ACES filmic, Krzysztof Narkowicz's fit, as third_party/tonemapping/bgfx-shaderlib.sh has it (toAcesFilmic).
vec3 aces(vec3 x) {
    return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}

// Khronos PBR Neutral, third_party/tonemapping/pbrNeutral.glsl.
vec3 khronosNeutral(vec3 color) {
    const float startCompression = 0.8 - 0.04;
    const float desaturation = 0.15;

    float x = min(color.r, min(color.g, color.b));
    float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
    color -= offset;

    float peak = max(color.r, max(color.g, color.b));
    if (peak < startCompression) return color;

    const float d = 1.0 - startCompression;
    float newPeak = 1.0 - d * d / (peak + d - startCompression);
    color *= newPeak / peak;

    float g = 1.0 - 1.0 / (desaturation * (peak - newPeak) + 1.0);
    return mix(color, newPeak * vec3(1.0, 1.0, 1.0), g);
}

// AgX, third_party/tonemapping/three-tonemapping_pars_fragment.glsl.js (AgXToneMapping, after Filament's, after Blender's). Its exposure factor is
// this chain's exposure, already applied.
vec3 agxContrast(vec3 x) {
    vec3 x2 = x * x;
    vec3 x4 = x2 * x2;
    return 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 - 6.868 * x2 * x + 0.4298 * x2 + 0.1191 * x - 0.00232;
}

vec3 agx(vec3 color) {
    const mat3 rec709ToRec2020 = mat3(vec3(0.6274, 0.0691, 0.0164), vec3(0.3293, 0.9195, 0.0880), vec3(0.0433, 0.0113, 0.8956));
    const mat3 rec2020ToRec709 = mat3(vec3(1.6605, -0.1246, -0.0182), vec3(-0.5876, 1.1329, -0.1006), vec3(-0.0728, -0.0083, 1.1187));
    const mat3 inset = mat3(vec3(0.856627153315983, 0.137318972929847, 0.11189821299995),
                            vec3(0.0951212405381588, 0.761241990602591, 0.0767994186031903),
                            vec3(0.0482516061458583, 0.101439036467562, 0.811302368396859));
    const mat3 outset = mat3(vec3(1.1271005818144368, -0.1413297634984383, -0.14132976349843826),
                             vec3(-0.11060664309660323, 1.157823702216272, -0.11060664309660294),
                             vec3(-0.016493938717834573, -0.016493938717834257, 1.2519364065950405));
    const float minEv = -12.47393;
    const float maxEv = 4.026069;

    color = inset * (rec709ToRec2020 * color);
    color = log2(max(color, vec3(1e-10)));
    color = clamp((color - minEv) / (maxEv - minEv), 0.0, 1.0);
    color = agxContrast(color);
    color = pow(max(vec3(0.0), outset * color), vec3(2.2));
    return clamp(rec2020ToRec709 * color, 0.0, 1.0);
}

vec3 toneMapped(vec3 color) {
    color = max(color, vec3(0.0));
    if (params.effects.x < 0.5) return color / (color + vec3(1.0));
    if (params.effects.x < 1.5) return aces(color);
    if (params.effects.x < 2.5) return khronosNeutral(color);
    return agx(color);
}

// The 2.2 power bloom_composite.frag uses, or the exact transfer of IEC 61966-2-1.
vec3 encoded(vec3 linear) {
    if (params.effects.y < 0.5) return pow(linear, vec3(1.0 / 2.2));
    vec3 high = 1.055 * pow(linear, vec3(1.0 / 2.4)) - 0.055;
    vec3 low = 12.92 * linear;
    return mix(high, low, lessThanEqual(linear, vec3(0.0031308)));
}

// The parametric grade of a display value (RenderSettings::Grade, CompositeMath::ApplyGrade): per channel pow(max(gain * (c + lift * (1 - c)), 0),
// 1 / gamma), then mix(luma, c, saturation) with Rec. 709 luma, held to [0, 1].
vec3 graded(vec3 color) {
    vec3 c = max(params.gain.rgb * (color + params.lift.rgb * (vec3(1.0) - color)), vec3(0.0));
    c = pow(c, vec3(1.0) / max(params.gamma.rgb, vec3(1e-3)));
    float luma = dot(c, vec3(0.2126, 0.7152, 0.0722));
    return clamp(mix(vec3(luma), c, params.lift.a), vec3(0.0), vec3(1.0));
}

// Film grain's noise for a pixel: unsigned integer arithmetic only, so every GPU and the CPU twin make the same bits.
uint grainHash(uint x, uint y, uint seed) {
    uint h = (x * 0x8DA6B343u) ^ (y * 0xD8163841u) ^ (seed * 0xCB1AB31Fu) ^ 0x27D4EB2Fu;
    h ^= h >> 16;
    h *= 0x7FEB352Du;
    h ^= h >> 15;
    h *= 0x846CA68Bu;
    h ^= h >> 16;
    return h;
}

// The 4x4 Bayer matrix, row by row.
const float kBayer[16] = float[16](0.0, 8.0, 2.0, 10.0, 12.0, 4.0, 14.0, 6.0, 3.0, 11.0, 1.0, 9.0, 15.0, 7.0, 13.0, 5.0);

void main() {
    vec3 scene = sampleSplit(sceneColor);
    vec3 bloom = sampleSplit(bloomColor);
    float exposure = max(params.value.y, 0.0001);

    vec3 color = (scene + bloom * params.value.x) * exposure;

    if (params.value.z < 0.5) {
        color = encoded(toneMapped(color));
    } else if (params.value.z < 1.5) {
        color = encoded(clamp(color, 0.0, 1.0));
    } else {
        // DisplayEncoded: the scene holds display values, and as in bloom_composite.frag there is no bloom, operator or transfer.
        color = clamp(scene * exposure, 0.0, 1.0);
    }

    // The grade, only when it is not the identity: pow(c, 1) need not give c back to the last bit on every GPU.
    if (params.lift != vec4(0.0, 0.0, 0.0, 1.0) || params.gamma.rgb != vec3(1.0) || params.gain.rgb != vec3(1.0)) {
        color = graded(color);
    }

    // The vignette: 1 - strength * smoothstep(1 - softness, 1, r), r being 1 at a corner. A softness below 0.0001 is taken as that, because
    // smoothstep with equal edges is undefined.
    float radius = length(fragUV - vec2(0.5)) / length(vec2(0.5));
    float softness = max(params.finish.y, 0.0001);
    color *= 1.0 - params.finish.x * smoothstep(1.0 - softness, 1.0, radius);

    uvec2 pixel = uvec2(gl_FragCoord.xy);
    if (params.finish.z > 0.0) {
        uint h = grainHash(pixel.x, pixel.y, uint(params.finish.w));
        color += vec3(params.finish.z * (float(h >> 8) / 8388608.0 - 1.0));
    }

    // Dithering: under half a step of 8 bits either way, before the store. The C++ side never asks for it with 5/6/5.
    if (params.effects.w > 0.5) {
        float level = kBayer[(pixel.y % 4u) * 4u + (pixel.x % 4u)];
        color += vec3(((level + 0.5) / 16.0 - 0.5) / 255.0);
    }

    color = clamp(color, 0.0, 1.0);

    if (params.value.w > 0.5) {
        // As bloom_composite.frag quantises.
        const vec3 levels = vec3(31.0, 63.0, 31.0);
        color = floor(floor(color * levels + 0.5) * 255.0 / levels + 0.5) / 255.0;
    }

    outColor = vec4(color, 1.0);
}
