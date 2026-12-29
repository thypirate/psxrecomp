#ifndef PSX_GR_PARITY_H
#define PSX_GR_PARITY_H

#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "gpu_render.h"

typedef struct {
    const char *name;
    int args[20];
    int arg_count;
    const uint16_t *pixels;
    int pixel_w;
    int pixel_h;
} GrParityOp;

typedef struct {
    int seed;
    const GrParityOp *ops;
    int op_count;
} GrParityCase;

#include "gr_parity_cases.inc"

static uint16_t gr_parity_zero[1024 * 512];

static int gr_parity_call(const GpuRenderBackend *b, const GrParityOp *op) {
    const int *a = op->args;
    if (!strncmp(op->name, "SET_", 4)) {
        if (!strcmp(op->name, "SET_SEMI")) {
            if (b->set_semi_transparency) b->set_semi_transparency(a[0], a[1]);
        } else if (!strcmp(op->name, "SET_MASK")) {
            if (b->set_mask_bits) b->set_mask_bits(a[0], a[1]);
        } else if (!strcmp(op->name, "SET_TEXWIN")) {
            if (b->set_texture_window) b->set_texture_window((uint32_t)a[0]);
        } else if (!strcmp(op->name, "SET_COLOR_MOD")) {
            if (b->set_color_modulation) b->set_color_modulation(a[0], a[1], a[2], a[3]);
        } else if (!strcmp(op->name, "SET_DRAW_AREA")) {
            if (b->set_draw_area) b->set_draw_area(a[0], a[1], a[2], a[3]);
        } else if (!strcmp(op->name, "SET_DRAW_OFFSET")) {
            if (b->set_draw_offset) b->set_draw_offset(a[0], a[1]);
        } else return 0;
    } else if (!strcmp(op->name, "FILL") && b->fill_rect)
        b->fill_rect(a[0], a[1], a[2], a[3], (uint16_t)a[4]);
    else if (!strcmp(op->name, "COPY") && b->copy_rect)
        b->copy_rect(a[0], a[1], a[2], a[3], a[4], a[5]);
    else if (!strcmp(op->name, "FLAT_TRI") && b->draw_flat_triangle)
        b->draw_flat_triangle(a[0], a[1], a[2], a[3], a[4], a[5], (uint16_t)a[6]);
    else if (!strcmp(op->name, "GOURAUD_TRI") && b->draw_gouraud_triangle)
        b->draw_gouraud_triangle(a[0], a[1], (uint16_t)a[2], a[3], a[4],
                                 (uint16_t)a[5], a[6], a[7], (uint16_t)a[8]);
    else if (!strcmp(op->name, "TEX_TRI") && b->draw_textured_triangle)
        b->draw_textured_triangle(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7],
                                  a[8], a[9], a[10], a[11], (uint16_t)a[12],
                                  (uint16_t)a[13], (uint16_t)a[14]);
    else if (!strcmp(op->name, "SHADED_TEX_TRI") && b->draw_shaded_textured_triangle)
        b->draw_shaded_textured_triangle(a[0], a[1], a[2], a[3], (uint32_t)a[4],
                                         a[5], a[6], a[7], a[8], (uint32_t)a[9],
                                         a[10], a[11], a[12], a[13], (uint32_t)a[14],
                                         (uint16_t)a[15], (uint16_t)a[16],
                                         (uint16_t)a[17], a[18]);
    else if (!strcmp(op->name, "FLAT_RECT") && b->draw_flat_rect)
        b->draw_flat_rect(a[0], a[1], a[2], a[3], (uint16_t)a[4]);
    else if (!strcmp(op->name, "TEX_RECT") && b->draw_textured_rect)
        b->draw_textured_rect(a[0], a[1], a[2], a[3], a[4], a[5],
                              (uint16_t)a[6], (uint16_t)a[7], (uint16_t)a[8]);
    else if (!strcmp(op->name, "LINE") && b->draw_line)
        b->draw_line(a[0], a[1], a[2], a[3], (uint16_t)a[4]);
    else if (!strcmp(op->name, "SHADED_LINE") && b->draw_shaded_line)
        b->draw_shaded_line(a[0], a[1], (uint16_t)a[2], a[3], a[4], (uint16_t)a[5]);
    else if (!strcmp(op->name, "TRANSFER_IN") && b->vram_transfer_in)
        b->vram_transfer_in(a[0], a[1], a[2], a[3], op->pixels);
    else return 0;
    return 1;
}

static int replay_case(const GpuRenderBackend *b, int seed, int stop, uint16_t *out) {
    if (!b || !out || !b->vram_transfer_in || !b->vram_transfer_out) return 0;
    if (b->init) b->init(out);
    if (b->set_scale) b->set_scale(1);
    if (b->set_texture_filter) b->set_texture_filter(0);
    if (b->set_semi_transparency) b->set_semi_transparency(0, 0);
    if (b->set_mask_bits) b->set_mask_bits(0, 0);
    if (b->set_texture_window) b->set_texture_window(0);
    if (b->set_color_modulation) b->set_color_modulation(128, 128, 128, 0);
    if (b->set_draw_area) b->set_draw_area(0, 0, 1023, 511);
    if (b->set_draw_offset) b->set_draw_offset(0, 0);
    memset(gr_parity_zero, 0, sizeof gr_parity_zero);
    if (b->vram_transfer_in) b->vram_transfer_in(0, 0, 1024, 512, gr_parity_zero);
    for (int c = 0; c < gr_parity_case_count; ++c) {
        if (gr_parity_cases[c].seed != seed) continue;
        int count = stop < 0 ? gr_parity_cases[c].op_count : stop + 1;
        if (count > gr_parity_cases[c].op_count) count = gr_parity_cases[c].op_count;
        for (int i = 0; i < count; ++i)
            if (!gr_parity_call(b, &gr_parity_cases[c].ops[i])) {
                fprintf(stderr, "seed %d op %d %s unavailable\n", seed, i,
                        gr_parity_cases[c].ops[i].name);
                return 0;
            }
        if (b->vram_transfer_out) b->vram_transfer_out(0, 0, 1024, 512, out);
        return 1;
    }
    return 0;
}

#endif
