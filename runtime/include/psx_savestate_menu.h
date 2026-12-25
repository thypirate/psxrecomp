#ifndef PSX_SAVESTATE_MENU_H
#define PSX_SAVESTATE_MENU_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void psx_savestate_menu_set_state(int open, int selected_slot);
/* A visible mode/ownership restriction; NULL clears it. */
void psx_savestate_menu_set_unavailable(const char *reason);
void psx_savestate_menu_get_state(int *open, int *selected_slot, int *unavailable);
void psx_savestate_menu_note_slots_changed(void);
int  psx_savestate_menu_needs_present(void);
int  psx_savestate_menu_overlay_image(const uint32_t **pixels, int *w, int *h);

/* A title's own drawing of this screen. The runtime keeps the slots, the input
 * and the pause; paint() turns the view into a width x height picture,
 * 0xAARRGGBB, top row first, when something in it changed. Return 0 to get the
 * built-in panel. Set it before the game runs (a constructor); the descriptor
 * must stay valid. A 16:9 picture keeps its shape in the window. */
#define PSX_SAVESTATE_MENU_HAS_PAINTER 1
typedef struct PsxSavestateMenuSlot {
    int used;
    int64_t saved_at;       /* seconds since 1970, when used */
    const uint32_t *thumb;  /* thumb_w x thumb_h ARGB, or NULL */
    int disc;               /* a state of another disc of the set, else 0 */
} PsxSavestateMenuSlot;
typedef struct PsxSavestateMenuView {
    int selected, slot_count;
    const PsxSavestateMenuSlot *slots;
    int thumb_w, thumb_h;
    const char *unavailable;  /* why saving and loading are blocked; "" when not */
} PsxSavestateMenuView;
typedef struct PsxSavestateMenuPainter {
    int width, height;        /* at most 640 x 480 */
    int (*paint)(void *context, const PsxSavestateMenuView *view, uint32_t *argb);
    void *context;
} PsxSavestateMenuPainter;
void psx_savestate_menu_set_painter(const PsxSavestateMenuPainter *painter);

#ifdef __cplusplus
}
#endif

#endif /* PSX_SAVESTATE_MENU_H */
