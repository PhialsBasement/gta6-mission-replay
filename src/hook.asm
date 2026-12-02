; Trampoline for the hook on Pad_EmitInputEvents (IDA 0x8B95A0, `55 48 89 E5 41 57`).
; The hook is `jmp hook_tramp; nop` over that prologue. Here: call menu_frame(slot) when the
; mailbox holds its address, then run the displaced prologue and jump back to 0x8B95A6.
; It reads only the mailbox (RW slack); the code pages are execute-only.
;
; Build: nasm -f elf64 hook.asm -o hook.o (linked by build.sh with game.ld)

BITS 64
DEFAULT REL

MB_ENTRY equ 8                  ; mailbox.entry: runtime address of menu_frame, 0 = skip

extern mailbox
extern emit_resume              ; 0x8B95A6, the instruction after the displaced prologue
global hook_tramp

section .text.tramp progbits alloc exec nowrite align=16

hook_tramp:
    push rdi                    ; Emit's argument registers (it is entered at rsp = 8 mod 16,
    push rsi                    ; so after three pushes rsp = 0 mod 16 at the call)
    push rdx
    mov rax, [mailbox + MB_ENTRY]
    test rax, rax
    jz .resume
    call rax                    ; void menu_frame(PadSlot *slot), slot still in rdi
.resume:
    pop rdx
    pop rsi
    pop rdi
    push rbp                    ; the displaced prologue
    mov rbp, rsp
    push r15
    jmp emit_resume
