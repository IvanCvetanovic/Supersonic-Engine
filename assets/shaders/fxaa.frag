#version 450

// FXAA: anti-aliasing of the finished picture (card S21 B2; RenderSettings::fxaa), on a single-sampled target only. Written from the published
// algorithm (T. Lottes, "FXAA", NVIDIA, 2009): where the luma around a pixel shows an edge, the direction of the edge is found, its two ends are
// searched for, and the pixel is blended towards the other side of the edge by how near it lies to an end; a pixel that stands out from all of its
// neighbours is blended too. A pixel with no edge around it is copied texel for texel, so flat areas keep their values to the bit.
//
// The input is the composite's encoded picture, so the lumas are those of display values. When this pass runs it does the 5/6/5 quantise that the
// composite would otherwise do, because it is the last one before the store (renderer/BloomPass).

layout(location = 0) in vec2 fragUV;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D image;

layout(push_constant) uniform Params {
    vec4 value;   // xy one texel in UV, z 1 to quantise to 5/6/5
} params;

const float kContrast = 0.125;       // the contrast, as a share of the brightest luma around, below which nothing is done
const float kContrastFloor = 0.0312; // and the least contrast that counts at all, so dark areas are left alone
const float kSinglePixel = 0.75;     // how much of the blend for a pixel that stands alone is applied
const float kSteps[10] = float[10](1.0, 1.0, 1.0, 1.0, 1.0, 1.5, 2.0, 2.0, 4.0, 8.0);   // texels walked along an edge, step by step

float lumaOf(vec3 color) { return dot(color, vec3(0.299, 0.587, 0.114)); }

float lumaAt(vec2 uv) { return lumaOf(textureLod(image, uv, 0.0).rgb); }

vec3 antialiased(vec2 texel) {
    vec3 centre = texelFetch(image, ivec2(gl_FragCoord.xy), 0).rgb;
    float m = lumaOf(centre);
    float n = lumaAt(fragUV + vec2(0.0, -texel.y));
    float s = lumaAt(fragUV + vec2(0.0, texel.y));
    float w = lumaAt(fragUV + vec2(-texel.x, 0.0));
    float e = lumaAt(fragUV + vec2(texel.x, 0.0));
    float highest = max(m, max(max(n, s), max(w, e)));
    float lowest = min(m, min(min(n, s), min(w, e)));
    float range = highest - lowest;
    if (range < max(kContrastFloor, highest * kContrast)) return centre;

    float nw = lumaAt(fragUV + vec2(-texel.x, -texel.y));
    float ne = lumaAt(fragUV + vec2(texel.x, -texel.y));
    float sw = lumaAt(fragUV + vec2(-texel.x, texel.y));
    float se = lumaAt(fragUV + vec2(texel.x, texel.y));

    // Which way the edge runs: the second differences across it, along columns and along rows.
    float horizontal = abs(nw + sw - 2.0 * w) + 2.0 * abs(n + s - 2.0 * m) + abs(ne + se - 2.0 * e);
    float vertical = abs(nw + ne - 2.0 * n) + 2.0 * abs(w + e - 2.0 * m) + abs(sw + se - 2.0 * s);
    bool isHorizontal = horizontal >= vertical;

    // The side of the pixel the edge is on: the neighbour across it that differs more.
    float before = isHorizontal ? n : w;
    float after = isHorizontal ? s : e;
    bool onBefore = abs(before - m) >= abs(after - m);
    float across = isHorizontal ? texel.y : texel.x;
    if (onBefore) across = -across;
    float edgeLuma = 0.5 * (m + (onBefore ? before : after));
    float enough = 0.25 * max(abs(before - m), abs(after - m));

    // Walk both ways along the line between the two pixels until the luma there leaves the edge's.
    vec2 start = fragUV;
    if (isHorizontal) start.y += 0.5 * across;
    else start.x += 0.5 * across;
    vec2 along = isHorizontal ? vec2(texel.x, 0.0) : vec2(0.0, texel.y);
    vec2 back = start - along * kSteps[0];
    vec2 ahead = start + along * kSteps[0];
    float backLuma = lumaAt(back) - edgeLuma;
    float aheadLuma = lumaAt(ahead) - edgeLuma;
    bool backDone = abs(backLuma) >= enough;
    bool aheadDone = abs(aheadLuma) >= enough;
    for (int i = 1; i < 10 && !(backDone && aheadDone); ++i) {
        if (!backDone) {
            back -= along * kSteps[i];
            backLuma = lumaAt(back) - edgeLuma;
            backDone = abs(backLuma) >= enough;
        }
        if (!aheadDone) {
            ahead += along * kSteps[i];
            aheadLuma = lumaAt(ahead) - edgeLuma;
            aheadDone = abs(aheadLuma) >= enough;
        }
    }
    float toBack = isHorizontal ? fragUV.x - back.x : fragUV.y - back.y;
    float toAhead = isHorizontal ? ahead.x - fragUV.x : ahead.y - fragUV.y;
    float nearest = min(toBack, toAhead);
    float span = toBack + toAhead;

    // The nearer end moves the pixel only if the edge turns there to the other side of the pixel's own luma.
    bool centreBelow = m - edgeLuma < 0.0;
    bool endBelow = (toBack < toAhead ? backLuma : aheadLuma) < 0.0;
    float offset = endBelow != centreBelow ? 0.5 - nearest / span : 0.0;

    // A pixel that stands out from its eight neighbours is blended whatever the ends say.
    float average = (2.0 * (n + s + w + e) + nw + ne + sw + se) / 12.0;
    float alone = clamp(abs(average - m) / range, 0.0, 1.0);
    alone = alone * alone * (3.0 - 2.0 * alone);
    offset = max(offset, alone * alone * kSinglePixel);

    vec2 uv = fragUV;
    if (isHorizontal) uv.y += offset * across;
    else uv.x += offset * across;
    return textureLod(image, uv, 0.0).rgb;
}

void main() {
    vec3 color = antialiased(params.value.xy);
    if (params.value.z > 0.5) {
        // As bloom_composite.frag quantises.
        const vec3 levels = vec3(31.0, 63.0, 31.0);
        color = floor(floor(color * levels + 0.5) * 255.0 / levels + 0.5) / 255.0;
    }
    outColor = vec4(color, 1.0);
}
