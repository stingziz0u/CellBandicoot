/* ps3_stack.S -- ps3_call_on_stack(fn, arg, stack_top): calls fn(arg) on
 * another stack. The game threads run on stacks allocated below 2 GB: the
 * game keeps addresses of stack variables in s32 variables, and lv2's own
 * thread stacks (0xD0000000...) would come back sign-extended.
 * PPC64 ELF ABI: fn is a function descriptor (entry, TOC, environment). */

    .section ".opd", "aw"
    .align 3
    .globl ps3_call_on_stack
ps3_call_on_stack:
    .quad .L.ps3_call_on_stack, .TOC.@tocbase, 0
    .previous

    .text
    .align 2
.L.ps3_call_on_stack:
    mflr    0
    std     0, 16(1)
    std     2, 40(1)
    mr      11, 1
    addi    5, 5, -256
    clrrdi  5, 5, 4
    std     11, 0(5)            /* back chain to the old stack */
    mr      1, 5
    std     11, 128(1)          /* old stack pointer */
    ld      0, 0(3)
    ld      2, 8(3)
    ld      11, 16(3)
    mtctr   0
    mr      3, 4
    bctrl
    ld      11, 128(1)
    mr      1, 11
    ld      2, 40(1)
    ld      0, 16(1)
    mtlr    0
    blr
    .size ps3_call_on_stack, .-.L.ps3_call_on_stack
