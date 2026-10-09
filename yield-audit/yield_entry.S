#include "yield_entry.h"
.syntax unified
.cpu cortex-a9
.thumb
.text
.p2align 2
.global yield_enter_checked
.type yield_enter_checked, %function
.thumb_func
yield_enter_checked:
    push.w {r4-r11, lr}
    sub sp, sp, #12
    mrs r4, cpsr
    cpsid i
    mov r5, r0
    tst r4, #0x80
    bne .Lcontext_error
    and r1, r4, #0x1f
    cmp r1, #0x1f
    bne .Lcontext_error
    cmp r5, #0
    beq .Lbinding_error
    tst r5, #3
    bne .Lbinding_error
    ldr r0, [r5, #YIELD_BIND_READY]
    cmp r0, #YIELD_ENTRY_READY
    bne .Lnot_ready
    dmb ish
    /* The publishing CPU cannot synchronize this CPU's instruction pipeline. */
    isb
    ldr r0, [r5, #YIELD_BIND_ABI]
    cmp r0, #YIELD_ENTRY_ABI
    bne .Lbinding_error
    ldr r0, [r5, #YIELD_BIND_SAVE]
    cmp r0, #1
    bls .Lbinding_error
    tst r0, #1
    bne .Lsave_pointer_ok
    tst r0, #3
    bne .Lbinding_error
.Lsave_pointer_ok:
    ldr r0, [r5, #YIELD_BIND_SWITCH]
    cmp r0, #1
    bls .Lbinding_error
    tst r0, #1
    beq .Lbinding_error
    ldr r0, [r5, #YIELD_BIND_RESTORE]
    cmp r0, #1
    bls .Lbinding_error
    tst r0, #1
    bne .Lrestore_pointer_ok
    tst r0, #3
    bne .Lbinding_error
.Lrestore_pointer_ok:
    mrc p15, 0, r7, c13, c0, 4
    cmp r7, #0
    beq .Lcontext_error
    tst r7, #3
    bne .Lcontext_error
    mrc p15, 0, r3, c12, c0, 0
    cmp r3, #0
    beq .Lcontext_error
    ldr r6, [r3, #0x2c]
    cmp r6, #0
    beq .Lcontext_error
    tst r6, #3
    bne .Lcontext_error
    ldr r0, [r6]
    cmp r0, r7
    bne .Lcontext_error
    ldr r0, [r6, #8]
    cmp r0, #0
    bne .Lcontext_error
    ldr r0, [r6, #0x4c]
    cmp r0, #0
    bne .Lcontext_error
    ldr r0, [r7, #0x9c]
    uxth r0, r0
    cmp r0, #1
    bne .Lcontext_error
    ldr r0, [r7, #0xb8]
    subs r0, #1
    cmp r0, #253
    bhi .Lpriority_error
    ldr r0, [r6, #4]
    cmp r0, #0
    beq .Lselection_ok
    cmp r0, r7
    bne .Lselection_error
.Lselection_ok:
    ldr r10, [r6, #0x48]
    cmp r10, #0
    beq .Lcontext_error
    tst r10, #7
    bne .Lcontext_error
    mov r0, sp
    tst r0, #7
    bne .Lcontext_error
    ldr r0, [r7, #12]
    cmp r0, #0
    beq .Lcontext_error
    tst r0, #3
    bne .Lcontext_error
    ldr r1, [r7, #16]
    cmp r1, #1
    beq .Lcontext_error
    bic r2, r1, #1
    tst r2, #7
    bne .Lcontext_error
    ldrd r8, r9, [r6, #0x18]
    ldr r12, [r5, #YIELD_BIND_SAVE]
    blx r12

yield_entry_resume:
    cmp r0, #0
    bne .Lsuccess
    /* Invalidation cannot discard a third TCB and precedes the native drain. */
    movs r0, #0
    str r0, [r6, #4]
    mov sp, r10
    mov r0, r7
    movs r1, #2
    mov r2, r8
    mov r3, r9
    ldr r12, [r5, #YIELD_BIND_SWITCH]
    blx r12
    mov r3, r0
    movs r1, #0
    ldr r0, [r3, #12]
    ldr r2, [r3, #16]
    ldr r12, [r5, #YIELD_BIND_RESTORE]
    blx r12
    /* Returning here would continue on the scheduler stack as the wrong TCB. */
yield_entry_restore_returned:
    udf #0
    b yield_entry_restore_returned
.Lsuccess:
    movs r0, #YIELD_OK
    b .Lreturn
.Lnot_ready:
    mov r0, #YIELD_NOT_READY
    b .Lreturn
.Lcontext_error:
    mov r0, #YIELD_BAD_CONTEXT
    b .Lreturn
.Lpriority_error:
    mov r0, #YIELD_BAD_PRIORITY
    b .Lreturn
.Lselection_error:
    mov r0, #YIELD_FOREIGN_SELECTION
    b .Lreturn
.Lbinding_error:
    mov r0, #YIELD_BAD_BINDING
.Lreturn:
    tst r4, #0x80
    bne .Lirq_restored
    cpsie i
.Lirq_restored:
    add sp, sp, #12
    pop.w {r4-r11, pc}
.size yield_enter_checked, .-yield_enter_checked
