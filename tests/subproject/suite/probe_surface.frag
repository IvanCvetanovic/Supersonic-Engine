#version 450
#extension GL_GOOGLE_include_directive : require
// A game's surface shader, as small as one can be, built by the subproject probe (HK9).
#include "surface_interface.glsl"

void main() {
    outColor = vec4(SurfaceFog(SURFACE_PARAM0.rgb, fragWorldPos), SURFACE_PARAM0.a);
}
