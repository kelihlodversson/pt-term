/* SPDX-License-Identifier: GPL-3.0-only */

/*
 * SDK 1.0.4 ships the native ELF libc entry in libc.a. Its default crt0
 * expects a legacy basepage, so pass the ELF initial stack to libc here.
 * Static executables have no dynamic-loader finalizer.
 */
    .text
    .globl _start

#if defined(__arm__)
    .syntax unified
    .arm
    .balign 4
    .type _start, %function
_start:
    mov r0, sp
    mov r1, #0
    b __libc_start_elf
    .size _start, . - _start
    .section .note.GNU-stack,"",%progbits
#elif defined(__m68k__)
    .balign 2
    .type _start, @function
_start:
    move.l %sp, %a0
    clr.l -(%sp)
    move.l %a0, -(%sp)
    jsr __libc_start_elf
    illegal
    .size _start, . - _start
    .section .note.GNU-stack,"",@progbits
#elif defined(__x86_64__) && defined(__ILP32__)
    .type _start, @function
_start:
    movl %esp, %edi
    xorl %esi, %esi
    call __libc_start_elf
    ud2
    .size _start, . - _start
    .section .note.GNU-stack,"",@progbits
#else
#error Unsupported pTOS ELF startup ABI
#endif
