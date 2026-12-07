# Post effects

Elective effects on the composed game image (OpenGL). All of them are off by
default. With none active, nothing below runs and the frame is the stock one.

Every effect is a **chain** of full-screen fragment passes run by one
executor (`runtime/src/gl_postfx.inc`). Three stages run in order, each from
a fresh copy of the image:

| stage | switch | chain |
|---|---|---|
| bloom | `[video] bloom = 0..2` (`PSX_BLOOM`) | built-in `bloom` |
| user | `[video] post_shader = "<file>.pfx"` (`PSX_POST_SHADER`) | your preset |
| AA | `[video] antialiasing_mode = "fxaa" \| "fxaa_hq" \| "smaa"` | built-in `fxaa` / `fxaa_hq` / `smaa` |

They run on whichever thread presents (the render thread included), before
hold-last capture, screenshots and the OSD. Every presented frame runs all
three stages, Smooth motion's generated frames included, so in-between frames
get the same AA as real ones (the presenter passes `with_aa = 1` for every
path). Passes marked `generated reuse` (bloom's bright and blur passes) would
reuse the last real frame's glow and mask on a frame presented without AA;
no present path does that at the moment.

`source` is a full-size copy of the image, made only when a pass that runs
reads it; `source_down` is the image blitted straight to that pass's size.
Bloom reads only `source_down` and composites with `blend screen`, so it never
copies the full image. The executor
owns targets, programs, uniforms and GL state, and puts back everything it
touches.

## Preset format (`.pfx`)

```
pfx 1                              # required first line
pass <name>                        # the last pass writes the window
  shader <file.glsl|builtin:name>  # file paths resolve next to the preset
  input <sampler> <source|source_down|mask|mask3d|depth|history|smaa_area|smaa_search|previous|<earlier pass>>
  scale <f>                        # target size as a fraction of the game rect (default 1)
  format rgba8|rgba16f             # default rgba8
  filter linear|nearest            # how later passes sample this target
  clear                            # zero the target before the pass draws (for a
                                   # shader that discards; not the last pass)
  uniform <name> <f> [f [f [f]]]   # float .. vec4
  blend replace|screen             # last pass: write, or screen o + dst*(1-o)
                                   # onto the window (discard keeps dst exactly)
  generated reuse|run              # Smooth motion generated frames: keep this pass's
                                   # target from the last real frame (default: run)
```

## Picking a preset in the launcher

The launcher's Display page lists every `.pfx` in the title's `shaders/`
folder (under the game root, where `game.toml`'s own paths resolve) as
"Post-effect preset", with "Off (original picture)" first; a hand-written path elsewhere shows as
"Custom: <file>". A preset names itself with a comment line among its first 64
lines; without one the file name is shown:

```
pfx 1
# name: Cinematic
```

The choice is saved as `[video] post_shader` in `settings.toml`, relative to
the game root (`"shaders/cinematic.pfx"`), and a relative value there resolves
against the game root too, never the working folder. Players add their own
look by dropping a `.pfx` (and its shaders) into `shaders/`.

A shader file is a GLSL 330 fragment body. It is appended to this header:

```glsl
in vec2 v_uv; out vec4 o;      // v_uv: 0..1 over the game rect, bottom-up
uniform vec2 u_rcp, u_size;    // this pass's target: 1/size and size in px
uniform ivec2 u_org;           // window origin of the game rect
uniform sampler2D <sampler>;   // one per input
```

Built-in shaders: `blur` (9-tap Gaussian along `u_dir`, in px), `fxaa`,
`bloom_bright`, `bloom_composite` and SMAA's three passes, `smaa_edges`
(input `u_tex`), `smaa_weights` (`u_edges`, `u_area`, `u_search`) and
`smaa_blend` (`u_tex`, `u_blend`): the reference SMAA 1x shader
(`runtime/third_party/smaa`, MIT) with the HIGH preset. `smaa_area` and
`smaa_search` are its precomputed AreaTex and SearchTex. The built-in presets are listed in
`runtime/src/postfx_chain.c`. A preset that fails to parse, or a pass that
fails to compile, is logged and its stage skipped.

Example: invert the image.

```
pfx 1
pass invert
  shader invert.glsl
  input u_tex source
```

with `invert.glsl` containing:

```glsl
void main(){ o = vec4(1.0 - texelFetch(u_tex, ivec2(gl_FragCoord.xy) - u_org, 0).rgb, 1.0); }
```

## The mask input

`mask` is 1 where the last thing drawn was a 3D primitive (proven from GTE
data, so it needs PGXP geometry) or an additive semi-transparent primitive
(blend modes 1 and 3). It is 0 where an opaque 2D primitive drew last, such as
a sprite, a fill or the HUD. Only while an active chain reads `mask` does every
draw keep that mark in stencil bit 1 (bit 0 is the PS1 mask-bit mirror). The
mark follows the picture through native-wide centre copies and Smooth motion
surfaces. At a real frame's present it is resolved in the presented surface's
own pixels (an R8 target sharing that surface's depth-stencil renderbuffer,
so no depth-stencil blit, which costs the CPU milliseconds on macOS) and mapped
to a window-sized R8 texture. Native-wide takes the centre's marks from the
hr surface directly. Generated frames reuse the newer real frame's mask. A chain that
does not read `mask` costs none of this.

Bloom uses the mask at both ends: only lit pixels feed its bright pass, and
only lit pixels take the glow back. Opaque HUD pixels are therefore never
changed, even next to a lamp; additive HUD and menu text is lit, so it can
glow and take glow (a game that draws its HUD additively shows this).

## The mask3d input

`mask3d` is the same mechanism on stencil bit 2 with a stricter rule: 1 where
a 3D primitive drew and nothing 2D was drawn over it since; every 2D fragment
clears it, opaque, see-through or additive. A look that only writes where
`mask3d` is 1 (`o = mix(original, graded, mask3d)`) therefore leaves the HUD,
menus, text, overlays and movies exactly as the game drew them, including
additive text, which `mask` keeps lit for bloom. So that looks do not switch
off under the game's own lighting and screen effects, a see-through 2D
primitive the 3D still shows through is a wash and leaves the mark as it was:
any see-through 2D primitive whose bounds cover at least 1/32 of the drawing
area (a fade, a tint, a darkness or fog layer, a night-vision filter), and
any see-through textured polygon (light pools, light maps, smoke and glows,
often drawn as small tiles). Text, icons and HUD art are sprites (rectangle
commands) and HUD boxes and bars small flat shapes, so they still clear it.
This is a heuristic: a game that draws its HUD text with see-through
textured polygons over 3D would see those pixels graded. A large see-through
2D panel over 3D (a pause menu backing) also keeps the 3D under it marked,
while its text still clears. It costs one
or two extra stencil-only draws per batch, only while a loaded chain reads it,
and is resolved and reused exactly like `mask`.

## Depth, history, time and live uniforms

- `input <sampler> depth`: view depth `sz` (GTE screen z) of the presented frame, R32F at window
  size, rebuilt from the surfaces' PGXP depth (`zn = 1 - 512/(sz + 256)`); 0 where nothing 3D drew.
  Only built while a loaded chain reads it.
- `input <sampler> history`: this pass's own target from the last real frame (trails, temporal
  filters), including the final window pass. Generated frames do not update it. History starts empty after loading or resizing.
- `u_time` (host seconds since the chain first drew, reset on reload) and `u_proj` (latest GTE projection: `240/H`, screen
  centre in uv, aspect) are declared in every pass.
- Live uniforms: a title sets a preset `uniform` from game state with
  `psx_host_set_post_uniform(name, x, y, z, w)` (`host_overlay.h`), e.g. a light source projected
  to the screen; the preset value is the default until the first call.

## Tests

- `postfx_chain_test`: the format, built-in presets, errors and file import.
- `gl_bloom_test`: bloom on 2D, additive and 3D primitives, plus a HUD beside
  and over a lamp. Also an imported chain (byte-exact invert), the mask input
  (the HUD unlit, the 3D scene lit), a bad preset, a pass that does not
  compile, and GL state restored with every stage on. It runs on the caller
  thread and on the render thread.
- `gl_post_aa_test`: FXAA on the pipeline. Its output is byte-identical to
  the former fixed pass.

The projection is a coherent latest CPU value. It is not associated with a
queued frame or an individual replay view; shaders requiring an exact camera
for a delayed or stereo image need corresponding frame/view metadata.
