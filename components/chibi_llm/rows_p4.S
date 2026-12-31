/* chibi-llm の行の内積（ESP32-P4 rev v3 の PIE SIMD）。ポインターはすべて 16 バイト境界（zero と scale を除く）
 * q3 はコンテキスト切り替えで保存されないため使わない。並びは chibi_llm.c の説明を参照 */
    .section .dram1.clm_masks, "aw", @progbits
    .balign 16
clm_masks:
    .fill 16, 1, 0x07
    .fill 16, 1, 0x03
    .fill 16, 1, 0x04
clm_mask15:
    .fill 16, 1, 0x0F

/* 32 個ぶんの内積 → ゼロ点を引き、係数を掛けて合計 t5 へ */
    .macro GROUP_END idx
    esp.movx.r.xacc.l  a5
    lw      t3, 4*\idx(a2)
    lb      t4, \idx(a3)
    esp.zero.xacc
    sub     a5, a5, t3
    mul     a5, a5, t4
    add     t5, t5, a5
    .endm
    .macro MAC                      /* q2 に重み */
    esp.vld.128.ip  q1, a1, 16
    esp.vmulas.s8.xacc  q2, q1
    .endm
    .macro FUNC name
    .section .iram1.\name, "ax", @progbits
    .option norvc
    .global \name
    .type   \name, @function
    .balign 4
\name:
    .endm
    .macro SETUP3
    la      a5, clm_masks
    esp.vld.128.ip  q5, a5, 16
    esp.vld.128.ip  q6, a5, 16
    esp.vld.128.ip  q7, a5, 16
    li      a5, 3
    esp.movx.w.sar  a5
    .endm
    .macro BLOCK3 emit, end
    esp.vld.128.ip  q0, a0, 16      /* V0: 2 個 + 余り（q4 に 2 倍して残す） */
    esp.andq        q2, q0, q5
    \emit
    esp.vsr.u32     q0, q0
    esp.andq        q2, q0, q5
    \emit
    \end 0
    esp.vsr.u32     q0, q0
    esp.andq        q4, q0, q6
    esp.vadd.s8     q4, q4, q4
    esp.vld.128.ip  q0, a0, 16      /* V1: 2 個 + 余りと V0 の bit6 */
    esp.andq        q2, q0, q5
    \emit
    esp.vsr.u32     q0, q0
    esp.andq        q2, q0, q5
    \emit
    \end 1
    esp.vsr.u32     q0, q0
    esp.andq        q2, q0, q6
    esp.vadd.s8     q0, q4, q4
    esp.andq        q0, q0, q7
    esp.orq         q2, q2, q0
    \emit
    esp.vld.128.ip  q0, a0, 16      /* V2: 2 個 + 余りと V0 の bit7 */
    esp.andq        q2, q0, q5
    \emit
    \end 2
    esp.vsr.u32     q0, q0
    esp.andq        q2, q0, q5
    \emit
    esp.vsr.u32     q0, q0
    esp.andq        q2, q0, q6
    esp.andq        q0, q4, q7
    esp.orq         q2, q2, q0
    \emit
    \end 3
    .endm
    .macro STORE
    esp.vst.128.ip  q2, a1, 16
    .endm
    .macro NOTHING idx
    .endm

/* int32_t clm_row_q3(w, x, zero, scale, blocks) */
    FUNC clm_row_q3
    SETUP3
    li      t5, 0
    esp.zero.xacc
1:  BLOCK3 MAC, GROUP_END
    addi    a2, a2, 16
    addi    a3, a3, 4
    addi    a4, a4, -1
    bnez    a4, 1b
    mv      a0, t5
    ret

/* void clm_unpack_q3(w, out, blocks) */
    FUNC clm_unpack_q3
    SETUP3
1:  BLOCK3 STORE, NOTHING
    addi    a2, a2, -1
    bnez    a2, 1b
    ret

/* int32_t clm_row_q4(w, x, zero, scale, groups) */
    FUNC clm_row_q4
    la      a5, clm_mask15
    esp.vld.128.ip  q5, a5, 16
    li      a5, 4
    esp.movx.w.sar  a5
    li      t5, 0
    esp.zero.xacc
1:  esp.vld.128.ip  q0, a0, 16
    esp.andq        q2, q0, q5
    MAC
    esp.vsr.u32     q0, q0
    esp.andq        q2, q0, q5
    MAC
    GROUP_END 0
    addi    a2, a2, 4
    addi    a3, a3, 1
    addi    a4, a4, -1
    bnez    a4, 1b
    mv      a0, t5
    ret

/* void clm_unpack_q4(w, out, groups) */
    FUNC clm_unpack_q4
    la      a5, clm_mask15
    esp.vld.128.ip  q5, a5, 16
    li      a5, 4
    esp.movx.w.sar  a5
1:  esp.vld.128.ip  q0, a0, 16
    esp.andq        q2, q0, q5
    STORE
    esp.vsr.u32     q0, q0
    esp.andq        q2, q0, q5
    STORE
    addi    a2, a2, -1
    bnez    a2, 1b
    ret

/* int32_t clm_row_u8(w, x, zero, scale, groups) */
    FUNC clm_row_u8
    li      t5, 0
    esp.zero.xacc
1:  esp.vld.128.ip  q2, a0, 16
    MAC
    esp.vld.128.ip  q2, a0, 16
    MAC
    GROUP_END 0
    addi    a2, a2, 4
    addi    a3, a3, 1
    addi    a4, a4, -1
    bnez    a4, 1b
    mv      a0, t5
    ret

/* int32_t clm_dot_s8(a, b, vectors) */
    FUNC clm_dot_s8
    esp.zero.xacc
1:  esp.vld.128.ip  q2, a0, 16
    MAC
    addi    a2, a2, -1
    bnez    a2, 1b
    esp.movx.r.xacc.l  a0
    ret
