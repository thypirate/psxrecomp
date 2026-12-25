#pragma once
/* These fixtures exercise native presentation. Decoder behavior has its own test. */
#include "gpu_fmv_hd.h"
int gpu_fmv_hd_lookup(const uint32_t *p,int w,int h,int cw,FmvHdTimeline timeline,FmvHdImage *out) {
    (void)p;(void)w;(void)h;(void)cw;(void)timeline;(void)out;return 0;
}
void gpu_fmv_hd_shutdown(void) {}
void gpu_fmv_hd_reset_tracking(void) {}
void gpu_fmv_hd_stats(uint64_t *h,uint64_t *q,uint64_t *m) {if(h)*h=0;if(q)*q=0;if(m)*m=0;}
int gpu_fmv_hd_debug_json(char *out,size_t cap) {if(out&&cap)out[0]=0;return 0;}
/* No HD picture pack either: test_gpu_hd_stills.cpp covers the real module. */
#include "gpu_hd_stills.h"
void gpu_hd_stills_init(void) {}
void gpu_hd_stills_shutdown(void) {}
int gpu_hd_stills_match(const uint16_t *px,int stride,int w,int h) {(void)px;(void)stride;(void)w;(void)h;return -1;}
int gpu_hd_stills_match_vram(const uint16_t *vram,int from,int *next,int *x,int *y) {
    (void)vram;(void)from;(void)next;(void)x;(void)y;return -1;
}
int gpu_hd_stills_acquire(int entry,HdStillImage *out) {(void)entry;(void)out;return 0;}
void gpu_hd_stills_release(int entry) {(void)entry;}
void gpu_hd_stills_note_drawn(int entry,double ms) {(void)entry;(void)ms;}
int gpu_hd_stills_debug_json(char *out,size_t cap) {if(out&&cap)out[0]=0;return 0;}
