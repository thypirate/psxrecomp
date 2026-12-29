#define main rt_fixture_main
#include "test_gl_render_thread.c"
#undef main

#include "gr_parity.h"

static int write_output(const char *path, const uint16_t *pixels) {
    FILE *f=fopen(path,"wb");
    if(!f)return 1;
    int ok=fwrite(pixels,2,1024*512,f)==1024*512;
    fclose(f);
    return ok?0:1;
}

int main(void) {
    const char *seed_text=getenv("GR_PARITY_SEED");
    const char *stop_text=getenv("GR_PARITY_STOP");
    const char *out=getenv("GR_PARITY_OUT");
    if(!seed_text||!stop_text||!out)return 2;
    if(SDL_Init(SDL_INIT_VIDEO)!=0)return 77;
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION,3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION,3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_Window *win=SDL_CreateWindow("Parity hidden test",0,0,320,240,
                                      SDL_WINDOW_OPENGL|SDL_WINDOW_HIDDEN);
    if(!win){SDL_Quit();return 77;}
    gr_set_backend(GR_BACKEND_OPENGL);
    gr_init(vram);
    gr_set_scale(1);
    if (!gl_renderer_init_context(win)) {
        /* Shader setup runs after GL entry point loading or device creation. */
        int status = p_glCreateShader ? 1 : 77;
        SDL_DestroyWindow(win);
        SDL_Quit();
        return status;
    }
    g_prim_id=1;
    const GpuRenderBackend *b=gl_backend_get();
    if(!b){SDL_DestroyWindow(win);SDL_Quit();return 1;}
    int seed=atoi(seed_text);
    if(!strcmp(stop_text,"all")){
        int count=0;
        for(int c=0;c<gr_parity_case_count;++c)
            if(gr_parity_cases[c].seed==seed){count=gr_parity_cases[c].op_count;break;}
        for(int stop=0;stop<count;++stop){
            char path[4096];
            snprintf(path,sizeof path,"%s/%d-%d.bin",out,seed,stop);
            if(!replay_case(b,seed,stop,vram))return 1;
            if(write_output(path,vram))return 1;
        }
    }else{
        int stop=atoi(stop_text);
        if(!strcmp(stop_text,"-1"))stop=-1;
        if(!replay_case(b,seed,stop,vram))return 1;
        if(write_output(out,vram))return 1;
    }
    gl_renderer_shutdown();
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
