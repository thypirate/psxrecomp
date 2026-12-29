#ifndef PSX_DITHER_BODY_H
#define PSX_DITHER_BODY_H
#define PSX_DITHER_BODY \
"vec3 psx_dither(vec3 c, vec2 native_pos, vec2 internal_pos, int eligible, int mode, int accurate)\n" \
"{\n" \
"  if (mode == 0 || eligible == 0) return c;\n" \
"  /* eligible 2: the PS1 grid in every mode (an exact pixel copy) */\n" \
"  ivec2 p = (mode == 2 && eligible != 2 ? ivec2(internal_pos) : ivec2(floor(native_pos))) & 3;\n" \
"  const float m[16] = float[16](-4.0,0.0,-3.0,1.0, 2.0,-2.0,3.0,-1.0,\n" \
"                                -3.0,1.0,-4.0,0.0, 3.0,-1.0,2.0,-2.0);\n" \
"  vec3 k = clamp(floor((c * 255.0 + m[p.y * 4 + p.x]) / 8.0), 0.0, 31.0);\n" \
"  return accurate != 0 ? k * (8.0 / 255.0) : k / 31.0;\n" \
"}\n"
#endif
