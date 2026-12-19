#ifndef PSX_PRESENTATION_GPU_H
#define PSX_PRESENTATION_GPU_H
#include "presentation_draw.h"
#ifdef __cplusplus
extern "C" {
#endif

enum {
    PSX_PRESENTATION_TEXTURED = 1, PSX_PRESENTATION_RAW_TEXTURE = 2,
    PSX_PRESENTATION_MASK_SET = 4, PSX_PRESENTATION_MASK_CHECK = 8,
    PSX_PRESENTATION_DITHER = 16
};
typedef struct PsxPresentationMaterial {
    uint64_t texture_version; /* retained immutable native-word texture */
    uint32_t flags, texture_window;
    uint16_t texpage, clut_x, clut_y;
    int16_t semi; /* -1 opaque, otherwise PS1 mode 0..3 */
    int16_t clip[4]; /* inclusive native VRAM draw area */
    uint16_t uv_limits[4];
    uint8_t filter; /* 0 nearest, 1 bilinear, 2 stable, 3 xBR */
} PsxPresentationMaterial;

/* Source-geometry integration for OpenGL and Vulkan. Calls serialize with
 * the renderer owner. Vulkan records the copy inline in native command order.
 * Unsupported backends return failure and keep ordinary presentation.
 * Snapshot copies stay on the GPU. No guest VRAM or GTE/CPU state is written.
 * A successful snapshot owns one reference; release every acquired reference.
 * Handles cannot revive after eviction or context recreation. */
uint64_t psx_presentation_gpu_snapshot(void);
/* Transfer user to callback on success. The ordered render-thread record
 * captures resources before subsequent native drawing, then calls ready on
 * the GL owner. Bounded to four queued captures. Zero means no transfer.
 * With no render thread, executes on the current renderer owner. */
typedef void (*PsxPresentationSnapshotReady)(void *user,uint64_t version);
int psx_presentation_gpu_snapshot_async(PsxPresentationSnapshotReady ready,void *user);
/* Full-VRAM forensic history owns a separate 64-version pool; the material
 * pool and its four queued captures keep their existing capacity. Replace
 * releases previous on the GL owner, before the ordered new capture. On zero,
 * no reference or callback has transferred. No GPU->CPU read occurs here. */
int psx_presentation_gpu_history_replace_async(uint64_t previous,
    PsxPresentationSnapshotReady ready,void *user);
/* Explicit export of one retained native-word image; never changes guest VRAM. */
int psx_presentation_gpu_snapshot_read_vram(uint64_t version,uint16_t *out);
/* Register before capture. Called after the render worker drains and before
 * context-owned history images are destroyed, so CPU history can preserve them. */
void psx_presentation_gpu_history_set_shutdown(void (*preserve)(void));
/* Lifecycle/debug mutation only: acquire before locking producer-owned data. */
void psx_presentation_gpu_acquire(void);
int psx_presentation_gpu_retain(uint64_t version);
void psx_presentation_gpu_release(uint64_t version);
/* Draw into a private VRAM-space target at the current output resolution.
 * Resolution changes reject old output until freshly rendered. Commands keep their
 * input order. Resource indices select materials; no correspondence is inferred.
 * Failed validation leaves the previous completed output intact.
 * Depth triangle flags supplement presentation_scene.h's. An opaque
 * PSX_PRESENTATION_DEPTH triangle is depth tested against the other DEPTH
 * triangles exactly as the OpenGL renderer's selective depth mode draws
 * title-marked triangles (psx_mod_set_selective_depth): its depth (vertex
 * depth, SZ units) first, then colour LEQUAL within the same SZ bias
 * (PSX_PGXP_DEPTH_SEL_BIAS). A semi-transparent one is tested without writing
 * depth when selective depth is 2, else not tested. An opaque
 * PSX_PRESENTATION_SCENE_DEPTH triangle
 * above the native near cutoff draws colour first with the native scene bias,
 * followed by the true depth write. Both modes share the native SZ clear
 * threshold. The private depth buffer starts clear. A triangle carrying
 * PSX_PRESENTATION_DEPTH_CLEAR clears it again if depth was used (e.g. a fill).
 * OpenGL only.
 * Mark flags: what the OpenGL renderer's `mask3d` mark ("3D on top", read by
 * post-effect chains; gl_postfx.inc) does under a triangle's pixels. The
 * producer classifies each triangle as the native draw of its primitive is:
 * PSX_PRESENTATION_MARK_3D sets the mark (a PGXP 3D triangle),
 * PSX_PRESENTATION_MARK_KEEP leaves it (a see-through 2D wash: bcls_wash),
 * neither clears it (2D: HUD, text, lines, fills). So a post-effect reads the
 * in-between's own marks instead of the last native frame's, under which
 * moving 2D drew as 3D or the other way round. */
enum {
    PSX_PRESENTATION_DEPTH = 8,
    PSX_PRESENTATION_DEPTH_CLEAR = 16,
    PSX_PRESENTATION_SCENE_DEPTH = 32,
    PSX_PRESENTATION_MARK_3D = 64,
    PSX_PRESENTATION_MARK_KEEP = 128
};
int psx_presentation_gpu_render(const PsxPresentationTriangle *triangles,
    uint32_t count, const PsxPresentationMaterial *materials, uint32_t material_count);
uint64_t psx_presentation_gpu_output_version(void);
/* Nonblocking completion check for exactly that private output generation. */
int psx_presentation_gpu_output_ready(uint64_t output_version);
/* Optional title producer, invoked on the GL owner at the ordinary native
 * present boundary. repeated means the same native display region was shown
 * last time. repeated is 2 when the host is also late: the guest is a whole
 * frame or more behind wall time because presenting is too slow. Count the
 * vblank, but keep the native display (return zero) instead of drawing
 * optional work, so the guest and its sound catch up to real time.
 * Select an already prepared, GPU-ready private target; output_crop
 * is x,y,width,height in that target. Never execute guest code, read mutable
 * guest state, wait for a scene, or shift the native presentation deadline.
 * A zero result keeps the ordinary native display. Register before starting
 * the renderer or while holding its context. */
typedef int (*PsxPresentationProvider)(void *user,int display_x,int display_y,
    int width,int height,int repeated,int output_crop[4]);
void psx_presentation_gpu_set_provider(PsxPresentationProvider provider,void *user);
/* Nonzero while the guest is a whole frame or more behind wall time (main.cpp
 * s_late_clock). The renderers pass it to the provider as repeated == 2. */
int psx_present_host_late(void);
/* Inside a provider call: nonzero when the present is native-wide (OpenGL).
 * The output is then wide_width columns, with native display column 0 at
 * column offset (native x maps to x - display_x + offset; geometry past the
 * native width fills the revealed margins). Render into the private target
 * at those columns and return output_crop = {0, display_y, wide_width,
 * height} or any origin holding that layout. Zero for a native-width present. */
int psx_presentation_gpu_wide_layout(int *wide_width,int *offset);

/* Optional companion to the ordinary midpoint provider. Runs on the GL owner
 * in available time before a native deadline, using the same immutable pair.
 * Return the private output version rendered for alpha, or zero on refusal.
 * Display-rate extras currently require OpenGL. Passing NULL disables them. */
typedef uint64_t (*PsxPresentationPrepareFn)(void *user, double alpha);
void psx_presentation_gpu_set_display_rate(PsxPresentationPrepareFn prepare);
/* Debug/export only: RGBA bytes, row zero is native VRAM row y. This explicit
 * readback is never part of snapshot capture or regular intermediate rendering. */
int psx_presentation_gpu_read_rgba(uint8_t *out, size_t capacity,
    int x, int y, int width, int height);
/* Export the requested native-coordinate rectangle at the private target's
 * actual internal resolution, preserving its raster pixels without downsampling. */
int psx_presentation_gpu_write_png(const char *path,int x,int y,int width,int height);
/* Debug-only qualification: temporarily changes one native texel, proves old
 * and new retained versions by rendered pixels, then restores that texel. */
int psx_presentation_gpu_test_versions(void);
#ifdef __cplusplus
}
#endif
#endif
