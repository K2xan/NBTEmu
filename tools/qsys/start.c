/* Program start for our QNX 6.5 x86 programs, written for NBTemu: the SDK's own start-up files (crt1.o, crti.o, crtn.o) may not be
 * passed on, so they are not used.  What is needed is public: the i386 System V ABI (the stack holds argc, argv, 0, environment, 0,
 * auxiliary vector; edx = function to call at exit) and the C library's _init_libc.  qgcc links this file into every program. */
extern void _init_libc(int argc, char **argv, char **envp, void *auxv, void (*at_exit)(void));
extern int main(int, char **, char **);
extern void exit(int) __attribute__((noreturn));
__asm__(".text\n.globl _start\n.type _start,@function\n_start:\n"
        "  xorl %ebp,%ebp\n  movl %esp,%eax\n  andl $-16,%esp\n  subl $8,%esp\n  pushl %edx\n  pushl %eax\n  call nbtemu_start\n  hlt\n");
__attribute__((noreturn, used)) void nbtemu_start(int *sp, void (*at_exit)(void)) {
    int argc = sp[0]; char **argv = (char **)(sp + 1), **envp = argv + argc + 1, **p = envp;
    while (*p) p++;
    _init_libc(argc, argv, envp, p + 1, at_exit);
    exit(main(argc, argv, envp));
}
