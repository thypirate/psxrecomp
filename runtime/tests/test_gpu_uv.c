#include "gpu_uv.h"
#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(c,m) do { if (!(c)) { fprintf(stderr,"FAIL: %s\n",m); ++failures; } } while(0)

/* Museum doorway packets captured from MediEvil II. Integer-rounded screen
 * derivatives classify only one half as a mirrored sprite. Shared world UVs
 * must stay identical on both halves, throughout camera settling. */
static void doorway(void) {
    const int x[4]={216,315,215,315}, y[4]={98,97,159,160};
    const int u[4]={95,49,95,49}, v[4]={151,151,197,197};
    const int triangles[2][3]={{0,1,2},{2,1,3}};
    for (int perturb=-1;perturb<=1;++perturb) {
        int saved_u[2][3],saved_v[2][3];
        for (int t=0;t<2;++t) {
            int xs[3],ys[3],us[3],vs[3],lim[4];
            for (int i=0;i<3;++i) {
                int j=triangles[t][i];
                xs[i]=x[j];ys[i]=y[j]+(j==0?perturb:0);
                us[i]=u[j];vs[i]=v[j];
            }
            psx_uv_tri_center_sample(xs,ys,NULL,NULL,us,vs,1,lim);
            for (int i=0;i<3;++i) {
                CHECK(us[i]==u[triangles[t][i]],"world U unchanged as camera rounds");
                CHECK(vs[i]==v[triangles[t][i]],"world V unchanged as camera rounds");
            }
            /* U 95 runs down the quad's slanted left edge (hit at isolated
             * pixels only) or is a lone vertex; V 197 lies on the bottom
             * edge (left out) or at a lone vertex. */
            CHECK(lim[0]==49 && lim[2]==94,"world U bounds drop a maximum on a slanted edge");
            CHECK(lim[1]==151 && lim[3]==196,"world V bounds drop a maximum on a bottom edge");
            memcpy(saved_u[t],us,sizeof us);memcpy(saved_v[t],vs,sizeof vs);
        }
        CHECK(saved_u[0][1]==saved_u[1][1] && saved_u[0][2]==saved_u[1][0],
              "shared diagonal has identical U on both sides");
        CHECK(saved_v[0][1]==saved_v[1][1] && saved_v[0][2]==saved_v[1][0],
              "shared diagonal has identical V on both sides");
    }
}

static void sprites(void) {
    const int x[3]={0,8,0},y[3]={0,0,8};
    int u[3]={8,0,8},v[3]={8,8,0},lim[4];
    psx_uv_tri_center_sample(x,y,NULL,NULL,u,v,0,lim);
    CHECK(u[0]==9 && u[1]==1 && u[2]==9,"mirrored affine U keeps one-texel correction");
    CHECK(v[0]==9 && v[1]==9 && v[2]==1,"mirrored affine V keeps one-texel correction");
    CHECK(lim[0]==1 && lim[2]==8 && lim[1]==1 && lim[3]==8,
          "mirrored sprites exclude never-sampled texels");
    int forward_u[3]={0,8,0},forward_v[3]={0,0,8};
    psx_uv_tri_center_sample(x,y,NULL,NULL,forward_u,forward_v,0,lim);
    CHECK(forward_u[0]==0 && forward_u[1]==8 && forward_v[2]==8,"forward sprites retain authored UVs");
    CHECK(lim[0]==0 && lim[2]==7 && lim[1]==0 && lim[3]==7,"forward sprites keep exclusive endpoints");
    int rect_u0=8,rect_u1=0,rect_v0=8,rect_v1=0;
    psx_uv_rect_mirror_offset(&rect_u0,&rect_v0,&rect_u1,&rect_v1);
    CHECK(rect_u0==9 && rect_u1==1 && rect_v0==9 && rect_v1==1,"rect sprite correction unchanged");
}

static void wrapping(void) {
    const int x[3]={0,40,0},y[3]={0,0,40};
    const int u[3]={250,260,250},v[3]={10,10,20};int lim[4];
    psx_uv_tri_world_limits(x,y,u,v,lim);
    CHECK(lim[0]==0 && lim[2]==255,"world page wrapping remains unclamped");
    CHECK(lim[1]==10 && lim[3]==19,"other axis drops its bottom-edge maximum");
}

/* Syphon Filter 3 hotel men's room: a stone wall panel, PGXP world quad
 * mapped u 64..95 from left to right in an 8-bit atlas whose column 95 is a
 * yellow trim. The PS1 never samples it (right edge), so no filter may. */
static void wall_panel(void) {
    const int x[4]={199,110,198,108}, y[4]={359,359,298,300};
    const int u[4]={95,64,95,64}, v[4]={64,64,127,127};
    const int triangles[2][3]={{0,1,2},{1,2,3}};
    for (int t=0;t<2;++t) {
        int xs[3],ys[3],us[3],vs[3],lim[4];
        for (int i=0;i<3;++i) { int j=triangles[t][i]; xs[i]=x[j];ys[i]=y[j];us[i]=u[j];vs[i]=v[j]; }
        psx_uv_tri_center_sample(xs,ys,NULL,NULL,us,vs,1,lim);
        CHECK(lim[0]==64 && lim[2]==94,"wall panel never samples its right-edge column");
        CHECK(lim[1]==64 && lim[3]==126,"wall panel V: maximum on a slanted top edge is not shown");
        /* Mirrored, u 95 lies on its slanted left edge: still not shown. */
        for (int i=0;i<3;++i) us[i]=159-us[i];
        psx_uv_tri_center_sample(xs,ys,NULL,NULL,us,vs,1,lim);
        CHECK(lim[0]==64 && lim[2]==94,"mirrored panel drops a slanted left-edge maximum");
    }
    /* An upright mirrored panel: u 95 on a vertical left edge, v 127 on a
     * horizontal top edge, both drawn as a whole column/row by the PS1. */
    const int sx[4]={200,110,200,110}, sy[4]={360,360,300,300};
    const int su[4]={64,95,64,95}, sv[4]={64,64,127,127};
    for (int t=0;t<2;++t) {
        int xs[3],ys[3],us[3],vs[3],lim[4];
        for (int i=0;i<3;++i) { int j=triangles[t][i]; xs[i]=sx[j];ys[i]=sy[j];us[i]=su[j];vs[i]=sv[j]; }
        psx_uv_tri_center_sample(xs,ys,NULL,NULL,us,vs,1,lim);
        CHECK(lim[2]==(t==0 ? 94 : 95),"vertical left-edge maximum is shown");
        CHECK(lim[3]==(t==0 ? 126 : 127),"horizontal top-edge maximum is shown");
        /* Forward: u 95 on the vertical right edge, never shown. */
        for (int i=0;i<3;++i) us[i]=159-us[i];
        psx_uv_tri_center_sample(xs,ys,NULL,NULL,us,vs,1,lim);
        CHECK(lim[2]==94,"vertical right-edge maximum is not shown");
    }
    /* Affine diagonal mapping: the same rule. */
    int xs[3]={0,40,4},ys[3]={0,3,40},us[3]={0,31,0},vs[3]={0,0,31},lim[4];
    psx_uv_tri_center_sample(xs,ys,NULL,NULL,us,vs,0,lim);
    CHECK(lim[2]==30 && lim[3]==30,"diagonal affine maxima at lone vertices are not sampled");
}

/* A fade drawn as the screen over itself (Porsche Challenge's logos): page (320,0), 15-bit. */
static void pixel_copy(void) {
    const int xs[3]={320,512,320},ys[3]={0,0,240},us[3]={0,192,0},vs[3]={0,0,240};
    const int other[3]={240,240,480},off[3]={320,511,320};
    CHECK(psx_uv_tri_pixel_copy(xs,ys,us,vs,0x105,0)==2,"the screen over itself is an in-place copy");
    CHECK(psx_uv_tri_pixel_copy(xs,other,us,vs,0x105,0)==1,"the same into the other buffer is a copy");
    CHECK(psx_uv_tri_pixel_copy(off,ys,us,vs,0x105,0)==0,"one texel short is a scaled draw");
    CHECK(psx_uv_tri_pixel_copy(xs,ys,us,vs,0x085,0)==0,"an 8-bit page is never a pixel copy");
    CHECK(psx_uv_tri_pixel_copy(xs,ys,us,vs,0x105,1)==0,"a texture window is never a pixel copy");
}
int main(void) {
    doorway();sprites();wrapping();wall_panel();pixel_copy();
    if(failures)return 1;
    puts("ALL PASS");return 0;
}
