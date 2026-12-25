/* gpu_hd_stills.h -- HD replacement of full-screen still pictures.
 *
 * A still is a picture the game copies straight into display memory (title,
 * loading covers, legal screens). It is never a texture, so the HD texture pack
 * cannot replace it. This module recognises the exact pixels of such an upload
 * and hands the renderer a larger version of the same picture.
 *
 * Pack: folder "hd_stills" beside the executable, or PSX_HD_STILLS_DIR
 * ("0" = off). Without a pack every call is a no-op. index.txt, one line each:
 *     <hash, 16 hex digits> <native width> <native height> <file name>
 * hash = 64-bit FNV-1a over the native pixels, row by row, each pixel as two
 * little-endian bytes with bit 15 (the mask bit) cleared.
 *
 * Order matters: the first pictures (256 MiB decoded) always stay in memory. Of
 * the others only the last shown one and its neighbours in the index do, so list
 * pages in the order the player turns them.
 */
#ifndef GPU_HD_STILLS_H
#define GPU_HD_STILLS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct HdStillImage {
    const uint8_t *rgba;        /* w * h * 4, top row first */
    int w, h;                   /* HD size */
    int native_w, native_h;     /* size of the upload it replaces */
} HdStillImage;

/* Reads the index and starts decoding in the background. Safe to call again. */
void gpu_hd_stills_init(void);
void gpu_hd_stills_shutdown(void);

/* The entry whose pixels equal the w x h picture at px (row stride in pixels),
 * or -1. Costs one comparison per entry when no entry has that size. */
int gpu_hd_stills_match(const uint16_t *px, int stride, int w, int h);

/* Finds a still at one of the usual framebuffer origins of a full 1024x512
 * VRAM restore. from: 0 for the first call, then the last result's *next. */
int gpu_hd_stills_match_vram(const uint16_t *vram, int from, int *next, int *x, int *y);

/* The decoded picture of an entry; decodes it now if the worker has not yet.
 * Every successful call needs one release. Returns 0 if the file is unusable. */
int gpu_hd_stills_acquire(int entry, HdStillImage *out);
void gpu_hd_stills_release(int entry);

/* ms: host time the swap took on the render thread. */
void gpu_hd_stills_note_drawn(int entry, double ms);
int gpu_hd_stills_debug_json(char *out, size_t capacity);

#ifdef __cplusplus
}
#endif
#endif
