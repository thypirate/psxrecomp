/* Included by gpu_gl_renderer.c after the high-resolution framebuffer helpers. */
#include "gpu_gl_movie_shaders.inc"

enum { FMV_FILTER_BICUBIC = 3, FMV_FILTER_ENHANCED = 4, FMV_SCALE = 4 };
static int s_fmv_override = -1;

typedef struct {
    GLuint cleanup, scaled, fbo;
    int w, h;
} FmvSurface;

typedef struct {
    GLuint id;
    GLint bounds;
} FmvPass;

static FmvPass s_fmv_clean, s_fmv_scale, s_fmv_compose;
static GLint s_fmv_compose_scale;
static int s_fmv_compiled;
static FmvSurface s_fmv_display, s_fmv_upload;
static uint32_t *s_fmv_display_pixels;
static size_t s_fmv_display_count;
static int s_fmv_display_valid;
static uint64_t s_fmv_display_updates, s_fmv_display_hits;

/* Timestamp pairs can run inside the renderer's existing elapsed queries.
 * Collection is opt-in. The render thread never waits for a query. */
enum { FMV_GPU_QUERY_COUNT = 24 };
typedef struct {
    GLuint id[2];
    int path, pending;
} FmvGpuQuery;
static FmvGpuQuery s_fmv_queries[FMV_GPU_QUERY_COUNT];
static uint64_t s_fmv_gpu_count[2], s_fmv_gpu_ns[2];
static int s_fmv_gpu_enabled;

static void fmv_gpu_poll(void) {
    for (int i = 0; i < FMV_GPU_QUERY_COUNT; ++i) {
        FmvGpuQuery *q = &s_fmv_queries[i];
        if (!q->pending) continue;
        GLint ready = 0;
        p_glGetQueryObjectiv(q->id[1], GL_QUERY_RESULT_AVAILABLE, &ready);
        if (!ready) continue;
        GLuint64 begin = 0, end = 0;
        p_glGetQueryObjectui64v(q->id[0], GL_QUERY_RESULT, &begin);
        p_glGetQueryObjectui64v(q->id[1], GL_QUERY_RESULT, &end);
        if (end >= begin) {
            s_fmv_gpu_count[q->path]++;
            s_fmv_gpu_ns[q->path] += end - begin;
        }
        q->pending = 0;
    }
}

static FmvGpuQuery *fmv_gpu_begin(int path) {
    if (!s_fmv_gpu_enabled) return NULL;
    fmv_gpu_poll();
    for (int i = 0; i < FMV_GPU_QUERY_COUNT; ++i) {
        FmvGpuQuery *q = &s_fmv_queries[i];
        if (q->pending) continue;
        if (!q->id[0]) p_glGenQueries(2, q->id);
        p_glQueryCounter(q->id[0], GL_TIMESTAMP);
        q->path = path;
        return q;
    }
    return NULL;
}

static void fmv_gpu_end(FmvGpuQuery *q) {
    if (!q) return;
    p_glQueryCounter(q->id[1], GL_TIMESTAMP);
    q->pending = 1;
}

static int fmv_compile(void) {
    if (!s_fmv_compiled) {
        s_fmv_compiled = 1;
        s_fmv_clean.id = build_program(PACK_VS, FMV_CLEAN_FS);
        s_fmv_scale.id = build_program(PACK_VS, FMV_SCALE_FS);
        s_fmv_compose.id = build_program(PACK_VS, FMV_COMPOSE_FS);
        if (s_fmv_clean.id) s_fmv_clean.bounds = p_glGetUniformLocation(s_fmv_clean.id, "u_bounds");
        if (s_fmv_scale.id) s_fmv_scale.bounds = p_glGetUniformLocation(s_fmv_scale.id, "u_bounds");
        if (s_fmv_compose.id) {
            s_fmv_compose.bounds = p_glGetUniformLocation(s_fmv_compose.id, "u_bounds");
            s_fmv_compose_scale = p_glGetUniformLocation(s_fmv_compose.id, "u_scale");
        }
    }
    return s_fmv_clean.id && s_fmv_scale.id && s_fmv_compose.id;
}

static DirtyRect fmv_grow(DirtyRect r, const DirtyRect *bounds, int n) {
    r.x0 = r.x0 - n > bounds->x0 ? r.x0 - n : bounds->x0;
    r.y0 = r.y0 - n > bounds->y0 ? r.y0 - n : bounds->y0;
    r.x1 = r.x1 + n < bounds->x1 ? r.x1 + n : bounds->x1;
    r.y1 = r.y1 + n < bounds->y1 ? r.y1 + n : bounds->y1;
    return r;
}

static void fmv_scissor(const DirtyRect *r, int scale) {
    glScissor(r->x0 * scale, r->y0 * scale,
              (r->x1 - r->x0 + 1) * scale, (r->y1 - r->y0 + 1) * scale);
}

static void fmv_bind_pass(FmvPass pass, GLuint tex, const DirtyRect *bounds) {
    p_glUseProgram(pass.id);  /* sampler uniforms use texture unit zero */
    p_glActiveTexture(PSXGL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    p_glUniform4i(pass.bounds, bounds->x0, bounds->y0, bounds->x1, bounds->y1);
    p_glBindVertexArray(s_present_vao);
}

static int fmv_surface_size(FmvSurface *s, int w, int h) {
    if (s->w == w && s->h == h) return 1;
    if (w <= 0 || h <= 0 || w > s_gl_max_dim / FMV_SCALE || h > s_gl_max_dim / FMV_SCALE)
        return 0;
    if (!s->fbo) p_glGenFramebuffers(1, &s->fbo);
    if (!s->cleanup) glGenTextures(1, &s->cleanup);
    if (!s->scaled) glGenTextures(1, &s->scaled);
    p_glActiveTexture(PSXGL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, s->cleanup);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, s->scaled);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w * FMV_SCALE, h * FMV_SCALE, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    p_glBindFramebuffer(PSXGL_FRAMEBUFFER, s->fbo);
    p_glFramebufferTexture2D(PSXGL_FRAMEBUFFER, PSXGL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s->cleanup, 0);
    const int cleanup_ok = p_glCheckFramebufferStatus(PSXGL_FRAMEBUFFER) == PSXGL_FRAMEBUFFER_COMPLETE;
    p_glFramebufferTexture2D(PSXGL_FRAMEBUFFER, PSXGL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s->scaled, 0);
    const int scaled_ok = p_glCheckFramebufferStatus(PSXGL_FRAMEBUFFER) == PSXGL_FRAMEBUFFER_COMPLETE;
    p_glBindFramebuffer(PSXGL_FRAMEBUFFER, 0);
    s->w = cleanup_ok && scaled_ok ? w : 0;
    s->h = cleanup_ok && scaled_ok ? h : 0;
    return s->w != 0;
}

/* Source and scratch coordinates have the same origin. On a partial upload,
 * recompute enough beyond the dirty region for both the directional filter and the
 * final linear fetch. Only the draw to the destination modifies the HR FBO. */
static void fmv_reconstruct(FmvSurface *s, GLuint src, const DirtyRect *bounds,
                            const DirtyRect *region) {
    const DirtyRect upscale = fmv_grow(*region, bounds, 1);
    const DirtyRect clean = fmv_grow(upscale, bounds, 1);
    glDisable(GL_BLEND);
    glDisable(GL_STENCIL_TEST);
    glEnable(GL_SCISSOR_TEST);
    p_glBindFramebuffer(PSXGL_FRAMEBUFFER, s->fbo);
    p_glFramebufferTexture2D(PSXGL_FRAMEBUFFER, PSXGL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s->cleanup, 0);
    glViewport(0, 0, s->w, s->h);
    fmv_scissor(&clean, 1);
    fmv_bind_pass(s_fmv_clean, src, bounds);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    p_glFramebufferTexture2D(PSXGL_FRAMEBUFFER, PSXGL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s->scaled, 0);
    glViewport(0, 0, s->w * FMV_SCALE, s->h * FMV_SCALE);
    fmv_scissor(&upscale, FMV_SCALE);
    fmv_bind_pass(s_fmv_scale, s->cleanup, bounds);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    p_glBindFramebuffer(PSXGL_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST);
}

static void fmv_release(void) {
    /* The GL resources belong to the context being destroyed. */
    s_fmv_clean = s_fmv_scale = s_fmv_compose = (FmvPass){0};
    s_fmv_display = s_fmv_upload = (FmvSurface){0};
    s_fmv_compiled = s_fmv_gpu_enabled = s_fmv_display_valid = 0;
    s_fmv_override = -1;
    memset(s_fmv_queries, 0, sizeof s_fmv_queries);
    memset(s_fmv_gpu_count, 0, sizeof s_fmv_gpu_count);
    memset(s_fmv_gpu_ns, 0, sizeof s_fmv_gpu_ns);
    s_fmv_display_updates = s_fmv_display_hits = 0;
    free(s_fmv_display_pixels);
    s_fmv_display_pixels = NULL;
    s_fmv_display_count = 0;
}
