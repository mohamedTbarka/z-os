; Stage 1: the 512-byte boot sector.
; The BIOS loads it at 0000:7C00. It reads stage 2 to 0000:7E00 and the
; kernel to 1000:0000 (64 sectors at a time), then jumps to stage 2.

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
