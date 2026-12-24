#ifndef TRACE_H
#define TRACE_H
#include <stdio.h>
#include <stdarg.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
extern int emu_frame;
void emu_log(const char *fmt, ...);
#define TR(...) do { if (emu_frame < 3) emu_log(__VA_ARGS__); } while (0)
#endif
