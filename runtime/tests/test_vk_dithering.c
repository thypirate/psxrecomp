#define main rt_fixture_main
#include "test_vk_depth24_authority.c"
#undef main

#include "dither_scene.h"
#include "dither_ref.h"

enum { WIDTH = 320, HEIGHT = 240, MAX_BYTES = WIDTH * HEIGHT * 16 * 4 };
static uint8_t rgba[MAX_BYTES], baseline[MAX_BYTES];
static const GpuRenderBackend *backend;

static int read_image(VkImage image, VkImageLayout *layout, uint8_t *dst, size_t bytes) {
    size_t size = WIDTH * HEIGHT * s_scale * s_scale * 4;
    if (bytes < size) return 0;
    VkImageLayout saved = *layout;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    void *mapped = NULL;
    if (!make_staging(size, &buffer, &memory, &mapped)) return 0;
    VkCommandBuffer cb = begin_oneshot();
    if (!cb) {
        free_staging(buffer, memory);
        return 0;
    }
    img_to(cb, image, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy copy = {0};
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageOffset = (VkOffset3D){0, 0, 0};
    copy.imageExtent = (VkExtent3D){WIDTH * s_scale, HEIGHT * s_scale, 1};
    p_vkCmdCopyImageToBuffer(cb, image, *layout, buffer, 1, &copy);
    VkBufferMemoryBarrier visible = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
    visible.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    visible.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    visible.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    visible.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    visible.buffer = buffer;
    visible.size = VK_WHOLE_SIZE;
    p_vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, NULL, 1, &visible, 0,
                           NULL);
    img_to(cb, image, layout, saved);
    end_oneshot(cb);
    gpu_sync();

    memcpy(dst, mapped, size);
    free_staging(buffer, memory);
    return 1;
}

static int read_vk_rgba(uint8_t *dst, size_t bytes) {
    flush_cpu_upload();
    flush_tex_batch();
    flush_geometry();
    gpu_sync();
    return read_image(s_vram_img, &s_vram_layout, dst, bytes);
}

static void capture(uint8_t *dst) {
    if (!read_vk_rgba(dst, MAX_BYTES)) {
        fprintf(stderr, "FAIL readback scale=%d mode=%d\n", s_scale, s_dither_mode);
        exit(1);
    }
}

static void native_picture(const char *out) {
    static uint16_t now[WIDTH * HEIGHT], prior[WIDTH * HEIGHT];
    char path[1024];
    snprintf(path, sizeof path, "%s/native.bin", out);
    backend->vram_transfer_out(0, 0, WIDTH, HEIGHT, now);
    FILE *f = fopen(path, s_scale == 1 ? "wb" : "rb");
    if (!f) {
        check(0, "native file");
        return;
    }
    if (s_scale == 1) {
        check(fwrite(now, sizeof now, 1, f) == 1, "save native");
    } else {
        check(fread(prior, sizeof prior, 1, f) == 1, "load native");
        DitherCheck c = {"native invariance", 1, s_scale};
        for (int r = 0; r < R_N; ++r) {
            if (r == R_SHADED_LINE || r == R_FLAT_LINE) continue;
            const int *p = DITHER_REG[r];
            for (int y = p[1]; y < p[1] + p[3]; ++y)
                for (int x = p[0]; x < p[0] + p[2]; ++x)
                    compare_value(&c, x, y, now[y * WIDTH + x], prior[y * WIDTH + x]);
        }
        finish_check(c);
    }
    check(!fclose(f), "close native");
}

static void scenes(const char *out) {
    int s = s_scale;
    dither_textures(backend);
    backend->set_dithering(0);
    dither_scene(backend, 0, 0);
    capture(baseline);
    for (int mode = 0; mode <= 2; ++mode) {
        backend->set_dithering(mode);
        dither_scene(backend, !mode, 0);
        capture(rgba);
        DitherCheck off = {mode ? "bit clear" : "mode off", mode, s};
        for (int i = 0; i < WIDTH * HEIGHT * s * s * 4; ++i)
            compare_value(&off, i / 4 % (WIDTH * s), i / 4 / (WIDTH * s), rgba[i], baseline[i]);
        finish_check(off);
        if (!mode) continue;
        dither_scene(backend, 1, 0);
        capture(rgba);
        for (int r = 0; r < R_N; ++r) {
            const int *p = DITHER_REG[r];
            DitherCheck c = {DITHER_RNAME[r], mode, s};
            int changed = 0, drawn = 0;
            for (int y = p[1] * s; y < (p[1] + p[3]) * s; ++y)
                for (int x = p[0] * s; x < (p[0] + p[2]) * s; ++x) {
                    int i = 4 * (y * WIDTH * s + x);
                    drawn |= baseline[i] | baseline[i + 1] | baseline[i + 2];
                    int diff = memcmp(rgba + i, baseline + i, 3) != 0;
                    changed += diff;
                    if (DITHER_ELIGIBLE[r])
                        ++c.count;
                    else
                        compare_value(&c, x, y, diff, 0);
                }
            compare_value(&c, p[0] * s, p[1] * s, !!drawn, 1);
            compare_value(&c, p[0] * s, p[1] * s, !!changed, DITHER_ELIGIBLE[r]);
            finish_check(c);
        }
        if (mode == 1) native_picture(out);
    }
}

static void in_between(int mode, int textured) {
    PsxPresentationMaterial mat[2] = {0};
    PsxPresentationTriangle tri[2] = {0};
    /* Choose colours that cross a quantization step even after modulation. */
    float grey = (textured ? 101 : 99) / 255.f;
    uint64_t version = textured ? vk_geometry_snapshot() : 0;
    for (int i = 0; i < 2; ++i) {
        mat[i].semi = -1;
        mat[i].clip[2] = 319;
        mat[i].clip[3] = 239;
        mat[i].flags = (textured ? PSX_PRESENTATION_TEXTURED : 0) | (i ? 0 : PSX_PRESENTATION_DITHER);
        mat[i].texture_version = version;
        mat[i].texpage = 0x108;
        mat[i].uv_limits[2] = mat[i].uv_limits[3] = 63;
        tri[i].resource = i;
        tri[i].flags = PSX_PRESENTATION_AFFINE_UV;
        for (int j = 0; j < 3; ++j) {
            PsxPresentationDrawVertex *v = &tri[i].vertices[j];
            v->x = 64 * i + (j == 1 ? 64 : 0);
            v->y = j == 2 ? 64 : 0;
            v->uv[0] = v->uv[1] = 10;
            v->reciprocal_z = 1;
            for (int k = 0; k < 3; ++k)
                v->color[k] = grey;
            v->color[3] = 1;
        }
    }
    int ok = geometry_same_batch(mat, mat + 1) && vk_geometry_render(tri, 2, mat, 2);
    gpu_sync();
    if (ok) ok = read_image(s_geometry.color.image, &s_geometry.color.layout, rgba, sizeof rgba);
    if (version) vk_geometry_release(version);
    for (int i = 0; i < 2; ++i) {
        DitherCheck c = {textured ? (i ? "in-between textured clear" : "in-between textured flagged")
                                  : (i ? "in-between plain clear" : "in-between plain flagged"),
                         mode, s_scale};
        if (ok)
            sample_block(&c, rgba, WIDTH * s_scale, 64 * i + 1, 1, 28, grey * (textured ? 34 / 31.f : 1),
                         i ? 0 : mode);
        finish_check(c);
    }
}

static void masks(int mode) {
    static uint16_t pixels[2][64 * 32];
    DitherCheck c = {"mask bit", mode, s_scale};
    dither_textures(backend);
    for (int mask = 0; mask <= 1; ++mask)
        for (int blend = -1; blend < 4; ++blend) {
            for (int i = 0; i < 2; ++i) {
                backend->set_mask_bits(0, 0);
                backend->fill_rect(0, 0, 64, 32, 0x2108);
                backend->set_mask_bits(mask, 0);
                backend->set_semi_transparency(blend >= 0, blend < 0 ? 0 : blend);
                backend->set_dithering(i ? mode : 0);
                grey_triangle(backend, 0, 0, 16);
                /* Texels with and without bit 15, which a textured draw copies. */
                dither_tquad(backend, 32, 0, 32, 32, 0x6080a0, 0);
                backend->vram_transfer_out(0, 0, 64, 32, pixels[i]);
            }
            /* The centre sample must be covered even if both reads agree. */
            compare_value(&c, 4, 4, pixels[0][4 * 64 + 4] >> 15, mask);
            int set = 0, clear = 0;
            for (int j = 0; j < 64 * 32; ++j) {
                compare_value(&c, j % 64, j / 64, pixels[1][j] >> 15, pixels[0][j] >> 15);
                if (j % 64 >= 32) pixels[0][j] >> 15 ? ++set : ++clear;
            }
            compare_value(&c, 32, 0, set > 0 && (mask || clear > 0), 1);
        }
    finish_check(c);
    backend->set_mask_bits(0, 0);
    backend->set_semi_transparency(0, 0);
}

static void proof(const char *out) {
    int s = s_scale;
    backend->set_draw_area(0, 0, 319, 239);
    grey_triangle(backend, 0, 0, 16);
    backend->set_dithering(0);
    grey_triangle(backend, 32, 0, 16);
    capture(rgba);
    DitherCheck first = {"pre-context", 2, s}, second = {"queued change", 0, s};
    sample_block(&first, rgba, WIDTH * s, 1, 1, 14, 16 / 31.f, 2);
    sample_block(&second, rgba, WIDTH * s, 33, 1, 14, 16 / 31.f, 0);
    finish_check(first);
    finish_check(second);
    scenes(out);
    for (int mode = 1; mode <= 2; ++mode) {
        backend->set_dithering(mode);
        draw_reference(backend);
        capture(rgba);
        verify_reference(rgba, WIDTH * s, s, mode, 1.f / 31.f, 2.f);
        in_between(mode, 0);
        in_between(mode, 1);
        masks(mode);
    }
}

int main(void) {
    const char *scale_text = getenv("DITHER_SCALE");
    const char *out = getenv("DITHER_OUT");
    int scale = scale_text ? atoi(scale_text) : 1;
    if (scale != 1 && scale != 4) return 2;
    if (!out) return 2;
    if (SDL_Init(SDL_INIT_VIDEO) != 0) return 77;
    SDL_Window *win =
        SDL_CreateWindow("Vulkan dithering hidden test", 0, 0, 320, 240, SDL_WINDOW_VULKAN | SDL_WINDOW_HIDDEN);
    if (!win) {
        SDL_Quit();
        return 77;
    }
    backend = vk_backend_get();
    if (!backend || !backend->set_dither || !backend->set_dithering || !backend->set_polygon_rect) return 1;
    backend->init(vram);
    backend->set_scale(scale);
    backend->set_dithering(2);
    backend->set_dither(1);
    if (!vk_renderer_init_context(win)) {
        int status = s_dev ? 1 : 77;
        vk_renderer_shutdown();
        SDL_DestroyWindow(win);
        SDL_Quit();
        return status;
    }
    check(backend->scale() == scale, "requested scale");
    proof(out);
    vk_renderer_shutdown();
    SDL_DestroyWindow(win);
    SDL_Quit();
    printf("Vulkan dithering failures=%d\n", failures);
    return failures ? 1 : 0;
}
