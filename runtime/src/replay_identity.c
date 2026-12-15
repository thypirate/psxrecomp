/* Player replay identity. See replay_identity.h. */
#include "replay_identity.h"
#include "psx_sha256.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <pthread.h>
#endif

#ifndef PSX_FRAMEWORK_COMMIT
#define PSX_FRAMEWORK_COMMIT ""
#endif
#define PATH_BYTES 4096u

/* The product fields are owned by the caller's thread (set_product and the
 * identity calls); the worker only reads its own copy of the disc path. */
static char s_serial[REPLAY_FILE_TEXT], s_disc[PATH_BYTES], s_bios_stem[REPLAY_FILE_TEXT];

/* The disc digest job. Everything in it is guarded by the lock below; the
 * worker writes the result once and signals. A failed digest is reported
 * once and then forgotten, so the next request reads the image again (as the
 * synchronous digest did). */
enum { DIGEST_IDLE = 0, DIGEST_RUNNING, DIGEST_DONE };
static struct {
    int state;
    int cancel;       /* set_product or shutdown: stop at the next chunk */
    int thread_live;  /* a worker thread to join */
    unsigned generation; /* changes with every set_product; never 0 */
    char path[PATH_BYTES];
    const char *error;
    uint32_t kind;
    uint8_t digest[32];
} s_job = {DIGEST_IDLE, 0, 0, 1u, "", NULL, 0, {0}};
static const char k_stopped[] = "the disc digest was stopped";

#ifdef _WIN32
static SRWLOCK s_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE s_done = CONDITION_VARIABLE_INIT;
static HANDLE s_thread;
static void job_lock(void) { AcquireSRWLockExclusive(&s_lock); }
static void job_unlock(void) { ReleaseSRWLockExclusive(&s_lock); }
static void job_wait(void) { SleepConditionVariableSRW(&s_done, &s_lock, INFINITE, 0); }
static void job_signal(void) { WakeAllConditionVariable(&s_done); }
#else
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_done = PTHREAD_COND_INITIALIZER;
static pthread_t s_thread;
static void job_lock(void) { pthread_mutex_lock(&s_lock); }
static void job_unlock(void) { pthread_mutex_unlock(&s_lock); }
static void job_wait(void) { pthread_cond_wait(&s_done, &s_lock); }
static void job_signal(void) { pthread_cond_broadcast(&s_done); }
#endif

static int job_cancelled(void)
{
    int cancel;
    job_lock();
    cancel = s_job.cancel;
    job_unlock();
    return cancel;
}

static void hex(const uint8_t *bytes, unsigned n, char *out)
{
    static const char digits[] = "0123456789abcdef";
    for (unsigned i = 0; i < n; ++i) {
        out[2 * i] = digits[bytes[i] >> 4];
        out[2 * i + 1] = digits[bytes[i] & 15];
    }
    out[2 * n] = 0;
}

static void copy_text(char *dst, size_t size, const char *src)
{
    size_t n = src ? strlen(src) : 0;
    if (n >= size) n = size - 1;
    if (n) memcpy(dst, src, n);
    dst[n] = 0;
}

static void job_stop_and_join(void);
static void job_at_exit(void) { job_stop_and_join(); }

void replay_identity_set_product(const char *disc_serial, const char *disc_path, const char *bios_path)
{
    static int exit_hooked;
    const char *base = bios_path ? bios_path : "", *dot;
    size_t n;
    if (!exit_hooked) exit_hooked = atexit(job_at_exit) == 0;
    job_stop_and_join();
    job_lock();
    if (++s_job.generation == 0) s_job.generation = 1;
    job_unlock();
    copy_text(s_serial, sizeof s_serial, disc_serial);
    copy_text(s_disc, sizeof s_disc, disc_path);
    for (const char *p = base; *p; ++p)
        if (*p == '/' || *p == '\\') base = p + 1;
    dot = strrchr(base, '.');
    n = dot && dot != base ? (size_t)(dot - base) : strlen(base);
    if (n >= sizeof s_bios_stem) n = sizeof s_bios_stem - 1;
    memcpy(s_bios_stem, base, n);
    s_bios_stem[n] = 0;
}

/* 1 = hashed, 0 = cannot read, -1 = stopped (`cancellable`: the worker). */
static int file_sha256(const char *path, uint8_t out[32], int cancellable)
{
    const size_t chunk_bytes = (size_t)1 << 16;
    FILE *f = fopen(path, "rb");
    uint8_t *chunk = f ? (uint8_t *)malloc(chunk_bytes) : NULL;
    size_t n;
    int failed, stopped = 0;
    psx_sha256_ctx ctx;
    if (!chunk) {
        if (f) fclose(f);
        return 0;
    }
    psx_sha256_init(&ctx);
    while ((n = fread(chunk, 1, chunk_bytes, f)) > 0) {
        psx_sha256_update(&ctx, chunk, n);
        if (cancellable && job_cancelled()) {
            stopped = 1;
            break;
        }
    }
    failed = ferror(f);
    free(chunk);
    fclose(f);
    if (stopped) return -1;
    if (failed) return 0;
    psx_sha256_final(&ctx, out);
    return 1;
}

static int ends_with_ci(const char *text, const char *suffix)
{
    size_t a = strlen(text), b = strlen(suffix);
    if (a < b) return 0;
    for (size_t i = 0; i < b; ++i)
        if (tolower((unsigned char)text[a - b + i]) != tolower((unsigned char)suffix[i])) return 0;
    return 1;
}

static int word_ci(const char *p, const char *word)
{
    for (; *word; ++p, ++word)
        if (toupper((unsigned char)*p) != *word) return 0;
    return 1;
}

/* One cue line: 0 when not a FILE line, 1 with `name` for a quoted BINARY
 * FILE line, -1 for any other FILE line. */
static int cue_file_line(const char *line, char *name, size_t size)
{
    const char *p = line, *start;
    while (isspace((unsigned char)*p)) ++p;
    if (!word_ci(p, "FILE") || isalnum((unsigned char)p[4]) || p[4] == '_') return 0;
    p += 4;
    if (!isspace((unsigned char)*p)) return -1;
    while (isspace((unsigned char)*p)) ++p;
    if (*p++ != '"') return -1;
    start = p;
    while (*p && *p != '"' && *p != '\r' && *p != '\n') ++p;
    if (*p != '"' || p == start || (size_t)(p - start) >= size) return -1;
    memcpy(name, start, (size_t)(p - start));
    name[p - start] = 0;
    ++p;
    if (!isspace((unsigned char)*p)) return -1;
    while (isspace((unsigned char)*p)) ++p;
    if (!word_ci(p, "BINARY")) return -1;
    p += 6;
    while (isspace((unsigned char)*p)) ++p;
    return *p ? -1 : 1;
}

/* Both the caller's thread and the worker run this: no static buffers. */
static const char *disc_digest(const char *path, uint32_t *kind, uint8_t out[32], int cancellable)
{
    enum { DIR = 0, NAME = PATH_BYTES, TRACK = 2 * PATH_BYTES };
    char *paths = NULL, *dir, *name, *track;
    uint8_t digest[32];
    char text[65];
    const char *error = NULL;
    size_t dir_len = 0;
    int tracks = 0, hashed;
    psx_sha256_ctx ctx;
    FILE *f;
    char *cue, *line;
    long size;
    if (!path || !path[0]) return "no disc is mounted";
    hashed = file_sha256(path, digest, cancellable);
    if (hashed < 0) return k_stopped;
    if (!hashed) return "cannot read the disc image";
    if (!ends_with_ci(path, ".cue")) {
        *kind = REPLAY_DISC_DIGEST_FILE;
        memcpy(out, digest, 32);
        return NULL;
    }
    f = fopen(path, "rb");
    if (!f || fseek(f, 0, SEEK_END) || (size = ftell(f)) < 0 || size > (1L << 20) || fseek(f, 0, SEEK_SET)) {
        if (f) fclose(f);
        return "cannot read the cue sheet";
    }
    cue = (char *)malloc((size_t)size + 1);
    if (!cue || fread(cue, 1, (size_t)size, f) != (size_t)size) {
        free(cue);
        fclose(f);
        return "cannot read the cue sheet";
    }
    fclose(f);
    cue[size] = 0;
    for (size_t i = 0; path[i]; ++i)
        if (path[i] == '/' || path[i] == '\\') dir_len = i + 1;
    if (dir_len >= PATH_BYTES) { free(cue); return "cue track path too long"; }
    if (!(paths = (char *)malloc(3 * PATH_BYTES))) { free(cue); return "out of memory"; }
    dir = paths + DIR;
    name = paths + NAME;
    track = paths + TRACK;
    memcpy(dir, path, dir_len);
    psx_sha256_init(&ctx);
    hex(digest, 32, text);
    psx_sha256_update(&ctx, (const uint8_t *)text, 64);
    line = cue;
    if (size >= 3 && (unsigned char)line[0] == 0xEF && (unsigned char)line[1] == 0xBB &&
        (unsigned char)line[2] == 0xBF) line += 3;
    while (!error && line && *line) {
        char *next = strpbrk(line, "\r\n");
        int kind_line;
        if (next) *next++ = 0;
        kind_line = cue_file_line(line, name, PATH_BYTES);
        if (kind_line < 0) error = "cue FILE line is not a quoted BINARY track";
        else if (kind_line > 0) {
            if (dir_len + strlen(name) >= PATH_BYTES) error = "cue track path too long";
            else {
                memcpy(track, dir, dir_len);
                strcpy(track + dir_len, name);
                hashed = file_sha256(track, digest, cancellable);
                if (hashed < 0) error = k_stopped;
                else if (!hashed) error = "cannot read a cue track";
                else {
                    hex(digest, 32, text);
                    psx_sha256_update(&ctx, (const uint8_t *)"\n", 1);
                    psx_sha256_update(&ctx, (const uint8_t *)text, 64);
                    ++tracks;
                }
            }
        }
        line = next;
    }
    free(cue);
    free(paths);
    if (error) return error;
    if (!tracks) return "cue sheet has no tracks";
    psx_sha256_final(&ctx, out);
    *kind = REPLAY_DISC_DIGEST_CUE;
    return NULL;
}

const char *replay_identity_disc_digest(const char *path, uint32_t *kind, uint8_t out[32])
{
    return disc_digest(path, kind, out, 0);
}

/* ---- The digest worker ---- */

#ifdef _WIN32
static DWORD WINAPI digest_worker(LPVOID arg)
#else
static void *digest_worker(void *arg)
#endif
{
    uint32_t kind = 0;
    uint8_t digest[32];
    /* s_job.path is written only while no job runs. */
    const char *error = disc_digest(s_job.path, &kind, digest, arg != NULL);
    job_lock();
    s_job.error = error;
    s_job.kind = kind;
    if (!error) memcpy(s_job.digest, digest, 32);
    s_job.state = DIGEST_DONE;
    job_signal();
    job_unlock();
    return 0;
}

/* Locked. The previous worker has finished (DONE seen or never started), so
 * the join is short. */
static void job_join_locked(void)
{
    if (!s_job.thread_live) return;
#ifdef _WIN32
    WaitForSingleObject(s_thread, INFINITE);
    CloseHandle(s_thread);
    s_thread = NULL;
#else
    pthread_join(s_thread, NULL);
#endif
    s_job.thread_live = 0;
}

/* Locked, state IDLE: starts the worker on the product's disc. Without a
 * thread the digest is taken here, as before. */
static void job_start_locked(void)
{
    int started;
    job_join_locked();
    copy_text(s_job.path, sizeof s_job.path, s_disc);
    s_job.cancel = 0;
    s_job.error = NULL;
    s_job.kind = 0;
    s_job.state = DIGEST_RUNNING;
#ifdef _WIN32
    s_thread = CreateThread(NULL, 0, digest_worker, (LPVOID)1, 0, NULL);
    started = s_thread != NULL;
    /* Whole-image reads must not take time from the game's own threads. */
    if (started) SetThreadPriority(s_thread, THREAD_PRIORITY_BELOW_NORMAL);
#else
    started = pthread_create(&s_thread, NULL, digest_worker, (void *)1) == 0;
#endif
    s_job.thread_live = started;
    if (!started) {
        job_unlock();
        digest_worker(NULL);
        job_lock();
    }
}

static void job_stop_and_join(void)
{
    job_lock();
    if (s_job.state == DIGEST_RUNNING) s_job.cancel = 1;
    while (s_job.state == DIGEST_RUNNING) job_wait();
    job_join_locked();
    s_job.state = DIGEST_IDLE;
    s_job.cancel = 0;
    job_unlock();
}

/* Locked. 1 = digest in kind/out, 0 = failed (reason in *error; the failure
 * is forgotten so the next request reads again), -1 = still being taken. */
static int job_take_locked(int wait, uint32_t *kind, uint8_t out[32], const char **error)
{
    if (s_job.state == DIGEST_IDLE) job_start_locked();
#ifdef _WIN32
    /* A thread now waits for the digest (a replay is written: a save state
     * was loaded, the game quits or changes disc). The worker no longer
     * yields to the game's threads: at below-normal priority, with other work
     * on the game's CPUs, it held the waiting main thread for more than 20 s
     * with no frames (4.5-9.6 s at the waiter's priority). It takes the
     * waiter's priority. */
    if (wait && s_job.state == DIGEST_RUNNING && s_job.thread_live && s_thread)
        SetThreadPriority(s_thread, GetThreadPriority(GetCurrentThread()));
#endif
    while (wait && s_job.state == DIGEST_RUNNING) job_wait();
    if (s_job.state == DIGEST_RUNNING) return -1;
    job_join_locked();
    if (s_job.error) {
        *error = s_job.error;
        s_job.state = DIGEST_IDLE;
        return 0;
    }
    *kind = s_job.kind;
    memcpy(out, s_job.digest, 32);
    return 1;
}

void replay_identity_prefetch(void)
{
    if (!s_serial[0] || !s_bios_stem[0]) return;
    job_lock();
    if (s_job.state == DIGEST_IDLE) job_start_locked();
    job_unlock();
}

void replay_identity_shutdown(void) { job_stop_and_join(); }

const char *replay_identity_boot_mode(int call_hle, int boot_skip)
{
    if (call_hle && boot_skip) return "hle";
    if (call_hle) return "hle-calls";
    if (boot_skip) return "hle-boot";
    return "lle";
}

static int valid_commit(const char *c)
{
    if (strlen(c) != 40) return 0;
    for (unsigned i = 0; i < 40; ++i)
        if (!((c[i] >= '0' && c[i] <= '9') || (c[i] >= 'a' && c[i] <= 'f'))) return 0;
    return 1;
}

/* `wait`: 1 waits for the digest, 0 leaves it out while it is being taken
 * (*ticket then names it). */
static int identity_fill(ReplayIdentity *id, int call_hle, int boot_skip, int wait, unsigned *ticket,
                         char *why, size_t why_size)
{
    const char *commit = PSX_FRAMEWORK_COMMIT;
    const char *error = NULL;
    uint32_t kind = 0;
    uint8_t digest[32] = {0};
    int taken = 0;
    unsigned generation = 0;
    if (!s_serial[0] || !s_bios_stem[0]) error = "a disc with a boot serial and a BIOS file are required";
    else {
        job_lock();
        taken = job_take_locked(wait, &kind, digest, &error);
        generation = s_job.generation;
        job_unlock();
    }
    if (error) {
        snprintf(why, why_size, "%s", error);
        return 0;
    }
    memset(id, 0, sizeof *id);
    /* A build outside a git checkout has no commit: a placeholder that never
     * matches, so playback warns. */
    copy_text(id->build, sizeof id->build,
              valid_commit(commit) ? commit : "0000000000000000000000000000000000000000");
    copy_text(id->disc_serial, sizeof id->disc_serial, s_serial);
    copy_text(id->bios_stem, sizeof id->bios_stem, s_bios_stem);
    copy_text(id->boot_mode, sizeof id->boot_mode, replay_identity_boot_mode(call_hle, boot_skip));
    if (ticket) *ticket = taken > 0 ? 0u : generation;
    if (taken > 0) {
        id->disc_digest_kind = kind;
        memcpy(id->disc_digest, digest, 32);
    }
    return 1;
}

int replay_identity_current(ReplayIdentity *id, int call_hle, int boot_skip, char *why, size_t why_size)
{
    return identity_fill(id, call_hle, boot_skip, 1, NULL, why, why_size);
}

int replay_identity_current_deferred(ReplayIdentity *id, int call_hle, int boot_skip, unsigned *ticket,
                                     char *why, size_t why_size)
{
    return identity_fill(id, call_hle, boot_skip, 0, ticket, why, why_size);
}

int replay_identity_complete(ReplayIdentity *id, unsigned ticket, char *why, size_t why_size)
{
    const char *error = NULL;
    uint32_t kind = 0;
    uint8_t digest[32];
    if (!ticket) return 1;
    job_lock();
    if (ticket != s_job.generation) error = "the disc changed while the replay was recorded";
    else (void)job_take_locked(1, &kind, digest, &error);
    job_unlock();
    if (error) {
        snprintf(why, why_size, "%s", error);
        return 0;
    }
    id->disc_digest_kind = kind;
    memcpy(id->disc_digest, digest, 32);
    return 1;
}

void replay_identity_line_value(const char *lines, const char *key, char *out, size_t cap)
{
    const size_t k = strlen(key);
    out[0] = 0;
    for (const char *p = lines; p && *p;) {
        const char *end = strchr(p, '\n');
        const size_t n = end ? (size_t)(end - p) : strlen(p);
        if (n > k && !strncmp(p, key, k) && p[k] == '=') {
            snprintf(out, cap, "%.*s", (int)(n - k - 1), p + k + 1);
            return;
        }
        p = end ? end + 1 : p + n;
    }
}

static int same_text_ci(const char *a, const char *b)
{
    for (; *a && *b; ++a, ++b)
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
    return *a == *b;
}

ReplayIdentityMatch replay_identity_check(const ReplayIdentity *rec, const char *rec_product,
                                          const ReplayIdentity *player, const char *player_product,
                                          char *why, size_t why_size)
{
    char rec_crc[64], player_crc[64], rec_exe[80], player_exe[80];
    const char *error = NULL;
    replay_identity_line_value(rec_product, "bios_crc32", rec_crc, sizeof rec_crc);
    replay_identity_line_value(player_product, "bios_crc32", player_crc, sizeof player_crc);
    replay_identity_line_value(rec_product, "exe_sha256", rec_exe, sizeof rec_exe);
    replay_identity_line_value(player_product, "exe_sha256", player_exe, sizeof player_exe);
    if (strcmp(rec->disc_serial, player->disc_serial) || rec->disc_digest_kind != player->disc_digest_kind ||
        memcmp(rec->disc_digest, player->disc_digest, 32))
        error = "it was recorded on a different game or disc image";
    else if (rec_crc[0] && player_crc[0] ? !same_text_ci(rec_crc, player_crc)
                                         : !same_text_ci(rec->bios_stem, player->bios_stem))
        error = "it was recorded with a different BIOS";
    else if (strcmp(rec->boot_mode, player->boot_mode))
        error = "it was recorded with a different boot mode";
    if (error) {
        if (why && why_size) snprintf(why, why_size, "%s", error);
        return REPLAY_IDENTITY_REFUSE;
    }
    if (why && why_size) why[0] = 0;
    if (strcmp(rec->build, player->build) || (rec_exe[0] && player_exe[0] && strcmp(rec_exe, player_exe)))
        return REPLAY_IDENTITY_OTHER_BUILD;
    return REPLAY_IDENTITY_SAME_BUILD;
}
