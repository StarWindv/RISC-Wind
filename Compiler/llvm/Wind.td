include "llvm/Target/Target.td"

def WindInstrInfo : InstrInfo;

class WindReg<string n> : Register<n> {
  let Namespace = "Wind";
}

def MR  : WindReg<"MR">;
def NR1 : WindReg<"NR1">;
def NR2 : WindReg<"NR2">;
def NR3 : WindReg<"NR3">;
def NR4 : WindReg<"NR4">;
def NR5 : WindReg<"NR5">;
def NR6 : WindReg<"NR6">;
def NR7 : WindReg<"NR7">;
def NR8 : WindReg<"NR8">;
def NR9 : WindReg<"NR9">;
def NRA : WindReg<"NRA">;
def TPR : WindReg<"TPR">;
def BPR : WindReg<"BPR">;
def LR  : WindReg<"LR">;
def NIP : WindReg<"NIP">;
def FPR : WindReg<"FPR">;

def GPR : RegisterClass<"Wind", [i64], 64,
    (add MR, NR1, NR2, NR3, NR4, NR5, NR6, NR7,
         NR8, NR9, NRA, TPR, BPR, LR, NIP, FPR)>;

def brtarget : Operand<OtherVT>;
def symtarget : Operand<i64>;
def fiproxy  : Operand<i64>;

class WindInst<dag outs, dag ins, string asm, list<dag> pattern = []>
    : Instruction {
  let Namespace = "Wind";
  let OutOperandList = outs;
  let InOperandList = ins;
  let AsmString = asm;
  let Pattern = pattern;
  let hasSideEffects = 0;
  let Size = 8;
}

class WindPseudo<dag outs, dag ins>
    : WindInst<outs, ins, "", []> {
  let isPseudo = 1;
  let Size = 0;
}

// Real instructions.
def W_COPY   : WindInst<(outs GPR:$rd), (ins GPR:$rs), "COPY $rs $rd", []>;
def W_SADD   : WindInst<(outs GPR:$rd), (ins GPR:$a, GPR:$b), "SADD $a, $b $rd", []>;
def W_SSUB   : WindInst<(outs GPR:$rd), (ins GPR:$a, GPR:$b), "SSUB $a, $b $rd", []>;
def W_NANDT  : WindInst<(outs GPR:$rd), (ins GPR:$a, GPR:$b), "NANDT $a, $b $rd", []>;
def W_LGR    : WindInst<(outs GPR:$rd), (ins GPR:$a, GPR:$b), "LGR $a, $b $rd", []>;
def W_ADDI   : WindInst<(outs GPR:$rd), (ins GPR:$rs, i64imm:$imm), "SADD $imm, $rs $rd", []>;
def W_SUBRI  : WindInst<(outs GPR:$rd), (ins GPR:$rs, i64imm:$imm), "SSUB $rs, $imm $rd", []>;
def W_RSUBI  : WindInst<(outs GPR:$rd), (ins GPR:$rs, i64imm:$imm), "SSUB $imm, $rs $rd", []>;
def W_LSFT   : WindInst<(outs GPR:$rd), (ins GPR:$amt, GPR:$val), "LSFT $amt, $val $rd", []>;
def W_LRSFT  : WindInst<(outs GPR:$rd), (ins GPR:$amt, GPR:$val), "LRSFT $amt, $val $rd", []>;
def W_LSFTI  : WindInst<(outs GPR:$rd), (ins GPR:$val, i64imm:$amt), "LSFT $amt, $val $rd", []>;
def W_LRSFTI : WindInst<(outs GPR:$rd), (ins GPR:$val, i64imm:$amt), "LRSFT $amt, $val $rd", []>;

def W_LOAD : WindInst<(outs GPR:$rd), (ins GPR:$addr), "LOAD $addr $rd", []> {
  let mayLoad = 1;
}
def W_STORE : WindInst<(outs), (ins GPR:$src, GPR:$addr), "STR $src $addr", []> {
  let mayStore = 1;
}

def W_JMP : WindInst<(outs), (ins brtarget:$dst), "JMP $dst", []> {
  let isTerminator = 1;
  let isBranch = 1;
  let isBarrier = 1;
}
def W_JMPR : WindInst<(outs), (ins GPR:$dst), "JMP $dst", []> {
  let isTerminator = 1;
  let isBranch = 1;
  let isBarrier = 1;
  let isIndirectBranch = 1;
}
def W_JZ : WindInst<(outs), (ins GPR:$cond, brtarget:$dst), "JZ $cond $dst", []> {
  let isTerminator = 1;
  let isBranch = 1;
}
def W_JNZ : WindInst<(outs), (ins GPR:$cond, brtarget:$dst), "JNZ $cond $dst", []> {
  let isTerminator = 1;
  let isBranch = 1;
}
def W_RET : WindInst<(outs), (ins), "JMP LR", []> {
  let isTerminator = 1;
  let isReturn = 1;
  let isBarrier = 1;
  let Uses = [LR];
}

// Pseudos that survive register allocation and are expanded by the target.
def P_CALL : WindPseudo<(outs), (ins brtarget:$target, i64imm:$stack_count, variable_ops)> {
  let isCall = 1;
  let hasSideEffects = 1;
  let Uses = [TPR];
  let Defs = [LR];
}
def P_CALLR : WindPseudo<(outs), (ins GPR:$target, i64imm:$stack_count, variable_ops)> {
  let isCall = 1;
  let hasSideEffects = 1;
  let Uses = [TPR];
  let Defs = [LR];
}

def P_MOVI64 : WindPseudo<(outs GPR:$rd), (ins i64imm:$imm)>;
def P_DYNALLOC : WindPseudo<(outs GPR:$rd), (ins GPR:$size, i64imm:$align)> {
  let hasSideEffects = 1;
  let Uses = [TPR];
  let Defs = [TPR];
}
def P_ADDR : WindPseudo<(outs GPR:$rd), (ins symtarget:$sym)>;
def P_FRAMEADDR : WindPseudo<(outs GPR:$rd), (ins fiproxy:$fi)>;
def P_STACK_STORE : WindPseudo<(outs), (ins GPR:$src, fiproxy:$fi)> {
  let mayStore = 1;
  let hasSideEffects = 1;
}
def P_STACK_LOAD : WindPseudo<(outs GPR:$rd), (ins fiproxy:$fi)> {
  let mayLoad = 1;
  let hasSideEffects = 1;
}
def P_LOAD_SUBWORD : WindPseudo<(outs GPR:$rd), (ins GPR:$addr, i64imm:$width, i64imm:$ext)> {
  let mayLoad = 1;
}
def P_STORE_SUBWORD : WindPseudo<(outs), (ins GPR:$value, GPR:$addr, i64imm:$width)> {
  let mayStore = 1;
}

// Pseudos expanded before register allocation (may create virtual temps).
def P_NOT : WindPseudo<(outs GPR:$rd), (ins GPR:$src)>;
def P_AND : WindPseudo<(outs GPR:$rd), (ins GPR:$a, GPR:$b)>;
def P_OR  : WindPseudo<(outs GPR:$rd), (ins GPR:$a, GPR:$b)>;
def P_XOR : WindPseudo<(outs GPR:$rd), (ins GPR:$a, GPR:$b)>;
def P_SETCC : WindPseudo<(outs GPR:$rd), (ins GPR:$lhs, GPR:$rhs, i64imm:$cc)>;
def P_SELECT : WindPseudo<(outs GPR:$rd), (ins GPR:$cond, GPR:$t, GPR:$f)>;
def P_SEXT : WindPseudo<(outs GPR:$rd), (ins GPR:$src, i64imm:$width)>;
def P_ZEXT : WindPseudo<(outs GPR:$rd), (ins GPR:$src, i64imm:$width)>;

def WindAsmWriter : AsmWriter {
  let AsmWriterClassName = "InstPrinter";
  let Variant = 0;
}

def Wind : Target {
  let InstructionSet = WindInstrInfo;
  let AssemblyWriters = [WindAsmWriter];
}
