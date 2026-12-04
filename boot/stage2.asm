; Stage 2: everything that needs the BIOS, then the jump to 64-bit mode.
;
; Leaves behind for the kernel:
;   0x0500  the BIOS 8x8 font, 128 glyphs
;   0x1000  page tables (identity map of the first 4 GiB, 2 MiB pages)
;   0x7000  memory map: dword count, then 24-byte E820 entries from 0x7008
;   0x7400  VBE mode information block for the 640x480 8-bit mode

bits 16
org 0x7E00

FONT     equ 0x0500
PML4     equ 0x1000
PDPT     equ 0x2000
PD       equ 0x3000
MEMMAP   equ 0x7000
VBEINFO  equ 0x7400
KERNEL   equ 0x10000
STACK    equ 0x200000

stage2:
    cld

    ; --- A20 line ---
    mov ax, 0x2401
    int 0x15
    in al, 0x92
    or al, 2
    and al, 0xFE
    out 0x92, al

    ; --- memory map (E820) ---
    mov dword [MEMMAP], 0
    mov dword [MEMMAP + 4], 0
    xor ebx, ebx
    mov di, MEMMAP + 8
.e820:
    mov eax, 0xE820
    mov edx, 0x534D4150                 ; 'SMAP'
    mov ecx, 24
    int 0x15
    jc .e820_done
    cmp eax, 0x534D4150
    jne .e820_done
    add di, 24
    inc word [MEMMAP]
    cmp word [MEMMAP], 40
    jae .e820_done
    test ebx, ebx
    jnz .e820
.e820_done:

    ; --- copy the ROM 8x8 font ---
    push ds
    push es
    mov ax, 0x1130
    mov bh, 0x03
    int 0x10                            ; ES:BP -> font
    push es
    pop ds
    mov si, bp
    xor ax, ax
    mov es, ax
    mov di, FONT
    mov cx, 1024
    cld
    rep movsb
    pop es
    pop ds

    ; --- 640x480, 8 bits per pixel, linear framebuffer ---
    mov ax, 0x4F01
    mov cx, 0x0101
    mov di, VBEINFO
    int 0x10
    cmp ax, 0x004F
    jne vbe_fail
    mov ax, 0x4F02
    mov bx, 0x4101
    int 0x10
    cmp ax, 0x004F
    jne vbe_fail

    ; --- page tables ---
    cld
    mov di, PML4
    xor ax, ax
    mov cx, 0x3000                      ; 0x1000..0x6FFF
    rep stosw
    mov dword [PML4], PDPT | 3
    mov dword [PDPT], PD | 3
    mov dword [PDPT + 8], (PD + 0x1000) | 3
    mov dword [PDPT + 16], (PD + 0x2000) | 3
    mov dword [PDPT + 24], (PD + 0x3000) | 3
    mov di, PD
    mov eax, 0x83                       ; present, writable, 2 MiB page
    mov cx, 2048
.pd:
    mov [di], eax
    add eax, 0x200000
    add di, 8
    loop .pd

    ; --- protected mode ---
    cli
    lgdt [gdtr]
    mov eax, cr0
    or al, 1
    mov cr0, eax
    jmp 0x08:pm

vbe_fail:
    mov si, vbe_msg
.ch:
    lodsb
    test al, al
    jz .halt
    mov ah, 0x0E
    int 0x10
    jmp .ch
.halt:
    cli
    hlt
    jmp .halt

vbe_msg: db "No 640x480x8 VESA mode", 0

bits 32
pm:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax

    mov eax, cr4
    or eax, 1 << 5                      ; PAE
    mov cr4, eax
    mov eax, PML4
    mov cr3, eax
    mov ecx, 0xC0000080                 ; EFER
    rdmsr
    or eax, 1 << 8                      ; long mode enable
    wrmsr
    mov eax, cr0
    or eax, 0x80000000                  ; paging
    mov cr0, eax
    jmp 0x18:lm

bits 64
lm:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov fs, ax
    mov gs, ax
    mov rsp, STACK
    mov rax, KERNEL
    jmp rax

align 8
gdt:
    dq 0
    dq 0x00CF9A000000FFFF               ; 0x08 32-bit code
    dq 0x00CF92000000FFFF               ; 0x10 data
    dq 0x00AF9A000000FFFF               ; 0x18 64-bit code
gdt_end:

gdtr:
    dw gdt_end - gdt - 1
    dd gdt

times STAGE2_SECTORS * 512 - ($ - $$) db 0
