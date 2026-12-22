; 0.10.7.1 verified site. The game frame is aligned for the Health getter
; call. r14 holds context, r12d the displaced entity, xmm7 the collision damage.
EXTERN ScaleKnockbackCollision:PROC
EXTERN g_collisionContinuation:QWORD
PUBLIC KnockbackCollisionBridge

.code
KnockbackCollisionBridge PROC
    pushfq
    sub rsp, 0B8h
    mov [rsp+20h], rax
    mov [rsp+28h], rcx
    mov [rsp+30h], rdx
    mov [rsp+38h], r8
    mov [rsp+40h], r9
    mov [rsp+48h], r10
    mov [rsp+50h], r11
    movdqu [rsp+58h], xmm0
    movdqu [rsp+68h], xmm1
    movdqu [rsp+78h], xmm2
    movdqu [rsp+88h], xmm3
    movdqu [rsp+98h], xmm4
    movdqu [rsp+0A8h], xmm5
    mov rcx, r14
    mov edx, r12d
    movss xmm2, xmm7
    call ScaleKnockbackCollision
    movss xmm7, xmm0
    movdqu xmm0, [rsp+58h]
    movdqu xmm1, [rsp+68h]
    movdqu xmm2, [rsp+78h]
    movdqu xmm3, [rsp+88h]
    movdqu xmm4, [rsp+98h]
    movdqu xmm5, [rsp+0A8h]
    mov rax, [rsp+20h]
    mov rcx, [rsp+28h]
    mov rdx, [rsp+30h]
    mov r8, [rsp+38h]
    mov r9, [rsp+40h]
    mov r10, [rsp+48h]
    mov r11, [rsp+50h]
    add rsp, 0B8h
    popfq
    mov rcx, [r14+100h]
    mov edx, r12d
    mov rcx, [rcx+0E0h]
    jmp QWORD PTR [g_collisionContinuation]
KnockbackCollisionBridge ENDP
END
