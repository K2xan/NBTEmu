#include "trace.h"
#include <string.h>
static unsigned next_id = 1;
static unsigned fnv(const void *p, int n){ const unsigned char*b=p; unsigned h=2166136261u; while(n--) {h^=*b++; h*=16777619u;} return h; }
static long draws, tris;
GL_APICALL GLenum GL_APIENTRY glGetError(void){ return GL_NO_ERROR; }
GL_APICALL GLuint GL_APIENTRY glCreateShader(GLenum t){ unsigned id=next_id++; emu_log("glCreateShader(0x%x) = %u", t, id); return id; }
GL_APICALL GLuint GL_APIENTRY glCreateProgram(void){ unsigned id=next_id++; emu_log("glCreateProgram() = %u", id); return id; }
#define GEN(fn) GL_APICALL void GL_APIENTRY fn(GLsizei n, GLuint *ids){ int i; for(i=0;i<n;i++) ids[i]=next_id++; TR(#fn "(%d) -> %u..", n, n?ids[0]:0); }
GEN(glGenTextures) GEN(glGenBuffers) GEN(glGenFramebuffers) GEN(glGenRenderbuffers)
GL_APICALL const GLubyte* GL_APIENTRY glGetString(GLenum n){
  const char *s = n==GL_VENDOR?"NBTemu":n==GL_RENDERER?"NBTemu trace":n==GL_VERSION?"OpenGL ES 2.0 NBTemu":
    n==GL_SHADING_LANGUAGE_VERSION?"OpenGL ES GLSL ES 1.00":n==GL_EXTENSIONS?"GL_OES_rgb8_rgba8 GL_OES_packed_depth_stencil GL_OES_depth24 GL_EXT_texture_format_BGRA8888 GL_OES_element_index_uint GL_NV_platform_binary":"";
  emu_log("glGetString(0x%x) = \"%s\"", n, s); return (const GLubyte*)s; }
GL_APICALL void GL_APIENTRY glGetIntegerv(GLenum p, GLint *v){
  switch(p){ case GL_MAX_TEXTURE_SIZE: *v=4096; break; case GL_MAX_VERTEX_ATTRIBS: *v=16; break;
   case GL_MAX_TEXTURE_IMAGE_UNITS: case GL_MAX_VERTEX_TEXTURE_IMAGE_UNITS: *v=16; break; case GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS: *v=32; break;
   case GL_MAX_VERTEX_UNIFORM_VECTORS: *v=256; break; case GL_MAX_FRAGMENT_UNIFORM_VECTORS: *v=256; break; case GL_MAX_VARYING_VECTORS: *v=8; break;
   case GL_MAX_RENDERBUFFER_SIZE: *v=4096; break; case GL_NUM_SHADER_BINARY_FORMATS: *v=1; break; case GL_SHADER_BINARY_FORMATS: *v=0x890B; break;
   case GL_NUM_COMPRESSED_TEXTURE_FORMATS: *v=0; break; case GL_VIEWPORT: v[0]=v[1]=0; v[2]=1280; v[3]=480; break;
   case GL_MAX_VIEWPORT_DIMS: v[0]=v[1]=4096; break; case GL_RED_BITS: case GL_GREEN_BITS: case GL_BLUE_BITS: case GL_ALPHA_BITS: *v=8; break;
   case GL_DEPTH_BITS: *v=24; break; case GL_STENCIL_BITS: *v=8; break; default: *v=0; }
  emu_log("glGetIntegerv(0x%x) = %d", p, *v); }
GL_APICALL void GL_APIENTRY glGetFloatv(GLenum p, GLfloat *v){ *v=0; emu_log("glGetFloatv(0x%x)", p); }
GL_APICALL void GL_APIENTRY glGetBooleanv(GLenum p, GLboolean *v){ *v=0; emu_log("glGetBooleanv(0x%x)", p); }
GL_APICALL void GL_APIENTRY glGetShaderiv(GLuint s, GLenum p, GLint *v){ *v = (p==GL_COMPILE_STATUS)?1:(p==GL_SHADER_TYPE?GL_FRAGMENT_SHADER:0); TR("glGetShaderiv(%u,0x%x)=%d",s,p,*v); }
GL_APICALL void GL_APIENTRY glGetProgramiv(GLuint s, GLenum p, GLint *v){ *v = (p==GL_LINK_STATUS||p==GL_VALIDATE_STATUS)?1:0; TR("glGetProgramiv(%u,0x%x)=%d",s,p,*v); }
GL_APICALL void GL_APIENTRY glGetShaderInfoLog(GLuint s, GLsizei n, GLsizei *l, char *b){ if(l)*l=0; if(n&&b)*b=0; }
GL_APICALL void GL_APIENTRY glGetProgramInfoLog(GLuint s, GLsizei n, GLsizei *l, char *b){ if(l)*l=0; if(n&&b)*b=0; }
GL_APICALL void GL_APIENTRY glGetShaderPrecisionFormat(GLenum a, GLenum b, GLint *r, GLint *p){ r[0]=r[1]=127; *p=23; }
GL_APICALL GLenum GL_APIENTRY glCheckFramebufferStatus(GLenum t){ return GL_FRAMEBUFFER_COMPLETE; }
static int loc_next = 0;
GL_APICALL int GL_APIENTRY glGetAttribLocation(GLuint p, const char *n){ int l=loc_next++%16; emu_log("glGetAttribLocation(%u,\"%s\") = %d", p, n, l); return l; }
GL_APICALL int GL_APIENTRY glGetUniformLocation(GLuint p, const char *n){ int l=100+loc_next++; emu_log("glGetUniformLocation(%u,\"%s\") = %d", p, n, l); return l; }
GL_APICALL GLboolean GL_APIENTRY glIsEnabled(GLenum c){ return 0; }
GL_APICALL void GL_APIENTRY glGetActiveUniform(GLuint p, GLuint i, GLsizei bs, GLsizei *l, GLint *sz, GLenum *t, char *n){ if(l)*l=0; if(bs&&n)*n=0; *sz=1; *t=GL_FLOAT; emu_log("glGetActiveUniform(%u,%u)",p,i); }
GL_APICALL void GL_APIENTRY glGetVertexAttribiv(GLuint i, GLenum p, GLint *v){ *v=0; }
GL_APICALL void GL_APIENTRY glShaderBinary(GLsizei n, const GLuint *sh, GLenum fmt, const void *bin, GLsizei len){
  emu_log("glShaderBinary(n=%d, shader=%u, fmt=0x%x, len=%d) hash=%08x head=%08x", n, n?sh[0]:0, fmt, len, fnv(bin,len), len>=4?*(const unsigned*)bin:0); }
GL_APICALL void GL_APIENTRY glTexImage2D(GLenum t, GLint lv, GLint ifmt, GLsizei w, GLsizei h, GLint b, GLenum fmt, GLenum ty, const void *px){
  TR("glTexImage2D(0x%x, lvl %d, ifmt 0x%x, %dx%d, fmt 0x%x, type 0x%x, %p)", t, lv, ifmt, w, h, fmt, ty, px); }
GL_APICALL void GL_APIENTRY glDrawArrays(GLenum m, GLint f, GLsizei c){ draws++; TR("glDrawArrays(0x%x,%d,%d)",m,f,c); }
GL_APICALL void GL_APIENTRY glDrawElements(GLenum m, GLsizei c, GLenum t, const void *i){ draws++; TR("glDrawElements(0x%x,%d,0x%x,%p)",m,c,t,i); }
GL_APICALL void GL_APIENTRY glUseProgram(GLuint p){ TR("glUseProgram(%u)",p); }
GL_APICALL void GL_APIENTRY glBindFramebuffer(GLenum t, GLuint f){ TR("glBindFramebuffer(0x%x,%u)",t,f); }
GL_APICALL void GL_APIENTRY glViewport(GLint x, GLint y, GLsizei w, GLsizei h){ TR("glViewport(%d,%d,%d,%d)",x,y,w,h); }
GL_APICALL void GL_APIENTRY glClear(GLbitfield m){ TR("glClear(0x%x)",m); }
GL_APICALL void GL_APIENTRY glReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum t, void *p){ emu_log("glReadPixels(%d,%d,%d,%d)",x,y,w,h); }
long emu_draw_count(void){ long d=draws; draws=0; return d; }
