; Stage 1: the 512-byte boot sector.
; The BIOS loads it at 0000:7C00. It reads stage 2 to 0000:7E00 and the
; kernel to 1000:0000 (32 KiB at a time), then jumps to stage 2.
; Built with CD_LBA defined, it boots from a CD instead of a disk.

bits 16
org 0x7C00

start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00
    sti
    cld
    mov [drive], dl

%ifdef CD_LBA
    ; Booted from a CD, where a sector is 2048 bytes and this image starts at
    ; sector CD_LBA. The BIOS has loaded its first sector: this code and
    ; three sectors of stage 2. The second holds the end of stage 2, then the
    ; kernel, 512 bytes in: read from there to 0xFE00 and the kernel lands
    ; at 0x10000.
%if STAGE2_SECTORS != 4
%error "the CD boot code expects a four-sector stage 2"
%endif
    mov word [dap.count], 1
    mov word [dap.off], 0
    mov word [dap.seg], 0x0840          ; 0x7C00 + 2048
    mov dword [dap.lba], CD_LBA + 1
    call read

    mov word [dap.seg], 0x0FE0
    mov cx, KERNEL_SECTORS / 64 + 1
.next:
    mov word [dap.count], 16            ; 16 sectors = 32 KiB
    call read
    add word [dap.seg], 0x0800
    add dword [dap.lba], 16
    loop .next
%else
    mov word [dap.count], STAGE2_SECTORS
    mov word [dap.off], 0x7E00
    mov word [dap.seg], 0
    mov dword [dap.lba], 1
    call read

    mov word [dap.off], 0
    mov word [dap.seg], 0x1000
    mov dword [dap.lba], 1 + STAGE2_SECTORS
    mov cx, KERNEL_SECTORS / 64
.next:
    mov word [dap.count], 64
    call read
    add word [dap.seg], 0x0800          ; 64 sectors = 32 KiB
    add dword [dap.lba], 64
    loop .next
%endif

    jmp 0x0000:0x7E00

read:
    pusha
    mov ah, 0x42                        ; extended (LBA) read
    mov dl, [drive]
    mov si, dap
    int 0x13
    jc fail
    popa
    ret

fail:
    mov si, msg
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

msg:   db "Disk read error", 0
drive: db 0

dap:
    db 0x10, 0
.count: dw 0
.off:   dw 0
.seg:   dw 0
.lba:   dq 0

times 510 - ($ - $$) db 0
dw 0xAA55
