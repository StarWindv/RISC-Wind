.intel_syntax noprefix
.text

.globl wind_jit_tpl_prologue_start
.globl wind_jit_tpl_prologue_end
wind_jit_tpl_prologue_start:
    push rdi
    push r12
    push r13
    push r14
    push r15
    mov rdi, rcx
    xor r12d, r12d
    mov r13, rdx
    sub rsp, 48
wind_jit_tpl_prologue_end:

.globl wind_jit_tpl_epilogue_start
.globl wind_jit_tpl_epilogue_end
wind_jit_tpl_epilogue_start:
    mov rax, r12
    add rsp, 48
    pop r15
    pop r14
    pop r13
    pop r12
    pop rdi
    ret
wind_jit_tpl_epilogue_end:

.globl wind_jit_tpl_inc_r12_start
.globl wind_jit_tpl_inc_r12_end
wind_jit_tpl_inc_r12_start:
    inc r12
wind_jit_tpl_inc_r12_end:

.globl wind_jit_tpl_mov_rax_mem_start
.globl wind_jit_tpl_mov_rax_mem_end
wind_jit_tpl_mov_rax_mem_start:
    mov rax, qword ptr [rdi + 0x7f7f7f7f]
wind_jit_tpl_mov_rax_mem_end:

.globl wind_jit_tpl_mov_rcx_mem_start
.globl wind_jit_tpl_mov_rcx_mem_end
wind_jit_tpl_mov_rcx_mem_start:
    mov rcx, qword ptr [rdi + 0x7f7f7f7f]
wind_jit_tpl_mov_rcx_mem_end:

.globl wind_jit_tpl_mov_rdx_mem_start
.globl wind_jit_tpl_mov_rdx_mem_end
wind_jit_tpl_mov_rdx_mem_start:
    mov rdx, qword ptr [rdi + 0x7f7f7f7f]
wind_jit_tpl_mov_rdx_mem_end:

.globl wind_jit_tpl_mov_r8_mem_start
.globl wind_jit_tpl_mov_r8_mem_end
wind_jit_tpl_mov_r8_mem_start:
    mov r8, qword ptr [rdi + 0x7f7f7f7f]
wind_jit_tpl_mov_r8_mem_end:

.globl wind_jit_tpl_store_rax_mem_start
.globl wind_jit_tpl_store_rax_mem_end
wind_jit_tpl_store_rax_mem_start:
    mov qword ptr [rdi + 0x7f7f7f7f], rax
wind_jit_tpl_store_rax_mem_end:

.globl wind_jit_tpl_store_byte_1_mem_start
.globl wind_jit_tpl_store_byte_1_mem_end
wind_jit_tpl_store_byte_1_mem_start:
    mov byte ptr [rdi + 0x7f7f7f7f], 1
wind_jit_tpl_store_byte_1_mem_end:

.globl wind_jit_tpl_mov_rax_imm64_start
.globl wind_jit_tpl_mov_rax_imm64_end
wind_jit_tpl_mov_rax_imm64_start:
    movabs rax, 0x1122334455667788
wind_jit_tpl_mov_rax_imm64_end:

.globl wind_jit_tpl_mov_rax_imm32_start
.globl wind_jit_tpl_mov_rax_imm32_end
wind_jit_tpl_mov_rax_imm32_start:
    mov eax, 0x11223344
wind_jit_tpl_mov_rax_imm32_end:

.globl wind_jit_tpl_mov_rcx_imm32_start
.globl wind_jit_tpl_mov_rcx_imm32_end
wind_jit_tpl_mov_rcx_imm32_start:
    mov ecx, 0x11223344
wind_jit_tpl_mov_rcx_imm32_end:

.globl wind_jit_tpl_mov_rcx_rdi_start
.globl wind_jit_tpl_mov_rcx_rdi_end
wind_jit_tpl_mov_rcx_rdi_start:
    mov rcx, rdi
wind_jit_tpl_mov_rcx_rdi_end:

.globl wind_jit_tpl_lea_r8_rsp32_start
.globl wind_jit_tpl_lea_r8_rsp32_end
wind_jit_tpl_lea_r8_rsp32_start:
    lea r8, [rsp + 0x20]
wind_jit_tpl_lea_r8_rsp32_end:

.globl wind_jit_tpl_mov_rax_rsp32_start
.globl wind_jit_tpl_mov_rax_rsp32_end
wind_jit_tpl_mov_rax_rsp32_start:
    mov rax, qword ptr [rsp + 0x20]
wind_jit_tpl_mov_rax_rsp32_end:

.globl wind_jit_tpl_call_rax_start
.globl wind_jit_tpl_call_rax_end
wind_jit_tpl_call_rax_start:
    call rax
wind_jit_tpl_call_rax_end:

.globl wind_jit_tpl_test_rax_rax_start
.globl wind_jit_tpl_test_rax_rax_end
wind_jit_tpl_test_rax_rax_start:
    test rax, rax
wind_jit_tpl_test_rax_rax_end:

.globl wind_jit_tpl_test_al_al_start
.globl wind_jit_tpl_test_al_al_end
wind_jit_tpl_test_al_al_start:
    test al, al
wind_jit_tpl_test_al_al_end:

.globl wind_jit_tpl_jz_rel32_start
.globl wind_jit_tpl_jz_rel32_end
wind_jit_tpl_jz_rel32_start:
    .byte 0x0f, 0x84
    .long 0x11223344
wind_jit_tpl_jz_rel32_end:

.globl wind_jit_tpl_jnz_rel32_start
.globl wind_jit_tpl_jnz_rel32_end
wind_jit_tpl_jnz_rel32_start:
    .byte 0x0f, 0x85
    .long 0x11223344
wind_jit_tpl_jnz_rel32_end:

.globl wind_jit_tpl_jae_rel32_start
.globl wind_jit_tpl_jae_rel32_end
wind_jit_tpl_jae_rel32_start:
    .byte 0x0f, 0x83
    .long 0x11223344
wind_jit_tpl_jae_rel32_end:

.globl wind_jit_tpl_jmp_rel32_start
.globl wind_jit_tpl_jmp_rel32_end
wind_jit_tpl_jmp_rel32_start:
    .byte 0xe9
    .long 0x11223344
wind_jit_tpl_jmp_rel32_end:

.globl wind_jit_tpl_add_rax_rcx_start
.globl wind_jit_tpl_add_rax_rcx_end
wind_jit_tpl_add_rax_rcx_start:
    add rax, rcx
wind_jit_tpl_add_rax_rcx_end:

.globl wind_jit_tpl_sub_rax_rcx_start
.globl wind_jit_tpl_sub_rax_rcx_end
wind_jit_tpl_sub_rax_rcx_start:
    sub rax, rcx
wind_jit_tpl_sub_rax_rcx_end:

.globl wind_jit_tpl_and_rax_rcx_start
.globl wind_jit_tpl_and_rax_rcx_end
wind_jit_tpl_and_rax_rcx_start:
    and rax, rcx
wind_jit_tpl_and_rax_rcx_end:

.globl wind_jit_tpl_not_rax_start
.globl wind_jit_tpl_not_rax_end
wind_jit_tpl_not_rax_start:
    not rax
wind_jit_tpl_not_rax_end:

.globl wind_jit_tpl_lgr_result_start
.globl wind_jit_tpl_lgr_result_end
wind_jit_tpl_lgr_result_start:
    cmp rax, rcx
    seta al
    movzx eax, al
wind_jit_tpl_lgr_result_end:

.globl wind_jit_tpl_cmp_rcx_imm8_start
.globl wind_jit_tpl_cmp_rcx_imm8_end
wind_jit_tpl_cmp_rcx_imm8_start:
    cmp rcx, 0x7f
wind_jit_tpl_cmp_rcx_imm8_end:

.globl wind_jit_tpl_shl_rax_cl_start
.globl wind_jit_tpl_shl_rax_cl_end
wind_jit_tpl_shl_rax_cl_start:
    shl rax, cl
wind_jit_tpl_shl_rax_cl_end:

.globl wind_jit_tpl_shr_rax_cl_start
.globl wind_jit_tpl_shr_rax_cl_end
wind_jit_tpl_shr_rax_cl_start:
    shr rax, cl
wind_jit_tpl_shr_rax_cl_end:

.globl wind_jit_tpl_shl_rax_imm8_start
.globl wind_jit_tpl_shl_rax_imm8_end
wind_jit_tpl_shl_rax_imm8_start:
    shl rax, 0x7f
wind_jit_tpl_shl_rax_imm8_end:

.globl wind_jit_tpl_shr_rax_imm8_start
.globl wind_jit_tpl_shr_rax_imm8_end
wind_jit_tpl_shr_rax_imm8_start:
    shr rax, 0x7f
wind_jit_tpl_shr_rax_imm8_end:

.globl wind_jit_tpl_xor_eax_eax_start
.globl wind_jit_tpl_xor_eax_eax_end
wind_jit_tpl_xor_eax_eax_start:
    xor eax, eax
wind_jit_tpl_xor_eax_eax_end:

.globl wind_jit_tpl_test_dl_imm8_start
.globl wind_jit_tpl_test_dl_imm8_end
wind_jit_tpl_test_dl_imm8_start:
    test dl, 0x7f
wind_jit_tpl_test_dl_imm8_end:

.globl wind_jit_tpl_mov_rax_rdx_start
.globl wind_jit_tpl_mov_rax_rdx_end
wind_jit_tpl_mov_rax_rdx_start:
    mov rax, rdx
wind_jit_tpl_mov_rax_rdx_end:

.globl wind_jit_tpl_inc_rax_start
.globl wind_jit_tpl_inc_rax_end
wind_jit_tpl_inc_rax_start:
    inc rax
wind_jit_tpl_inc_rax_end:

.globl wind_jit_tpl_cmp_rax_mem_start
.globl wind_jit_tpl_cmp_rax_mem_end
wind_jit_tpl_cmp_rax_mem_start:
    cmp rax, qword ptr [rdi + 0x7f7f7f7f]
wind_jit_tpl_cmp_rax_mem_end:

.globl wind_jit_tpl_mov_eax_mem_start
.globl wind_jit_tpl_mov_eax_mem_end
wind_jit_tpl_mov_eax_mem_start:
    mov eax, dword ptr [rdi + 0x7f7f7f7f]
wind_jit_tpl_mov_eax_mem_end:

.globl wind_jit_tpl_cmp_eax_mem_start
.globl wind_jit_tpl_cmp_eax_mem_end
wind_jit_tpl_cmp_eax_mem_start:
    cmp eax, dword ptr [rdi + 0x7f7f7f7f]
wind_jit_tpl_cmp_eax_mem_end:

.globl wind_jit_tpl_test_byte_mem_imm8_start
.globl wind_jit_tpl_test_byte_mem_imm8_end
wind_jit_tpl_test_byte_mem_imm8_start:
    test byte ptr [rdi + 0x7f7f7f7f], 0x7f
wind_jit_tpl_test_byte_mem_imm8_end:

.globl wind_jit_tpl_mov_ecx_edx_start
.globl wind_jit_tpl_mov_ecx_edx_end
wind_jit_tpl_mov_ecx_edx_start:
    mov ecx, edx
wind_jit_tpl_mov_ecx_edx_end:

.globl wind_jit_tpl_and_ecx_imm32_start
.globl wind_jit_tpl_and_ecx_imm32_end
wind_jit_tpl_and_ecx_imm32_start:
    and ecx, 0x11223344
wind_jit_tpl_and_ecx_imm32_end:

.globl wind_jit_tpl_mov_rax_rax_rcx_start
.globl wind_jit_tpl_mov_rax_rax_rcx_end
wind_jit_tpl_mov_rax_rax_rcx_start:
    mov rax, qword ptr [rax + rcx]
wind_jit_tpl_mov_rax_rax_rcx_end:

.globl wind_jit_tpl_store_rax_r8_rcx_start
.globl wind_jit_tpl_store_rax_r8_rcx_end
wind_jit_tpl_store_rax_r8_rcx_start:
    mov qword ptr [r8 + rcx], rax
wind_jit_tpl_store_rax_r8_rcx_end:

.globl wind_jit_tpl_mov_r8d_imm32_start
.globl wind_jit_tpl_mov_r8d_imm32_end
wind_jit_tpl_mov_r8d_imm32_start:
    mov r8d, 0x11223344
wind_jit_tpl_mov_r8d_imm32_end:

.globl wind_jit_tpl_jb_rel32_start
.globl wind_jit_tpl_jb_rel32_end
wind_jit_tpl_jb_rel32_start:
    .byte 0x0f, 0x82
    .long 0x11223344
wind_jit_tpl_jb_rel32_end:

.globl wind_jit_tpl_mov_rcx_rdx_start
.globl wind_jit_tpl_mov_rcx_rdx_end
wind_jit_tpl_mov_rcx_rdx_start:
    mov rcx, rdx
wind_jit_tpl_mov_rcx_rdx_end:

.globl wind_jit_tpl_shr_rcx_imm8_start
.globl wind_jit_tpl_shr_rcx_imm8_end
wind_jit_tpl_shr_rcx_imm8_start:
    shr rcx, 0x7f
wind_jit_tpl_shr_rcx_imm8_end:

.globl wind_jit_tpl_cmp_rcx_rax_mem_start
.globl wind_jit_tpl_cmp_rcx_rax_mem_end
wind_jit_tpl_cmp_rcx_rax_mem_start:
    cmp rcx, qword ptr [rax + 0x7f7f7f7f]
wind_jit_tpl_cmp_rcx_rax_mem_end:

.globl wind_jit_tpl_mov_r8_rax_mem_start
.globl wind_jit_tpl_mov_r8_rax_mem_end
wind_jit_tpl_mov_r8_rax_mem_start:
    mov r8, qword ptr [rax + 0x7f7f7f7f]
wind_jit_tpl_mov_r8_rax_mem_end:

.globl wind_jit_tpl_mov_rax_rcx_start
.globl wind_jit_tpl_mov_rax_rcx_end
wind_jit_tpl_mov_rax_rcx_start:
    mov rax, rcx
wind_jit_tpl_mov_rax_rcx_end:

.globl wind_jit_tpl_mov_r8_r8_rax8_start
.globl wind_jit_tpl_mov_r8_r8_rax8_end
wind_jit_tpl_mov_r8_r8_rax8_start:
    mov r8, qword ptr [r8 + rax*8]
wind_jit_tpl_mov_r8_r8_rax8_end:

.globl wind_jit_tpl_bt_r8_rcx_start
.globl wind_jit_tpl_bt_r8_rcx_end
wind_jit_tpl_bt_r8_rcx_start:
    bt r8, rcx
wind_jit_tpl_bt_r8_rcx_end:

.globl wind_jit_tpl_cmp_r12_r13_start
.globl wind_jit_tpl_cmp_r12_r13_end
wind_jit_tpl_cmp_r12_r13_start:
    cmp r12, r13
wind_jit_tpl_cmp_r12_r13_end:

.globl wind_jit_tpl_mov_rcx_imm64_start
.globl wind_jit_tpl_mov_rcx_imm64_end
wind_jit_tpl_mov_rcx_imm64_start:
    movabs rcx, 0x1122334455667788
wind_jit_tpl_mov_rcx_imm64_end:

.globl wind_jit_tpl_add_rax_imm32_start
.globl wind_jit_tpl_add_rax_imm32_end
wind_jit_tpl_add_rax_imm32_start:
    .byte 0x48, 0x05
    .long 0x11223344
wind_jit_tpl_add_rax_imm32_end:

.globl wind_jit_tpl_sub_rax_imm32_start
.globl wind_jit_tpl_sub_rax_imm32_end
wind_jit_tpl_sub_rax_imm32_start:
    .byte 0x48, 0x2d
    .long 0x11223344
wind_jit_tpl_sub_rax_imm32_end:

.globl wind_jit_tpl_and_rax_imm32_start
.globl wind_jit_tpl_and_rax_imm32_end
wind_jit_tpl_and_rax_imm32_start:
    .byte 0x48, 0x25
    .long 0x11223344
wind_jit_tpl_and_rax_imm32_end:

.globl wind_jit_tpl_cmp_dword_mem_imm32_start
.globl wind_jit_tpl_cmp_dword_mem_imm32_end
wind_jit_tpl_cmp_dword_mem_imm32_start:
    .byte 0x81, 0xbf
    .long 0x7f7f7f7f
    .long 0x11223344
wind_jit_tpl_cmp_dword_mem_imm32_end:

.globl wind_jit_tpl_mov_eax_rax_mem_start
.globl wind_jit_tpl_mov_eax_rax_mem_end
wind_jit_tpl_mov_eax_rax_mem_start:
    mov eax, dword ptr [rax + 0x7f7f7f7f]
wind_jit_tpl_mov_eax_rax_mem_end:

.globl wind_jit_tpl_cmp_eax_imm32_start
.globl wind_jit_tpl_cmp_eax_imm32_end
wind_jit_tpl_cmp_eax_imm32_start:
    cmp eax, 0x11223344
wind_jit_tpl_cmp_eax_imm32_end:

.globl wind_jit_tpl_mov_r8_rdi_mem_start
.globl wind_jit_tpl_mov_r8_rdi_mem_end
wind_jit_tpl_mov_r8_rdi_mem_start:
    mov r8, qword ptr [rdi + 0x7f7f7f7f]
wind_jit_tpl_mov_r8_rdi_mem_end:

.globl wind_jit_tpl_mov_rcx_rax_start
.globl wind_jit_tpl_mov_rcx_rax_end
wind_jit_tpl_mov_rcx_rax_start:
    mov rcx, rax
wind_jit_tpl_mov_rcx_rax_end:

.globl wind_jit_tpl_cmp_rax_r8_rcx8_off_start
.globl wind_jit_tpl_cmp_rax_r8_rcx8_off_end
wind_jit_tpl_cmp_rax_r8_rcx8_off_start:
    .byte 0x49, 0x3b, 0x84, 0xc8
    .long 0x7f7f7f7f
wind_jit_tpl_cmp_rax_r8_rcx8_off_end:

.globl wind_jit_tpl_mov_rdx_r8_rcx8_off_start
.globl wind_jit_tpl_mov_rdx_r8_rcx8_off_end
wind_jit_tpl_mov_rdx_r8_rcx8_off_start:
    .byte 0x49, 0x8b, 0x94, 0xc8
    .long 0x7f7f7f7f
wind_jit_tpl_mov_rdx_r8_rcx8_off_end:

.globl wind_jit_tpl_jmp_rdx_start
.globl wind_jit_tpl_jmp_rdx_end
wind_jit_tpl_jmp_rdx_start:
    .byte 0xff, 0xe2
wind_jit_tpl_jmp_rdx_end:

.globl wind_jit_tpl_cmp_byte_r8_rcx_imm8_start
.globl wind_jit_tpl_cmp_byte_r8_rcx_imm8_end
wind_jit_tpl_cmp_byte_r8_rcx_imm8_start:
    .byte 0x41, 0x80, 0x3c, 0x08, 0x7f
wind_jit_tpl_cmp_byte_r8_rcx_imm8_end:

.globl wind_jit_tpl_mov_r14_rdi_mem_start
.globl wind_jit_tpl_mov_r14_rdi_mem_end
wind_jit_tpl_mov_r14_rdi_mem_start:
    mov r14, qword ptr [rdi + 0x7f7f7f7f]
wind_jit_tpl_mov_r14_rdi_mem_end:

.globl wind_jit_tpl_mov_r15_r14_mem_start
.globl wind_jit_tpl_mov_r15_r14_mem_end
wind_jit_tpl_mov_r15_r14_mem_start:
    mov r15, qword ptr [r14 + 0x7f7f7f7f]
wind_jit_tpl_mov_r15_r14_mem_end:

.globl wind_jit_tpl_cmp_byte_r15_rcx_imm8_start
.globl wind_jit_tpl_cmp_byte_r15_rcx_imm8_end
wind_jit_tpl_cmp_byte_r15_rcx_imm8_start:
    .byte 0x41, 0x80, 0x3c, 0x0f, 0x7f
wind_jit_tpl_cmp_byte_r15_rcx_imm8_end:

.globl wind_jit_tpl_mov_eax_r14_mem_start
.globl wind_jit_tpl_mov_eax_r14_mem_end
wind_jit_tpl_mov_eax_r14_mem_start:
    mov eax, dword ptr [r14 + 0x7f7f7f7f]
wind_jit_tpl_mov_eax_r14_mem_end:

.globl wind_jit_tpl_cmp_rax_r14_rcx8_off_start
.globl wind_jit_tpl_cmp_rax_r14_rcx8_off_end
wind_jit_tpl_cmp_rax_r14_rcx8_off_start:
    .byte 0x49, 0x3b, 0x84, 0xce
    .long 0x7f7f7f7f
wind_jit_tpl_cmp_rax_r14_rcx8_off_end:

.globl wind_jit_tpl_mov_rdx_r14_rcx8_off_start
.globl wind_jit_tpl_mov_rdx_r14_rcx8_off_end
wind_jit_tpl_mov_rdx_r14_rcx8_off_start:
    .byte 0x49, 0x8b, 0x94, 0xce
    .long 0x7f7f7f7f
wind_jit_tpl_mov_rdx_r14_rcx8_off_end:

.globl wind_jit_tpl_add_r12_2_start
.globl wind_jit_tpl_add_r12_2_end
wind_jit_tpl_add_r12_2_start:
    .byte 0x49, 0x83, 0xc4, 0x02
wind_jit_tpl_add_r12_2_end:
