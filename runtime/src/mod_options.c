/* Option-reading helpers for title plugins (mod_plugins.h): the pattern every
 * port repeated, buffer + strcmp + getenv, once. They read the running
 * plugin's options through psx_mod_current_option_value and only call public
 * psx_mod_* setters, so runtime/tests/test_mod_options.c links them alone. */
#include "mod_plugins.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int psx_mod_option_is(const char* option_id, const char* value) {
    char v[64];
    return value && psx_mod_current_option_value(option_id, v, sizeof v) && strcmp(v, value) == 0;
}

int psx_mod_option_bool(int choice, const char* env_name) {
    const char* e = env_name ? getenv(env_name) : NULL;
    return e && *e ? *e != '0' : choice;
}

/* ENV when set and not empty, else option OPTION_ID copied to BUF; NULL when neither has a value. */
static const char* env_or_option(const char* env, const char* option_id, char* buf, uint32_t size) {
    const char* e = env ? getenv(env) : NULL;
    if (e && *e) return e;
    return psx_mod_current_option_value(option_id, buf, size) ? buf : NULL;
}

int psx_mod_apply_widescreen_options(const char* aspect_env, const char* side_fill_env,
                                     const char* movie_fit_env, PSXModWidescreenChoice* out) {
    static const struct { const char* name; int mode; } fills[] = {
        { "black", PSX_MOD_SIDE_FILL_BLACK }, { "mirror", PSX_MOD_SIDE_FILL_MIRROR },
        { "stretch", PSX_MOD_SIDE_FILL_STRETCH }, { "repeat", PSX_MOD_SIDE_FILL_REPEAT },
    };
    char choice[16];
    unsigned num = 16u, den = 9u;
    const char* aspect = env_or_option(aspect_env, "aspect", choice, sizeof choice);
    if (!aspect) return 0;
    const int fit = strcmp(aspect, "fit") == 0;
    if (!fit && sscanf(aspect, "%u%*[_:]%u", &num, &den) != 2) return 0;
    if (!num || !den || (uint64_t)num * 3u == (uint64_t)den * 4u) return 0; /* 4:3 is the original view */
    if ((uint64_t)num * 9u > (uint64_t)den * 21u) { num = 21u; den = 9u; }
    if (!psx_mod_set_fixed_display_aspect(num, den)) return 0;
    if (fit) (void)psx_mod_set_adaptive_display_aspect(21u, 9u);
    const char* fill = env_or_option(side_fill_env, "side_fill", choice, sizeof choice);
    for (size_t i = 0; fill && i < sizeof fills / sizeof fills[0]; i++)
        if (strcmp(fill, fills[i].name) == 0) { (void)psx_mod_set_side_fill(fills[i].mode); break; }
    if (movie_fit_env) {
        const char* movie = env_or_option(movie_fit_env, "movie_fit", choice, sizeof choice);
        if (movie && strcmp(movie, "full") == 0) (void)psx_mod_set_movie_fit(PSX_MOD_MOVIE_FIT_FILL);
    }
    if (out) { out->num = num; out->den = den; out->fit = fit; }
    return 1;
}
