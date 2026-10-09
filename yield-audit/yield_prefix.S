.syntax unified
.cpu cortex-a9
.thumb
.text
.p2align 2
#ifndef YIELD_RUNTIME
/* Retained only to reproduce starvation in the rejected prefix-only design. */
.global yield_switch_prefix
.type yield_switch_prefix, %function
.thumb_func
yield_switch_prefix:
    push.w {r4-r11, lr}
    mov r9, r1
    sub sp, sp, #0x34
    str.w lr, [sp, #0x1c]
    strd r2, r3, [sp, #0x20]
    mrc p15, 0, r5, c0, c0, 5
    mrc p15, 0, r3, c12, c0, 0
    ldr r6, [r3, #0x2c]
    ldr r3, [r6, #8]
    ldr.w r11, [r6, #0x1c]
    cbz r3, .Ldrain
    add sp, sp, #0x34
    pop.w {r4-r11, pc}
.Ldrain:
    adr.w r12, .Lbindings
    ldr.w r12, [r12]
    blx r12
    ldr r0, [r6, #4]
    cbnz r0, .Lresume
    push {r4, r7}
    ldr r4, [r6]
    cbz r4, .Lnative_threshold
    ldr r1, [r4, #0xb8]
    cmp r1, #255
    bhi .Lnative_threshold
    adr.w r7, .Lbindings
    ldr r7, [r7, #12]
    and r2, r5, #3
    add r2, r2, r2, lsl #1
    add r7, r7, r2, lsl #6
    adds r1, #1
    str r1, [r7, #0xb8]
    mov r0, r7
    adr.w r12, .Lbindings
    ldr.w r12, [r12, #4]
    blx r12
    ldr r0, [r6, #4]
    cmp r0, r7
    it eq
    streq r4, [r6, #4]
    b .Lselected
.Lnative_threshold:
    mov r0, r4
    adr.w r12, .Lbindings
    ldr.w r12, [r12, #4]
    blx r12
.Lselected:
    pop {r4, r7}
.Lresume:
    adr.w r12, .Lbindings
    ldr.w r12, [r12, #8]
    bx r12
.size yield_switch_prefix, .-yield_switch_prefix
#endif

.p2align 2
/* The private-switch prototype uses this helper only after admission checks. */
.global yield_select_equal
.type yield_select_equal, %function
.thumb_func
yield_select_equal:
    push {r4-r6, lr}
    mov r4, r0
    mrc p15, 0, r3, c12, c0, 0
    ldr r6, [r3, #0x2c]
    cbz r4, .Lselect_native
    adr.w r12, .Lbindings
    ldr.w r12, [r12, #16]
    blx r12
    and r0, r0, #3
    add r0, r0, r0, lsl #1
    adr.w r5, .Lbindings
    ldr r5, [r5, #12]
    add r5, r5, r0, lsl #6
    ldr r1, [r4, #0xb8]
    adds r1, #1
    str r1, [r5, #0xb8]
    mov r0, r5
    adr.w r12, .Lbindings
    ldr.w r12, [r12, #4]
    blx r12
    ldr r0, [r6, #4]
    cmp r0, r5
    it eq
    streq r4, [r6, #4]
    pop {r4-r6, pc}
.Lselect_native:
    mov r0, r4
    adr.w r12, .Lbindings
    ldr.w r12, [r12, #4]
    blx r12
    pop {r4-r6, pc}
.size yield_select_equal, .-yield_select_equal

.p2align 2
.global yield_bindings
.type yield_bindings, %object
yield_bindings:
.Lbindings:
    .word 0
    .word 0
    .word 0
    .word 0
    .word 0
.size yield_bindings, .-yield_bindings
