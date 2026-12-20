#ifndef INST_H
#define INST_H 

#include <stdint.h>
#include "./opcode.h"


#define IDX_0 60
#define IDX_1 56
#define IDX_2 52
#define IDX_3 48
#define IDX_4 44
#define IDX_5 40
#define IDX_6 36


#define GET(inst, idx) (((inst) >> idx) & 0xF)


#define GENERAL_GET_KIND(w)  GET(w, IDX_0)

#define INST_GET_ALU(w)      GET(w, IDX_1)
#define TRAP_GET_OP(w)       GET(w, IDX_1)

#define INST_GET_OP(w)       GET(w, IDX_2)
#define TRAP_GET_ADDR(w)     GET(w, IDX_2)

#define INST_GET_S1(w)       GET(w, IDX_3)
#define TRAP_GET_SUB_OP(w)   GET(w, IDX_3)

#define INST_GET_S2(w)       GET(w, IDX_4)
#define TRAP_GET_RS1(w)      GET(w, IDX_4)

#define INST_GET_RD(w)       GET(w, IDX_5)
#define TRAP_GET_RS2(w)      GET(w, IDX_5)

#define INST_GET_IMMLEN(w)   GET(w, IDX_6)
#define INST_GET_IMM_TAG(w)  (((w) >> 32) & 0xF)
#define INST_GET_IMM(w)      ((w) & 0xFFFFFFFFULL)

#define IMM_TAG_ALU_HAS_IMMEDIATE 0x8U
#define IMM_TAG_ALU_IMMEDIATE_S2  0x4U
#define IMM_TAG_JUMP_REGISTER     0x8U
#define IMM_TAG_JUMP_BACKWARD     0x4U

#define MK_IMM(tag_, value_) ((((uint64_t)(tag_) & 0xF) << 32) | ((uint64_t)(value_) & 0xFFFFFFFFULL))


#define MK_INST(kind_, alu_, op_, s1_, s2_, rd_, immlen_, imm_)    \
    ((((uint64_t)(kind_)    & 0xF) << IDX_0) |               \
     (((uint64_t)(alu_)     & 0xF) << IDX_1) |               \
     (((uint64_t)(op_)      & 0xF) << IDX_2) |               \
     (((uint64_t)(s1_)      & 0xF) << IDX_3) |               \
     (((uint64_t)(s2_)      & 0xF) << IDX_4) |               \
     (((uint64_t)(rd_)      & 0xF) << IDX_5) |               \
     (((uint64_t)(immlen_)  & 0xF) << IDX_6) |               \
     (((uint64_t)(imm_)     & 0xFFFFFFFFFULL)))


#define MK_TRAP(kind_, op_, addr_rd_, sub_op_, rs1_, rs2_)   \
    ((((uint64_t)(kind_)    & 0xF) << IDX_0) |               \
     (((uint64_t)(op_)      & 0xF) << IDX_1) |               \
     (((uint64_t)(addr_rd_) & 0xF) << IDX_2) |               \
     (((uint64_t)(sub_op_)  & 0xF) << IDX_3) |               \
     (((uint64_t)(rs1_)     & 0xF) << IDX_4) |               \
     (((uint64_t)(rs2_)     & 0xF) << IDX_5))

#define SYSTEM_GET_OP(w)     GET(w, IDX_1)
#define SYSTEM_GET_CSR(w)    GET(w, IDX_2)
#define SYSTEM_GET_REG(w)    GET(w, IDX_5)
#define SYSTEM_VALID_MASK    ((0xFULL << IDX_0) | (0xFULL << IDX_1) | (0xFULL << IDX_2) | (0xFULL << IDX_5))

#define MK_SYSTEM(op_, csr_, reg_)                               \
    ((((uint64_t)SYSTEM & 0xFULL) << IDX_0) |                    \
     (((uint64_t)(op_)  & 0xFULL) << IDX_1) |                    \
     (((uint64_t)(csr_) & 0xFULL) << IDX_2) |                    \
     (((uint64_t)(reg_) & 0xFULL) << IDX_5))


struct Inst;
typedef struct Inst Inst_t;


/*
 * 可以不用这个, 它主要是用来声明结构 —— 当然用了也没事, 需要保证读写都走位域即可
 * */
struct Inst {  // 4 * 7 + 36 = 64-bit
    /**
     * 使用的 ALU 版本 (Scalar / ALU_8 / ... 等)
     * 用于扩展未来也许会存在的 SIMD
     */
    uint64_t kind    : 4 ;  // 指令类型
    uint64_t  alu    : 4 ;
    uint64_t   op    : 4 ;
    uint64_t   s1    : 4 ;
    uint64_t   s2    : 4 ;
    uint64_t   rd    : 4 ;

    // immlen 为位数指数: 立即数位宽 = 2^immlen 位
    // 例如 immlen = 2 表示 4-bit 位宽, 最大值为 0b1111
    // imm 字段 36-bit: 高 4-bit (bit35~32) 为指示位(imm tag), 低 32-bit 为立即数值
    // 立即数值最多 32-bit, 因此当前 immlen 只允许 0~5
    // "STRAI 3, 16 address"
    // 表示向 address 内存入一个长度在 2^3-bit 内
    // 值为 16 的立即数
    uint64_t immlen : 4 ;
    uint64_t   imm  : 36;
};
_Static_assert(sizeof(struct Inst) == 8, "Inst must be 8 bytes");

/*
 * 让我想一想, 如果按照这个INST走的话
 * 那么我们一行 "COPY BPR TPR" 就应该写成这样:
 * 0b0000 0b0000 0b0110 0x000C 0b0000 0x000B 0b0000   0b0000
 * [Kind] [ ALU] [ op ] [ s1 ] [ s2 ] [ rd ] [immlen] [imm]
 * 看上去似乎是正常的
 * 让我们读一遍它
 * Kind : 0, 说明这是一个通用指令, 不是陷阱处理
 * ALU Version: 0, 说明这是一个基础操作
 * OP : 0b0110, 在基础操作里查表得到这是 COPY
 * S1 : 0x000C, 这是 BPR
 * S2 : 0b0000, 因为 COPY 不需要它, 所以跳过它的值
 * RD : 0x000B, 这是 TPR
 * ImmLength: 0b0000, 这条指令不需要立即数
 * Imm: 0b0000, 立即数也是 0, 但是本来也用不到
 * 所以这条指令是合理的、可以表达出来的
 * */


enum InstKind {
    NORMAL = 0b0000,
    TRAP   = 0b0001,
    SYSTEM = 0b0010,
};


struct TrapInst {
    uint64_t         kind :  4;
    uint64_t           op :  4;
    uint64_t   addr_in_rd :  4;
    uint64_t       sub_op :  4;
    uint64_t          rs1 :  4;
    uint64_t          rs2 :  4;
    uint64_t      _unused : 40;
};

/*
 * 0b0001 0b0000 addr_rd WRITE_D
 *
 * */


#endif

