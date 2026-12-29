.syntax unified
.arm
.section .text.dsLoadGameWithStack, "ax", %progbits
.align 2
.global dsLoadGameWithStack
.type dsLoadGameWithStack, %function
dsLoadGameWithStack:
    @ r0: filename, r1: new stack top. The callee receives the saved stack in r1.
    push {r4, lr}
    mov r4, sp
    mov sp, r1
    mov r1, r4
    bl dsLoadGameOnMainStack
    mov sp, r4
    pop {r4, pc}
.size dsLoadGameWithStack, .-dsLoadGameWithStack
.section .note.GNU-stack, "", %progbits
