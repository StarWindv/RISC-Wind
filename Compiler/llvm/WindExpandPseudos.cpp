#include "WindMCTargetDesc.h"
#include "WindISelLowering.h"
#include "WindPasses.h"
#include "WindRegisterInfo.h"
#include "llvm/CodeGen/MachineFrameInfo.h"
#include "llvm/CodeGen/MachineFunctionPass.h"
#include "llvm/CodeGen/MachineInstrBuilder.h"
#include "llvm/CodeGen/MachineRegisterInfo.h"
#include "llvm/CodeGen/TargetInstrInfo.h"
#include "llvm/CodeGen/TargetRegisterInfo.h"
#include "llvm/Pass.h"

using namespace llvm;

namespace {
class WindExpandPseudosPass : public MachineFunctionPass {
public:
  static char ID;
  WindExpandPseudosPass() : MachineFunctionPass(ID) {}

  bool runOnMachineFunction(MachineFunction &MF) override;

  StringRef getPassName() const override {
    return "Wind Expand Pre-RA Pseudos";
  }
};
} // namespace

char WindExpandPseudosPass::ID = 0;

FunctionPass *llvm::createWindExpandPseudosPass() {
  return new WindExpandPseudosPass();
}

namespace {
struct PseudoExpander {
  MachineBasicBlock &MBB;
  MachineBasicBlock::iterator InsertPt;
  MachineInstr &MI;
  const TargetInstrInfo &TII;
  MachineRegisterInfo &MRI;
  DebugLoc DL;

  PseudoExpander(MachineBasicBlock &MBB, MachineBasicBlock::iterator It,
                 MachineInstr &MI, const TargetInstrInfo &TII,
                 MachineRegisterInfo &MRI)
      : MBB(MBB), InsertPt(It), MI(MI), TII(TII), MRI(MRI),
        DL(MI.getDebugLoc()) {}

  Register newVReg() { return MRI.createVirtualRegister(&Wind::GPRRegClass); }

  template <typename... Args>
  void emit(unsigned Opc, Register Dst, Args... A) {
    BuildMI(MBB, InsertPt, DL, TII.get(Opc), Dst).addReg(A...);
  }

  void emitRROp(unsigned Opc, Register Dst, Register A, Register B) {
    BuildMI(MBB, InsertPt, DL, TII.get(Opc), Dst).addReg(A).addReg(B);
  }

  void emitImmOp(unsigned Opc, Register Dst, Register Src, int64_t Imm) {
    BuildMI(MBB, InsertPt, DL, TII.get(Opc), Dst).addReg(Src).addImm(Imm);
  }

  void copy(Register Dst, Register Src) {
    BuildMI(MBB, InsertPt, DL, TII.get(Wind::W_COPY), Dst).addReg(Src);
  }
  void add(Register Dst, Register A, Register B) {
    emitRROp(Wind::W_SADD, Dst, A, B);
  }
  void sub(Register Dst, Register A, Register B) {
    emitRROp(Wind::W_SSUB, Dst, A, B);
  }
  void nand(Register Dst, Register A, Register B) {
    emitRROp(Wind::W_NANDT, Dst, A, B);
  }
  void lgr(Register Dst, Register A, Register B) {
    emitRROp(Wind::W_LGR, Dst, A, B);
  }
  void addi(Register Dst, Register Src, int64_t Imm) {
    emitImmOp(Wind::W_ADDI, Dst, Src, Imm);
  }
  void subri(Register Dst, Register Src, int64_t Imm) {
    emitImmOp(Wind::W_SUBRI, Dst, Src, Imm);
  }
  void rsubi(Register Dst, Register Src, int64_t Imm) {
    emitImmOp(Wind::W_RSUBI, Dst, Src, Imm);
  }
  void lsfti(Register Dst, Register Src, int64_t Imm) {
    emitImmOp(Wind::W_LSFTI, Dst, Src, Imm);
  }
  void lrsfti(Register Dst, Register Src, int64_t Imm) {
    emitImmOp(Wind::W_LRSFTI, Dst, Src, Imm);
  }
  void lsft(Register Dst, Register Amt, Register Src) {
    emitRROp(Wind::W_LSFT, Dst, Amt, Src);
  }
  void lrsft(Register Dst, Register Amt, Register Src) {
    emitRROp(Wind::W_LRSFT, Dst, Amt, Src);
  }

  void emitNot(Register Dst, Register A) { nand(Dst, A, A); }

  void emitAnd(Register Dst, Register A, Register B) {
    Register T = newVReg();
    nand(T, A, B);
    nand(Dst, T, T);
  }

  void emitOr(Register Dst, Register A, Register B) {
    Register NA = newVReg();
    Register NB = newVReg();
    emitNot(NA, A);
    emitNot(NB, B);
    nand(Dst, NA, NB);
  }

  void emitXor(Register Dst, Register A, Register B) {
    Register T = newVReg();
    Register U = newVReg();
    Register V = newVReg();
    nand(T, A, B);
    nand(U, A, T);
    nand(V, B, T);
    nand(Dst, U, V);
  }

  void emitInvertBool(Register Dst, Register Src) { rsubi(Dst, Src, 1); }

  void emitZeroExt(Register Dst, Register Src, unsigned Width) {
    if (Width >= 64) {
      copy(Dst, Src);
      return;
    }
    if (Width == 0) {
      sub(Dst, Src, Src);
      return;
    }
    lsfti(Dst, Src, 64 - Width);
    lrsfti(Dst, Dst, 64 - Width);
  }

  void emitSignExt(Register Dst, Register Src, unsigned Width) {
    if (Width >= 64) {
      copy(Dst, Src);
      return;
    }
    if (Width == 0) {
      sub(Dst, Src, Src);
      return;
    }
    Register T1 = newVReg();
    Register Sign = newVReg();
    Register Mask = newVReg();
    Register Upper = newVReg();
    Register Low = newVReg();
    lsfti(T1, Src, 64 - Width);
    lrsfti(Sign, T1, 63);
    rsubi(Mask, Sign, 0); // 0 - sign -> 0 or -1
    lsfti(Upper, Mask, Width);
    lrsfti(Low, T1, 64 - Width);
    emitOr(Dst, Low, Upper);
  }

  void emitUnsignedCmp(Register Dst, Register LHS, Register RHS, unsigned CC) {
    switch (CC) {
    case ISD::SETUGT:
      lgr(Dst, LHS, RHS);
      return;
    case ISD::SETULT:
      lgr(Dst, RHS, LHS);
      return;
    case ISD::SETUGE: {
      Register T = newVReg();
      lgr(T, RHS, LHS);
      emitInvertBool(Dst, T);
      return;
    }
    case ISD::SETULE: {
      Register T = newVReg();
      lgr(T, LHS, RHS);
      emitInvertBool(Dst, T);
      return;
    }
    case ISD::SETEQ: {
      Register T1 = newVReg();
      Register T2 = newVReg();
      lgr(T1, LHS, RHS);
      lgr(T2, RHS, LHS);
      add(T1, T1, T2);
      emitInvertBool(Dst, T1);
      return;
    }
    case ISD::SETNE: {
      Register T1 = newVReg();
      Register T2 = newVReg();
      lgr(T1, LHS, RHS);
      lgr(T2, RHS, LHS);
      add(Dst, T1, T2);
      return;
    }
    default:
      report_fatal_error("Wind: unsupported unsigned condition");
    }
  }

  void emitSignedCmp(Register Dst, Register LHS, Register RHS, unsigned CC) {
    if (CC == ISD::SETEQ || CC == ISD::SETNE) {
      emitUnsignedCmp(Dst, LHS, RHS, CC);
      return;
    }
    Register Sign = newVReg();
    BuildMI(MBB, InsertPt, DL, TII.get(Wind::P_MOVI64), Sign)
        .addImm((int64_t)0x8000000000000000ULL);
    Register BL = newVReg();
    Register BR = newVReg();
    emitXor(BL, LHS, Sign);
    emitXor(BR, RHS, Sign);
    switch (CC) {
    case ISD::SETLT: {
      lgr(Dst, BR, BL);
      return;
    }
    case ISD::SETGT: {
      lgr(Dst, BL, BR);
      return;
    }
    case ISD::SETLE: {
      Register T = newVReg();
      lgr(T, BL, BR);
      emitInvertBool(Dst, T);
      return;
    }
    case ISD::SETGE: {
      Register T = newVReg();
      lgr(T, BR, BL);
      emitInvertBool(Dst, T);
      return;
    }
    default:
      report_fatal_error("Wind: unsupported signed condition");
    }
  }

  void expandSetCC() {
    Register Dst = MI.getOperand(0).getReg();
    Register LHS = MI.getOperand(1).getReg();
    Register RHS = MI.getOperand(2).getReg();
    unsigned CC = (unsigned)MI.getOperand(3).getImm();
    switch (CC) {
    case ISD::SETEQ:
    case ISD::SETNE:
    case ISD::SETUGT:
    case ISD::SETUGE:
    case ISD::SETULT:
    case ISD::SETULE:
      emitUnsignedCmp(Dst, LHS, RHS, CC);
      return;
    case ISD::SETLT:
    case ISD::SETGT:
    case ISD::SETLE:
    case ISD::SETGE:
      emitSignedCmp(Dst, LHS, RHS, CC);
      return;
    default:
      report_fatal_error("Wind: unsupported condition code");
    }
  }

  void emitSelect() {
    Register Dst = MI.getOperand(0).getReg();
    Register Cond = MI.getOperand(1).getReg();
    Register TV = MI.getOperand(2).getReg();
    Register FV = MI.getOperand(3).getReg();
    Register Mask = newVReg();
    Register NotMask = newVReg();
    Register T1 = newVReg();
    Register F1 = newVReg();
    rsubi(Mask, Cond, 0); // 0 - cond -> 0 or -1
    emitNot(NotMask, Mask);
    emitAnd(T1, TV, Mask);
    emitAnd(F1, FV, NotMask);
    emitOr(Dst, T1, F1);
  }

  void computeWordAddress(Register Addr, Register &WordAddr, Register &BitOff) {
    Register T1 = newVReg();
    Register T2 = newVReg();
    Register T3 = newVReg();
    WordAddr = newVReg();
    BitOff = newVReg();
    lrsfti(T1, Addr, 3);
    lsfti(WordAddr, T1, 3);
    lsfti(T2, Addr, 61);
    lrsfti(T3, T2, 61);
    lsfti(BitOff, T3, 3);
  }

  void emitSubwordLoad(Register Dst, Register Addr, unsigned Width,
                       unsigned Ext) {
    Register WordAddr, BitOff;
    computeWordAddress(Addr, WordAddr, BitOff);
    Register Word = newVReg();
    BuildMI(MBB, InsertPt, DL, TII.get(Wind::W_LOAD), Word).addReg(WordAddr);
    Register Shifted = newVReg();
    BuildMI(MBB, InsertPt, DL, TII.get(Wind::W_LRSFT), Shifted)
        .addReg(BitOff)
        .addReg(Word);
    Register Val = Shifted;
    unsigned Bits = Width * 8;
    if (Bits < 64) {
      Register Masked = newVReg();
      emitZeroExt(Masked, Shifted, Bits);
      Val = Masked;
      if (Ext == ISD::SEXTLOAD) {
        Register Signed = newVReg();
        emitSignExt(Signed, Val, Bits);
        Val = Signed;
      }
    }
    copy(Dst, Val);
  }

  void emitSubwordStore(Register Value, Register Addr, unsigned Width) {
    if (Width == 8) {
      BuildMI(MBB, InsertPt, DL, TII.get(Wind::W_STORE))
          .addReg(Value)
          .addReg(Addr);
      return;
    }
    Register WordAddr, BitOff;
    computeWordAddress(Addr, WordAddr, BitOff);
    Register OldWord = newVReg();
    BuildMI(MBB, InsertPt, DL, TII.get(Wind::W_LOAD), OldWord)
        .addReg(WordAddr);
    Register AllOnes = newVReg();
    BuildMI(MBB, InsertPt, DL, TII.get(Wind::P_MOVI64), AllOnes)
        .addImm((int64_t)0xFFFFFFFFFFFFFFFFULL);
    Register Mask = newVReg();
    lrsfti(Mask, AllOnes, 64 - Width * 8);
    Register MaskShifted = newVReg();
    BuildMI(MBB, InsertPt, DL, TII.get(Wind::W_LSFT), MaskShifted)
        .addReg(BitOff)
        .addReg(Mask);
    Register NotMask = newVReg();
    emitNot(NotMask, MaskShifted);
    Register Clr = newVReg();
    emitAnd(Clr, OldWord, NotMask);
    Register ValMasked = newVReg();
    emitAnd(ValMasked, Value, Mask);
    Register ValShifted = newVReg();
    BuildMI(MBB, InsertPt, DL, TII.get(Wind::W_LSFT), ValShifted)
        .addReg(BitOff)
        .addReg(ValMasked);
    Register NewWord = newVReg();
    emitOr(NewWord, Clr, ValShifted);
    BuildMI(MBB, InsertPt, DL, TII.get(Wind::W_STORE))
        .addReg(NewWord)
        .addReg(WordAddr);
  }
};
} // namespace

bool WindExpandPseudosPass::runOnMachineFunction(MachineFunction &MF) {
  const TargetInstrInfo &TII = *MF.getSubtarget().getInstrInfo();
  MachineRegisterInfo &MRI = MF.getRegInfo();
  bool Changed = false;
  for (MachineBasicBlock &MBB : MF) {
    for (auto It = MBB.begin(); It != MBB.end();) {
      auto Cur = It++;
      MachineInstr &MI = *Cur;
      unsigned Opc = MI.getOpcode();
      if ((Opc == Wind::P_CALL || Opc == Wind::P_CALLR) &&
          MI.getOperand(1).getImm() > 0) {
        unsigned StackCount = (unsigned)MI.getOperand(1).getImm();
        // Move stack-passed arguments into ordinary frame slots and let the
        // post-RA call expansion copy them to the outgoing argument area one
        // at a time.  Keeping the values as call operands would force the
        // register allocator to keep all of them live in GPRs at the call.
        SmallVector<int, 8> ArgFrameIndices;
        for (unsigned I = 0; I < StackCount; ++I) {
          Register Src = MI.getOperand(2 + I).getReg();
          int FI = MF.getFrameInfo().CreateStackObject(8, Align(8), false);
          BuildMI(MBB, Cur, MI.getDebugLoc(), TII.get(Wind::P_STACK_STORE))
              .addReg(Src)
              .addFrameIndex(FI);
          ArgFrameIndices.push_back(FI);
        }
        MachineInstrBuilder NewCall =
            BuildMI(MBB, Cur, MI.getDebugLoc(), TII.get(Opc));
        NewCall.add(MI.getOperand(0));
        NewCall.addImm((int64_t)StackCount);
        for (int FI : ArgFrameIndices)
          NewCall.addFrameIndex(FI);
        for (unsigned O = 2 + StackCount; O < MI.getNumOperands(); ++O)
          NewCall.add(MI.getOperand(O));
        MI.eraseFromParent();
        Changed = true;
        continue;
      }
      bool Handled = false;
      switch (Opc) {
      case Wind::P_NOT:
      case Wind::P_AND:
      case Wind::P_OR:
      case Wind::P_XOR:
      case Wind::P_SETCC:
      case Wind::P_SELECT:
      case Wind::P_SEXT:
      case Wind::P_ZEXT:
      case Wind::P_LOAD_SUBWORD:
      case Wind::P_STORE_SUBWORD:
        Handled = true;
        break;
      default:
        break;
      }
      if (!Handled)
        continue;
      PseudoExpander P(MBB, MI, MI, TII, MRI);
      switch (Opc) {
      case Wind::P_NOT:
        P.emitNot(MI.getOperand(0).getReg(), MI.getOperand(1).getReg());
        break;
      case Wind::P_AND:
        P.emitAnd(MI.getOperand(0).getReg(), MI.getOperand(1).getReg(),
                  MI.getOperand(2).getReg());
        break;
      case Wind::P_OR:
        P.emitOr(MI.getOperand(0).getReg(), MI.getOperand(1).getReg(),
                 MI.getOperand(2).getReg());
        break;
      case Wind::P_XOR:
        P.emitXor(MI.getOperand(0).getReg(), MI.getOperand(1).getReg(),
                  MI.getOperand(2).getReg());
        break;
      case Wind::P_SEXT:
        P.emitSignExt(MI.getOperand(0).getReg(), MI.getOperand(1).getReg(),
                      (unsigned)MI.getOperand(2).getImm());
        break;
      case Wind::P_ZEXT:
        P.emitZeroExt(MI.getOperand(0).getReg(), MI.getOperand(1).getReg(),
                      (unsigned)MI.getOperand(2).getImm());
        break;
      case Wind::P_SETCC:
        P.expandSetCC();
        break;
      case Wind::P_SELECT:
        P.emitSelect();
        break;
      case Wind::P_LOAD_SUBWORD:
        P.emitSubwordLoad(MI.getOperand(0).getReg(), MI.getOperand(1).getReg(),
                          (unsigned)MI.getOperand(2).getImm(),
                          (unsigned)MI.getOperand(3).getImm());
        break;
      case Wind::P_STORE_SUBWORD:
        P.emitSubwordStore(MI.getOperand(0).getReg(), MI.getOperand(1).getReg(),
                           (unsigned)MI.getOperand(2).getImm());
        break;
      default:
        break;
      }
      MI.eraseFromParent();
      Changed = true;
    }
  }
  return Changed;
}
