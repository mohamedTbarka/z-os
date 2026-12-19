; Kernel entry point: first bytes of the flat kernel image at 0x10000.

bits 64

extern kmain
extern __bss_start
extern __bss_end

section .text.entry
global _start
_start:
    mov rsp, 0x200000
    xor ebp, ebp
    cld
    mov rdi, __bss_start
    mov rcx, __bss_end
    sub rcx, rdi
    xor eax, eax
    rep stosb
    call kmain
.hang:
    hlt
    jmp .hang

; The startup script, compiled by the kernel's own compiler at boot.
section .rodata
global boot_zc
boot_zc:
    incbin "build/sys.zc"
    db 0

section .note.GNU-stack noalloc noexec nowrite progbits
