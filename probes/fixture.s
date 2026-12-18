.syntax unified
.arch armv7-a
.text
.arm
    movw r1,#0x5678
    movt r1,#0x1234
    str  r1,[r3]
    ldr  r2,[r3]
    eor  r2,r2,r0
    bx   r4
.org 64
.thumb
    ubfx r1,r2,#8,#16
    add.w r1,r1,#3
    str r1,[r5]
    ldr r0,[r5]
    svc #0x37
.org 128
.arm
    ldr r0,[r3]
    svc #0x38
