# Tone-map operator sources

The sources `assets/shaders/bloom_composite_fx.frag` and `src/renderer/CompositeMath.hpp` take their tone-map operators from, copied as they were
fetched on 26 December 2026, with each project's licence. Nothing here is compiled. A change to a constant in the shader or the twin starts from the
file named here.

| File | Copied from | Licence | What is used |
|---|---|---|---|
| `pbrNeutral.glsl` | https://raw.githubusercontent.com/KhronosGroup/ToneMapping/main/PBR_Neutral/pbrNeutral.glsl | `Khronos-LICENSE.md` (Apache-2.0) | `PBRNeutralToneMapping`, the `KhronosNeutral` operator |
| `three-tonemapping_pars_fragment.glsl.js` | https://raw.githubusercontent.com/mrdoob/three.js/dev/src/renderers/shaders/ShaderChunk/tonemapping_pars_fragment.glsl.js | `three-LICENSE` (MIT) | `AgXToneMapping`, its two colour-space matrices and `agxDefaultContrastApprox`, the `AgX` operator (three.js takes it from Filament, which takes it from Blender) |
| `bgfx-shaderlib.sh` | https://raw.githubusercontent.com/bkaradzic/bgfx/master/examples/common/shaderlib.sh | `bgfx-LICENSE` (BSD-2-Clause) | `toAcesFilmic`, Krzysztof Narkowicz's fit of the ACES filmic curve, the `Aces` operator |

Narkowicz's own write-up, which `toAcesFilmic` cites, was not reachable from where these were fetched; the constants are bgfx's copy of them.
