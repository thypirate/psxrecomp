/* gpu_uv.h — the ONE shared PS1 uv-sampling model for all render backends.
 *
 * The PS1 DDA latches interpolants at each pixel's TOP-LEFT corner and
 * truncates, so along any axis-aligned 2D mapping the prim's exclusive
 * raster edge (+x right / +y bottom) never samples its end texel. Which uv
 * extreme that is depends on the mapping direction: forward (uv increasing
 * toward the exclusive edge) never samples max-uv; mirrored (uv decreasing
 * — X/Y-flipped 2D sprites) never samples min-uv. The helpers here encode
 * that model ONCE:
 *
 *   psx_uv_tri_limits / psx_uv_rect_limits
 *     Exact inclusive sampled texel range for the mapping direction, on the
 *     prim's ORIGINAL uv values: forward [lo, hi-1], mirrored [lo+1, hi].
 *     Crossing a 256 boundary means the prim relies on page wrapping — the
 *     bounds widen to the full page (clamp disabled). Used as sampling
 *     clamps (bilinear neighbours, S>1 interpolation overshoot).
 *
 *   psx_uv_tri_mirror_offset / psx_uv_rect_mirror_offset
 *     The Beetle-PSX / parallel-psx Calc_UVOffsets_Adjust_Verts model for
 *     CENTER-SAMPLED rasterizers (GL/VK). Their sample-grid shift
 *     (u_shift = 0.5/S - 1/64) makes floor(uv) land on the exact PS1 texel
 *     for forward mappings, but mirrored ones interpolate 1/64 SHORT of
 *     each integer and floor one texel LOW — painting the cel's
 *     never-sampled edge column/row as detached 1px slivers (MMX6 sprite
 *     slivers; pink line under rolling wheels). Compensate by bumping the
 *     prim's uv +1 along each decreasing axis. The software rasterizer's
 *     own DDA truncates exactly like the PS1 and must NOT apply this.
 *
 * Derivative direction is area2-normalized (winding-independent); diagonal
 * (3D-ish) mappings — both derivatives nonzero on an axis — get no
 * compensation. Like Beetle, a rare affine poly that happens to be
 * axis-aligned accepts a one-texel shift in exchange for correct 2D sprites.
 * Perspective-correct world primitives must retain their authored UVs:
 * rounding their screen positions can make just one triangle of a quad
 * appear axis-aligned, moving its shared edge by a texel.
 *
 *   psx_uv_max_sampled
 *     Diagonal and world mappings keep their authored minimum, which
 *     magnified texels approach from inside, and keep their authored maximum
 *     only where the PS1 draws it as a whole row or column (see the
 *     function). A filter's footprint is clamped to these bounds, so it never
 *     blends in a texel the PS1 does not show: SF3's stone wall cell has a
 *     yellow last column, which became a thin seam at every panel join.
 *
 * History: GL, VK and SW each carried a private copy of this math; the
 * copies drifted (the mirrored back-off bug lived only in the GPU backends)
 * and the fix then had to be hand-mirrored into five sites. One model, one
 * file, all backends. */

#ifndef PSXRECOMP_GPU_UV_H
#define PSXRECOMP_GPU_UV_H

#include <stddef.h>

/* Signed uv step along each screen axis, area2-scaled (only signs matter;
 * area2's sign normalizes winding). du/dv are the axis-aligned direction:
 * the nonzero-vs-zero derivative pair, or 0 when the mapping is diagonal. */
static inline void psx_uv_tri_dirs(const int *xs, const int *ys,
                                   const int *us, const int *vs,
                                   long *du, long *dv) {
    long dudx = -(long)(ys[1]-ys[0])*us[2] - (long)(ys[2]-ys[1])*us[0] - (long)(ys[0]-ys[2])*us[1];
    long dvdx = -(long)(ys[1]-ys[0])*vs[2] - (long)(ys[2]-ys[1])*vs[0] - (long)(ys[0]-ys[2])*vs[1];
    long dudy =  (long)(xs[1]-xs[0])*us[2] + (long)(xs[2]-xs[1])*us[0] + (long)(xs[0]-xs[2])*us[1];
    long dvdy =  (long)(xs[1]-xs[0])*vs[2] + (long)(xs[2]-xs[1])*vs[0] + (long)(xs[0]-xs[2])*vs[1];
    long area2 = (long)(xs[1]-xs[0])*(ys[2]-ys[0]) - (long)(xs[2]-xs[0])*(ys[1]-ys[0]);
    if (area2 == 0) { *du = 0; *dv = 0; return; }
    *du = dudx == 0 ? dudy : (dudy == 0 ? dudx : 0);
    *dv = dvdx == 0 ? dvdy : (dvdy == 0 ? dvdx : 0);
    if (area2 < 0) { *du = -*du; *dv = -*dv; }
}

/* Does the PS1 rasterizer show an axis' largest uv, hi? Inside a triangle an
 * interpolated uv stays below its maximum, which it reaches only on the
 * boundary: at a lone vertex, or along an edge carrying hi at both ends. The
 * PS1 evaluates uv at integer pixel positions and fills left and top edges,
 * not right and bottom ones, so a whole row or column of hi appears only on a
 * vertical left edge or a horizontal top edge. A slanted edge passes through
 * a pixel position at a few isolated points (its vertices among them), a
 * right or bottom edge never; there the filtered image must look as the
 * PS1's does, without hi. xs/ys in screen units, y down; t = the axis' uv
 * per vertex. A wall panel mapped u = lo..hi from left to right has hi on its
 * right edge, so its last texel column is never on screen. */
static inline int psx_uv_max_sampled_f(const float *xs, const float *ys,
                                       const int *t, int hi) {
    const float area2 = (xs[1]-xs[0])*(ys[2]-ys[0]) - (xs[2]-xs[0])*(ys[1]-ys[0]);
    if (area2 == 0.0f) return 1;
    for (int a = 0; a < 3; a++) {
        const int b = a == 2 ? 0 : a + 1;
        if (t[a] != hi || t[b] != hi) continue;
        const float dx = xs[b]-xs[a], dy = ys[b]-ys[a];
        const float nx = area2 > 0.0f ? dy : -dy, ny = area2 > 0.0f ? -dx : dx; /* outward */
        if ((dx == 0.0f && nx < 0.0f) || (dy == 0.0f && ny < 0.0f)) return 1;
    }
    return 0;
}

/* Judged on the drawn positions px/py when given (PGXP sub-pixel vertices:
 * the positions the Smooth Motion in-betweens are judged on too, so both
 * agree), else on the PS1's integer ones. */
static inline int psx_uv_max_sampled(const int *xs, const int *ys,
                                     const float *px, const float *py,
                                     const int *t, int hi) {
    if (px && py) return psx_uv_max_sampled_f(px, py, t, hi);
    const float fx[3] = {(float)xs[0], (float)xs[1], (float)xs[2]};
    const float fy[3] = {(float)ys[0], (float)ys[1], (float)ys[2]};
    return psx_uv_max_sampled_f(fx, fy, t, hi);
}

/* Pre-wrap one axis' exact sampled range into lim_lo/lim_hi. dir > 0 =
 * forward (hi exclusive), dir < 0 = mirrored (lo exclusive), 0 = diagonal
 * (keep full min..max). */
static inline void psx_uv_axis_limits(int lo, int hi, long dir,
                                      int *lim_lo, int *lim_hi) {
    if (dir > 0 && hi > lo) hi--;
    if (dir < 0 && hi > lo) lo++;
    if ((lo >> 8) == (hi >> 8)) { lo &= 255; hi &= 255; }
    else                        { lo = 0; hi = 255; }
    *lim_lo = lo; *lim_hi = hi;
}

/* Inclusive sampled uv bounds for a textured triangle, from its ORIGINAL
 * (uncompensated) vertex uvs. lim = {lo_u, lo_v, hi_u, hi_v}. px/py: the
 * drawn sub-pixel positions or NULL (psx_uv_max_sampled). */
static inline void psx_uv_tri_limits_at(const int *xs, const int *ys,
                                        const float *px, const float *py,
                                        const int *us, const int *vs, int lim[4]) {
    int lo_u = us[0], hi_u = us[0], lo_v = vs[0], hi_v = vs[0];
    for (int i = 1; i < 3; i++) {
        if (us[i] < lo_u) lo_u = us[i]; if (us[i] > hi_u) hi_u = us[i];
        if (vs[i] < lo_v) lo_v = vs[i]; if (vs[i] > hi_v) hi_v = vs[i];
    }
    long du, dv;
    psx_uv_tri_dirs(xs, ys, us, vs, &du, &dv);
    if (du == 0 && hi_u > lo_u && !psx_uv_max_sampled(xs, ys, px, py, us, hi_u)) hi_u--;
    if (dv == 0 && hi_v > lo_v && !psx_uv_max_sampled(xs, ys, px, py, vs, hi_v)) hi_v--;
    psx_uv_axis_limits(lo_u, hi_u, du, &lim[0], &lim[2]);
    psx_uv_axis_limits(lo_v, hi_v, dv, &lim[1], &lim[3]);
}

static inline void psx_uv_tri_limits(const int *xs, const int *ys,
                                     const int *us, const int *vs, int lim[4]) {
    psx_uv_tri_limits_at(xs, ys, NULL, NULL, us, vs, lim);
}

/* Inclusive sampled uv bounds for a rect prim, from its ORIGINAL uv corners
 * (u0/v0 at the top-left raster corner; u1/v1 at the exclusive corner —
 * u1 < u0 / v1 < v0 means mirrored). */
static inline void psx_uv_rect_limits(int u0, int v0, int u1, int v1, int lim[4]) {
    int lo_u = u0 < u1 ? u0 : u1, hi_u = u0 < u1 ? u1 : u0;
    int lo_v = v0 < v1 ? v0 : v1, hi_v = v0 < v1 ? v1 : v0;
    psx_uv_axis_limits(lo_u, hi_u, (long)(u1 - u0), &lim[0], &lim[2]);
    psx_uv_axis_limits(lo_v, hi_v, (long)(v1 - v0), &lim[1], &lim[3]);
}

/* Mirrored-2D compensation for center-sampled rasterizers (GL/VK ONLY —
 * never the software DDA): bump the uv +1 along each decreasing axis.
 * Triangle form mutates the 3-vertex uv arrays in place. */
static inline void psx_uv_tri_mirror_offset(const int *xs, const int *ys,
                                            int *us, int *vs) {
    long du, dv;
    psx_uv_tri_dirs(xs, ys, us, vs, &du, &dv);
    if (du < 0) { us[0]++; us[1]++; us[2]++; }
    if (dv < 0) { vs[0]++; vs[1]++; vs[2]++; }
}

/* Rect form: bump each mirrored axis' corner pair. */
static inline void psx_uv_rect_mirror_offset(int *u0, int *v0, int *u1, int *v1) {
    if (*u1 < *u0) { (*u0)++; (*u1)++; }
    if (*v1 < *v0) { (*v0)++; (*v1)++; }
}

/* Perspective mapping has no affine, integer-DDA exclusive texel endpoint.
 * Keep a stable atlas footprint independent of rounded screen derivatives:
 * the authored minimum, and the authored maximum where the fill rule samples
 * it (psx_uv_max_sampled), judged on the PS1's own integer positions. */
static inline void psx_uv_tri_world_limits_at(const int *xs, const int *ys,
                                              const float *px, const float *py,
                                              const int *us, const int *vs, int lim[4]) {
    int lo_u=us[0], hi_u=us[0], lo_v=vs[0], hi_v=vs[0];
    for (int i=1;i<3;++i) {
        if (us[i]<lo_u) lo_u=us[i]; if (us[i]>hi_u) hi_u=us[i];
        if (vs[i]<lo_v) lo_v=vs[i]; if (vs[i]>hi_v) hi_v=vs[i];
    }
    if (hi_u>lo_u && !psx_uv_max_sampled(xs,ys,px,py,us,hi_u)) hi_u--;
    if (hi_v>lo_v && !psx_uv_max_sampled(xs,ys,px,py,vs,hi_v)) hi_v--;
    psx_uv_axis_limits(lo_u,hi_u,0,&lim[0],&lim[2]);
    psx_uv_axis_limits(lo_v,hi_v,0,&lim[1],&lim[3]);
}

static inline void psx_uv_tri_world_limits(const int *xs, const int *ys,
                                           const int *us, const int *vs, int lim[4]) {
    psx_uv_tri_world_limits_at(xs,ys,NULL,NULL,us,vs,lim);
}

/* Is a textured triangle an exact copy of VRAM pixels, one 15-bit texel per
 * pixel? A fade can be drawn this way (Porsche Challenge's logo screens: the
 * screen as a texture over itself and into the other display buffer, dimmed by
 * the vertex colour, again every frame). Each pixel then shows one texel and
 * nothing of its neighbours: a filter, or a texel coordinate a rounding error
 * below its integer, moves the picture a little on every pass, and at the
 * triangles' shared edge it reads pixels the first triangle has already dimmed.
 * xs/ys are VRAM positions (draw offset applied), window = GP0(E2h)'s masks
 * (0: none). 0: no; 1: a copy; 2: onto the very pixels it reads. */
static inline int psx_uv_tri_pixel_copy(const int *xs, const int *ys,
                                        const int *us, const int *vs,
                                        unsigned texpage, unsigned window) {
    const int bx = (int)(texpage & 0xFu) * 64, by = (int)((texpage >> 4) & 1u) * 256;
    const int dx = us[0] + bx - xs[0], dy = vs[0] + by - ys[0];
    if (((texpage >> 7) & 3u) < 2u || window) return 0;
    for (int i = 1; i < 3; i++)
        if (us[i] + bx - xs[i] != dx || vs[i] + by - ys[i] != dy) return 0;
    return dx == 0 && dy == 0 ? 2 : 1;
}

/* GL/VK polygon sampling: preserve world UVs; apply the existing PS1
 * center-sampling compensation only to affine primitives. px/py: the drawn
 * sub-pixel positions, or NULL when the triangle is drawn at xs/ys. */
static inline void psx_uv_tri_center_sample(const int *xs, const int *ys,
    const float *px, const float *py, int *us, int *vs, int perspective, int lim[4]) {
    if (perspective) {
        psx_uv_tri_world_limits_at(xs,ys,px,py,us,vs,lim);
    } else {
        psx_uv_tri_limits_at(xs,ys,px,py,us,vs,lim);
        psx_uv_tri_mirror_offset(xs,ys,us,vs);
    }
}

#endif /* PSXRECOMP_GPU_UV_H */
