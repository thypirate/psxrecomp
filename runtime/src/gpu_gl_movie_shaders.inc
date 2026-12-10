/* OpenGL movie reconstruction. The upload stages and the VRAM pack continue to
 * use the unfiltered data. Both movie paths share these two spatial passes. */
static const char *FMV_CLEAN_FS =
    "#version 330\n"
    "uniform sampler2D u_source;\n"
    "uniform ivec4 u_bounds;\n"
    "out vec4 frag;\n"
    "const vec3 y601 = vec3(0.299, 0.587, 0.114);\n"
    "vec3 rgb(ivec2 p) { return texelFetch(u_source, clamp(p, u_bounds.xy, u_bounds.zw), 0).rgb; }\n"
    "vec2 chroma(vec3 c, float y) { return vec2((c.b-y)/1.772, (c.r-y)/1.402); }\n"
    /* Filter the two edge-adjacent pixels only on the aligned 8x8 grid.
     * Reject hard steps, texture beside the boundary and linear ramps. */
    "float deblock(ivec2 p, ivec2 d, float y) {\n"
    "  ivec2 q = p + d;\n"
    "  if (any(lessThan(q,u_bounds.xy)) || any(greaterThan(q,u_bounds.zw))) return 0.0;\n"
    "  vec3 c = rgb(q);\n"
    "  float z = dot(c,y601), stepY = z-y;\n"
    "  float a = y-dot(rgb(p-d),y601), b = dot(rgb(q+d),y601)-z;\n"
    "  float detail = max(abs(a),abs(b));\n"
    "  float block = smoothstep(0.002,0.015,abs(stepY)-detail);\n"
    "  vec3 dc = abs(c-rgb(p));\n"
    "  float hard = max(dc.r,max(dc.g,dc.b));\n"
    "  return 0.40 * stepY * block * (1.0-smoothstep(0.045,0.115,hard));\n"
    "}\n"
    /* Rebuild a center-sited 4:2:0 color plane from the decoded 2x2 cells.
     * RGB clipping and 5-bit quantization can make the four inferred chroma
     * values differ. Favor similar luma and softly prefer unclipped pixels. */
    "vec2 rebuild(ivec2 p, ivec2 phase, float y, vec3 c) {\n"
    "  ivec2 cell = p-(phase&1);\n"
    "  ivec2 dir = (phase&1)*2-1;\n"
    "  vec2 base = chroma(c,y);\n"
    "  vec2 sum = 0.002*base;\n"
    "  float total = 0.002;\n"
    "  for (int j=0; j<2; ++j) for (int i=0; i<2; ++i) {\n"
    "    ivec2 a = cell+2*ivec2(i,j)*dir;\n"
    "    float w = (i==0 ? 0.75 : 0.25)*(j==0 ? 0.75 : 0.25);\n"
    "    for (int k=0; k<4; ++k) {\n"
    "      vec3 s = rgb(a+ivec2(k&1,k>>1));\n"
    "      float l = dot(s,y601);\n"
    "      float guide = 1.0-smoothstep(0.018,0.12,abs(l-y));\n"
    "      vec2 uv = chroma(s,l);\n"
    "      float edge = 1.0-0.8*smoothstep(0.035,0.16,length(uv-base));\n"
    "      float room = min(min(s.r,min(s.g,s.b)),1.0-max(s.r,max(s.g,s.b)));\n"
    "      float weight = w*guide*edge*mix(0.5,1.0,smoothstep(0.0,0.06,room));\n"
    "      sum += weight*uv; total += weight;\n"
    "    }\n"
    "  }\n"
    "  return sum/total;\n"
    "}\n"
    "void main() {\n"
    "  ivec2 p = ivec2(gl_FragCoord.xy);\n"
    "  ivec2 phase = p-u_bounds.xy;\n"
    "  vec3 c = rgb(p);\n"
    "  float y = dot(c,y601);\n"
    "  vec2 cc = rebuild(p,phase,y,c);\n"
    "  ivec2 grid = phase&7;\n"
    "  float delta = 0.0;\n"
    "  if (grid.x==0 || grid.x==7) delta += deblock(p,ivec2(grid.x==0 ? -1 : 1,0),y);\n"
    "  if (grid.y==0 || grid.y==7) delta += deblock(p,ivec2(0,grid.y==0 ? -1 : 1),y);\n"
    "  y += clamp(delta,-0.024,0.024);\n"
    "  vec3 outRgb = clamp(vec3(y+1.402*cc.y,y-0.344136*cc.x-0.714136*cc.y,y+1.772*cc.x),0.0,1.0);\n"
    "  frag = vec4(outRgb,dot(outRgb,y601));\n"
    "}\n";

static const char *FMV_SCALE_FS =
    "#version 330\n"
    "uniform sampler2D u_source;\n"
    "uniform ivec4 u_bounds;\n"
    "out vec4 frag;\n"
    "vec4 tx(ivec2 p) { return texelFetch(u_source,clamp(p,u_bounds.xy,u_bounds.zw),0); }\n"
    "void main() {\n"
    /* The present quad places the first source center 1/4 of a native texel
     * from the intermediate origin. Keep its phase on the finer 4x grid. */
    "  vec2 p = (gl_FragCoord.xy-1.0)*0.25;\n"
    "  ivec2 q = ivec2(floor(p));\n"
    "  vec2 f = fract(p);\n"
    "  vec4 a=tx(q), b=tx(q+ivec2(1,0)), c=tx(q+ivec2(0,1)), d=tx(q+1);\n"
    /* Two triangular reconstructions across the pixel quad. Weight toward
     * the lower-contrast diagonal. Continuous weights avoid direction flips
     * on small frame-to-frame changes. */
    "  float ad = abs(a.a-d.a), bc = abs(b.a-c.a);\n"
    "  float dir = smoothstep(-0.15,0.15,bc-ad);\n"
    "  vec4 crossAD = mix(a,d,min(f.x,f.y)) + max(f.x-f.y,0.0)*(b-a) + max(f.y-f.x,0.0)*(c-a);\n"
    "  vec4 crossBC = a + f.x*(b-a) + f.y*(c-a) + max(f.x+f.y-1.0,0.0)*(a+d-b-c);\n"
    "  vec4 base = mix(mix(a,b,f.x),mix(c,d,f.x),f.y);\n"
    "  vec4 edge = mix(base,mix(crossBC,crossAD,dir),smoothstep(0.02,0.16,abs(bc-ad)));\n"
    /* Sharpen only resolved contrast, and limit the result to the source
     * neighborhood's luma and color ranges to suppress halos. */
    "  vec4 lo = min(min(a,b),min(c,d)), hi = max(max(a,b),max(c,d));\n"
    "  float contrast = hi.a-lo.a;\n"
    "  float sharp = 0.35*smoothstep(0.025,0.16,contrast);\n"
    "  float y = clamp(edge.a + sharp*(edge.a-(lo.a+hi.a)*0.5),lo.a,hi.a);\n"
    /* A small bilinear contribution to chroma damps steps on saturated
     * diagonals. Keep the directional reconstruction and sharpening in luma. */
    "  vec4 color = mix(base,edge,0.75);\n"
    "  frag = vec4(clamp(color.rgb+vec3(y-color.a),lo.rgb,hi.rgb),1.0);\n"
    "}\n";

/* Keep the original 1555 sample at the exact coordinates PACK_FS reads.
 * RGB elsewhere comes from the enhanced picture. Alpha and stencil are
 * already installed by the normal upload and must survive the redraw. */
static const char *FMV_COMPOSE_FS =
    "#version 330\n"
    "uniform sampler2D u_movie;\n"
    "uniform ivec4 u_bounds;\n"
    "uniform int u_scale;\n"
    "out vec4 frag;\n"
    "void main() {\n"
    "  ivec2 p = ivec2(gl_FragCoord.xy);\n"
    "  if (all(equal(p%u_scale,ivec2(0)))) discard;\n"
    "  vec2 n = vec2(p)/float(u_scale);\n"
    "  vec2 s = clamp(4.0*n+1.0,4.0*vec2(u_bounds.xy)+1.0,4.0*vec2(u_bounds.zw)+3.0);\n"
    "  frag = texture(u_movie,s/vec2(textureSize(u_movie,0)));\n"
    "}\n";
