/* gl_sampler_audit.inc - included by gpu_gl_renderer.c before its first draw.
 *
 * Sampler audit (debug cmd "gl_sampler_audit", env PSX_GL_SAMPLER_AUDIT=1).
 * While armed, every glDrawArrays in the renderer first checks each active
 * sampler of the current program against the texture bound on its unit, by
 * the OpenGL completeness and sampler-type rules:
 *   - no texture bound (name 0) or an empty level 0;
 *   - integer texture on a float sampler, or float texture on an integer one;
 *   - integer texture with a LINEAR filter, or a mipmap minification filter
 *     without the mip levels (both make the texture incomplete);
 *   - depth texture compare mode that does not match the sampler (shadow or not);
 *   - samplers of different types sharing one unit (INVALID_OPERATION at draw).
 * Drivers differ in what they report: macOS logs "unit N ... is unloadable"
 * once with no program or call site, Windows and Linux drivers usually say
 * nothing and sample zeros. The audit names the draw (source line), program,
 * sampler and texture, on any driver.
 *
 * Disarmed cost: one relaxed atomic load per draw. Armed: a few state queries
 * per active uniform per draw (debug only). Findings are deduplicated by call
 * site, program, sampler, unit and reason, each with a count and first frame. */

#define GLSA_MAX_RECORDS  32
#define GLSA_MAX_SAMPLERS 16

#define GLSA_ACTIVE_UNIFORMS       0x8B86
#define GLSA_ACTIVE_TEXTURE        0x84E0
#define GLSA_TEXTURE_BINDING_2D    0x8069
#define GLSA_TEXTURE_INTERNAL_FMT  0x1003
#define GLSA_TEXTURE_WIDTH         0x1000
#define GLSA_TEXTURE_MIN_FILTER    0x2801
#define GLSA_TEXTURE_MAG_FILTER    0x2800
#define GLSA_TEXTURE_BASE_LEVEL    0x813C
#define GLSA_TEXTURE_MAX_LEVEL     0x813D
#define GLSA_TEXTURE_COMPARE_MODE  0x884C
#define GLSA_LINEAR                0x2601
#define GLSA_SAMPLER_2D            0x8B5E
#define GLSA_SAMPLER_2D_SHADOW     0x8B62
#define GLSA_INT_SAMPLER_2D        0x8DCA
#define GLSA_UINT_SAMPLER_2D       0x8DD2

typedef void (APIENTRY *GlsaGetActiveUniformFn)(GLuint, GLuint, GLsizei, GLsizei *, GLint *, GLenum *, char *);
typedef void (APIENTRY *GlsaGetUniformivFn)(GLuint, GLint, GLint *);

enum { GLSA_CLASS_FLOAT, GLSA_CLASS_INT, GLSA_CLASS_UINT, GLSA_CLASS_DEPTH };

typedef struct {
    const char *file;
    int         line;
    GLuint      prog;
    char        sampler[40];
    GLenum      sampler_type;
    GLint       unit;
    GLuint      tex;
    GLint       internal_format;
    GLint       min_filter, mag_filter;
    GLint       width;
    const char *reason;
    uint32_t    first_frame;
    uint64_t    count;
} GlsaRecord;

extern uint64_t s_frame_count;  /* defined in debug_server.c */

static atomic_int        s_glsa_armed = -1;   /* -1: read PSX_GL_SAMPLER_AUDIT on first draw */
static _Atomic uint64_t  s_glsa_draws, s_glsa_violations, s_glsa_dropped;
static atomic_flag       s_glsa_lock = ATOMIC_FLAG_INIT;
static GlsaRecord        s_glsa_rec[GLSA_MAX_RECORDS];
static int               s_glsa_nrec;
static GlsaGetActiveUniformFn p_glsa_GetActiveUniform;
static GlsaGetUniformivFn     p_glsa_GetUniformiv;
static int               s_glsa_loaded;       /* 1 ok, -1 unavailable */

static void glsa_lock(void) { while (atomic_flag_test_and_set_explicit(&s_glsa_lock, memory_order_acquire)) {} }
static void glsa_unlock(void) { atomic_flag_clear_explicit(&s_glsa_lock, memory_order_release); }

static int glsa_armed(void) {
    int a = atomic_load_explicit(&s_glsa_armed, memory_order_relaxed);
    if (a < 0) {
        const char *e = getenv("PSX_GL_SAMPLER_AUDIT");
        int want = e && *e && strcmp(e, "0") != 0;
        int expected = -1;
        atomic_compare_exchange_strong(&s_glsa_armed, &expected, want);
        a = atomic_load(&s_glsa_armed);
    }
    return a > 0;
}

static int glsa_format_class(GLint f) {
    switch (f) {
    case 0x8232: case 0x8234: case 0x8236: case 0x8238: case 0x823A: case 0x823C:   /* R/RG 8,16,32 UI */
    case 0x8D70: case 0x8D71: case 0x8D76: case 0x8D77: case 0x8D7C: case 0x8D7D:   /* RGB(A) 32,16,8 UI */
    case 0x906F:                                                                     /* RGB10_A2UI */
        return GLSA_CLASS_UINT;
    case 0x8231: case 0x8233: case 0x8235: case 0x8237: case 0x8239: case 0x823B:   /* R/RG 8,16,32 I */
    case 0x8D82: case 0x8D83: case 0x8D88: case 0x8D89: case 0x8D8E: case 0x8D8F:   /* RGB(A) 32,16,8 I */
        return GLSA_CLASS_INT;
    case 0x1902: case 0x81A5: case 0x81A6: case 0x81A7: case 0x8CAC:                 /* DEPTH_COMPONENT* */
    case 0x84F9: case 0x88F0: case 0x8CAD:                                           /* DEPTH_STENCIL, D24S8, D32FS8 */
        return GLSA_CLASS_DEPTH;
    default:
        return GLSA_CLASS_FLOAT;
    }
}

static void glsa_note(const char *file, int line, GLuint prog, const char *name, GLenum stype,
                      GLint unit, GLuint tex, GLint ifmt, GLint minf, GLint magf, GLint width,
                      const char *reason) {
    atomic_fetch_add(&s_glsa_violations, 1);
    glsa_lock();
    for (int i = 0; i < s_glsa_nrec; i++) {
        GlsaRecord *r = &s_glsa_rec[i];
        if (r->line == line && r->file == file && r->prog == prog && r->unit == unit &&
            r->reason == reason && !strcmp(r->sampler, name)) {
            r->count++;
            r->tex = tex; r->internal_format = ifmt;
            r->min_filter = minf; r->mag_filter = magf; r->width = width;
            glsa_unlock();
            return;
        }
    }
    if (s_glsa_nrec < GLSA_MAX_RECORDS) {
        GlsaRecord *r = &s_glsa_rec[s_glsa_nrec++];
        memset(r, 0, sizeof *r);
        r->file = file; r->line = line; r->prog = prog;
        snprintf(r->sampler, sizeof r->sampler, "%s", name);
        r->sampler_type = stype; r->unit = unit; r->tex = tex;
        r->internal_format = ifmt; r->min_filter = minf; r->mag_filter = magf; r->width = width;
        r->reason = reason; r->first_frame = (uint32_t)s_frame_count; r->count = 1;
    } else {
        atomic_fetch_add(&s_glsa_dropped, 1);
    }
    glsa_unlock();
}

static void glsa_check_draw(const char *file, int line) {
    if (!s_glsa_loaded) {
        p_glsa_GetActiveUniform = (GlsaGetActiveUniformFn)SDL_GL_GetProcAddress("glGetActiveUniform");
        p_glsa_GetUniformiv = (GlsaGetUniformivFn)SDL_GL_GetProcAddress("glGetUniformiv");
        s_glsa_loaded = p_glsa_GetActiveUniform && p_glsa_GetUniformiv && p_glGetProgramiv ? 1 : -1;
    }
    if (s_glsa_loaded < 0) return;
    GLint prog = 0;
    glGetIntegerv(0x8B8D /*GL_CURRENT_PROGRAM*/, &prog);
    if (prog <= 0) return;
    atomic_fetch_add(&s_glsa_draws, 1);
    GLint nuni = 0;
    p_glGetProgramiv((GLuint)prog, GLSA_ACTIVE_UNIFORMS, &nuni);
    GLint active = 0;
    glGetIntegerv(GLSA_ACTIVE_TEXTURE, &active);
    struct { GLint unit; int cls; char name[40]; } seen[GLSA_MAX_SAMPLERS];
    int nseen = 0;
    for (GLint i = 0; i < nuni; i++) {
        char name[40]; GLsizei len = 0; GLint size = 0; GLenum type = 0;
        p_glsa_GetActiveUniform((GLuint)prog, (GLuint)i, (GLsizei)sizeof name, &len, &size, &type, name);
        int scls;
        switch (type) {
        case GLSA_SAMPLER_2D:        scls = GLSA_CLASS_FLOAT; break;
        case GLSA_SAMPLER_2D_SHADOW: scls = GLSA_CLASS_DEPTH; break;
        case GLSA_INT_SAMPLER_2D:    scls = GLSA_CLASS_INT; break;
        case GLSA_UINT_SAMPLER_2D:   scls = GLSA_CLASS_UINT; break;
        default: continue;           /* not a 2D sampler: nothing bound here to check */
        }
        const GLint loc = p_glGetUniformLocation((GLuint)prog, name);
        if (loc < 0) continue;
        GLint unit = 0;
        p_glsa_GetUniformiv((GLuint)prog, loc, &unit);
        /* Samplers of different types on one unit: the draw itself is invalid. */
        const int type_cls = scls == GLSA_CLASS_DEPTH ? GLSA_CLASS_FLOAT : scls;
        for (int k = 0; k < nseen; k++) {
            if (seen[k].unit == unit && seen[k].cls != type_cls)
                glsa_note(file, line, (GLuint)prog, name, type, unit, 0, 0, 0, 0, 0,
                          "samplers of different types share this unit");
        }
        if (nseen < GLSA_MAX_SAMPLERS) {
            seen[nseen].unit = unit; seen[nseen].cls = type_cls;
            snprintf(seen[nseen].name, sizeof seen[nseen].name, "%s", name);
            nseen++;
        }
        p_glActiveTexture(PSXGL_TEXTURE0 + (GLenum)unit);
        GLint tex = 0;
        glGetIntegerv(GLSA_TEXTURE_BINDING_2D, &tex);
        if (tex == 0) {
            glsa_note(file, line, (GLuint)prog, name, type, unit, 0, 0, 0, 0, 0,
                      "no texture bound (name 0)");
            continue;
        }
        GLint ifmt = 0, width = 0, minf = 0, magf = 0, base = 0, maxl = 0, cmp = 0;
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GLSA_TEXTURE_INTERNAL_FMT, &ifmt);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GLSA_TEXTURE_WIDTH, &width);
        glGetTexParameteriv(GL_TEXTURE_2D, GLSA_TEXTURE_MIN_FILTER, &minf);
        glGetTexParameteriv(GL_TEXTURE_2D, GLSA_TEXTURE_MAG_FILTER, &magf);
        glGetTexParameteriv(GL_TEXTURE_2D, GLSA_TEXTURE_BASE_LEVEL, &base);
        glGetTexParameteriv(GL_TEXTURE_2D, GLSA_TEXTURE_MAX_LEVEL, &maxl);
        glGetTexParameteriv(GL_TEXTURE_2D, GLSA_TEXTURE_COMPARE_MODE, &cmp);
        const char *reason = NULL;
        const int tcls = glsa_format_class(ifmt);
        if (width <= 0) {
            reason = "level 0 has no image";
        } else if (scls == GLSA_CLASS_FLOAT && (tcls == GLSA_CLASS_INT || tcls == GLSA_CLASS_UINT)) {
            reason = "integer texture on a float sampler";
        } else if ((scls == GLSA_CLASS_INT || scls == GLSA_CLASS_UINT) && tcls != scls) {
            reason = "texture format does not match the integer sampler";
        } else if (scls == GLSA_CLASS_DEPTH && (tcls != GLSA_CLASS_DEPTH || cmp == 0)) {
            reason = "shadow sampler without a depth texture in compare mode";
        } else if (scls == GLSA_CLASS_FLOAT && tcls == GLSA_CLASS_DEPTH && cmp != 0) {
            reason = "depth texture in compare mode on a non-shadow sampler";
        } else if ((tcls == GLSA_CLASS_INT || tcls == GLSA_CLASS_UINT) &&
                   (magf == GLSA_LINEAR || (minf != 0x2600 /*NEAREST*/ && minf != 0x2700 /*NEAREST_MIPMAP_NEAREST*/))) {
            reason = "integer texture with a linear filter (incomplete)";
        } else if (minf >= 0x2700 && minf <= 0x2703 && maxl > base) {
            GLint w1 = 0;
            glGetTexLevelParameteriv(GL_TEXTURE_2D, base + 1, GLSA_TEXTURE_WIDTH, &w1);
            if (w1 <= 0) reason = "mipmap minification filter without mip levels (incomplete)";
        }
        if (reason)
            glsa_note(file, line, (GLuint)prog, name, type, unit, (GLuint)tex, ifmt, minf, magf, width, reason);
    }
    p_glActiveTexture((GLenum)active);
}

static void glsa_draw_arrays(const char *file, int line, GLenum mode, GLint first, GLsizei count) {
    if (glsa_armed()) glsa_check_draw(file, line);
    glDrawArrays(mode, first, count);
}
/* Every glDrawArrays below this point (renderer + its .inc files) is audited. */
#define glDrawArrays(m, f, c) glsa_draw_arrays(__FILE__, __LINE__, (m), (f), (c))

static const char *glsa_basename(const char *p) {
    const char *b = p;
    for (const char *s = p; *s; s++) if (*s == '/' || *s == '\\') b = s + 1;
    return b;
}

/* op: "on", "off", "reset" or NULL/"" (status only). JSON members, no braces. */
void gl_sampler_audit_json(const char *op, char *out, int cap) {
    if (op && !strcmp(op, "on")) { glsa_armed(); atomic_store(&s_glsa_armed, 1); }
    else if (op && !strcmp(op, "off")) { glsa_armed(); atomic_store(&s_glsa_armed, 0); }
    else if (op && !strcmp(op, "reset")) {
        glsa_lock();
        s_glsa_nrec = 0;
        glsa_unlock();
        atomic_store(&s_glsa_draws, 0);
        atomic_store(&s_glsa_violations, 0);
        atomic_store(&s_glsa_dropped, 0);
    }
    int n = snprintf(out, (size_t)cap,
                     "\"armed\":%d,\"queries_available\":%d,\"draws_audited\":%llu,\"violations\":%llu,"
                     "\"dropped\":%llu,\"records\":[",
                     glsa_armed(), s_glsa_loaded, (unsigned long long)atomic_load(&s_glsa_draws),
                     (unsigned long long)atomic_load(&s_glsa_violations),
                     (unsigned long long)atomic_load(&s_glsa_dropped));
    glsa_lock();
    for (int i = 0; i < s_glsa_nrec && n > 0 && n < cap; i++) {
        const GlsaRecord *r = &s_glsa_rec[i];
        n += snprintf(out + n, (size_t)(cap - n),
                      "%s{\"site\":\"%s:%d\",\"program\":%u,\"sampler\":\"%s\",\"sampler_type\":\"0x%04X\","
                      "\"unit\":%d,\"texture\":%u,\"internal_format\":\"0x%04X\",\"min_filter\":\"0x%04X\","
                      "\"mag_filter\":\"0x%04X\",\"width\":%d,\"reason\":\"%s\",\"first_frame\":%u,\"count\":%llu}",
                      i ? "," : "", glsa_basename(r->file), r->line, r->prog, r->sampler,
                      (unsigned)r->sampler_type, r->unit, r->tex, (unsigned)r->internal_format,
                      (unsigned)r->min_filter, (unsigned)r->mag_filter, r->width, r->reason,
                      r->first_frame, (unsigned long long)r->count);
    }
    glsa_unlock();
    if (n > 0 && n < cap) snprintf(out + n, (size_t)(cap - n), "]");
}
