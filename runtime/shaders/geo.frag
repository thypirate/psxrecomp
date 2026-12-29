#version 450
#extension GL_GOOGLE_include_directive : require
#include "shared/psx_dither.glsl"
/* Untextured fragment: emit the interpolated vertex colour. Mask bit (alpha)
 * is carried so the stencil-mirror pass reads it; for opaque draws alpha=1. */
layout(location = 0) noperspective in vec4 v_col;
layout(location = 1) noperspective in vec2 v_npos;
layout(location = 2) flat in int v_dith;
layout(location = 0) out vec4 o_col;
void main() {
    o_col = v_col;
    o_col.rgb = psx_dither(o_col.rgb, v_npos, gl_FragCoord.xy, 1, v_dith, 0);
}
