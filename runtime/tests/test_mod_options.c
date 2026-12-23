/* psx_mod_option_is, psx_mod_option_bool and psx_mod_apply_widescreen_options
 * (runtime/src/mod_options.c) against a fake option table and recorded setter
 * calls: default, each choice, the env override and unreadable values. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "mod_plugins.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
static void check(int ok, const char* what) {
    if (!ok) { fprintf(stderr, "FAIL %s\n", what); failures++; }
}

static void set_env(const char* name, const char* value) {
#ifdef _WIN32
    (void)_putenv_s(name, value ? value : ""); /* "" removes it on Windows */
#else
    if (value) (void)setenv(name, value, 1); else (void)unsetenv(name);
#endif
}

/* Fake committed options of the running plugin: NULL = no value. */
static const char* s_aspect, *s_side_fill, *s_movie_fit, *s_other;
int psx_mod_current_option_value(const char* id, char* out, uint32_t size) {
    const char* v = !strcmp(id, "aspect") ? s_aspect : !strcmp(id, "side_fill") ? s_side_fill
                  : !strcmp(id, "movie_fit") ? s_movie_fit : !strcmp(id, "other") ? s_other : NULL;
    if (size) out[0] = '\0';
    if (!v || !*v || strlen(v) + 1 > size) return 0;
    memcpy(out, v, strlen(v) + 1);
    return 1;
}

/* Recorded setter calls; -1 = not called. */
static int s_num, s_den, s_adaptive_num, s_fill, s_movie;
static void reset_calls(void) { s_num = s_den = s_adaptive_num = s_fill = s_movie = -1; }
int psx_mod_set_fixed_display_aspect(uint32_t n, uint32_t d) {
    if (!n || !d || n > 99 || d > 99 || 3u * n < 4u * d) return 0;
    s_num = (int)n; s_den = (int)d; return 1;
}
int psx_mod_set_adaptive_display_aspect(uint32_t n, uint32_t d) { (void)d; s_adaptive_num = (int)n; return 1; }
int psx_mod_set_side_fill(int mode) { s_fill = mode; return 1; }
int psx_mod_set_movie_fit(int mode) { s_movie = mode; return 1; }

static int apply(const char* env_aspect, const char* aspect, PSXModWidescreenChoice* c) {
    reset_calls();
    set_env("T_WIDESCREEN", env_aspect);
    s_aspect = aspect;
    return psx_mod_apply_widescreen_options("T_WIDESCREEN", "T_SIDE_FILL", "T_MOVIE_FIT", c);
}

int main(void) {
    set_env("T_WIDESCREEN", NULL); set_env("T_SIDE_FILL", NULL); set_env("T_MOVIE_FIT", NULL); set_env("T_FLAG", NULL);

    /* psx_mod_option_is */
    s_other = "smooth";
    check(psx_mod_option_is("other", "smooth"), "is: same value");
    check(!psx_mod_option_is("other", "smoot"), "is: prefix is not a match");
    check(!psx_mod_option_is("other", "original"), "is: other value");
    check(!psx_mod_option_is("other", NULL), "is: NULL value");
    check(!psx_mod_option_is("missing", "smooth"), "is: no such option");
    s_other = NULL;
    check(!psx_mod_option_is("other", "false"), "is: no value, so a default-on switch (!is \"false\") reads on");

    /* psx_mod_option_bool */
    check(psx_mod_option_bool(1, NULL) == 1 && psx_mod_option_bool(0, NULL) == 0, "bool: no env name keeps the choice");
    check(psx_mod_option_bool(1, "T_FLAG") == 1 && psx_mod_option_bool(0, "T_FLAG") == 0, "bool: unset env keeps the choice");
    set_env("T_FLAG", "0");
    check(psx_mod_option_bool(1, "T_FLAG") == 0, "bool: env 0 turns off");
    set_env("T_FLAG", "1");
    check(psx_mod_option_bool(0, "T_FLAG") == 1, "bool: env 1 turns on");
    set_env("T_FLAG", "2");
    check(psx_mod_option_bool(0, "T_FLAG") == 1, "bool: any other first character is on");
    set_env("T_FLAG", "0x");
    check(psx_mod_option_bool(1, "T_FLAG") == 0, "bool: only the first character counts");
    set_env("T_FLAG", NULL);

    /* widescreen: no value, 4:3 and unreadable values set nothing */
    PSXModWidescreenChoice c = { 7, 7, 7 };
    check(!apply(NULL, NULL, &c) && s_num < 0 && c.num == 7, "ws: no option, no env");
    check(!apply(NULL, "4_3", &c) && s_num < 0, "ws: 4_3 is the original view");
    check(!apply("4:3", "16_9", &c) && s_num < 0, "ws: env 4:3 wins over the option");
    check(!apply("abc", "16_9", &c) && s_num < 0, "ws: unreadable env does not fall back to the option");
    check(!apply("0:9", NULL, &c) && s_num < 0, "ws: zero numerator");
    check(!apply(NULL, "16_9_and_some_more", &c) && s_num < 0, "ws: a value too long for the option buffer is no value");

    /* each choice */
    check(apply(NULL, "16_9", &c) && s_num == 16 && s_den == 9 && s_adaptive_num < 0 && c.num == 16 && c.den == 9 && !c.fit,
          "ws: 16_9");
    check(apply(NULL, "21_9", &c) && s_num == 21 && s_den == 9 && s_adaptive_num < 0, "ws: 21_9");
    check(apply(NULL, "fit", &c) && s_num == 16 && s_den == 9 && s_adaptive_num == 21 && c.fit, "ws: fit");
    check(apply(NULL, "32_9", &c) && s_num == 21 && s_den == 9 && c.num == 21, "ws: capped at 21:9");
    /* env overrides, both separators */
    check(apply("21:9", "16_9", &c) && s_num == 21, "ws: env 21:9 over the option");
    check(apply("16_9", "4_3", &c) && s_num == 16, "ws: env with _");
    check(apply("fit", "4_3", &c) && s_adaptive_num == 21 && c.fit, "ws: env fit");
    check(apply("", "16_9", &c) && s_num == 16, "ws: empty env falls back to the option");
    check(apply(NULL, "16_9", NULL) && s_num == 16, "ws: OUT may be NULL");

    /* side fill and movie fit only after a wide aspect; env over option; unknown names set nothing */
    s_side_fill = "mirror"; s_movie_fit = "full";
    check(!apply(NULL, "4_3", &c) && s_fill < 0 && s_movie < 0, "fills: none at 4:3");
    check(apply(NULL, "16_9", &c) && s_fill == PSX_MOD_SIDE_FILL_MIRROR && s_movie == PSX_MOD_MOVIE_FIT_FILL,
          "fills: options");
    set_env("T_SIDE_FILL", "repeat"); set_env("T_MOVIE_FIT", "original");
    check(apply(NULL, "16_9", &c) && s_fill == PSX_MOD_SIDE_FILL_REPEAT && s_movie < 0, "fills: env over options");
    set_env("T_SIDE_FILL", "stretch");
    check(apply(NULL, "16_9", &c) && s_fill == PSX_MOD_SIDE_FILL_STRETCH, "fills: env stretch");
    set_env("T_SIDE_FILL", "black");
    check(apply(NULL, "16_9", &c) && s_fill == PSX_MOD_SIDE_FILL_BLACK, "fills: env black");
    set_env("T_SIDE_FILL", "purple"); set_env("T_MOVIE_FIT", NULL);
    check(apply(NULL, "16_9", &c) && s_fill < 0 && s_movie == PSX_MOD_MOVIE_FIT_FILL, "fills: unknown env name");
    set_env("T_SIDE_FILL", NULL);
    s_side_fill = NULL; s_movie_fit = NULL;
    check(apply(NULL, "16_9", &c) && s_fill < 0 && s_movie < 0, "fills: no options");
    /* a title without movie_fit */
    s_movie_fit = "full"; set_env("T_MOVIE_FIT", "full");
    reset_calls(); s_aspect = "16_9";
    check(psx_mod_apply_widescreen_options(NULL, "T_SIDE_FILL", NULL, &c) && s_movie < 0, "fills: no movie_fit option");
    set_env("T_MOVIE_FIT", NULL); s_movie_fit = NULL;
    /* no aspect env name: the option alone */
    set_env("T_WIDESCREEN", "4:3"); reset_calls(); s_aspect = "21_9";
    check(psx_mod_apply_widescreen_options(NULL, NULL, NULL, &c) && s_num == 21, "ws: NULL env name reads the option");
    set_env("T_WIDESCREEN", NULL);

    if (failures) { fprintf(stderr, "%d failure(s)\n", failures); return 1; }
    puts("PASS mod option helpers: option_is, option_bool, widescreen aspect, side fill and movie fit");
    return 0;
}
