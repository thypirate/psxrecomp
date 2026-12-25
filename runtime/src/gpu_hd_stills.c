/* gpu_hd_stills.c -- HD replacement of full-screen still pictures (see
 * gpu_hd_stills.h). All calls except the worker come from the render thread. */
#include "gpu_hd_stills.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "psx_sdl.h"

#define STBI_NO_STDIO
#include "../third_party/stb_image.h"

#define STILL_MAX        256
#define STILL_FILE_MAX   (64u * 1024u * 1024u)
#define STILL_DIM_MAX    8192
#define STILL_PIN_MAX    (256u * 1024u * 1024u)   /* decoded pictures that always stay */
#define STILL_NEAR       2                        /* neighbours of the last shown picture kept */

enum { ST_WAITING, ST_DECODING, ST_READY, ST_FAILED };

typedef struct Still {
    uint64_t hash;
    int nw, nh;
    char file[128];
    int state;
    int users;
    uint8_t *rgba;
    int w, h;
    uint64_t drawn;
} Still;

static int s_init;
static char s_root[1024];
static Still s_still[STILL_MAX];
static int s_n;
static SDL_mutex *s_mutex;
static SDL_cond *s_cond;
static SDL_Thread *s_worker;
static int s_stopping;
static size_t s_kept;                    /* bytes in ST_READY pictures */
static int s_pinned;                     /* entries [0, s_pinned) always stay */
static int s_near = -1;                  /* last shown entry; its neighbours are decoded ahead */
static uint64_t s_checked, s_matched, s_drawn, s_late;
static int s_last = -1;
static double s_max_ms;

static uint8_t *read_all(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    uint8_t *b = NULL;
    long n = -1;
    if (fseek(f, 0, SEEK_END) == 0) n = ftell(f);
    if (n > 0 && (unsigned long)n <= STILL_FILE_MAX && fseek(f, 0, SEEK_SET) == 0) {
        b = (uint8_t *)malloc((size_t)n + 1);
        if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
        if (b) { b[n] = 0; *len = (size_t)n; }
    }
    fclose(f);
    return b;
}

/* No lock held: only touches the entry's constant fields and the results. */
static uint8_t *decode(const Still *e, int *w, int *h) {
    char path[1200];
    snprintf(path, sizeof path, "%s/%s", s_root, e->file);
    size_t len = 0;
    uint8_t *file = read_all(path, &len), *px = NULL;
    int comp = 0;
    if (file && stbi_info_from_memory(file, (int)len, w, h, &comp) &&
        *w > 0 && *h > 0 && *w <= STILL_DIM_MAX && *h <= STILL_DIM_MAX)
        px = stbi_load_from_memory(file, (int)len, w, h, &comp, 4);
    free(file);
    if (!px) fprintf(stderr, "psxrecomp: HD still %s cannot be read\n", e->file);
    return px;
}

/* Lock held on entry and exit; released while the file is decoded. */
static void decode_entry(Still *e) {
    int w = 0, h = 0;
    e->state = ST_DECODING;
    SDL_UnlockMutex(s_mutex);
    uint8_t *px = decode(e, &w, &h);
    SDL_LockMutex(s_mutex);
    e->rgba = px;
    e->w = w;
    e->h = h;
    e->state = px ? ST_READY : ST_FAILED;
    if (px) s_kept += (size_t)w * (size_t)h * 4;
    SDL_CondBroadcast(s_cond);
}

static void drop_picture(Still *e) {
    s_kept -= (size_t)e->w * (size_t)e->h * 4;
    stbi_image_free(e->rgba);
    e->rgba = NULL;
    e->state = ST_WAITING;
}

static int wanted(int i) {
    return i < s_pinned || (s_near >= 0 && abs(i - s_near) <= STILL_NEAR);
}

static void drop_unwanted(void) {
    for (int i = 0; i < s_n; i++)
        if (s_still[i].state == ST_READY && !s_still[i].users && !wanted(i))
            drop_picture(&s_still[i]);
}

/* The next picture to decode ahead: closest to the last shown one, the
 * following page before the previous one. */
static int next_near(void) {
    for (int d = 1; s_near >= 0 && d <= STILL_NEAR; d++)
        for (int k = 0; k < 2; k++) {
            const int i = k ? s_near - d : s_near + d;
            if (i >= 0 && i < s_n && s_still[i].state == ST_WAITING) return i;
        }
    return -1;
}

/* First decodes the start of the index, which stays in memory, then the pages
 * around the one on screen. */
static int worker_main(void *arg) {
    (void)arg;
    SDL_LockMutex(s_mutex);
    int pinning = 1;
    while (!s_stopping) {
        int i = next_near();
        if (i < 0 && pinning) {
            if (s_pinned < s_n && s_kept < STILL_PIN_MAX) i = s_pinned++;
            else pinning = 0;
        }
        if (i < 0) SDL_CondWait(s_cond, s_mutex);
        else if (s_still[i].state == ST_WAITING) {
            decode_entry(&s_still[i]);
            drop_unwanted();
        }
    }
    SDL_UnlockMutex(s_mutex);
    return 0;
}

void gpu_hd_stills_init(void) {
    if (s_init) return;
    s_init = 1;
    const char *env = getenv("PSX_HD_STILLS_DIR");
    if (env && env[0] == '0' && env[1] == 0) return;
    int n;
    if (env && env[0]) n = snprintf(s_root, sizeof s_root, "%s", env);
    else {
        const char *base = SDL_GetBasePath();
        n = snprintf(s_root, sizeof s_root, "%shd_stills", base ? base : "");
#if !defined(PSX_SDL3)
        SDL_free((void *)base);
#endif
    }
    if (n < 0 || (size_t)n >= sizeof s_root) return;
    char path[1200];
    snprintf(path, sizeof path, "%s/index.txt", s_root);
    size_t len = 0;
    char *txt = (char *)read_all(path, &len);
    if (!txt) return;
    for (char *line = txt; line && *line && s_n < STILL_MAX;) {
        char *end = strpbrk(line, "\r\n");
        if (end) *end = 0;
        Still e;
        memset(&e, 0, sizeof e);
        if (line[0] != '#' &&
            sscanf(line, "%16" SCNx64 " %d %d %127s", &e.hash, &e.nw, &e.nh, e.file) == 4 &&
            e.nw > 0 && e.nw <= 1024 && e.nh > 0 && e.nh <= 512 &&
            !strpbrk(e.file, "/\\:") && strcmp(e.file, "..") != 0)
            s_still[s_n++] = e;
        line = end ? end + 1 : NULL;
        while (line && (*line == '\r' || *line == '\n')) line++;
    }
    free(txt);
    if (!s_n) return;
    s_mutex = SDL_CreateMutex();
    s_cond = SDL_CreateCond();
    if (!s_mutex || !s_cond) { s_n = 0; return; }
    /* Without a worker every picture is decoded when it is first shown. */
    s_worker = SDL_CreateThread(worker_main, "hd stills", NULL);
    fprintf(stdout, "psxrecomp: HD stills: %d pictures in %s\n", s_n, s_root);
}

void gpu_hd_stills_shutdown(void) {
    if (s_mutex) {
        SDL_LockMutex(s_mutex);
        s_stopping = 1;
        SDL_CondBroadcast(s_cond);
        SDL_UnlockMutex(s_mutex);
        if (s_worker) SDL_WaitThread(s_worker, NULL);
    }
    for (int i = 0; i < s_n; i++)
        if (s_still[i].rgba) stbi_image_free(s_still[i].rgba);
    memset(s_still, 0, sizeof s_still);
    if (s_cond) SDL_DestroyCond(s_cond);
    if (s_mutex) SDL_DestroyMutex(s_mutex);
    s_cond = NULL;
    s_mutex = NULL;
    s_worker = NULL;
    s_kept = 0;
    s_n = s_init = s_stopping = 0;
    s_last = s_near = -1;
    s_pinned = 0;
}

int gpu_hd_stills_match(const uint16_t *px, int stride, int w, int h) {
    int sized = 0;
    for (int i = 0; i < s_n && !sized; i++)
        sized = s_still[i].nw == w && s_still[i].nh == h;
    if (!sized) return -1;
    s_checked++;
    uint64_t hash = 0xcbf29ce484222325ull;
    for (int y = 0; y < h; y++) {
        const uint16_t *row = px + (size_t)y * (size_t)stride;
        for (int x = 0; x < w; x++) {
            hash = (hash ^ (row[x] & 0xFFu)) * 0x100000001b3ull;
            hash = (hash ^ ((row[x] >> 8) & 0x7Fu)) * 0x100000001b3ull;
        }
    }
    for (int i = 0; i < s_n; i++)
        if (s_still[i].hash == hash && s_still[i].nw == w && s_still[i].nh == h) {
            s_matched++;
            return i;
        }
    return -1;
}

int gpu_hd_stills_match_vram(const uint16_t *vram, int from, int *next, int *x, int *y) {
    static const int origin_y[] = { 0, 240, 256 };
    const int origins = (int)(sizeof origin_y / sizeof origin_y[0]);
    /* One candidate = one origin and one distinct picture size. */
    for (int c = from; c < origins * s_n; c++) {
        const int oy = origin_y[c / s_n], i = c % s_n;
        const int w = s_still[i].nw, h = s_still[i].nh;
        int seen = oy + h > 512;
        for (int k = 0; k < i && !seen; k++) seen = s_still[k].nw == w && s_still[k].nh == h;
        if (seen) continue;
        const int m = gpu_hd_stills_match(vram + (size_t)oy * 1024, 1024, w, h);
        if (m < 0) continue;
        *next = c + 1;
        *x = 0;
        *y = oy;
        return m;
    }
    return -1;
}

int gpu_hd_stills_acquire(int entry, HdStillImage *out) {
    if (entry < 0 || entry >= s_n) return 0;
    Still *e = &s_still[entry];
    SDL_LockMutex(s_mutex);
    if (e->state == ST_WAITING || e->state == ST_DECODING) s_late++;
    while (e->state == ST_DECODING) SDL_CondWait(s_cond, s_mutex);
    if (e->state == ST_WAITING) decode_entry(e);
    const int ok = e->state == ST_READY;
    if (ok) {
        e->users++;
        out->rgba = e->rgba;
        out->w = e->w;
        out->h = e->h;
        out->native_w = e->nw;
        out->native_h = e->nh;
    }
    SDL_UnlockMutex(s_mutex);
    return ok;
}

void gpu_hd_stills_release(int entry) {
    if (entry < 0 || entry >= s_n) return;
    Still *e = &s_still[entry];
    SDL_LockMutex(s_mutex);
    if (e->users > 0) e->users--;
    if (s_near != entry) {
        s_near = entry;
        SDL_CondBroadcast(s_cond);
    }
    drop_unwanted();
    SDL_UnlockMutex(s_mutex);
}

void gpu_hd_stills_note_drawn(int entry, double ms) {
    if (entry < 0 || entry >= s_n) return;
    s_still[entry].drawn++;
    s_drawn++;
    s_last = entry;
    if (ms > s_max_ms) s_max_ms = ms;
}

int gpu_hd_stills_debug_json(char *out, size_t capacity) {
    int ready = 0, failed = 0;
    size_t kept = 0;
    if (s_mutex) {
        SDL_LockMutex(s_mutex);
        for (int i = 0; i < s_n; i++) {
            ready += s_still[i].state == ST_READY;
            failed += s_still[i].state == ST_FAILED;
        }
        kept = s_kept;
        SDL_UnlockMutex(s_mutex);
    }
    return snprintf(out, capacity,
                    "\"entries\":%d,\"ready\":%d,\"failed\":%d,\"kept_mib\":%u,"
                    "\"checked\":%" PRIu64 ",\"matched\":%" PRIu64 ",\"drawn\":%" PRIu64
                    ",\"late\":%" PRIu64 ",\"max_ms\":%.2f,\"last\":\"%s\"",
                    s_n, ready, failed, (unsigned)(kept >> 20), s_checked, s_matched,
                    s_drawn, s_late, s_max_ms, s_last >= 0 ? s_still[s_last].file : "");
}
