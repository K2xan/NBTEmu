#include "trace.h"
GL_APICALL void GL_APIENTRY glActiveTexture(GLenum texture) {
  TR("glActiveTexture(0x%x)", texture);
}
GL_APICALL void GL_APIENTRY glAttachShader(GLuint program, GLuint shader) {
  TR("glAttachShader(%u, %u)", program, shader);
}
GL_APICALL void GL_APIENTRY glBindAttribLocation(GLuint program, GLuint index, const GLchar* name) {
  TR("glBindAttribLocation(%u, %u, %p)", program, index, (const void*)name);
}
GL_APICALL void GL_APIENTRY glBindBuffer(GLenum target, GLuint buffer) {
  TR("glBindBuffer(0x%x, %u)", target, buffer);
}
GL_APICALL void GL_APIENTRY glBindRenderbuffer(GLenum target, GLuint renderbuffer) {
  TR("glBindRenderbuffer(0x%x, %u)", target, renderbuffer);
}
GL_APICALL void GL_APIENTRY glBindTexture(GLenum target, GLuint texture) {
  TR("glBindTexture(0x%x, %u)", target, texture);
}
GL_APICALL void GL_APIENTRY glBlendColor(GLclampf red, GLclampf green, GLclampf blue, GLclampf alpha) {
  TR("glBlendColor(%g, %g, %g, %g)", (double)red, (double)green, (double)blue, (double)alpha);
}
GL_APICALL void GL_APIENTRY glBlendEquation(GLenum mode) {
  TR("glBlendEquation(0x%x)", mode);
}
GL_APICALL void GL_APIENTRY glBlendEquationSeparate(GLenum modeRGB, GLenum modeAlpha) {
  TR("glBlendEquationSeparate(0x%x, 0x%x)", modeRGB, modeAlpha);
}
GL_APICALL void GL_APIENTRY glBlendFunc(GLenum sfactor, GLenum dfactor) {
  TR("glBlendFunc(0x%x, 0x%x)", sfactor, dfactor);
}
GL_APICALL void GL_APIENTRY glBlendFuncSeparate(GLenum srcRGB, GLenum dstRGB, GLenum srcAlpha, GLenum dstAlpha) {
  TR("glBlendFuncSeparate(0x%x, 0x%x, 0x%x, 0x%x)", srcRGB, dstRGB, srcAlpha, dstAlpha);
}
GL_APICALL void GL_APIENTRY glBufferData(GLenum target, GLsizeiptr size, const GLvoid* data, GLenum usage) {
  TR("glBufferData(0x%x, %ld, %p, 0x%x)", target, (long)size, (const void*)data, usage);
}
GL_APICALL void GL_APIENTRY glBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, const GLvoid* data) {
  TR("glBufferSubData(0x%x, %ld, %ld, %p)", target, (long)offset, (long)size, (const void*)data);
}
GL_APICALL void GL_APIENTRY glClearColor(GLclampf red, GLclampf green, GLclampf blue, GLclampf alpha) {
  TR("glClearColor(%g, %g, %g, %g)", (double)red, (double)green, (double)blue, (double)alpha);
}
GL_APICALL void GL_APIENTRY glClearDepthf(GLclampf depth) {
  TR("glClearDepthf(%g)", (double)depth);
}
GL_APICALL void GL_APIENTRY glClearStencil(GLint s) {
  TR("glClearStencil(%d)", s);
}
GL_APICALL void GL_APIENTRY glColorMask(GLboolean red, GLboolean green, GLboolean blue, GLboolean alpha) {
  TR("glColorMask(%d, %d, %d, %d)", red, green, blue, alpha);
}
GL_APICALL void GL_APIENTRY glCompileShader(GLuint shader) {
  TR("glCompileShader(%u)", shader);
}
GL_APICALL void GL_APIENTRY glCompressedTexImage2D(GLenum target, GLint level, GLenum internalformat, GLsizei width, GLsizei height, GLint border, GLsizei imageSize, const GLvoid* data) {
  TR("glCompressedTexImage2D(0x%x, %d, 0x%x, %d, %d, %d, %d, %p)", target, level, internalformat, width, height, border, imageSize, (const void*)data);
}
GL_APICALL void GL_APIENTRY glCompressedTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLsizei imageSize, const GLvoid* data) {
  TR("glCompressedTexSubImage2D(0x%x, %d, %d, %d, %d, %d, 0x%x, %d, %p)", target, level, xoffset, yoffset, width, height, format, imageSize, (const void*)data);
}
GL_APICALL void GL_APIENTRY glCopyTexImage2D(GLenum target, GLint level, GLenum internalformat, GLint x, GLint y, GLsizei width, GLsizei height, GLint border) {
  TR("glCopyTexImage2D(0x%x, %d, 0x%x, %d, %d, %d, %d, %d)", target, level, internalformat, x, y, width, height, border);
}
GL_APICALL void GL_APIENTRY glCopyTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint x, GLint y, GLsizei width, GLsizei height) {
  TR("glCopyTexSubImage2D(0x%x, %d, %d, %d, %d, %d, %d, %d)", target, level, xoffset, yoffset, x, y, width, height);
}
GL_APICALL void GL_APIENTRY glCullFace(GLenum mode) {
  TR("glCullFace(0x%x)", mode);
}
GL_APICALL void GL_APIENTRY glDeleteBuffers(GLsizei n, const GLuint* buffers) {
  TR("glDeleteBuffers(%d, %p)", n, (const void*)buffers);
}
GL_APICALL void GL_APIENTRY glDeleteFramebuffers(GLsizei n, const GLuint* framebuffers) {
  TR("glDeleteFramebuffers(%d, %p)", n, (const void*)framebuffers);
}
GL_APICALL void GL_APIENTRY glDeleteProgram(GLuint program) {
  TR("glDeleteProgram(%u)", program);
}
GL_APICALL void GL_APIENTRY glDeleteRenderbuffers(GLsizei n, const GLuint* renderbuffers) {
  TR("glDeleteRenderbuffers(%d, %p)", n, (const void*)renderbuffers);
}
GL_APICALL void GL_APIENTRY glDeleteShader(GLuint shader) {
  TR("glDeleteShader(%u)", shader);
}
GL_APICALL void GL_APIENTRY glDeleteTextures(GLsizei n, const GLuint* textures) {
  TR("glDeleteTextures(%d, %p)", n, (const void*)textures);
}
GL_APICALL void GL_APIENTRY glDepthFunc(GLenum func) {
  TR("glDepthFunc(0x%x)", func);
}
GL_APICALL void GL_APIENTRY glDepthMask(GLboolean flag) {
  TR("glDepthMask(%d)", flag);
}
GL_APICALL void GL_APIENTRY glDepthRangef(GLclampf zNear, GLclampf zFar) {
  TR("glDepthRangef(%g, %g)", (double)zNear, (double)zFar);
}
GL_APICALL void GL_APIENTRY glDetachShader(GLuint program, GLuint shader) {
  TR("glDetachShader(%u, %u)", program, shader);
}
GL_APICALL void GL_APIENTRY glDisable(GLenum cap) {
  TR("glDisable(0x%x)", cap);
}
GL_APICALL void GL_APIENTRY glDisableVertexAttribArray(GLuint index) {
  TR("glDisableVertexAttribArray(%u)", index);
}
GL_APICALL void GL_APIENTRY glEnable(GLenum cap) {
  TR("glEnable(0x%x)", cap);
}
GL_APICALL void GL_APIENTRY glEnableVertexAttribArray(GLuint index) {
  TR("glEnableVertexAttribArray(%u)", index);
}
GL_APICALL void GL_APIENTRY glFinish(void) {
  TR("glFinish()");
}
GL_APICALL void GL_APIENTRY glFlush(void) {
  TR("glFlush()");
}
GL_APICALL void GL_APIENTRY glFramebufferRenderbuffer(GLenum target, GLenum attachment, GLenum renderbuffertarget, GLuint renderbuffer) {
  TR("glFramebufferRenderbuffer(0x%x, 0x%x, 0x%x, %u)", target, attachment, renderbuffertarget, renderbuffer);
}
GL_APICALL void GL_APIENTRY glFramebufferTexture2D(GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level) {
  TR("glFramebufferTexture2D(0x%x, 0x%x, 0x%x, %u, %d)", target, attachment, textarget, texture, level);
}
GL_APICALL void GL_APIENTRY glFrontFace(GLenum mode) {
  TR("glFrontFace(0x%x)", mode);
}
GL_APICALL void GL_APIENTRY glGenerateMipmap(GLenum target) {
  TR("glGenerateMipmap(0x%x)", target);
}
GL_APICALL void GL_APIENTRY glGetActiveAttrib(GLuint program, GLuint index, GLsizei bufsize, GLsizei* length, GLint* size, GLenum* type, GLchar* name) {
  TR("glGetActiveAttrib(%u, %u, %d, %p, %p, %p, %p)", program, index, bufsize, (const void*)length, (const void*)size, (const void*)type, (const void*)name);
}
GL_APICALL void GL_APIENTRY glGetAttachedShaders(GLuint program, GLsizei maxcount, GLsizei* count, GLuint* shaders) {
  TR("glGetAttachedShaders(%u, %d, %p, %p)", program, maxcount, (const void*)count, (const void*)shaders);
}
GL_APICALL void GL_APIENTRY glGetBufferParameteriv(GLenum target, GLenum pname, GLint* params) {
  TR("glGetBufferParameteriv(0x%x, 0x%x, %p)", target, pname, (const void*)params);
}
GL_APICALL void GL_APIENTRY glGetFramebufferAttachmentParameteriv(GLenum target, GLenum attachment, GLenum pname, GLint* params) {
  TR("glGetFramebufferAttachmentParameteriv(0x%x, 0x%x, 0x%x, %p)", target, attachment, pname, (const void*)params);
}
GL_APICALL void GL_APIENTRY glGetRenderbufferParameteriv(GLenum target, GLenum pname, GLint* params) {
  TR("glGetRenderbufferParameteriv(0x%x, 0x%x, %p)", target, pname, (const void*)params);
}
GL_APICALL void GL_APIENTRY glGetShaderSource(GLuint shader, GLsizei bufsize, GLsizei* length, GLchar* source) {
  TR("glGetShaderSource(%u, %d, %p, %p)", shader, bufsize, (const void*)length, (const void*)source);
}
GL_APICALL void GL_APIENTRY glGetTexParameterfv(GLenum target, GLenum pname, GLfloat* params) {
  TR("glGetTexParameterfv(0x%x, 0x%x, %p)", target, pname, (const void*)params);
}
GL_APICALL void GL_APIENTRY glGetTexParameteriv(GLenum target, GLenum pname, GLint* params) {
  TR("glGetTexParameteriv(0x%x, 0x%x, %p)", target, pname, (const void*)params);
}
GL_APICALL void GL_APIENTRY glGetUniformfv(GLuint program, GLint location, GLfloat* params) {
  TR("glGetUniformfv(%u, %d, %p)", program, location, (const void*)params);
}
GL_APICALL void GL_APIENTRY glGetUniformiv(GLuint program, GLint location, GLint* params) {
  TR("glGetUniformiv(%u, %d, %p)", program, location, (const void*)params);
}
GL_APICALL void GL_APIENTRY glGetVertexAttribfv(GLuint index, GLenum pname, GLfloat* params) {
  TR("glGetVertexAttribfv(%u, 0x%x, %p)", index, pname, (const void*)params);
}
GL_APICALL void GL_APIENTRY glGetVertexAttribPointerv(GLuint index, GLenum pname, GLvoid** pointer) {
  TR("glGetVertexAttribPointerv(%u, 0x%x, %p)", index, pname, (const void*)pointer);
}
GL_APICALL void GL_APIENTRY glHint(GLenum target, GLenum mode) {
  TR("glHint(0x%x, 0x%x)", target, mode);
}
GL_APICALL GLboolean GL_APIENTRY glIsBuffer(GLuint buffer) {
  TR("glIsBuffer(%u)", buffer);
  return (GLboolean)0;
}
GL_APICALL GLboolean GL_APIENTRY glIsFramebuffer(GLuint framebuffer) {
  TR("glIsFramebuffer(%u)", framebuffer);
  return (GLboolean)0;
}
GL_APICALL GLboolean GL_APIENTRY glIsProgram(GLuint program) {
  TR("glIsProgram(%u)", program);
  return (GLboolean)0;
}
GL_APICALL GLboolean GL_APIENTRY glIsRenderbuffer(GLuint renderbuffer) {
  TR("glIsRenderbuffer(%u)", renderbuffer);
  return (GLboolean)0;
}
GL_APICALL GLboolean GL_APIENTRY glIsShader(GLuint shader) {
  TR("glIsShader(%u)", shader);
  return (GLboolean)0;
}
GL_APICALL GLboolean GL_APIENTRY glIsTexture(GLuint texture) {
  TR("glIsTexture(%u)", texture);
  return (GLboolean)0;
}
GL_APICALL void GL_APIENTRY glLineWidth(GLfloat width) {
  TR("glLineWidth(%g)", (double)width);
}
GL_APICALL void GL_APIENTRY glLinkProgram(GLuint program) {
  TR("glLinkProgram(%u)", program);
}
GL_APICALL void GL_APIENTRY glPixelStorei(GLenum pname, GLint param) {
  TR("glPixelStorei(0x%x, %d)", pname, param);
}
GL_APICALL void GL_APIENTRY glPolygonOffset(GLfloat factor, GLfloat units) {
  TR("glPolygonOffset(%g, %g)", (double)factor, (double)units);
}
GL_APICALL void GL_APIENTRY glReleaseShaderCompiler(void) {
  TR("glReleaseShaderCompiler()");
}
GL_APICALL void GL_APIENTRY glRenderbufferStorage(GLenum target, GLenum internalformat, GLsizei width, GLsizei height) {
  TR("glRenderbufferStorage(0x%x, 0x%x, %d, %d)", target, internalformat, width, height);
}
GL_APICALL void GL_APIENTRY glSampleCoverage(GLclampf value, GLboolean invert) {
  TR("glSampleCoverage(%g, %d)", (double)value, invert);
}
GL_APICALL void GL_APIENTRY glScissor(GLint x, GLint y, GLsizei width, GLsizei height) {
  TR("glScissor(%d, %d, %d, %d)", x, y, width, height);
}
GL_APICALL void GL_APIENTRY glShaderSource(GLuint shader, GLsizei count, const GLchar* const* string, const GLint* length) {
  TR("glShaderSource(%u, %d, %p, %p)", shader, count, (const void*)string, (const void*)length);
}
GL_APICALL void GL_APIENTRY glStencilFunc(GLenum func, GLint ref, GLuint mask) {
  TR("glStencilFunc(0x%x, %d, %u)", func, ref, mask);
}
GL_APICALL void GL_APIENTRY glStencilFuncSeparate(GLenum face, GLenum func, GLint ref, GLuint mask) {
  TR("glStencilFuncSeparate(0x%x, 0x%x, %d, %u)", face, func, ref, mask);
}
GL_APICALL void GL_APIENTRY glStencilMask(GLuint mask) {
  TR("glStencilMask(%u)", mask);
}
GL_APICALL void GL_APIENTRY glStencilMaskSeparate(GLenum face, GLuint mask) {
  TR("glStencilMaskSeparate(0x%x, %u)", face, mask);
}
GL_APICALL void GL_APIENTRY glStencilOp(GLenum fail, GLenum zfail, GLenum zpass) {
  TR("glStencilOp(0x%x, 0x%x, 0x%x)", fail, zfail, zpass);
}
GL_APICALL void GL_APIENTRY glStencilOpSeparate(GLenum face, GLenum fail, GLenum zfail, GLenum zpass) {
  TR("glStencilOpSeparate(0x%x, 0x%x, 0x%x, 0x%x)", face, fail, zfail, zpass);
}
GL_APICALL void GL_APIENTRY glTexParameterf(GLenum target, GLenum pname, GLfloat param) {
  TR("glTexParameterf(0x%x, 0x%x, %g)", target, pname, (double)param);
}
GL_APICALL void GL_APIENTRY glTexParameterfv(GLenum target, GLenum pname, const GLfloat* params) {
  TR("glTexParameterfv(0x%x, 0x%x, %p)", target, pname, (const void*)params);
}
GL_APICALL void GL_APIENTRY glTexParameteri(GLenum target, GLenum pname, GLint param) {
  TR("glTexParameteri(0x%x, 0x%x, %d)", target, pname, param);
}
GL_APICALL void GL_APIENTRY glTexParameteriv(GLenum target, GLenum pname, const GLint* params) {
  TR("glTexParameteriv(0x%x, 0x%x, %p)", target, pname, (const void*)params);
}
GL_APICALL void GL_APIENTRY glTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLenum type, const GLvoid* pixels) {
  TR("glTexSubImage2D(0x%x, %d, %d, %d, %d, %d, 0x%x, 0x%x, %p)", target, level, xoffset, yoffset, width, height, format, type, (const void*)pixels);
}
GL_APICALL void GL_APIENTRY glUniform1f(GLint location, GLfloat x) {
  TR("glUniform1f(%d, %g)", location, (double)x);
}
GL_APICALL void GL_APIENTRY glUniform1fv(GLint location, GLsizei count, const GLfloat* v) {
  TR("glUniform1fv(%d, %d, %p)", location, count, (const void*)v);
}
GL_APICALL void GL_APIENTRY glUniform1i(GLint location, GLint x) {
  TR("glUniform1i(%d, %d)", location, x);
}
GL_APICALL void GL_APIENTRY glUniform1iv(GLint location, GLsizei count, const GLint* v) {
  TR("glUniform1iv(%d, %d, %p)", location, count, (const void*)v);
}
GL_APICALL void GL_APIENTRY glUniform2f(GLint location, GLfloat x, GLfloat y) {
  TR("glUniform2f(%d, %g, %g)", location, (double)x, (double)y);
}
GL_APICALL void GL_APIENTRY glUniform2fv(GLint location, GLsizei count, const GLfloat* v) {
  TR("glUniform2fv(%d, %d, %p)", location, count, (const void*)v);
}
GL_APICALL void GL_APIENTRY glUniform2i(GLint location, GLint x, GLint y) {
  TR("glUniform2i(%d, %d, %d)", location, x, y);
}
GL_APICALL void GL_APIENTRY glUniform2iv(GLint location, GLsizei count, const GLint* v) {
  TR("glUniform2iv(%d, %d, %p)", location, count, (const void*)v);
}
GL_APICALL void GL_APIENTRY glUniform3f(GLint location, GLfloat x, GLfloat y, GLfloat z) {
  TR("glUniform3f(%d, %g, %g, %g)", location, (double)x, (double)y, (double)z);
}
GL_APICALL void GL_APIENTRY glUniform3fv(GLint location, GLsizei count, const GLfloat* v) {
  TR("glUniform3fv(%d, %d, %p)", location, count, (const void*)v);
}
GL_APICALL void GL_APIENTRY glUniform3i(GLint location, GLint x, GLint y, GLint z) {
  TR("glUniform3i(%d, %d, %d, %d)", location, x, y, z);
}
GL_APICALL void GL_APIENTRY glUniform3iv(GLint location, GLsizei count, const GLint* v) {
  TR("glUniform3iv(%d, %d, %p)", location, count, (const void*)v);
}
GL_APICALL void GL_APIENTRY glUniform4f(GLint location, GLfloat x, GLfloat y, GLfloat z, GLfloat w) {
  TR("glUniform4f(%d, %g, %g, %g, %g)", location, (double)x, (double)y, (double)z, (double)w);
}
GL_APICALL void GL_APIENTRY glUniform4fv(GLint location, GLsizei count, const GLfloat* v) {
  TR("glUniform4fv(%d, %d, %p)", location, count, (const void*)v);
}
GL_APICALL void GL_APIENTRY glUniform4i(GLint location, GLint x, GLint y, GLint z, GLint w) {
  TR("glUniform4i(%d, %d, %d, %d, %d)", location, x, y, z, w);
}
GL_APICALL void GL_APIENTRY glUniform4iv(GLint location, GLsizei count, const GLint* v) {
  TR("glUniform4iv(%d, %d, %p)", location, count, (const void*)v);
}
GL_APICALL void GL_APIENTRY glUniformMatrix2fv(GLint location, GLsizei count, GLboolean transpose, const GLfloat* value) {
  TR("glUniformMatrix2fv(%d, %d, %d, %p)", location, count, transpose, (const void*)value);
}
GL_APICALL void GL_APIENTRY glUniformMatrix3fv(GLint location, GLsizei count, GLboolean transpose, const GLfloat* value) {
  TR("glUniformMatrix3fv(%d, %d, %d, %p)", location, count, transpose, (const void*)value);
}
GL_APICALL void GL_APIENTRY glUniformMatrix4fv(GLint location, GLsizei count, GLboolean transpose, const GLfloat* value) {
  TR("glUniformMatrix4fv(%d, %d, %d, %p)", location, count, transpose, (const void*)value);
}
GL_APICALL void GL_APIENTRY glValidateProgram(GLuint program) {
  TR("glValidateProgram(%u)", program);
}
GL_APICALL void GL_APIENTRY glVertexAttrib1f(GLuint indx, GLfloat x) {
  TR("glVertexAttrib1f(%u, %g)", indx, (double)x);
}
GL_APICALL void GL_APIENTRY glVertexAttrib1fv(GLuint indx, const GLfloat* values) {
  TR("glVertexAttrib1fv(%u, %p)", indx, (const void*)values);
}
GL_APICALL void GL_APIENTRY glVertexAttrib2f(GLuint indx, GLfloat x, GLfloat y) {
  TR("glVertexAttrib2f(%u, %g, %g)", indx, (double)x, (double)y);
}
GL_APICALL void GL_APIENTRY glVertexAttrib2fv(GLuint indx, const GLfloat* values) {
  TR("glVertexAttrib2fv(%u, %p)", indx, (const void*)values);
}
GL_APICALL void GL_APIENTRY glVertexAttrib3f(GLuint indx, GLfloat x, GLfloat y, GLfloat z) {
  TR("glVertexAttrib3f(%u, %g, %g, %g)", indx, (double)x, (double)y, (double)z);
}
GL_APICALL void GL_APIENTRY glVertexAttrib3fv(GLuint indx, const GLfloat* values) {
  TR("glVertexAttrib3fv(%u, %p)", indx, (const void*)values);
}
GL_APICALL void GL_APIENTRY glVertexAttrib4f(GLuint indx, GLfloat x, GLfloat y, GLfloat z, GLfloat w) {
  TR("glVertexAttrib4f(%u, %g, %g, %g, %g)", indx, (double)x, (double)y, (double)z, (double)w);
}
GL_APICALL void GL_APIENTRY glVertexAttrib4fv(GLuint indx, const GLfloat* values) {
  TR("glVertexAttrib4fv(%u, %p)", indx, (const void*)values);
}
GL_APICALL void GL_APIENTRY glVertexAttribPointer(GLuint indx, GLint size, GLenum type, GLboolean normalized, GLsizei stride, const GLvoid* ptr) {
  TR("glVertexAttribPointer(%u, %d, 0x%x, %d, %d, %p)", indx, size, type, normalized, stride, (const void*)ptr);
}
