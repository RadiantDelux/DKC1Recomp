/* OpenGL implementation of the existing Mac presentation passes, used by the
 * Windows and Linux hosts, plus the single-pass CRT-Lottes and CRT-Hyllian
 * filters. Only immutable completed host pixels are read. No guest state is
 * touched. */
#include "windows_platform.h"
#include "desktop_crt.h"
/* The phones run the same passes on OpenGL ES 3.0 (DKC1_GLES): GLSL ES
 * 3.00 headers, RGBA uploads with an R/B swizzle in place of BGRA, half-float
 * targets only where the driver can render to them, and on iOS the
 * framebuffer SDL's view owns instead of 0. */
#if defined(DKC1_IOS) || defined(__ANDROID__)
#define DKC1_GLES 1
#endif
#ifdef DKC1_GLES
#ifdef DKC1_IOS
#define GLES_SILENCE_DEPRECATION 1
#include <OpenGLES/ES3/gl.h>
#include <OpenGLES/ES3/glext.h>
#else
#include <GLES3/gl3.h>
#endif
#include <SDL_syswm.h>
#else
#include <SDL_opengl.h>
#include <SDL_opengl_glext.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "windows_shaders.h"
#include "desktop_crt_shaders.h"

#define DKC1_GL_FUNCS(X) \
 X(PFNGLCREATESHADERPROC,CreateShader) X(PFNGLSHADERSOURCEPROC,ShaderSource) \
 X(PFNGLCOMPILESHADERPROC,CompileShader) X(PFNGLGETSHADERIVPROC,GetShaderiv) \
 X(PFNGLGETSHADERINFOLOGPROC,GetShaderInfoLog) X(PFNGLDELETESHADERPROC,DeleteShader) \
 X(PFNGLCREATEPROGRAMPROC,CreateProgram) X(PFNGLATTACHSHADERPROC,AttachShader) \
 X(PFNGLLINKPROGRAMPROC,LinkProgram) X(PFNGLGETPROGRAMIVPROC,GetProgramiv) \
 X(PFNGLGETPROGRAMINFOLOGPROC,GetProgramInfoLog) X(PFNGLDELETEPROGRAMPROC,DeleteProgram) \
 X(PFNGLUSEPROGRAMPROC,UseProgram) X(PFNGLGETUNIFORMLOCATIONPROC,GetUniformLocation) \
 X(PFNGLUNIFORM1IVPROC,Uniform1iv) X(PFNGLUNIFORM1FVPROC,Uniform1fv) \
 X(PFNGLACTIVETEXTUREPROC,ActiveTexture) X(PFNGLGENVERTEXARRAYSPROC,GenVertexArrays) \
 X(PFNGLBINDVERTEXARRAYPROC,BindVertexArray) X(PFNGLDELETEVERTEXARRAYSPROC,DeleteVertexArrays) \
 X(PFNGLGENFRAMEBUFFERSPROC,GenFramebuffers) X(PFNGLBINDFRAMEBUFFERPROC,BindFramebuffer) \
 X(PFNGLFRAMEBUFFERTEXTURE2DPROC,FramebufferTexture2D) \
 X(PFNGLCHECKFRAMEBUFFERSTATUSPROC,CheckFramebufferStatus) X(PFNGLDELETEFRAMEBUFFERSPROC,DeleteFramebuffers) \
 X(PFNGLGENERATEMIPMAPPROC,GenerateMipmap) X(PFNGLUNIFORM4FVPROC,Uniform4fv)
#ifdef DKC1_GLES
#define DECLARE(type,name) static __typeof__(&gl##name) p##name;
#else
#define DECLARE(type,name) static type p##name;
#endif
DKC1_GL_FUNCS(DECLARE)
#undef DECLARE
#ifdef DKC1_GLES
#define kUploadFormat GL_RGBA /* bytes B,G,R,A: swizzled back on sampling */
static bool s_float_targets; /* EXT_color_buffer_(half_)float */
static void SwizzleBgra(void){
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_SWIZZLE_R,GL_BLUE);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_SWIZZLE_B,GL_RED);
}
#else
#define kUploadFormat GL_BGRA
static void SwizzleBgra(void){}
#endif
static GLuint s_window_fbo; /* the window's framebuffer: 0, or SDL's on iOS */
enum { Flat,Reconstruct,Lines,Beam,Down,Blur,Compose,Lottes,Hyllian,PassCount };
typedef struct Target { GLuint texture; int w,h; } Target;
static SDL_Window *s_window;
static SDL_GLContext s_context;
static GLuint s_programs[PassCount],s_vao,s_fbo;
static Target s_input,s_lines,s_beam,s_glow[2],s_halo[2];
/* Final-pass destination: the window (0), or an offscreen framebuffer of
 * s_present_w x s_present_h for the graphics test's captures. */
static GLuint s_present_fbo;
static int s_present_w,s_present_h;
/* Overlay sprites: premultiplied, mipmapped, linearly filtered. */
enum { kMaxGlSprites = 32 };
static Dkc1GlSprite s_sprites[kMaxGlSprites];
static int s_sprite_count;
static GLuint s_sprite_program,s_sprite_texture;
static const char *sprite_source=
  "#version 330 core\nin vec2 v_uv;out vec4 color;uniform sampler2D source;"
  "void main(){color=texture(source,v_uv);}";
/* Touch controls: each quad is a sub-rectangle of one picture, tinted. */
static Dkc1TouchQuad s_touch[kDkc1TouchMaxQuads];
static int s_touch_count,s_touch_w,s_touch_h;
static GLuint s_touch_program,s_touch_textures[kDkc1TouchImageCount];
static const char *touch_vertex_source=
  "#version 330 core\nout vec2 v_uv;uniform vec4 rect;uniform vec4 uvs;\n"
  "void main(){vec2 c[4]=vec2[](vec2(0,0),vec2(0,1),vec2(1,0),vec2(1,1));vec2 k=c[gl_VertexID];"
  "v_uv=mix(uvs.xy,uvs.zw,k);gl_Position=vec4(mix(rect.xy,rect.zw,k),0,1);}";
static const char *touch_fragment_source=
  "#version 330 core\nin vec2 v_uv;out vec4 color;uniform sampler2D source;uniform vec4 tint;"
  "void main(){color=texture(source,v_uv)*tint;}";
static const char *vertex_source=
  "#version 330 core\nout vec2 v_uv;\n"
  "uniform int final_pass;\n"
  "void main(){vec2 p[4]=vec2[](vec2(-1,-1),vec2(-1,1),vec2(1,-1),vec2(1,1));"
  "vec2 t[4]=vec2[](vec2(0,0),vec2(0,1),vec2(1,0),vec2(1,1));"
  "v_uv=t[gl_VertexID]; if(final_pass!=0) v_uv.y=1.0-v_uv.y;"
  "gl_Position=vec4(p[gl_VertexID],0,1);}";

static GLuint Shader(GLenum type,const char *source) {
#ifdef DKC1_GLES
  static const char desktop[]="#version 330 core\n";
  char *es=NULL;
  if(!strncmp(source,desktop,sizeof desktop-1)){
    static const char header[]="#version 300 es\nprecision highp float;\nprecision highp int;\n";
    const char *body=source+sizeof desktop-1;
    es=malloc(sizeof header+strlen(body));
    if(!es)return 0;
    memcpy(es,header,sizeof header-1);strcpy(es+sizeof header-1,body);
    source=es;
  }
#endif
  GLuint shader=pCreateShader(type); pShaderSource(shader,1,&source,NULL);
#ifdef DKC1_GLES
  free(es);
#endif
  pCompileShader(shader); GLint ok=0; pGetShaderiv(shader,GL_COMPILE_STATUS,&ok);
  if (!ok) { char error[4096]; pGetShaderInfoLog(shader,sizeof error,NULL,error);
    fprintf(stderr,"OpenGL shader compile failure: %s\n",error); pDeleteShader(shader); return 0; }
  return shader;
}
static bool Ensure(Target *target,int w,int h,bool input) {
  if (target->texture && target->w==w && target->h==h) return true;
  if (!target->texture) glGenTextures(1,&target->texture);
  target->w=w; target->h=h; glBindTexture(GL_TEXTURE_2D,target->texture);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
#ifdef DKC1_GLES
  if(input){glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,w,h,0,GL_RGBA,GL_UNSIGNED_BYTE,NULL);SwizzleBgra();}
  else if(s_float_targets)glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA16F,w,h,0,GL_RGBA,GL_HALF_FLOAT,NULL);
  else glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,w,h,0,GL_RGBA,GL_UNSIGNED_BYTE,NULL);
#else
  glTexImage2D(GL_TEXTURE_2D,0,input ? GL_RGBA8 : GL_RGBA16F,w,h,0,GL_BGRA,GL_UNSIGNED_BYTE,NULL);
#endif
  return glGetError()==GL_NO_ERROR;
}
static void Bind(int unit,Target *target,bool linear) {
  pActiveTexture(GL_TEXTURE0+unit); glBindTexture(GL_TEXTURE_2D,target->texture);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,linear ? GL_LINEAR : GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,linear ? GL_LINEAR : GL_NEAREST);
}
static GLuint PresentFbo(void){return s_present_fbo?s_present_fbo:s_window_fbo;}
static bool Pass(int index,Target *source,Target *target,int x,int y,int w,int h,float *u) {
  pBindFramebuffer(GL_FRAMEBUFFER,target ? s_fbo : PresentFbo());
  if (target) {
    pFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,target->texture,0);
    if (pCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE) return false;
  }
  glViewport(x,y,w,h); pUseProgram(s_programs[index]);
  u[0]=(float)source->w; u[1]=(float)source->h;
  pUniform1fv(pGetUniformLocation(s_programs[index],"u"),27,u);
  int final=target==NULL; pUniform1iv(pGetUniformLocation(s_programs[index],"final_pass"),1,&final);
  bool linear=index==Down || index==Blur || index==Compose || (index==Flat && u[4]!=0);
  Bind(0,source,linear);
  if (index==Compose) { Bind(1,&s_glow[0],true); Bind(2,&s_halo[0],true); }
  pBindVertexArray(s_vao); glDrawArrays(GL_TRIANGLE_STRIP,0,4);
  return glGetError()==GL_NO_ERROR;
}
static bool GraphicsInit(SDL_Window *window);
/* A failed init must leave no context behind: Linux then presents the same
 * window through SDL_Renderer. */
bool Dkc1WindowsGraphicsInit(SDL_Window *window) {
  if (GraphicsInit(window)) return true;
  if (s_context) { SDL_GL_DeleteContext(s_context); s_context=NULL; }
  return false;
}
static bool GraphicsInit(SDL_Window *window) {
  s_window=window; s_context=SDL_GL_CreateContext(window);
  if (!s_context) return false;
#ifdef DKC1_GLES
#define LOAD(type,name) p##name=&gl##name;
  DKC1_GL_FUNCS(LOAD)
#undef LOAD
  {
    GLint count=0;glGetIntegerv(GL_NUM_EXTENSIONS,&count);
    for(GLint i=0;i<count;i++){
      const char *e=(const char *)glGetStringi(GL_EXTENSIONS,(GLuint)i);
      if(e&&(!strcmp(e,"GL_EXT_color_buffer_half_float")||!strcmp(e,"GL_EXT_color_buffer_float")))
        s_float_targets=true;
    }
  }
#ifdef DKC1_IOS
  {
    SDL_SysWMinfo info;SDL_VERSION(&info.version);
    if(SDL_GetWindowWMInfo(window,&info)&&info.subsystem==SDL_SYSWM_UIKIT)
      s_window_fbo=info.info.uikit.framebuffer;
  }
#endif
#else
#define LOAD(type,name) p##name=(type)SDL_GL_GetProcAddress("gl" #name); if(!p##name)return false;
  DKC1_GL_FUNCS(LOAD)
#undef LOAD
#endif
  GLuint vertex=Shader(GL_VERTEX_SHADER,vertex_source); if(!vertex)return false;
  for(int i=0;i<PassCount;i++) {
    const char *source=i==Lottes?kDkc1CrtLottesShader:i==Hyllian?kDkc1CrtHyllianShader:kWindowsShaders[i];
    GLuint fragment=Shader(GL_FRAGMENT_SHADER,source); if(!fragment)return false;
    GLuint program=pCreateProgram(); pAttachShader(program,vertex); pAttachShader(program,fragment);
    pLinkProgram(program); pDeleteShader(fragment); GLint ok=0; pGetProgramiv(program,GL_LINK_STATUS,&ok);
    if(!ok) { char error[4096];pGetProgramInfoLog(program,sizeof error,NULL,error);
      fprintf(stderr,"OpenGL shader link failure: %s\n",error);return false; }
    s_programs[i]=program; pUseProgram(program);
    const char *names[]={"source","lines","image","glow","halo"};
    const int units[]={0,0,0,1,2};
    for(int j=0;j<5;j++) pUniform1iv(pGetUniformLocation(program,names[j]),1,&units[j]);
  }
  { /* Optional: without it overlay icons stay in the frame image. */
    GLuint fragment=Shader(GL_FRAGMENT_SHADER,sprite_source);
    if(fragment){
      GLuint program=pCreateProgram(); pAttachShader(program,vertex); pAttachShader(program,fragment);
      pLinkProgram(program); pDeleteShader(fragment); GLint ok=0; pGetProgramiv(program,GL_LINK_STATUS,&ok);
      if(ok){ s_sprite_program=program; pUseProgram(program); const int unit=0;
        pUniform1iv(pGetUniformLocation(program,"source"),1,&unit); }
      else pDeleteProgram(program);
    }
  }
  { /* Optional: without it there are no touch controls on this presenter. */
    GLuint tv=Shader(GL_VERTEX_SHADER,touch_vertex_source),tf=tv?Shader(GL_FRAGMENT_SHADER,touch_fragment_source):0;
    if(tv&&tf){
      GLuint program=pCreateProgram(); pAttachShader(program,tv); pAttachShader(program,tf);
      pLinkProgram(program); GLint ok=0; pGetProgramiv(program,GL_LINK_STATUS,&ok);
      if(ok){ s_touch_program=program; pUseProgram(program); const int unit=0;
        pUniform1iv(pGetUniformLocation(program,"source"),1,&unit); }
      else pDeleteProgram(program);
    }
    if(tv)pDeleteShader(tv);
    if(tf)pDeleteShader(tf);
  }
  pDeleteShader(vertex); pGenVertexArrays(1,&s_vao);pGenFramebuffers(1,&s_fbo);
  SDL_GL_SetSwapInterval(0); /* QPC is the single 60 Hz producer authority. */
  fprintf(stderr,"[gl-graphics] %s; all %d shader passes ready\n",glGetString(GL_VERSION),(int)PassCount);
  return true;
}
static char s_capture_path[1024];
void Dkc1WindowsGraphicsCaptureNext(const char *path){
  snprintf(s_capture_path,sizeof s_capture_path,"%s",path?path:"");
}
static void CaptureWindow(int ow,int oh){
  if(!s_capture_path[0])return;
#ifdef DKC1_GLES
  s_capture_path[0]=0;(void)ow;(void)oh;return; /* desktop diagnostics only */
#endif
  uint8_t *out=malloc((size_t)ow*oh*3);FILE *o=out?fopen(s_capture_path,"wb"):NULL;
  if(o){
    pBindFramebuffer(GL_FRAMEBUFFER,PresentFbo());glPixelStorei(GL_PACK_ALIGNMENT,1);
    glReadPixels(0,0,ow,oh,GL_RGB,GL_UNSIGNED_BYTE,out);
    fprintf(o,"P6\n%d %d\n255\n",ow,oh);
    for(int y=oh-1;y>=0;y--)fwrite(out+(size_t)y*ow*3,3,(size_t)ow,o);
    fclose(o);fprintf(stderr,"[capture] %s\n",s_capture_path);
  }
  free(out);s_capture_path[0]=0;
}
void Dkc1WindowsGraphicsSetSprites(const Dkc1GlSprite *sprites,int count){
  s_sprite_count=count<0?0:count>kMaxGlSprites?kMaxGlSprites:count;
  if(s_sprite_count)memcpy(s_sprites,sprites,sizeof *sprites*(size_t)s_sprite_count);
}
void Dkc1WindowsGraphicsSetTouch(const Dkc1TouchQuad *quads,int count,int width,int height){
  s_touch_count=count<0?0:count>kDkc1TouchMaxQuads?kDkc1TouchMaxQuads:count;
  if(s_touch_count)memcpy(s_touch,quads,sizeof *quads*(size_t)s_touch_count);
  s_touch_w=width;s_touch_h=height;
}
/* The picture as a premultiplied, mipmapped texture, uploaded once. */
static GLuint TouchTexture(int image){
  if(s_touch_textures[image])return s_touch_textures[image];
  const Dkc1TouchImage *im=Dkc1TouchImageGet(image);
  if(!im)return 0;
  uint32_t *pre=malloc((size_t)im->w*im->h*4);
  if(!pre)return 0;
  for(int p=0;p<im->w*im->h;p++){
    const uint32_t c=im->px[p],a=c>>24;
    pre[p]=(a<<24)|((((c>>16)&255)*a/255)<<16)|((((c>>8)&255)*a/255)<<8)|((c&255)*a/255);
  }
  GLuint t=0;glGenTextures(1,&t);glBindTexture(GL_TEXTURE_2D,t);
  glPixelStorei(GL_UNPACK_ALIGNMENT,4);
  glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,im->w,im->h,0,kUploadFormat,GL_UNSIGNED_BYTE,pre);SwizzleBgra();
  pGenerateMipmap(GL_TEXTURE_2D);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR_MIPMAP_LINEAR);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
  free(pre);
  s_touch_textures[image]=t;
  return t;
}
static void DrawTouch(int ow,int oh){
  if(!s_touch_program||!s_touch_count||s_touch_w<1||s_touch_h<1)return;
  pBindFramebuffer(GL_FRAMEBUFFER,PresentFbo());glViewport(0,0,ow,oh);
  pUseProgram(s_touch_program);pActiveTexture(GL_TEXTURE0);pBindVertexArray(s_vao);
  glEnable(GL_BLEND);glBlendFunc(GL_ONE,GL_ONE_MINUS_SRC_ALPHA);
  const GLint rect=pGetUniformLocation(s_touch_program,"rect");
  const GLint uvs=pGetUniformLocation(s_touch_program,"uvs");
  const GLint tint=pGetUniformLocation(s_touch_program,"tint");
  const float sx=(float)ow/s_touch_w,sy=(float)oh/s_touch_h;
  for(int i=0;i<s_touch_count;i++){
    const Dkc1TouchQuad *q=&s_touch[i];
    const GLuint t=TouchTexture(q->image);
    if(!t)continue;
    glBindTexture(GL_TEXTURE_2D,t);
    /* Top-left pixels to clip space (y up). */
    const float r[4]={q->x0*sx/ow*2-1,1-q->y0*sy/oh*2,q->x1*sx/ow*2-1,1-q->y1*sy/oh*2};
    const float u[4]={q->u0,q->v0,q->u1,q->v1};
    const float c[4]={q->r*q->alpha,q->g*q->alpha,q->b*q->alpha,q->alpha};
    pUniform4fv(rect,1,r);pUniform4fv(uvs,1,u);pUniform4fv(tint,1,c);
    glDrawArrays(GL_TRIANGLE_STRIP,0,4);
  }
  glDisable(GL_BLEND);
}
/* Strips at the window's left and right edges (hud.sides). */
static const uint32_t *s_side_pixels[2];
static int s_side_w,s_side_h;
static uint32_t s_side_color,s_side_serial;
static GLuint s_side_textures[2];
void Dkc1WindowsGraphicsSetSides(const uint32_t *left,const uint32_t *right,int w,int h,uint32_t color,uint32_t serial){
  s_side_pixels[0]=left;s_side_pixels[1]=right;s_side_w=s_sprite_program?w:0;s_side_h=h;s_side_color=color;s_side_serial=serial;
}
/* Their width in window pixels: never more than leaves the picture 40%. */
static int SideWidth(int ow,int oh){
  if(s_side_w<1||s_side_h<1)return 0;
  const int w=(int)((int64_t)s_side_w*oh/s_side_h),most=ow*3/10;
  return w<most?w:most;
}
static void DrawSides(int ow,int oh){
  static uint32_t shown=0;static int shown_w=0;
  const int w=SideWidth(ow,oh);if(!w)return;
  const int h=(int)((int64_t)w*s_side_h/s_side_w);
  pBindFramebuffer(GL_FRAMEBUFFER,PresentFbo());
  pUseProgram(s_sprite_program);
  int final=1;pUniform1iv(pGetUniformLocation(s_sprite_program,"final_pass"),1,&final);
  pActiveTexture(GL_TEXTURE0);glPixelStorei(GL_UNPACK_ALIGNMENT,4);
  const bool fresh=!s_side_textures[0]||shown!=s_side_serial||shown_w!=s_side_w;
  if(!s_side_textures[0])glGenTextures(2,s_side_textures);
  for(int i=0;i<2;i++){
    glBindTexture(GL_TEXTURE_2D,s_side_textures[i]);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,h<s_side_h*2/3?GL_LINEAR_MIPMAP_LINEAR:GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    if(fresh){
      glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,s_side_w,s_side_h,0,kUploadFormat,GL_UNSIGNED_BYTE,s_side_pixels[i]);SwizzleBgra();
      if(h<s_side_h*2/3)pGenerateMipmap(GL_TEXTURE_2D);
    }
    glViewport(i?ow-w:0,(oh-h)/2,w,h);
    pBindVertexArray(s_vao);glDrawArrays(GL_TRIANGLE_STRIP,0,4);
  }
  shown=s_side_serial;shown_w=s_side_w;
}
/* Frame-pixel rectangles mapped onto the viewport the final pass used. */
static void DrawSprites(int vx,int vy,int vw,int vh,int fw,int fh){
  if(!s_sprite_program||!s_sprite_count||fw<1||fh<1)return;
  static uint32_t pre[64*64];
  if(!s_sprite_texture){glGenTextures(1,&s_sprite_texture);}
  pBindFramebuffer(GL_FRAMEBUFFER,PresentFbo());
  pUseProgram(s_sprite_program);
  int final=1;pUniform1iv(pGetUniformLocation(s_sprite_program,"final_pass"),1,&final);
  pActiveTexture(GL_TEXTURE0);glBindTexture(GL_TEXTURE_2D,s_sprite_texture);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR_MIPMAP_LINEAR);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
  glEnable(GL_BLEND);glBlendFunc(GL_ONE,GL_ONE_MINUS_SRC_ALPHA);glEnable(GL_SCISSOR_TEST);
  const double sx=(double)vw/fw,sy=(double)vh/fh;
  for(int i=0;i<s_sprite_count;i++){
    const Dkc1GlSprite *sp=&s_sprites[i];
    if(!sp->px||sp->w<1||sp->h<1||sp->w*sp->h>64*64)continue;
    for(int p=0;p<sp->w*sp->h;p++){ /* premultiply: no dark fringes when filtered */
      const uint32_t c=sp->px[p],a=c>>24;
      pre[p]=(a<<24)|((((c>>16)&255)*a/255)<<16)|((((c>>8)&255)*a/255)<<8)|((c&255)*a/255);
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT,4);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,sp->w,sp->h,0,kUploadFormat,GL_UNSIGNED_BYTE,pre);SwizzleBgra();
    pGenerateMipmap(GL_TEXTURE_2D);
    const int x0=vx+(int)(sp->x*sx+0.5),x1=vx+(int)((sp->x+sp->size)*sx+0.5);
    const int top=(int)(sp->y*sy+0.5),bottom=(int)((sp->y+sp->size)*sy+0.5);
    const int c0=(int)(sp->clip_y0*sy+0.5),c1=(int)(sp->clip_y1*sy+0.5);
    glScissor(vx,vy+vh-c1,vw,c1-c0>0?c1-c0:0);
    glViewport(x0,vy+vh-bottom,x1-x0,bottom-top);
    pBindVertexArray(s_vao);glDrawArrays(GL_TRIANGLE_STRIP,0,4);
  }
  glDisable(GL_SCISSOR_TEST);glDisable(GL_BLEND);
}
void Dkc1WindowsGraphicsDraw(const uint32_t *pixels,int w,int h,int display_width,const Dkc1GraphicsSettings *settings) {
  if(!s_context)return;
  SDL_GL_MakeCurrent(s_window,s_context);
  int ow,oh;SDL_GL_GetDrawableSize(s_window,&ow,&oh);
  if(s_present_fbo){ow=s_present_w;oh=s_present_h;}
  if(ow<1||oh<1)return;
  const int side=SideWidth(ow,oh),fit=ow-2*side;
  int vw=fit,vh=fit*h/display_width;
  if(vh>oh){vh=oh;vw=oh*display_width/h;}
  int x=(ow-vw)/2,y=(oh-vh)/2;
  pBindFramebuffer(GL_FRAMEBUFFER,PresentFbo());glViewport(0,0,ow,oh);
  if(side)glClearColor(((s_side_color>>16)&255)/255.f,((s_side_color>>8)&255)/255.f,(s_side_color&255)/255.f,1);
  else glClearColor(0,0,0,1);
  glClear(GL_COLOR_BUFFER_BIT);
  pActiveTexture(GL_TEXTURE0);
  if(!Ensure(&s_input,w,h,true))return;
  glBindTexture(GL_TEXTURE_2D,s_input.texture);
  glTexSubImage2D(GL_TEXTURE_2D,0,0,0,w,h,kUploadFormat,GL_UNSIGNED_BYTE,pixels);
  float u[27]={(float)w,(float)h,(float)vw,(float)vh,(float)settings->reconstruct_mode,
    settings->strength/100.f,settings->softness/100.f,settings->shading/100.f};
  Dkc1CrtFrameParams c;
  bool ok=true;
  if(settings->display==kDkc1DisplayCrt && Dkc1CrtDerive(&settings->crt,vw,vh,w,h,&c)) {
    int gw=vw/4>0?vw/4:1,gh=vh/4>0?vh/4:1,hw=vw/16>0?vw/16:1,hh=vh/16>0?vh/16:1;
    ok=Ensure(&s_lines,vw,h,false)&&Ensure(&s_beam,vw,vh,false);
    for(int i=0;i<2;i++)ok=ok&&Ensure(&s_glow[i],gw,gh,false)&&Ensure(&s_halo[i],hw,hh,false);
    u[8]=c.sigma_h;u[9]=c.sigma_dark;u[10]=c.sigma_bright;u[11]=c.beam_fade;
    u[14]=c.glow;u[15]=c.halation;u[16]=c.curvature_x;u[17]=c.curvature_y;
    u[18]=c.corner_radius;u[19]=c.vignette;u[20]=c.mask==kDkc1CrtMaskNone?0.f:c.mask==kDkc1CrtMaskSlot?2.f:1.f;
    u[21]=(float)c.mask_pitch;u[22]=c.mask_strength;u[23]=c.mask_gain;u[24]=c.knee;
    ok=ok&&Pass(Lines,&s_input,&s_lines,0,0,vw,h,u)&&Pass(Beam,&s_lines,&s_beam,0,0,vw,vh,u);
    for(int i=0;i<2;i++) {
      Target *source=i?&s_glow[0]:&s_beam,*a=i?&s_halo[0]:&s_glow[0],*b=i?&s_halo[1]:&s_glow[1];
      ok=ok&&Pass(Down,source,a,0,0,a->w,a->h,u);
      u[12]=1;u[13]=0;ok=ok&&Pass(Blur,a,b,0,0,b->w,b->h,u);
      u[12]=0;u[13]=1;ok=ok&&Pass(Blur,b,a,0,0,a->w,a->h,u);
    }
    ok=ok&&Pass(Compose,&s_beam,NULL,x,y,vw,vh,u);
  }else if(settings->display==kDkc1DisplayLottes||settings->display==kDkc1DisplayHyllian){
    ok=Pass(settings->display==kDkc1DisplayLottes?Lottes:Hyllian,&s_input,NULL,x,y,vw,vh,u);
  }else{
    if(settings->upscaler!=kDkc1UpscalerReconstruct)u[4]=(float)settings->upscaler;
    ok=Pass(settings->upscaler==kDkc1UpscalerReconstruct?Reconstruct:Flat,&s_input,NULL,x,y,vw,vh,u);
  }
  if(ok&&settings->display==kDkc1DisplayFlat)DrawSprites(x,y,vw,vh,w,h);
  if(side)DrawSides(ow,oh);
  if(ok)DrawTouch(ow,oh);
  CaptureWindow(ow,oh);
  if(!ok)fprintf(stderr,"[gl-graphics] render pass failed\n");
}
void Dkc1WindowsGraphicsSwap(void){if(s_context)SDL_GL_SwapWindow(s_window);}
void Dkc1WindowsGraphicsClose(void){
  if(!s_context)return;
  Target *targets[]={&s_input,&s_lines,&s_beam,&s_glow[0],&s_glow[1],&s_halo[0],&s_halo[1]};
  for(int i=0;i<7;i++){glDeleteTextures(1,&targets[i]->texture);memset(targets[i],0,sizeof(Target));}
  for(int i=0;i<PassCount;i++){pDeleteProgram(s_programs[i]);s_programs[i]=0;}
  if(s_sprite_program){pDeleteProgram(s_sprite_program);s_sprite_program=0;}
  if(s_sprite_texture){glDeleteTextures(1,&s_sprite_texture);s_sprite_texture=0;}
  if(s_side_textures[0]){glDeleteTextures(2,s_side_textures);s_side_textures[0]=s_side_textures[1]=0;}
  s_sprite_count=0;
  if(s_touch_program){pDeleteProgram(s_touch_program);s_touch_program=0;}
  for(int i=0;i<kDkc1TouchImageCount;i++)if(s_touch_textures[i]){glDeleteTextures(1,&s_touch_textures[i]);s_touch_textures[i]=0;}
  s_touch_count=0;
  pDeleteVertexArrays(1,&s_vao);pDeleteFramebuffers(1,&s_fbo);SDL_GL_DeleteContext(s_context);s_context=NULL;
}
/* Optional visual check: DKC1_GRAPHICS_TEST_SOURCE names a binary PPM
 * frame and DKC1_GRAPHICS_TEST_DUMP a directory; every display mode is
 * drawn from it at 4x and written there as display-N.ppm. */
static void DumpDisplayModes(SDL_Window *window){
  const char *source_path=getenv("DKC1_GRAPHICS_TEST_SOURCE"),*dir=getenv("DKC1_GRAPHICS_TEST_DUMP");
  if(!source_path||!dir)return;
  FILE *f=fopen(source_path,"rb");if(!f)return;
  int w=0,h=0,max=0;
  if(fscanf(f,"P6 %d %d %d",&w,&h,&max)!=3||w<1||h<1||w>4096||h>4096){fclose(f);return;}
  fgetc(f);
  uint8_t *rgb=malloc((size_t)w*h*3);uint32_t *src=malloc((size_t)w*h*4);
  if(!rgb||!src||fread(rgb,3,(size_t)w*h,f)!=(size_t)w*h){fclose(f);free(rgb);free(src);return;}
  fclose(f);
  for(int i=0;i<w*h;i++)src[i]=0xff000000u|((uint32_t)rgb[i*3]<<16)|((uint32_t)rgb[i*3+1]<<8)|rgb[i*3+2];
  (void)window;
  const int ow=w*4,oh=h*4;
  GLuint color=0;glGenTextures(1,&color);glBindTexture(GL_TEXTURE_2D,color);
  glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,ow,oh,0,GL_RGBA,GL_UNSIGNED_BYTE,NULL);
  pGenFramebuffers(1,&s_present_fbo);pBindFramebuffer(GL_FRAMEBUFFER,s_present_fbo);
  pFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,color,0);
  s_present_w=ow;s_present_h=oh;
  uint8_t *out=malloc((size_t)ow*oh*3);
  for(int display=0;out&&display<kDkc1DisplayCount;display++){
    Dkc1GraphicsSettings s;Dkc1GraphicsDefault(&s);s.display=display;
    Dkc1WindowsGraphicsDraw(src,w,h,w,&s);
    pBindFramebuffer(GL_FRAMEBUFFER,s_present_fbo);
    glPixelStorei(GL_PACK_ALIGNMENT,1);
    glReadPixels(0,0,ow,oh,GL_RGB,GL_UNSIGNED_BYTE,out);
    char path[1024];snprintf(path,sizeof path,"%s/display-%d.ppm",dir,display);
    FILE *o=fopen(path,"wb");if(!o)continue;
    fprintf(o,"P6\n%d %d\n255\n",ow,oh);
    for(int y=oh-1;y>=0;y--)fwrite(out+(size_t)y*ow*3,3,(size_t)ow,o);
    fclose(o);
  }
  pBindFramebuffer(GL_FRAMEBUFFER,0);pDeleteFramebuffers(1,&s_present_fbo);
  s_present_fbo=0;glDeleteTextures(1,&color);
  free(out);free(rgb);free(src);
}
int Dkc1WindowsGraphicsTest(void){
  SDL_Window *window=SDL_CreateWindow("Synthetic graphics test",0,0,256,224,SDL_WINDOW_OPENGL|SDL_WINDOW_HIDDEN);
  if(!window||!Dkc1WindowsGraphicsInit(window))return 1;
  if(getenv("DKC1_GRAPHICS_TEST_DUMP")){
    DumpDisplayModes(window);
    Dkc1WindowsGraphicsClose();SDL_DestroyWindow(window);
    puts("GRAPHICS_DUMP_DONE");return 0;
  }
  uint32_t pixels[256*224],copy[256*224];uint8_t rgb[256*224*3],repeat[256*224*3];
  for(int y=0;y<224;y++)for(int x=0;x<256;x++)pixels[y*256+x]=0xff000000u|((uint32_t)x<<16)|((uint32_t)y<<8)|(((x+y)&1)?80:180);
  memcpy(copy,pixels,sizeof copy);Dkc1GraphicsSettings s;Dkc1GraphicsDefault(&s);
  for(int mode=0;mode<14;mode++){
    s.display=mode>=12?mode-10:mode>=9;s.upscaler=mode<4?mode:2;s.reconstruct_mode=mode<4?3:(mode-4)%5;
    if(mode>=9&&mode<12)Dkc1CrtSettingsApplyPreset(&s.crt,mode-9);
    Dkc1WindowsGraphicsDraw(pixels,256,224,256,&s);glReadPixels(0,0,256,224,GL_RGB,GL_UNSIGNED_BYTE,rgb);
    if(glGetError()!=GL_NO_ERROR)return 2;
    if(mode==0)for(int y=0;y<224;y++)for(int x=0;x<256;x++){
      uint32_t p=pixels[y*256+x];size_t j=((223-y)*256+x)*3;
      if(rgb[j]!=(uint8_t)(p>>16)||rgb[j+1]!=(uint8_t)(p>>8)||rgb[j+2]!=(uint8_t)p)return 3;
    }
    Dkc1WindowsGraphicsDraw(pixels,256,224,256,&s);glReadPixels(0,0,256,224,GL_RGB,GL_UNSIGNED_BYTE,repeat);
    if(memcmp(rgb,repeat,sizeof rgb)||memcmp(pixels,copy,sizeof copy))return 4;
  }
  /* Exercise real upscaling, including fractional drawable geometry and
   * same-size source replacement. Native-size tests alone can hide no-ops. */
  const int sizes[][2]={{1024,896},{913,701}};
  for(int size=0;size<2;size++){
    int width=sizes[size][0],height=sizes[size][1];
    SDL_SetWindowSize(window,width,height);
    SDL_GL_GetDrawableSize(window,&width,&height);
    size_t bytes=(size_t)width*height*4;
    uint8_t *base=malloc(bytes),*current=malloc(bytes),*again=malloc(bytes);
    if(!base||!current||!again)return 5;
    for(int mode=0;mode<14;mode++){
      Dkc1GraphicsDefault(&s);s.display=mode>=12?mode-10:mode>=9;
      s.upscaler=mode<4?mode:kDkc1UpscalerReconstruct;
      s.reconstruct_mode=mode<4?3:(mode-4)%5;
      if(mode>=9&&mode<12)Dkc1CrtSettingsApplyPreset(&s.crt,mode-9);
      Dkc1WindowsGraphicsDraw(pixels,256,224,256,&s);
      glReadPixels(0,0,width,height,GL_RGBA,GL_UNSIGNED_BYTE,current);
      if(glGetError()!=GL_NO_ERROR)return 6;
      Dkc1WindowsGraphicsDraw(pixels,256,224,256,&s);
      glReadPixels(0,0,width,height,GL_RGBA,GL_UNSIGNED_BYTE,again);
      if(memcmp(current,again,bytes)||memcmp(pixels,copy,sizeof copy)){fprintf(stderr,"graphics test: mode %d unstable at %dx%d\n",mode,width,height);return 7;}
      if(!mode)memcpy(base,current,bytes);
      /* Sharp bilinear and sharp-pixel reconstruction can match nearest at
       * an integer scale. CRT must visibly transform this source. */
      else if(mode>=9&&!memcmp(base,current,bytes))return 8;
    }
    for(size_t i=0;i<256*224;i++)pixels[i]^=0x00ffffffu;
    Dkc1WindowsGraphicsDraw(pixels,256,224,256,&s);
    glReadPixels(0,0,width,height,GL_RGBA,GL_UNSIGNED_BYTE,again);
    if(!memcmp(current,again,bytes))return 9;
    memcpy(pixels,copy,sizeof copy);free(base);free(current);free(again);
  }
  Dkc1WindowsGraphicsClose();SDL_DestroyWindow(window);
  puts("WINDOWS_GRAPHICS_PASS: 14 modes at native, 4x and fractional sizes; exact native RGB; stable repeats; immutable input; source invalidation");return 0;
}
