#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gpu_render.h"
#include "gpu_sw_renderer.h"
#include "gr_parity.h"

int g_ws_bd_stretch_on;
int g_ws_bd_stretch_pct;
int psx_ws_prim_in_backdrop(void){return 0;}
int g_psx_vram_dirty_tracking=0;
void gpu_vram_dirty_mark_row_impl(uint32_t y){(void)y;}
void gpu_vram_dirty_mark_rect(int x,int y,int w,int h){(void)x;(void)y;(void)w;(void)h;}
void gpu_vram_dirty_mark_all(void){}

static uint16_t sw_parity_vram[1024*512];

static const GpuRenderBackend SW_PARITY_BACKEND = {
    .init=sw_renderer_init,
    .set_scale=sw_renderer_set_scale,
    .set_texture_filter=sw_set_texture_filter,
    .set_semi_transparency=sw_set_semi_transparency,
    .set_mask_bits=sw_set_mask_bits,
    .set_texture_window=sw_set_texture_window,
    .set_color_modulation=sw_set_color_modulation,
    .fill_rect=sw_fill_rect,
    .copy_rect=sw_copy_rect,
    .draw_flat_triangle=sw_draw_flat_triangle,
    .draw_gouraud_triangle=sw_draw_gouraud_triangle,
    .draw_textured_triangle=sw_draw_textured_triangle,
    .draw_shaded_textured_triangle=sw_draw_shaded_textured_triangle,
    .draw_flat_rect=sw_draw_flat_rect,
    .draw_textured_rect=sw_draw_textured_rect,
    .draw_line=sw_draw_line,
    .draw_shaded_line=sw_draw_shaded_line,
    .vram_write=sw_vram_write,
    .vram_read=sw_vram_read,
    .vram_transfer_in=sw_vram_transfer_in,
    .vram_transfer_out=sw_vram_transfer_out,
    .set_draw_area=sw_set_draw_area,
    .get_draw_area=sw_get_draw_area,
    .set_draw_offset=sw_set_draw_offset,
};

static int write_one(const char *path) {
    FILE *f=fopen(path,"wb");
    if(!f)return 1;
    int ok=fwrite(sw_parity_vram,2,sizeof sw_parity_vram/2,f)==sizeof sw_parity_vram/2;
    fclose(f);
    return ok?0:1;
}

int main(void) {
    const char *seed_text=getenv("GR_PARITY_SEED");
    const char *stop_text=getenv("GR_PARITY_STOP");
    const char *out=getenv("GR_PARITY_OUT");
    if(!seed_text||!stop_text||!out)return 2;
    int seed=atoi(seed_text);
    if(!strcmp(stop_text,"all")){
        int count=0;
        for(int c=0;c<gr_parity_case_count;++c)
            if(gr_parity_cases[c].seed==seed){count=gr_parity_cases[c].op_count;break;}
        for(int stop=0;stop<count;++stop){
            char path[4096];
            snprintf(path,sizeof path,"%s/%d-%d.bin",out,seed,stop);
            if(!replay_case(&SW_PARITY_BACKEND,seed,stop,sw_parity_vram))return 1;
            if(write_one(path))return 1;
        }
        return 0;
    }
    int stop=atoi(stop_text);
    if(!strcmp(stop_text,"-1"))stop=-1;
    if(!replay_case(&SW_PARITY_BACKEND,seed,stop,sw_parity_vram))return 1;
    return write_one(out);
}
