# Multiboot v1 stub: copy module 0 (QNX IFS) to its link address and jump to startup.
        .set MB_MAGIC, 0x1BADB002
        .set MB_FLAGS, 0x00000003
        .section .multiboot,"a"
        .align 4
        .long MB_MAGIC, MB_FLAGS, -(MB_MAGIC+MB_FLAGS)
        .text
        .globl _start
_start: cli
        mov $0x90000, %esp
        mov %eax, %ebp            # multiboot magic
        mov %ebx, %edi            # mbi pointer
        mov %edi, saved_mbi
        # serial: print 'L'
        mov $0x3f8, %dx
        mov $'L', %al
        out %al, %dx
        mov 24(%edi), %eax        # mods_addr
        mov 0(%eax), %esi         # mod_start
        mov 4(%eax), %ecx         # mod_end
        sub %esi, %ecx            # length
        mov $IMAGE_PADDR, %edi
        # backward copy (dest may overlap above src)
        std
        lea -1(%esi,%ecx), %esi
        lea -1(%edi,%ecx), %edi
        rep movsb
        cld
        mov $'J', %al
        mov $0x3f8, %dx
        out %al, %dx
        mov $0x2BADB002, %eax
        mov saved_mbi, %ebx
        jmp *entry
        .data
saved_mbi: .long 0
entry:  .long STARTUP_VADDR
