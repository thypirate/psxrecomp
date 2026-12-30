#ifndef PSXRECOMP_PGXP_WELD_H
#define PSXRECOMP_PGXP_WELD_H

/* The PGXP vertex weld's rule (what it is for: gpu.h, gpu_pgxp_weld_set).
 *
 * Shared by the GPU (gpu.c prepare_precise_triangle) and by a presentation
 * provider that draws the frame's triangles again (an in-between frame) and
 * must put each corner where the GPU puts it. A provider reads the display
 * list before the GPU draws it, so it cannot ask the GPU for the result: it
 * runs the same rule over the same triangles, in the same order, with a table
 * of its own. gpu_pgxp_weld_enabled says whether the GPU welds at all.
 *
 * For each triangle: pgxp_weld_corners once, with the positions before any
 * weld, then pgxp_weld_vertex for each corner that it names and that has a
 * PGXP position (pgxp_peek_precise_vertex_depth did not return
 * PGXP_SRC_NATIVE), in corner order. A native corner is never welded and
 * never becomes a weld target.
 *
 * Integer positions are the final ones, draw offset included; precise
 * positions are 16.16 in the same space. */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Only triangles at least this many pixels long weld (or become a weld
 * target): a distant model's triangles are a few pixels across, so
 * distinct vertices share integer positions, and moving a corner by up to a
 * pixel reshapes the triangle (a far face's eyes and mouth changed shape as
 * it drifted across pixel boundaries; a two-pixel floor did not stop it).
 * The slivers the weld closes are visible only on larger triangles. */
#define PGXP_WELD_MIN_EDGE 4.0
/* Only copies of one point weld: a pixel can also hold distinct vertices
 * (at a distant face, 3-4 pairs per frame: nose and cheek corners up to
 * 10 SZ apart, or two corners of one triangle), and snapping one onto the
 * other reshapes the mesh as the pairs change from frame to frame. Two
 * corners of one triangle never weld to each other, and copies whose GTE
 * depths differ by more than rounding are left apart. */
#define PGXP_WELD_MAX_DZ 1
#define PGXP_WELD_CAP 4096u /* a power of two; the hash keeps its 12 bits */
#define PGXP_WELD_PROBES 16u

/* Open-addressed by the vertex's final integer position. A slot belongs to the
 * frame stamped in it, so a new frame needs no clearing. */
typedef struct PgxpWeldSlot {
    uint32_t key, frame;
    int32_t x16, y16;
    uint16_t sz;
} PgxpWeldSlot;
/* Zero-initialised by its owner; one thread at a time. */
typedef struct PgxpWeldTable {
    PgxpWeldSlot slot[PGXP_WELD_CAP];
} PgxpWeldTable;

/* The corners (bit i) of a triangle that may weld: none when its longest
 * precise edge is under PGXP_WELD_MIN_EDGE, and never two corners at one
 * integer position. They are different vertices: a pixel holding two of them
 * does not name one vertex, and welding there would collapse the triangle's
 * edge. */
static inline unsigned pgxp_weld_corners(const int32_t ix[3], const int32_t iy[3],
                                         const int32_t x16[3], const int32_t y16[3]) {
    double longest = 0;
    unsigned corners = 0;
    for (int i = 0; i < 3; i++) {
        const int j = (i + 1) % 3;
        const double ex = ((double)x16[j] - x16[i]) / 65536.0, ey = ((double)y16[j] - y16[i]) / 65536.0;
        if (ex * ex + ey * ey > longest) longest = ex * ex + ey * ey;
    }
    if (longest < PGXP_WELD_MIN_EDGE * PGXP_WELD_MIN_EDGE) return 0;
    for (int i = 0; i < 3; i++) {
        const int j = (i + 1) % 3, k = (i + 2) % 3;
        if ((ix[i] == ix[j] && iy[i] == iy[j]) || (ix[i] == ix[k] && iy[i] == iy[k])) continue;
        corners |= 1u << i;
    }
    return corners;
}

/* Moves *x16, *y16 onto the first copy of this vertex seen in `frame`, or
 * records it as the first copy. Returns 1 if it moved. `frame` is any number
 * that is never 0 (0 marks an unused slot) and changes with each frame; `sz`
 * is the GTE depth, 0 when it is not known. A vertex is moved only onto a
 * position less than one pixel away on both axes, so it never leaves the pixel
 * the PS1 drew it at by more than the precision it gained. A full probe run
 * leaves the vertex alone. */
static inline int pgxp_weld_vertex(PgxpWeldTable *table, uint32_t frame, int32_t ix, int32_t iy,
                                   int32_t *x16, int32_t *y16, uint16_t sz) {
    const uint32_t key = (uint32_t)(uint16_t)ix | ((uint32_t)(uint16_t)iy << 16);
    const uint32_t h = (key * 2654435761u) >> 20;
    for (uint32_t probe = 0; probe < PGXP_WELD_PROBES; probe++) {
        PgxpWeldSlot *slot = &table->slot[(h + probe) & (PGXP_WELD_CAP - 1u)];
        if (slot->frame != frame) {
            slot->frame = frame; slot->key = key; slot->x16 = *x16; slot->y16 = *y16; slot->sz = sz;
            return 0;
        }
        if (slot->key != key) continue;
        const int64_t dx = (int64_t)slot->x16 - *x16, dy = (int64_t)slot->y16 - *y16;
        /* Copies of one point carry its GTE depth (SZ) to within rounding;
         * a different SZ is another vertex that shares the pixel. */
        const int dz = (int)slot->sz - (int)sz;
        if (sz && slot->sz && (dz > PGXP_WELD_MAX_DZ || dz < -PGXP_WELD_MAX_DZ)) return 0;
        if ((dx || dy) && dx > -65536 && dx < 65536 && dy > -65536 && dy < 65536) {
            *x16 = slot->x16; *y16 = slot->y16;
            return 1;
        }
        return 0;
    }
    return 0;
}

#ifdef __cplusplus
}
#endif

#endif /* PSXRECOMP_PGXP_WELD_H */
