/*
 * setjmp/longjmp compatible with VitaSDK's prebuilt libraries.
 *
 * The current newlib setjmp stores r4-r11, sp, lr and d8-d15 (104 bytes), but
 * the prebuilt libpng, libturbojpeg, vita2d and freetype archives were compiled
 * with a 92-byte jmp_buf. Their setjmp() calls overflowed into neighbouring
 * struct fields (e.g. TurboJPEG's emit_message pointer), crashing the app.
 *
 * This version stores 88 bytes: the 10 core registers and d8-d13. d14/d15 are
 * not preserved across longjmp; it's only used on decoder error paths, and the
 * image worker threads keep no floating-point state across those calls.
 * Defining these symbols here stops the linker from pulling libc's versions.
 */
    .syntax unified
    .thumb
    .fpu vfpv3
    .text

    .global setjmp
    .type   setjmp, %function
    .thumb_func
    .align  2
setjmp:
    mov     ip, sp
    stmia   r0!, {r4, r5, r6, r7, r8, r9, r10, r11, ip, lr}
    vstmia  r0, {d8-d13}
    movs    r0, #0
    bx      lr
    .size   setjmp, . - setjmp

    .global longjmp
    .type   longjmp, %function
    .thumb_func
    .align  2
longjmp:
    ldmia   r0!, {r4, r5, r6, r7, r8, r9, r10, r11, ip, lr}
    mov     sp, ip
    vldmia  r0, {d8-d13}
    movs    r0, r1
    it      eq
    moveq   r0, #1
    bx      lr
    .size   longjmp, . - longjmp
