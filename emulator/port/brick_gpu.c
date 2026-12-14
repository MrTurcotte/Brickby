/* Experimental PowerVR path. The fbdev port remains the default and owns
 * display handover; no libretro state, input or audio is managed here. */
#include <SDL.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "brick_gpu.h"
#include "pt_math.h"
#define GL_TEXTURE_2D 0x0de1
#define GL_RGBA 0x1908
#define GL_RGB 0x1907
#define GL_UNSIGNED_BYTE 0x1401
#define GL_UNSIGNED_SHORT_5_6_5 0x8363
#define GL_FLOAT 0x1406
#define GL_TEXTURE_MIN_FILTER 0x2801
#define GL_TEXTURE_MAG_FILTER 0x2800
#define GL_TEXTURE_WRAP_S 0x2802
#define GL_TEXTURE_WRAP_T 0x2803
#define GL_CLAMP_TO_EDGE 0x812f
#define GL_NEAREST 0x2600
#define GL_LINEAR 0x2601
#define GL_VERTEX_SHADER 0x8b31
#define GL_FRAGMENT_SHADER 0x8b30
#define GL_COMPILE_STATUS 0x8b81
#define GL_LINK_STATUS 0x8b82
#define GL_TRIANGLE_STRIP 5
#define GL_ARRAY_BUFFER 0x8892
#define GL_TEXTURE0 0x84c0
#define GL_TEXTURE1 0x84c1
#define GL_TEXTURE2 0x84c2
#define GL_COLOR_BUFFER_BIT 0x4000
#define GL_UNPACK_ALIGNMENT 0x0cf5
#define GL_PACK_ALIGNMENT 0x0d05
#define GL_BLEND 0x0be2
#define GL_SRC_ALPHA 0x0302
#define GL_ONE_MINUS_SRC_ALPHA 0x0303
#define GL_ONE 1
#define F(ret,name,args) static ret (*name) args
F(const unsigned char*,glGetString,(unsigned));
F(unsigned,glGetError,(void)); F(void,glFinish,(void));
F(void,glGenTextures,(int,unsigned*)); F(void,glBindTexture,(unsigned,unsigned));
F(void,glTexParameteri,(unsigned,unsigned,int)); F(void,glActiveTexture,(unsigned));
F(void,glTexImage2D,(unsigned,int,int,int,int,int,unsigned,unsigned,const void*));
F(void,glTexSubImage2D,(unsigned,int,int,int,int,int,unsigned,unsigned,const void*));
F(void,glPixelStorei,(unsigned,int)); F(void,glReadPixels,(int,int,int,int,unsigned,unsigned,void*));
F(void,glViewport,(int,int,int,int));
F(unsigned,glCreateShader,(unsigned)); F(void,glShaderSource,(unsigned,int,const char* const*,const int*));
F(void,glCompileShader,(unsigned)); F(void,glGetShaderiv,(unsigned,unsigned,int*));
F(void,glGetShaderInfoLog,(unsigned,int,int*,char*)); F(unsigned,glCreateProgram,(void));
F(void,glAttachShader,(unsigned,unsigned)); F(void,glBindAttribLocation,(unsigned,unsigned,const char*));
F(void,glLinkProgram,(unsigned)); F(void,glGetProgramiv,(unsigned,unsigned,int*));
F(void,glGetProgramInfoLog,(unsigned,int,int*,char*)); F(void,glUseProgram,(unsigned));
F(int,glGetUniformLocation,(unsigned,const char*)); F(void,glUniform1i,(int,int));
F(void,glUniform2f,(int,float,float));
F(void,glBindBuffer,(unsigned,unsigned)); F(void,glEnableVertexAttribArray,(unsigned));
F(void,glVertexAttribPointer,(unsigned,int,unsigned,unsigned char,int,const void*));
F(void,glDrawArrays,(unsigned,int,int));
F(void,glEnable,(unsigned)); F(void,glDisable,(unsigned));
F(void,glBlendFuncSeparate,(unsigned,unsigned,unsigned,unsigned));
F(void,glClearColor,(float,float,float,float)); F(void,glClear,(unsigned));
F(void,glDeleteTextures,(int,const unsigned*));
F(void,glDeleteShader,(unsigned)); F(void,glDeleteProgram,(unsigned));
#define LOAD(x) do { x=(__typeof__(x))SDL_GL_GetProcAddress(#x); if(!x){fprintf(stderr,"brick gpu: missing %s\n",#x);goto fail;} } while(0)
static SDL_Window *window;
static SDL_GLContext context;
static bool video_owned, ready, last_valid;
static unsigned texture, program_id, sharp_program, current_program;
static unsigned lcd_program, lcd_texture;
static unsigned pt_program, pt_mask, pt_map;
static bool pt_live, pt_cached, tex_pt565;
static float pt_values[PT_NPARAMS], pt_uploaded[PT_NPARAMS];
static int pt_w,pt_h,pt_dw,pt_dh;
static bool lcd_live, lcd_cached;
static float lcd_params[2], lcd_uploaded[2];
static int lcd_w, lcd_h, lcd_dw, lcd_dh, lcd_size_loc;
static unsigned notice_texture, notice_program, bezel_texture;
static unsigned gain_texture, dot_texture;
static bool gain_live, gain_uploaded, dot_live, dot_uploaded;
static int gain_fill, gain_kind;
static bool bezel_live, bezel_uploaded;
static uint64_t bezel_generation;
static bool notice_live, notice_uploaded;
static uint64_t notice_generation;
static diatom_rect notice_rect;
static int sharp_size_loc, sharp_scale_loc;
static int sharp_w, sharp_h, sharp_dw, sharp_dh;
static int panel_w, panel_h, tex_w, tex_h;
static diatom_pixfmt tex_fmt, last_fmt;
static int last_w,last_h;
static diatom_rect last_dst;
static diatom_filter last_filter;
static uint8_t *raw,*rgba;
static size_t raw_cap,rgba_cap,last_pitch;
static unsigned compile(unsigned kind,const char*s){unsigned sh=glCreateShader(kind);int ok=0;char msg[2048]={0};if(!sh)return 0;glShaderSource(sh,1,&s,NULL);glCompileShader(sh);glGetShaderiv(sh,GL_COMPILE_STATUS,&ok);if(!ok){glGetShaderInfoLog(sh,sizeof(msg),NULL,msg);fprintf(stderr,"brick gpu shader: %s\n",msg);glDeleteShader(sh);return 0;}return sh;}
static unsigned link_program(int kind){
    const char *vs="attribute vec2 pos; varying highp vec2 uv; void main(){uv=vec2(pos.x*0.5+0.5,0.5-pos.y*0.5);gl_Position=vec4(pos,0.0,1.0);}";
    const char *fs="precision mediump float;varying highp vec2 uv;uniform sampler2D src;void main(){gl_FragColor=vec4(texture2D(src,uv).rgb,1.0);}";
    /* The CPU map steepens the bilinear ramp by the destination/source
     * ratio, then quantizes its weight to 1/256. Hardware filtering supplies
     * the final colour blend; its rounding is not necessarily CPU-identical. */
    const char *sharp_fs="precision highp float;varying highp vec2 uv;uniform sampler2D src;"
        "uniform vec2 source_size;uniform vec2 scale;void main(){"
        "vec2 c=uv*source_size-0.5;vec2 base=floor(c);"
        "vec2 weight=clamp((c-base-0.5)*scale+0.5,0.0,1.0);"
        "weight=floor(weight*256.0+0.5)/256.0;"
        "vec2 sample_uv=(base+weight+0.5)/source_size;"
        "gl_FragColor=vec4(texture2D(src,sample_uv).rgb,1.0);}";
    /* Upload BGRA bytes as RGBA and swap R/B in the shader. This preserves
     * straight alpha without requiring a CPU conversion or BGRA extension. */
    const char *notice_fs="precision mediump float;varying highp vec2 uv;uniform sampler2D src;void main(){gl_FragColor=texture2D(src,uv).bgra;}";
    /* The mask is precomputed once on the CPU, including all sin() calls.
     * Two nearest texture reads and one RGB multiply per fragment. */
    const char *lcd_fs="precision highp float;varying highp vec2 uv;uniform sampler2D src, lcd_mask;"
        "uniform vec2 lcd_size;void main(){"
        "vec2 p=(floor(uv*lcd_size+0.0001)+0.5)/lcd_size;"
        "gl_FragColor=vec4(texture2D(src,p).rgb*texture2D(lcd_mask,uv).rgb,1.0);}";
    /* PT SkyWalker541 (MIT): static geometry is supplied by the same CPU
     * math as the software shader. Source maps avoid boundary rounding. */
    const char *pt_fs="precision highp float;varying highp vec2 uv;"
        "uniform highp sampler2D src,pt_mask,pt_map;"
        "uniform vec2 pt_size,pt_trans,pt_white,pt_dark,pt_tint_rg,pt_tint_bs,pt_fx,pt_dot,pt_gap;"
        "float bright(vec3 c){return dot(c,vec3(0.2126,0.7152,0.0722));}"
        "bool white(vec3 c,float b){return b>pt_white.x && min(c.r,min(c.g,c.b))>pt_white.x*0.9;}"
        "void main(){vec4 m=texture2D(pt_mask,uv);vec4 loc=floor(texture2D(pt_map,uv)*255.0+0.5);"
        "vec3 raw=texture2D(src,(loc.rg+0.5)/pt_size).rgb;float b=bright(raw);"
        "vec3 c=raw*max(1.0-pt_dark.x*b,0.0);float cb=bright(c);"
        "float a=clamp(pt_trans.x==1.0?pt_trans.y*cb*2.665:cb/3.0+pt_trans.y,0.0,1.0);"
        "bool wh=white(raw,b);if(wh)a=max(a,pt_white.y);else if(pt_trans.x==0.0)a=0.0;"
        "float grain=0.449+0.058*m.r;"
        "if(pt_dark.y>0.0){vec3 sh=texture2D(src,(loc.ba+0.5)/pt_size).rgb;float sb=bright(sh);"
        "if(!white(sh,sb))grain*=1.0-0.8*(1.0-sb)*pt_dark.y;}"
        "vec3 bg=mix(vec3(grain),clamp(vec3(pt_tint_rg,pt_tint_bs.x)+2.0*grain-1.0,0.0,1.0),pt_tint_bs.y);"
        "vec3 col=mix(c,bg,a);float effect=(floor(m.g*255.0+0.5)*256.0+floor(m.b*255.0+0.5))/65535.0;"
        "vec3 gap=pt_gap.x==0.0?bg:vec3(pt_gap.x==2.0?1.0:0.0);"
        "if(pt_fx.x==1.0)col=mix(col,gap,effect);"
        "else if(pt_fx.x==2.0){float radius=pt_fx.y+0.08*bright(col);"
        "float soft=max(pt_dot.x*radius,0.02);float mask=clamp((radius-effect)/soft,0.0,1.0);"
        "float fade=b<0.01?0.0:smoothstep(0.0,pt_gap.y,b);col=mix(col,gap,(1.0-mask)*pt_dot.y*fade);}"
        "gl_FragColor=vec4(clamp(col*m.a,0.0,1.0),1.0);}";
    unsigned v=compile(GL_VERTEX_SHADER,vs),f=compile(GL_FRAGMENT_SHADER,kind==4?pt_fs:kind==3?lcd_fs:kind==2?notice_fs:kind==1?sharp_fs:fs),p=0;int ok=0;char msg[2048]={0};
    if(v&&f){p=glCreateProgram();if(p){glAttachShader(p,v);glAttachShader(p,f);glBindAttribLocation(p,0,"pos");glLinkProgram(p);glGetProgramiv(p,GL_LINK_STATUS,&ok);if(!ok){glGetProgramInfoLog(p,sizeof(msg),NULL,msg);fprintf(stderr,"brick gpu link: %s\n",msg);glDeleteProgram(p);p=0;}}}
    if(v)glDeleteShader(v);
    if(f)glDeleteShader(f);
    return p;
}
static bool reserve(uint8_t **p,size_t *cap,size_t n){if(n<=*cap)return true;uint8_t *q=realloc(*p,n);if(!q)return false;*p=q;*cap=n;return true;}
bool bb_gpu_active(void){return ready;}
void bb_gpu_close(void){
    if(context){if(glFinish)glFinish();if(program_id&&glDeleteProgram)glDeleteProgram(program_id);if(sharp_program&&glDeleteProgram)glDeleteProgram(sharp_program);if(pt_program&&glDeleteProgram)glDeleteProgram(pt_program);if(pt_mask&&glDeleteTextures)glDeleteTextures(1,&pt_mask);if(pt_map&&glDeleteTextures)glDeleteTextures(1,&pt_map);if(lcd_program&&glDeleteProgram)glDeleteProgram(lcd_program);if(lcd_texture&&glDeleteTextures)glDeleteTextures(1,&lcd_texture);if(notice_program&&glDeleteProgram)glDeleteProgram(notice_program);if(gain_texture&&glDeleteTextures)glDeleteTextures(1,&gain_texture);if(dot_texture&&glDeleteTextures)glDeleteTextures(1,&dot_texture);if(bezel_texture&&glDeleteTextures)glDeleteTextures(1,&bezel_texture);if(notice_texture&&glDeleteTextures)glDeleteTextures(1,&notice_texture);if(texture&&glDeleteTextures)glDeleteTextures(1,&texture);SDL_GL_DeleteContext(context);}
    context=NULL;current_program=program_id=sharp_program=texture=0;
    pt_program=pt_mask=pt_map=0;pt_live=pt_cached=tex_pt565=false;
    lcd_program=lcd_texture=0;lcd_live=lcd_cached=false;
    notice_texture=notice_program=bezel_texture=0;notice_live=notice_uploaded=false;
    bezel_live=bezel_uploaded=false;
    gain_texture=dot_texture=0;gain_live=gain_uploaded=dot_live=dot_uploaded=false;
    sharp_w=sharp_h=sharp_dw=sharp_dh=0;ready=false;tex_w=tex_h=0;
    if(window){SDL_DestroyWindow(window);window=NULL;}
    if(video_owned){SDL_QuitSubSystem(SDL_INIT_VIDEO);video_owned=false;}
}
void bb_gpu_free(void){bb_gpu_close();free(raw);free(rgba);raw=rgba=NULL;raw_cap=rgba_cap=0;last_valid=false;}
bool bb_gpu_open(int pw,int ph){
    static const float quad[]={-1,-1,1,-1,-1,1,1,1};
    int dw=0,dh=0;
    if(ready)return true;
    if(pw<=0||ph<=0||pw>2048||ph>2048||SDL_WasInit(SDL_INIT_VIDEO))return false;
    last_valid=false;panel_w=pw;panel_h=ph;
    /* Match the proven standalone probes. Restore the inherited environment
     * immediately after initialization; audio and events stay initialized. */
    const char *old=getenv("SDL_VIDEODRIVER");char *saved=old?strdup(old):NULL;
    if(old&&!saved)return false;
    if(setenv("SDL_VIDEODRIVER","pvrfb",1)){free(saved);return false;}
    int rc=SDL_InitSubSystem(SDL_INIT_VIDEO);
    if(saved){setenv("SDL_VIDEODRIVER",saved,1);free(saved);}else unsetenv("SDL_VIDEODRIVER");
    if(rc!=0)goto fail;
    video_owned=true;
    if(SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK,SDL_GL_CONTEXT_PROFILE_ES)||
       SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION,2)||SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION,0)||
       SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER,1)||SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE,0)||SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE,0))goto fail;
    window=SDL_CreateWindow("Brickby GPU preview",SDL_WINDOWPOS_UNDEFINED,SDL_WINDOWPOS_UNDEFINED,pw,ph,SDL_WINDOW_OPENGL|SDL_WINDOW_SHOWN);
    if(!window)goto fail;
    context=SDL_GL_CreateContext(window);if(!context)goto fail;
    SDL_GL_GetDrawableSize(window,&dw,&dh);if(dw!=pw||dh!=ph)goto fail;
    LOAD(glGetString);LOAD(glGetError);LOAD(glFinish);LOAD(glGenTextures);LOAD(glBindTexture);LOAD(glTexParameteri);LOAD(glActiveTexture);LOAD(glTexImage2D);LOAD(glTexSubImage2D);LOAD(glPixelStorei);LOAD(glReadPixels);LOAD(glViewport);LOAD(glCreateShader);LOAD(glShaderSource);LOAD(glCompileShader);LOAD(glGetShaderiv);LOAD(glGetShaderInfoLog);LOAD(glCreateProgram);LOAD(glAttachShader);LOAD(glBindAttribLocation);LOAD(glLinkProgram);LOAD(glGetProgramiv);LOAD(glGetProgramInfoLog);LOAD(glUseProgram);LOAD(glGetUniformLocation);LOAD(glUniform1i);LOAD(glUniform2f);LOAD(glBindBuffer);LOAD(glEnableVertexAttribArray);LOAD(glVertexAttribPointer);LOAD(glDrawArrays);LOAD(glEnable);LOAD(glDisable);LOAD(glBlendFuncSeparate);LOAD(glClearColor);LOAD(glClear);LOAD(glDeleteTextures);LOAD(glDeleteShader);LOAD(glDeleteProgram);
    program_id=link_program(0);if(!program_id)goto fail;
    /* Compile before emulation starts, not on the first notification. */
    notice_program=link_program(2);if(!notice_program)goto fail;
    glUseProgram(notice_program);glUniform1i(glGetUniformLocation(notice_program,"src"),0);
    glUseProgram(program_id);current_program=program_id;glUniform1i(glGetUniformLocation(program_id,"src"),0);
    glActiveTexture(GL_TEXTURE0);glGenTextures(1,&texture);glBindTexture(GL_TEXTURE_2D,texture);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    glGenTextures(1,&notice_texture);glBindTexture(GL_TEXTURE_2D,notice_texture);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    glGenTextures(1,&bezel_texture);glBindTexture(GL_TEXTURE_2D,bezel_texture);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    unsigned *ui_textures[]={&gain_texture,&dot_texture};
    for(unsigned i=0;i<sizeof ui_textures/sizeof ui_textures[0];i++){
        glGenTextures(1,ui_textures[i]);glBindTexture(GL_TEXTURE_2D,*ui_textures[i]);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
    }
    glBindTexture(GL_TEXTURE_2D,texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT,1);glPixelStorei(GL_PACK_ALIGNMENT,1);
    glBindBuffer(GL_ARRAY_BUFFER,0);glEnableVertexAttribArray(0);glVertexAttribPointer(0,2,GL_FLOAT,0,0,quad);glClearColor(0,0,0,1);
    if(!texture||!notice_texture||!bezel_texture||!gain_texture||!dot_texture||glGetError())goto fail;
    rc=SDL_GL_SetSwapInterval(1);
    if(rc)goto fail;
    printf("brick gpu: active %s, swap interval requested=1 result=%d\n",glGetString(0x1f01),rc);ready=true;return true;
fail:
    fprintf(stderr,"brick gpu: video initialization failed: %s\n",SDL_GetError());bb_gpu_close();return false;
}
bool bb_gpu_notice(const uint8_t *bgra,diatom_rect rect,uint64_t generation){
    if(!ready)return false;
    if(!bgra){notice_live=false;return true;}
    if(rect.w<=0||rect.h<=0||rect.x<0||rect.y<0||rect.x>panel_w-rect.w||rect.y>panel_h-rect.h)return false;
    if(!notice_uploaded||generation!=notice_generation||rect.w!=notice_rect.w||rect.h!=notice_rect.h){
        glBindTexture(GL_TEXTURE_2D,notice_texture);
        if(!notice_uploaded||rect.w!=notice_rect.w||rect.h!=notice_rect.h)
            glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,rect.w,rect.h,0,GL_RGBA,GL_UNSIGNED_BYTE,bgra);
        else glTexSubImage2D(GL_TEXTURE_2D,0,0,0,rect.w,rect.h,GL_RGBA,GL_UNSIGNED_BYTE,bgra);
        glBindTexture(GL_TEXTURE_2D,texture);
        if(glGetError())return false;
        notice_uploaded=true;notice_generation=generation;
        printf("brick gpu: notification uploaded %dx%d\n",rect.w,rect.h);
    }
    notice_rect=rect;notice_live=true;return true;
}
/* Bezel data is straight-alpha BGRA at panel resolution. The host owns it;
 * this function copies to a texture only on replacement or context creation. */
bool bb_gpu_bezel(const uint8_t *bgra,uint64_t generation){
    if(!ready)return false;
    if(!bgra){bezel_live=false;return true;}
    if(!bezel_uploaded||generation!=bezel_generation){
        glBindTexture(GL_TEXTURE_2D,bezel_texture);
        if(!bezel_uploaded)
            glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,panel_w,panel_h,0,GL_RGBA,GL_UNSIGNED_BYTE,bgra);
        else glTexSubImage2D(GL_TEXTURE_2D,0,0,0,panel_w,panel_h,GL_RGBA,GL_UNSIGNED_BYTE,bgra);
        glBindTexture(GL_TEXTURE_2D,texture);
        if(glGetError())return false;
        bezel_uploaded=true;bezel_generation=generation;
        printf("brick gpu: bezel uploaded %dx%d\n",panel_w,panel_h);
    }
    bezel_live=true;return true;
}
/* Match the CPU indicator geometry and colours. GLES alpha rounding may
 * differ by one colour unit for the half-black scrim. */
bool bb_gpu_indicators(bool gain, int level, int max, int kind, bool dot){
    if(!ready)return false;
    gain_live=false;dot_live=false;
    if(gain && panel_h>=12){
        int fill=level<0||max<=0?0:level>=max?panel_w:(int)((int64_t)panel_w*level/max);
        kind=!!kind;
        if(!gain_uploaded||fill!=gain_fill||kind!=gain_kind){
            size_t n=(size_t)panel_w*12*4;
            uint8_t *p=malloc(n);if(!p)return false;
            for(int y=0;y<12;y++)for(int x=0;x<panel_w;x++){
                uint8_t *q=p+((size_t)y*panel_w+x)*4;
                if(y<3||y>=9){q[0]=q[1]=q[2]=0;q[3]=128;}
                else if(x<fill){q[0]=kind?128:255;q[1]=kind?206:214;q[2]=kind?255:61;q[3]=255;}
                else{q[0]=72;q[1]=62;q[2]=60;q[3]=255;}
            }
            glBindTexture(GL_TEXTURE_2D,gain_texture);
            if(!gain_uploaded)glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,panel_w,12,0,GL_RGBA,GL_UNSIGNED_BYTE,p);
            else glTexSubImage2D(GL_TEXTURE_2D,0,0,0,panel_w,12,GL_RGBA,GL_UNSIGNED_BYTE,p);
            free(p);glBindTexture(GL_TEXTURE_2D,texture);
            if(glGetError())return false;
            gain_uploaded=true;gain_fill=fill;gain_kind=kind;
            printf("brick gpu: %s indicator uploaded\n",kind?"brightness":"volume");
        }
        gain_live=true;
    }
    if(dot && panel_w>=43 && panel_h>=44){
        if(!dot_uploaded){
            uint8_t p[19*19*4]={0};
            for(int dy=-9;dy<=9;dy++){
                int v=81-dy*dy,dx=0;
                while((2*(dx+1)-1)*(2*(dx+1)-1)<=4*v)dx++;
                for(int x=-dx;x<=dx;x++){
                    uint8_t *q=p+((dy+9)*19+x+9)*4;
                    q[0]=72;q[1]=72;q[2]=224;q[3]=255;
                }
            }
            glBindTexture(GL_TEXTURE_2D,dot_texture);
            glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,19,19,0,GL_RGBA,GL_UNSIGNED_BYTE,p);
            glBindTexture(GL_TEXTURE_2D,texture);
            if(glGetError())return false;
            dot_uploaded=true;printf("brick gpu: low battery indicator uploaded\n");
        }
        dot_live=true;
    }
    return true;
}
static void draw_layer(unsigned layer,diatom_rect rect){
    glViewport(rect.x,panel_h-rect.y-rect.h,rect.w,rect.h);
    glUseProgram(notice_program);glBindTexture(GL_TEXTURE_2D,layer);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA,GL_ONE,GL_ONE_MINUS_SRC_ALPHA);
    glDrawArrays(GL_TRIANGLE_STRIP,0,4);
    glDisable(GL_BLEND);glBindTexture(GL_TEXTURE_2D,texture);glUseProgram(current_program);
}
static void draw(void){
    glViewport(0,0,panel_w,panel_h);glClear(GL_COLOR_BUFFER_BIT);
    /* Match the CPU renderer's margins-only policy: the opaque game covers
     * the bezel inside its rectangle. Notifications are above both. */
    if(bezel_live)draw_layer(bezel_texture,(diatom_rect){0,0,panel_w,panel_h});
    glViewport(last_dst.x,panel_h-last_dst.y-last_dst.h,last_dst.w,last_dst.h);
    glDrawArrays(GL_TRIANGLE_STRIP,0,4);
    if(gain_live)draw_layer(gain_texture,(diatom_rect){0,0,panel_w,12});
    if(dot_live)draw_layer(dot_texture,(diatom_rect){panel_w-43,25,19,19});
    if(notice_live)draw_layer(notice_texture,notice_rect);
}
bool bb_gpu_lcd_supported(const float *params,int nparams){
    return params && nparams==2 && isfinite(params[0]) && isfinite(params[1]) &&
        params[0]>=1.0f && params[0]<=32.0f && params[1]>=1.0f && params[1]<=12.0f;
}
bool bb_gpu_lcd(const float *params){
    if(!ready)return false;
    if(!params){lcd_live=false;return true;}
    if(!bb_gpu_lcd_supported(params,2))return false;
    memcpy(lcd_params,params,sizeof lcd_params);lcd_live=true;return true;
}
static bool lcd_prepare(int w,int h,int dw,int dh){
    if(!lcd_program){
        lcd_program=link_program(3);if(!lcd_program)return false;
        glUseProgram(lcd_program);current_program=lcd_program;
        glUniform1i(glGetUniformLocation(lcd_program,"src"),0);
        glUniform1i(glGetUniformLocation(lcd_program,"lcd_mask"),1);
        lcd_size_loc=glGetUniformLocation(lcd_program,"lcd_size");
        if(lcd_size_loc<0)return false;
        glActiveTexture(GL_TEXTURE1);glGenTextures(1,&lcd_texture);glBindTexture(GL_TEXTURE_2D,lcd_texture);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
        glActiveTexture(GL_TEXTURE0);
        if(!lcd_texture||glGetError())return false;
        printf("brick gpu: LCD3x shader compiled (cached mask)\n");
    }
    if(current_program!=lcd_program){glUseProgram(lcd_program);current_program=lcd_program;}
    glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,lcd_texture);glActiveTexture(GL_TEXTURE0);
    if(lcd_cached && w==lcd_w && h==lcd_h && dw==lcd_dw && dh==lcd_dh &&
       !memcmp(lcd_params,lcd_uploaded,sizeof lcd_params))return true;
    /* Use the CPU LCD3x formula and double precision phase. Quantize only
     * the final product, to limit the error to about half a colour level. */
    const double pi=3.141592654, off[]={pi*0.5,pi*(0.5-2.0/3.0),pi*(0.5-4.0/3.0)};
    double bs=lcd_params[0],bl=lcd_params[1];
    float *xf=malloc((size_t)dw*3*sizeof *xf);
    uint8_t *mask=malloc((size_t)dw*dh*4);
    if(!xf||!mask){free(xf);free(mask);return false;}
    for(int x=0;x<dw;x++)for(int k=0;k<3;k++)
        xf[x*3+k]=(float)((bl+sin(((x+0.5)/dw)*(pi*2.0*w)+off[k]))/(bl+1.0));
    for(int y=0;y<dh;y++){
        float yf=(float)((bs+sin(((y+0.5)/dh)*(pi*2.0*h)))/(bs+1.0));
        for(int x=0;x<dw;x++){
            uint8_t *p=mask+((size_t)y*dw+x)*4;
            for(int k=0;k<3;k++)p[k]=(uint8_t)(255.0f*(yf*xf[x*3+k])+0.5f);
            p[3]=255;
        }
    }
    glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,lcd_texture);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,dw,dh,0,GL_RGBA,GL_UNSIGNED_BYTE,mask);
    glActiveTexture(GL_TEXTURE0);free(mask);free(xf);
    glUniform2f(lcd_size_loc,(float)w,(float)h);
    if(glGetError())return false;
    lcd_w=w;lcd_h=h;lcd_dw=dw;lcd_dh=dh;memcpy(lcd_uploaded,lcd_params,sizeof lcd_params);lcd_cached=true;
    printf("brick gpu: LCD3x mask uploaded %dx%d\n",dw,dh);return true;
}
bool bb_gpu_pt_supported(const float *params,int nparams){
    if(!params||nparams!=PT_NPARAMS)return false;
    for(int i=0;i<PT_NPARAMS;i++)if(!isfinite(params[i])||params[i]<pt_param_table[i].min||params[i]>pt_param_table[i].max)return false;
    /* The CPU retains static and drifting glare/sheen for this experiment. */
    return params[PT_GLARE_AND_SHEEN]<=0.5f;
}
bool bb_gpu_pt(const float *params){
    if(!ready)return false;
    if(!params){pt_live=false;return true;}
    if(!bb_gpu_pt_supported(params,PT_NPARAMS))return false;
    memcpy(pt_values,params,sizeof pt_values);pt_live=true;return true;
}
static void pt_bind(unsigned unit,unsigned tex){
    glActiveTexture(unit);glBindTexture(GL_TEXTURE_2D,tex);
}
static void pt_init_texture(unsigned unit,unsigned *tex){
    glActiveTexture(unit);glGenTextures(1,tex);glBindTexture(GL_TEXTURE_2D,*tex);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
}
static void pt_uniform(const char *name,float x,float y){
    glUniform2f(glGetUniformLocation(pt_program,name),x,y);
}
static bool pt_prepare(int w,int h,int dw,int dh){
    if(w>256||h>256)return false; /* four exact 8-bit source indices */
    if(!pt_program){
        pt_program=link_program(4);if(!pt_program)return false;
        glUseProgram(pt_program);current_program=pt_program;
        glUniform1i(glGetUniformLocation(pt_program,"src"),0);
        glUniform1i(glGetUniformLocation(pt_program,"pt_mask"),1);
        glUniform1i(glGetUniformLocation(pt_program,"pt_map"),2);
        pt_init_texture(GL_TEXTURE1,&pt_mask);pt_init_texture(GL_TEXTURE2,&pt_map);
        glActiveTexture(GL_TEXTURE0);
        if(!pt_mask||!pt_map||glGetError())return false;
        printf("brick gpu: PT SkyWalker541 shader compiled (cached geometry)\n");
    }
    if(current_program!=pt_program){glUseProgram(pt_program);current_program=pt_program;}
    pt_bind(GL_TEXTURE1,pt_mask);pt_bind(GL_TEXTURE2,pt_map);glActiveTexture(GL_TEXTURE0);
    if(pt_cached&&w==pt_w&&h==pt_h&&dw==pt_dw&&dh==pt_dh&&!memcmp(pt_values,pt_uploaded,sizeof pt_values))return true;
    const float *P=pt_values;
    int fx=P[PT_PIXEL_EFFECT]<0.5f?0:P[PT_PIXEL_EFFECT]<1.5f?1:2;
    int scale=dw%w==0&&dh%h==0&&dw/w==dh/h?dw/w:0;
    if(!scale)fx=0;
    float dirx,diry,tint[3]={0},str=0;
    pt_shadow_dir(P,&dirx,&diry);
    if(P[PT_BACKING_COLOR]>0.5f){pt_tint(P[PT_BACKING_COLOR],tint);str=P[PT_BACKING_COLOR_STRENGTH];}
    size_t n=(size_t)dw*dh*4;
    uint8_t *mask=malloc(n),*map=malloc(n);
    if(!mask||!map){free(mask);free(map);return false;}
    float bs=pt_bezel_scale(P),bz=P[PT_BEZEL_EDGE_SHADOW]>=0.001f?P[PT_BEZEL_EDGE_SHADOW]:0;
    for(int y=0;y<dh;y++){
        float v=pt_tex0(y,dh),gy=pt_grid_axis(y,dh,h,P),by=pt_bezel_axis(y,dh,bs);
        int sy=(int)floorf(v*h),shy=pt_shadow_src(y,dh,h,diry,P[PT_SHADOW_DISTANCE]);
        for(int x=0;x<dw;x++){
            float u=pt_tex0(x,dw),effect=0;
            int sx=(int)floorf(u*w),shx=pt_shadow_src(x,dw,w,dirx,P[PT_SHADOW_DISTANCE]);
            size_t i=((size_t)y*dw+x)*4;
            if(fx==1)effect=fmaxf(pt_grid_axis(x,dw,w,P),gy);
            else if(fx==2)effect=pt_dot_dist(x%scale,y%scale,dw,dh,w,h);
            unsigned e=(unsigned)(clampf(effect,0,1)*65535.0f+0.5f);
            mask[i]=(uint8_t)(clampf((pt_grain(u,v)-0.449f)/0.058f,0,1)*255.0f+0.5f);
            mask[i+1]=e>>8;mask[i+2]=e;
            mask[i+3]=(uint8_t)((1.0f-bz+bz*pt_bezel_axis(x,dw,bs)*by)*255.0f+0.5f);
            map[i]=(uint8_t)(sx<w?sx:w-1);map[i+1]=(uint8_t)(sy<h?sy:h-1);
            map[i+2]=(uint8_t)shx;map[i+3]=(uint8_t)shy;
        }
    }
    pt_bind(GL_TEXTURE1,pt_mask);glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,dw,dh,0,GL_RGBA,GL_UNSIGNED_BYTE,mask);
    pt_bind(GL_TEXTURE2,pt_map);glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,dw,dh,0,GL_RGBA,GL_UNSIGNED_BYTE,map);
    glActiveTexture(GL_TEXTURE0);free(mask);free(map);
    pt_uniform("pt_size",w,h);
    pt_uniform("pt_trans",P[PT_TRANSPARENT_PIXELS]<0.5f?0:P[PT_TRANSPARENT_PIXELS]<1.5f?1:2,P[PT_TRANSPARENCY_AMOUNT]);
    pt_uniform("pt_white",pt_threshold(P),P[PT_MINIMUM_WHITE_TRANSPARENCY]);
    pt_uniform("pt_dark",P[PT_DARKEN_PICTURE]>0.5f?P[PT_DARKEN_PICTURE]*0.01f:0,P[PT_DROP_SHADOW_OPACITY]>0.001f?P[PT_DROP_SHADOW_OPACITY]:0);
    pt_uniform("pt_tint_rg",tint[0],tint[1]);pt_uniform("pt_tint_bs",tint[2],str);
    pt_uniform("pt_fx",fx,P[PT_DOT_SIZE]*0.5f);pt_uniform("pt_dot",P[PT_DOT_EDGE_SOFTNESS],P[PT_DOT_GAP_OPACITY]);
    pt_uniform("pt_gap",P[PT_GAP_COLOR]<0.5f?0:P[PT_GAP_COLOR]<1.5f?1:2,fmaxf(P[PT_MIN_BRIGHTNESS_FOR_DOTS],0.001f));
    if(glGetError())return false;
    pt_w=w;pt_h=h;pt_dw=dw;pt_dh=dh;memcpy(pt_uploaded,pt_values,sizeof pt_values);pt_cached=true;
    printf("brick gpu: PT geometry uploaded %dx%d (effect=%d)\n",dw,dh,fx);return true;
}
bool bb_gpu_present(const void *src,int w,int h,size_t pitch,diatom_pixfmt fmt,diatom_rect dst,diatom_filter filter){
    if(!ready||!src||w<=0||h<=0||w>2048||h>2048||dst.x<0||dst.y<0||dst.w<=0||dst.h<=0||dst.x>panel_w-dst.w||dst.y>panel_h-dst.h||
       (fmt!=DIATOM_PIX_RGB565&&fmt!=DIATOM_PIX_XRGB8888)||
       (filter!=DIATOM_FILTER_NEAREST&&filter!=DIATOM_FILTER_BILINEAR&&filter!=DIATOM_FILTER_SHARP))return false;
    const size_t bpp=fmt==DIATOM_PIX_RGB565?2:4,row=(size_t)w*bpp,n=row*(size_t)h;
    if(pitch<row||!reserve(&raw,&raw_cap,n))return false;
    for(int y=0;y<h;y++)memcpy(raw+(size_t)y*row,(const uint8_t*)src+(size_t)y*pitch,row);
    last_w=w;last_h=h;last_pitch=row;last_fmt=fmt;last_dst=dst;last_filter=filter;last_valid=true;
    const void *upload=raw;unsigned format=GL_RGB,type=GL_UNSIGNED_SHORT_5_6_5;
    if(fmt==DIATOM_PIX_XRGB8888){if(!reserve(&rgba,&rgba_cap,n))return false;for(size_t i=0;i<n;i+=4){uint32_t v;memcpy(&v,raw+i,4);rgba[i]=v>>16;rgba[i+1]=v>>8;rgba[i+2]=v;rgba[i+3]=255;}upload=rgba;format=GL_RGBA;type=GL_UNSIGNED_BYTE;}
    /* PT white detection must see exactly the CPU's bit-replicated 565
     * colours. Keep the original raw frame intact for fbdev handover. */
    bool pt565=pt_live&&fmt==DIATOM_PIX_RGB565;
    if(pt565){
        if(!reserve(&rgba,&rgba_cap,(size_t)w*h*4))return false;
        for(size_t i=0;i<(size_t)w*h;i++){
            uint16_t v;memcpy(&v,raw+i*2,2);unsigned r=v>>11,g=(v>>5)&63,b=v&31;
            rgba[4*i]=(r<<3)|(r>>2);rgba[4*i+1]=(g<<2)|(g>>4);rgba[4*i+2]=(b<<3)|(b>>2);rgba[4*i+3]=255;
        }
        upload=rgba;format=GL_RGBA;type=GL_UNSIGNED_BYTE;
    }
    if(pt_live&&!pt_prepare(w,h,dst.w,dst.h))return false;
    if(lcd_live&&!pt_live&&!lcd_prepare(w,h,dst.w,dst.h))return false;
    bool sharp=!pt_live && !lcd_live && filter==DIATOM_FILTER_SHARP && (dst.w%w || dst.h%h);
    if(sharp && !sharp_program){
        sharp_program=link_program(1);
        if(!sharp_program){fprintf(stderr,"brick gpu: Sharp Bilinear shader unavailable\n");return false;}
        glUseProgram(sharp_program);current_program=sharp_program;
        glUniform1i(glGetUniformLocation(sharp_program,"src"),0);
        sharp_size_loc=glGetUniformLocation(sharp_program,"source_size");
        sharp_scale_loc=glGetUniformLocation(sharp_program,"scale");
        if(sharp_size_loc<0||sharp_scale_loc<0)return false;
    }
    unsigned wanted=pt_live?pt_program:lcd_live?lcd_program:sharp?sharp_program:program_id;
    if(current_program!=wanted){glUseProgram(wanted);current_program=wanted;}
    if(sharp&&(w!=sharp_w||h!=sharp_h||dst.w!=sharp_dw||dst.h!=sharp_dh)){
        glUniform2f(sharp_size_loc,(float)w,(float)h);
        glUniform2f(sharp_scale_loc,(float)dst.w/w,(float)dst.h/h);
        sharp_w=w;sharp_h=h;sharp_dw=dst.w;sharp_dh=dst.h;
    }
    int glfilter=!pt_live&&!lcd_live&&(filter==DIATOM_FILTER_BILINEAR||sharp)?GL_LINEAR:GL_NEAREST;
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,glfilter);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,glfilter);
    if(w!=tex_w||h!=tex_h||fmt!=tex_fmt||pt565!=tex_pt565){glTexImage2D(GL_TEXTURE_2D,0,format,w,h,0,format,type,upload);tex_w=w;tex_h=h;tex_fmt=fmt;tex_pt565=pt565;}
    else glTexSubImage2D(GL_TEXTURE_2D,0,0,0,w,h,format,type,upload);
    draw();if(glGetError())return false;SDL_GL_SwapWindow(window);return glGetError()==0;
}
bool bb_gpu_last(const void **src,int *w,int *h,size_t *pitch,diatom_pixfmt *fmt,diatom_rect *dst,diatom_filter *filter){
    if(!last_valid)return false;
    *src=raw;*w=last_w;*h=last_h;*pitch=last_pitch;*fmt=last_fmt;*dst=last_dst;*filter=last_filter;return true;
}
bool bb_gpu_capture(const char *path){
    if(!ready||!last_valid||!path)return false;
    size_t row=(size_t)panel_w*4,n=row*(size_t)panel_h;
    uint8_t *p=malloc(n),*tmp=malloc(row);if(!p||!tmp){free(p);free(tmp);return false;}
    /* Read a fresh rendering of the last uploaded frame, not undefined
     * post-swap backbuffer contents. Do not present another frame. */
    draw();glReadPixels(0,0,panel_w,panel_h,GL_RGBA,GL_UNSIGNED_BYTE,p);
    if(glGetError()){free(p);free(tmp);return false;}
    for(int y=0;y<panel_h/2;y++){uint8_t *a=p+(size_t)y*row,*b=p+(size_t)(panel_h-1-y)*row;memcpy(tmp,a,row);memcpy(a,b,row);memcpy(b,tmp,row);}
    free(tmp);
    SDL_Surface *s=SDL_CreateRGBSurfaceFrom(p,panel_w,panel_h,32,(int)row,0xff,0xff00,0xff0000,0);
    SDL_Surface *rgb=s?SDL_ConvertSurfaceFormat(s,SDL_PIXELFORMAT_RGB24,0):NULL;
    bool ok=rgb&&SDL_SaveBMP(rgb,path)==0;
    if(rgb)SDL_FreeSurface(rgb);
    if(s)SDL_FreeSurface(s);
    free(p);return ok;
}
