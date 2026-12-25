#include "WindMCTargetDesc.h"
#include "WindPasses.h"
#include "WindSubtarget.h"

#include "llvm/CodeGen/MachineFrameInfo.h"
#include "llvm/CodeGen/MachineFunction.h"
#include "llvm/CodeGen/MachineFunctionPass.h"
#include "llvm/CodeGen/MachineInstrBuilder.h"
#include "llvm/CodeGen/MachineRegisterInfo.h"
#include "llvm/CodeGen/TargetFrameLowering.h"
#include "llvm/CodeGen/TargetInstrInfo.h"
#include "llvm/CodeGen/TargetRegisterInfo.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/DataLayout.h"
#include "llvm/IR/DerivedTypes.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/GlobalAlias.h"
#include "llvm/IR/GlobalValue.h"
#include "llvm/IR/GlobalVariable.h"
#include "llvm/IR/Module.h"
#include "llvm/Support/raw_ostream.h"

#include <algorithm>
#include <map>
#include <string>
#include <vector>

using namespace llvm;

namespace {
class WindEmitPass : public MachineFunctionPass {
  raw_pwrite_stream &Out;
  std::string StartSymbol;
  uint64_t StackTop;
  bool HeaderWritten = false;
  unsigned LastFunctionNumber = UINT32_MAX;
  std::map<std::string, std::vector<std::string>> AliasesByTarget;

public:
  static char ID;
  WindEmitPass(raw_pwrite_stream &Out, StringRef StartSymbol, uint64_t StackTop)
      : MachineFunctionPass(ID), Out(Out), StartSymbol(StartSymbol),
        StackTop(StackTop) {}

  bool doInitialization(Module &M) override;
  bool doFinalization(Module &M) override;
  bool runOnMachineFunction(MachineFunction &MF) override;
  StringRef getPassName() const override { return "Wind Assembly Emitter"; }

private:
  void expandPseudos(MachineFunction &MF);
  void printFunction(MachineFunction &MF);
  void printInstruction(MachineFunction &MF, const MachineInstr &MI);
  void printOperand(MachineFunction &MF, const MachineInstr &MI,
                    unsigned OpIdx);
  void expandOnePseudo(MachineBasicBlock &MBB, MachineBasicBlock::iterator It,
                       MachineInstr &MI);
};
} // namespace

char WindEmitPass::ID = 0;

FunctionPass *llvm::createWindEmitPass(raw_pwrite_stream &Out,
                                       StringRef StartSymbol,
                                       uint64_t StackTop) {
  return new WindEmitPass(Out, StartSymbol, StackTop);
}

static std::string sanitizeSymbol(StringRef Name) {
  std::string Result;
  for (char C : Name) {
    if ((C >= 'a' && C <= 'z') || (C >= 'A' && C <= 'Z') ||
        (C >= '0' && C <= '9') || C == '_')
      Result.push_back(C);
    else
      Result.push_back('_');
  }
  if (Result.empty())
    Result = "_unnamed";
  if (Result[0] >= '0' && Result[0] <= '9')
    Result.insert(Result.begin(), '_');
  return Result;
}

static const GlobalValue *resolveGlobalPointer(const Constant *C,
                                               const DataLayout &DL,
                                               int64_t &Addend);

bool WindEmitPass::doInitialization(Module &M) {
  if (!HeaderWritten) {
    Out << "@[code]\n\n";
    HeaderWritten = true;
  }
  const DataLayout &DL = M.getDataLayout();
  for (GlobalAlias &GA : M.aliases()) {
    if (GA.hasLocalLinkage())
      continue;
    const Constant *Target = GA.getAliasee();
    while (const auto *Alias = dyn_cast_or_null<GlobalAlias>(Target))
      Target = Alias->getAliasee();
    int64_t Offset = 0;
    const GlobalValue *GV = resolveGlobalPointer(Target, DL, Offset);
    if (!GV || Offset != 0 || GV->isDeclaration())
      continue;
    AliasesByTarget[sanitizeSymbol(GV->getName())].push_back(
        sanitizeSymbol(GA.getName()));
  }
  auto emitWeakImport = [&](const GlobalValue &GV) {
    if (!GV.isDeclaration() || !GV.hasExternalWeakLinkage())
      return;
    std::string Name = sanitizeSymbol(GV.getName());
    if (Name.empty())
      return;
    Out << "@[weak_import(name=\"" << Name << "\")]\n";
  };
  for (const Function &F : M)
    emitWeakImport(F);
  for (const GlobalVariable &GV : M.globals())
    emitWeakImport(GV);
  return false;
}

static void emitRawBytes(raw_ostream &Out, const uint8_t *Data, size_t Size) {
  size_t Pos = 0;
  while (Pos < Size) {
    size_t Chunk = std::min<size_t>(16, Size - Pos);
    Out << "@[byte(1)] ";
    for (size_t I = 0; I < Chunk; ++I) {
      if (I)
        Out << ", ";
      Out << (unsigned)Data[Pos + I];
    }
    Out << "\n";
    Pos += Chunk;
  }
}

static void emitZeroBytes(raw_ostream &Out, uint64_t Size) {
  while (Size > 0) {
    uint64_t Chunk = std::min<uint64_t>(8, Size);
    Out << "@[byte(" << Chunk << ")]\n";
    Size -= Chunk;
  }
}

static const GlobalValue *resolveGlobalPointer(const Constant *C,
                                               const DataLayout &DL,
                                               int64_t &Addend) {
  if (auto *GV = dyn_cast<GlobalValue>(C))
    return GV;
  if (auto *CE = dyn_cast<ConstantExpr>(C)) {
    switch (CE->getOpcode()) {
    case Instruction::BitCast:
    case Instruction::AddrSpaceCast:
      return resolveGlobalPointer(cast<Constant>(CE->getOperand(0)), DL,
                                  Addend);
    case Instruction::GetElementPtr: {
      const GEPOperator *GEP = cast<GEPOperator>(CE);
      APInt Off(DL.getIndexTypeSizeInBits(CE->getType()), 0);
      if (!GEP->accumulateConstantOffset(DL, Off))
        return nullptr;
      Addend += Off.getSExtValue();
      return resolveGlobalPointer(cast<Constant>(CE->getOperand(0)), DL,
                                  Addend);
    }
    default:
      return nullptr;
    }
  }
  return nullptr;
}

static bool emitSimpleGlobalPointer(raw_ostream &Out, const Constant *C,
                                    const DataLayout &DL, int64_t &OffsetOut) {
  int64_t Addend = 0;
  const GlobalValue *GV = resolveGlobalPointer(C, DL, Addend);
  if (!GV)
    return false;
  Out << "@[byte(" << DL.getPointerSize() << ")] "
      << sanitizeSymbol(GV->getName());
  if (Addend > 0)
    Out << "+" << Addend;
  else if (Addend < 0)
    Out << "-" << (-Addend);
  Out << "\n";
  OffsetOut = Addend;
  return true;
}

static void emitConstantData(raw_ostream &Out, const Constant *C,
                             const DataLayout &DL) {
  if (!C) {
    return;
  }
  Type *Ty = C->getType();
  if (auto *CDS = dyn_cast<ConstantDataSequential>(C)) {
    StringRef Data = CDS->getRawDataValues();
    emitRawBytes(Out, (const uint8_t *)Data.data(), Data.size());
    return;
  }
  if (auto *CI = dyn_cast<ConstantInt>(C)) {
    uint64_t Bytes = DL.getTypeStoreSize(Ty);
    APInt Value = CI->getValue();
    uint8_t Buffer[16] = {0};
    size_t Count = std::min<uint64_t>(Bytes, sizeof(Buffer));
    uint64_t Small = Value.getZExtValue();
    for (size_t I = 0; I < Count; ++I)
      Buffer[I] = (uint8_t)((Small >> (8 * I)) & 0xFF);
    emitRawBytes(Out, Buffer, Count);
    if (Bytes > Count)
      emitZeroBytes(Out, Bytes - Count);
    return;
  }
  if (auto *CF = dyn_cast<ConstantFP>(C)) {
    APInt Bits = CF->getValueAPF().bitcastToAPInt();
    uint64_t Bytes = DL.getTypeStoreSize(Ty);
    uint8_t Buffer[8] = {0};
    size_t Count = std::min<uint64_t>(Bytes, sizeof(Buffer));
    uint64_t Small = Bits.getZExtValue();
    for (size_t I = 0; I < Count; ++I)
      Buffer[I] = (uint8_t)((Small >> (8 * I)) & 0xFF);
    emitRawBytes(Out, Buffer, Count);
    return;
  }
  if (Ty->isPointerTy()) {
    int64_t Offset = 0;
    if (emitSimpleGlobalPointer(Out, C, DL, Offset))
      return;
    if (isa<ConstantPointerNull>(C) || isa<ConstantAggregateZero>(C) ||
        isa<UndefValue>(C)) {
      emitZeroBytes(Out, DL.getPointerSize());
      return;
    }
    emitZeroBytes(Out, DL.getPointerSize());
    return;
  }
  if (isa<ConstantAggregateZero>(C) || isa<UndefValue>(C) ||
      isa<ConstantPointerNull>(C)) {
    emitZeroBytes(Out, DL.getTypeAllocSize(Ty));
    return;
  }
  if (auto *CS = dyn_cast<ConstantStruct>(C)) {
    const StructLayout *SL = DL.getStructLayout(CS->getType());
    uint64_t Cursor = 0;
    for (unsigned I = 0; I < CS->getNumOperands(); ++I) {
      uint64_t FieldOff = SL->getElementOffset(I);
      if (FieldOff > Cursor)
        emitZeroBytes(Out, FieldOff - Cursor);
      const Constant *Field = CS->getOperand(I);
      emitConstantData(Out, Field, DL);
      uint64_t FieldSize = DL.getTypeAllocSize(Field->getType());
      if (FieldSize > 0)
        Cursor = FieldOff + FieldSize;
    }
    uint64_t Total = DL.getTypeAllocSize(CS->getType());
    if (Total > Cursor)
      emitZeroBytes(Out, Total - Cursor);
    return;
  }
  if (auto *CA = dyn_cast<ConstantArray>(C)) {
    for (unsigned I = 0; I < CA->getNumOperands(); ++I)
      emitConstantData(Out, CA->getOperand(I), DL);
    return;
  }
  if (auto *CV = dyn_cast<ConstantVector>(C)) {
    for (unsigned I = 0; I < CV->getNumOperands(); ++I)
      emitConstantData(Out, CV->getOperand(I), DL);
    return;
  }
  if (auto *CE = dyn_cast<ConstantExpr>(C)) {
    if (CE->getType()->isPointerTy()) {
      int64_t Offset = 0;
      if (emitSimpleGlobalPointer(Out, CE, DL, Offset))
        return;
    }
    emitZeroBytes(Out, DL.getTypeAllocSize(Ty));
    return;
  }
  emitZeroBytes(Out, DL.getTypeAllocSize(Ty));
}

static void emitRuntimeHelpers(raw_ostream &Out) {
  Out << R"ASM(
__wind_rt_mul64:
    SSUB NR3, NR3 NR3
    SSUB NR4, NR4 NR4
    SADD 64, NR4 NR4
__wind_rt_mul64_loop:
    LSFT 63, NR2 NR5
    LRSFT 63, NR5 NR5
    JZ NR5 __wind_rt_mul64_skip
    SADD NR1, NR3 NR3
__wind_rt_mul64_skip:
    LSFT 1, NR1 NR1
    LRSFT 1, NR2 NR2
    SSUB NR4, 1 NR4
    JNZ NR4 __wind_rt_mul64_loop
    COPY NR3 NR1
    JMP LR

__wind_rt_udiv64:
    SSUB NR3, NR3 NR3
    SSUB NR4, NR4 NR4
    SSUB NR5, NR5 NR5
    SADD 64, NR5 NR5
__wind_rt_udiv64_loop:
    LRSFT 63, NR1 MR
    LSFT 1, NR4 NR4
    SADD NR4, MR NR4
    LSFT 1, NR1 NR1
    LSFT 1, NR3 NR3
    LGR NR2, NR4 MR
    JNZ MR __wind_rt_udiv64_skip
    SSUB NR4, NR2 NR4
    SADD NR3, 1 NR3
__wind_rt_udiv64_skip:
    SSUB NR5, 1 NR5
    JNZ NR5 __wind_rt_udiv64_loop
    COPY NR3 NR1
    JMP LR

__wind_rt_umod64:
    SSUB NR3, NR3 NR3
    SSUB NR4, NR4 NR4
    SSUB NR5, NR5 NR5
    SADD 64, NR5 NR5
__wind_rt_umod64_loop:
    LRSFT 63, NR1 MR
    LSFT 1, NR4 NR4
    SADD NR4, MR NR4
    LSFT 1, NR1 NR1
    LSFT 1, NR3 NR3
    LGR NR2, NR4 MR
    JNZ MR __wind_rt_umod64_skip
    SSUB NR4, NR2 NR4
    SADD NR3, 1 NR3
__wind_rt_umod64_skip:
    SSUB NR5, 1 NR5
    JNZ NR5 __wind_rt_umod64_loop
    COPY NR4 NR1
    JMP LR

__wind_rt_sdiv64:
    LRSFT 63, NR1 NR7
    JZ NR7 __wind_rt_sdiv64_a_pos
    SSUB 0, NR1 NR1
__wind_rt_sdiv64_a_pos:
    LRSFT 63, NR2 NR6
    JZ NR6 __wind_rt_sdiv64_b_pos
    SSUB 0, NR2 NR2
__wind_rt_sdiv64_b_pos:
    SSUB NR3, NR3 NR3
    SSUB NR4, NR4 NR4
    SSUB NR5, NR5 NR5
    SADD 64, NR5 NR5
__wind_rt_sdiv64_loop:
    LRSFT 63, NR1 MR
    LSFT 1, NR4 NR4
    SADD NR4, MR NR4
    LSFT 1, NR1 NR1
    LSFT 1, NR3 NR3
    LGR NR2, NR4 MR
    JNZ MR __wind_rt_sdiv64_skip
    SSUB NR4, NR2 NR4
    SADD NR3, 1 NR3
__wind_rt_sdiv64_skip:
    SSUB NR5, 1 NR5
    JNZ NR5 __wind_rt_sdiv64_loop
    SADD NR7, NR6 MR
    LSFT 63, MR MR
    LRSFT 63, MR NR7
    JZ NR7 __wind_rt_sdiv64_done
    SSUB 0, NR3 NR3
__wind_rt_sdiv64_done:
    COPY NR3 NR1
    JMP LR

__wind_rt_smod64:
    LRSFT 63, NR1 NR7
    JZ NR7 __wind_rt_smod64_a_pos
    SSUB 0, NR1 NR1
__wind_rt_smod64_a_pos:
    LRSFT 63, NR2 NR6
    JZ NR6 __wind_rt_smod64_b_pos
    SSUB 0, NR2 NR2
__wind_rt_smod64_b_pos:
    SSUB NR3, NR3 NR3
    SSUB NR4, NR4 NR4
    SSUB NR5, NR5 NR5
    SADD 64, NR5 NR5
__wind_rt_smod64_loop:
    LRSFT 63, NR1 MR
    LSFT 1, NR4 NR4
    SADD NR4, MR NR4
    LSFT 1, NR1 NR1
    LSFT 1, NR3 NR3
    LGR NR2, NR4 MR
    JNZ MR __wind_rt_smod64_skip
    SSUB NR4, NR2 NR4
    SADD NR3, 1 NR3
__wind_rt_smod64_skip:
    SSUB NR5, 1 NR5
    JNZ NR5 __wind_rt_smod64_loop
    JZ NR7 __wind_rt_smod64_done
    SSUB 0, NR4 NR4
__wind_rt_smod64_done:
    COPY NR4 NR1
    JMP LR

__wind_rt_ashr64:
    LRSFT 63, NR1 NR3
    SSUB 0, NR3 NR3
    LRSFT NR2, NR1 NR1
    SSUB 64, NR2 NR4
    LSFT NR4, NR3 NR3
    NANDT NR1, NR1 NR5
    NANDT NR3, NR3 NR6
    NANDT NR5, NR6 NR1
    JMP LR
)ASM";
}

bool WindEmitPass::doFinalization(Module &M) {
  if (!StartSymbol.empty()) {
    Out << "\n@[export]\n_start:\n";
    Out << "    SSUB TPR, TPR TPR\n";
    Out << "    SADD " << StackTop << ", TPR TPR\n";
    Out << "    SADD 8, NIP LR\n";
    Out << "    JMP " << sanitizeSymbol(StartSymbol) << "\n";
    Out << "    HALT\n";
  }
  emitRuntimeHelpers(Out);
  const DataLayout &DL = M.getDataLayout();

  struct GlobalGroup {
    std::string Section;
    bool Initialized;
    const char *Permission;
    bool ReserveOnly;
    std::vector<const GlobalVariable *> Globals;
  };
  auto addGlobal = [](std::vector<GlobalGroup> &Groups,
                      const GlobalVariable *GV, bool Initialized,
                      const char *Permission, bool ReserveOnly) {
    std::string Section = GV->getSection().str();
    for (GlobalGroup &Group : Groups) {
      if (Group.Initialized == Initialized &&
          Group.ReserveOnly == ReserveOnly &&
          Group.Permission == std::string(Permission) &&
          Group.Section == Section) {
        Group.Globals.push_back(GV);
        return;
      }
    }
    GlobalGroup Group;
    Group.Section = std::move(Section);
    Group.Initialized = Initialized;
    Group.Permission = Permission;
    Group.ReserveOnly = ReserveOnly;
    Group.Globals.push_back(GV);
    Groups.push_back(std::move(Group));
  };

  std::vector<GlobalGroup> RoGroups;
  std::vector<GlobalGroup> RwGroups;
  std::vector<GlobalGroup> BssGroups;
  for (const GlobalVariable &GV : M.globals()) {
    if (GV.isDeclaration())
      continue;
    StringRef Name = GV.getName();
    if (Name.starts_with("llvm.") || GV.hasAppendingLinkage())
      continue;
    const Constant *Init = GV.getInitializer();
    if (GV.isConstant())
      addGlobal(RoGroups, &GV, true, "r", false);
    else if (Init && (isa<ConstantAggregateZero>(Init) || isa<UndefValue>(Init)))
      addGlobal(BssGroups, &GV, false, "rw", true);
    else
      addGlobal(RwGroups, &GV, true, "rw", false);
  }

  auto emitGroup = [&](const GlobalGroup &Group) {
    if (Group.Globals.empty())
      return;
    Out << "\n@[data(init=" << (Group.Initialized ? "true" : "false")
        << ", permission=\"" << Group.Permission << "\"";
    if (!Group.Section.empty())
      Out << ", name=\"" << Group.Section << "\"";
    Out << ")]\n";
    uint64_t Offset = 0;
    for (const GlobalVariable *GV : Group.Globals) {
      uint64_t Align = std::min<uint64_t>(
          8, DL.getPreferredAlign(GV).value());
      if (Align > 1) {
        uint64_t Aligned = (Offset + Align - 1) & ~(Align - 1);
        if (Aligned > Offset) {
          emitZeroBytes(Out, Aligned - Offset);
          Offset = Aligned;
        }
      }
      if (!GV->hasLocalLinkage())
        Out << "@[export]\n";
      std::string SymbolName = sanitizeSymbol(GV->getName());
      Out << SymbolName << ":\n";
      auto AliasIt = AliasesByTarget.find(SymbolName);
      if (AliasIt != AliasesByTarget.end()) {
        for (const std::string &AliasName : AliasIt->second) {
          Out << "@[export]\n" << AliasName << ":\n";
        }
      }
      uint64_t Size = DL.getTypeAllocSize(GV->getValueType());
      if (Group.ReserveOnly) {
        emitZeroBytes(Out, Size);
      } else {
        emitConstantData(Out, GV->getInitializer(), DL);
      }
      Offset += Size;
    }
  };

  for (const GlobalGroup &Group : RoGroups)
    emitGroup(Group);
  for (const GlobalGroup &Group : RwGroups)
    emitGroup(Group);
  for (const GlobalGroup &Group : BssGroups)
    emitGroup(Group);
  return false;
}

bool WindEmitPass::runOnMachineFunction(MachineFunction &MF) {
  expandPseudos(MF);
  printFunction(MF);
  return false;
}

static void moveMBBOperand(MachineInstrBuilder &MIB, const MachineOperand &MO) {
  if (MO.isMBB())
    MIB.addMBB(MO.getMBB());
  else if (MO.isGlobal())
    MIB.addGlobalAddress(MO.getGlobal(), MO.getOffset(), MO.getTargetFlags());
  else if (MO.isSymbol())
    MIB.addExternalSymbol(MO.getSymbolName(), MO.getTargetFlags());
  else if (MO.isReg())
    MIB.addReg(MO.getReg());
  else if (MO.isImm())
    MIB.addImm(MO.getImm());
}

void WindEmitPass::expandOnePseudo(MachineBasicBlock &MBB,
                                   MachineBasicBlock::iterator It,
                                   MachineInstr &MI) {
  MachineFunction &MF = *MBB.getParent();
  const WindSubtarget &STI = MF.getSubtarget<WindSubtarget>();
  const TargetInstrInfo &TII = *STI.getInstrInfo();
  const TargetFrameLowering *TFI = STI.getFrameLowering();
  DebugLoc DL = MI.getDebugLoc();
  unsigned Opc = MI.getOpcode();

  auto emitAddrAdjust = [&](MachineBasicBlock::iterator Pos, unsigned Op,
                            Register Dst, Register Src, int64_t Offset) {
    BuildMI(MBB, Pos, DL, TII.get(Op), Dst).addReg(Src).addImm(Offset);
  };

  auto emitMovImm64 = [&](Register Dst, uint64_t Value) {
    BuildMI(MBB, It, DL, TII.get(Wind::W_SSUB), Dst)
        .addReg(Dst)
        .addReg(Dst);
    if (Value == 0)
      return;
    if (Value <= 0xFFFFFFFFULL) {
      BuildMI(MBB, It, DL, TII.get(Wind::W_ADDI), Dst)
          .addReg(Dst)
          .addImm((int64_t)Value);
      return;
    }
    bool Started = false;
    for (int ChunkIdx = 3; ChunkIdx >= 0; --ChunkIdx) {
      uint64_t Chunk = (Value >> (ChunkIdx * 16)) & 0xFFFFULL;
      if (!Started) {
        if (Chunk != 0) {
          BuildMI(MBB, It, DL, TII.get(Wind::W_ADDI), Dst)
              .addReg(Dst)
              .addImm((int64_t)Chunk);
          Started = true;
        }
      } else {
        BuildMI(MBB, It, DL, TII.get(Wind::W_LSFTI), Dst)
            .addReg(Dst)
            .addImm(16);
        if (Chunk != 0) {
          BuildMI(MBB, It, DL, TII.get(Wind::W_ADDI), Dst)
              .addReg(Dst)
              .addImm((int64_t)Chunk);
        }
      }
    }
  };

  if (Opc == Wind::P_CALL || Opc == Wind::P_CALLR) {
    bool IsIndirect = Opc == Wind::P_CALLR;
    unsigned StackCount = (unsigned)MI.getOperand(1).getImm();
    uint64_t AllocSize = 0;
    if (StackCount > 0) {
      AllocSize = ((uint64_t)StackCount * 8ULL + 15ULL) & ~15ULL;
      BuildMI(MBB, It, DL, TII.get(Wind::W_SUBRI), Wind::TPR)
          .addReg(Wind::TPR)
          .addImm((int64_t)AllocSize);
      for (unsigned I = 0; I < StackCount; ++I) {
        int FI = MI.getOperand(2 + I).getIndex();
        Register FrameReg;
        StackOffset Off = TFI->getFrameIndexReference(MF, FI, FrameReg);
        int64_t SrcOff = Off.getFixed();
        // Without a frame pointer TPR moved by AllocSize, so the static
        // frame reference shifted with it.  With BPR the frame base is
        // stable and no adjustment is needed.
        if (FrameReg == Wind::TPR)
          SrcOff += (int64_t)AllocSize;
        BuildMI(MBB, It, DL, TII.get(Wind::W_COPY), Wind::FPR)
            .addReg(FrameReg);
        if (SrcOff > 0)
          BuildMI(MBB, It, DL, TII.get(Wind::W_ADDI), Wind::FPR)
              .addReg(Wind::FPR)
              .addImm(SrcOff);
        else if (SrcOff < 0)
          BuildMI(MBB, It, DL, TII.get(Wind::W_SUBRI), Wind::FPR)
              .addReg(Wind::FPR)
              .addImm(-SrcOff);
        // LR is reserved and not needed until the call target is set up.
        BuildMI(MBB, It, DL, TII.get(Wind::W_LOAD), Wind::LR)
            .addReg(Wind::FPR);
        BuildMI(MBB, It, DL, TII.get(Wind::W_COPY), Wind::FPR)
            .addReg(Wind::TPR);
        if (I > 0)
          BuildMI(MBB, It, DL, TII.get(Wind::W_ADDI), Wind::FPR)
              .addReg(Wind::FPR)
              .addImm((int64_t)I * 8);
        BuildMI(MBB, It, DL, TII.get(Wind::W_STORE))
            .addReg(Wind::LR)
            .addReg(Wind::FPR);
      }
    }
    BuildMI(MBB, It, DL, TII.get(Wind::W_ADDI), Wind::LR)
        .addReg(Wind::NIP)
        .addImm(8);
    if (IsIndirect) {
      BuildMI(MBB, It, DL, TII.get(Wind::W_JMPR))
          .addReg(MI.getOperand(0).getReg());
    } else {
      MachineInstrBuilder J = BuildMI(MBB, It, DL, TII.get(Wind::W_JMP));
      moveMBBOperand(J, MI.getOperand(0));
    }
    if (AllocSize > 0) {
      BuildMI(MBB, It, DL, TII.get(Wind::W_ADDI), Wind::TPR)
          .addReg(Wind::TPR)
          .addImm((int64_t)AllocSize);
    }
    MI.eraseFromParent();
    return;
  }
  if (Opc == Wind::P_MOVI64) {
    Register Dst = MI.getOperand(0).getReg();
    uint64_t Value = (uint64_t)MI.getOperand(1).getImm();
    emitMovImm64(Dst, Value);
    MI.eraseFromParent();
    return;
  }
  if (Opc == Wind::P_DYNALLOC) {
    Register Dst = MI.getOperand(0).getReg();
    Register Size = MI.getOperand(1).getReg();
    uint64_t Align = (uint64_t)MI.getOperand(2).getImm();
    if (Align == 0)
      Align = 16;
    if (Align < 16)
      Align = 16;
    // Round the allocation size up to 16 bytes so TPR remains 16-byte
    // aligned across nested calls and further allocations.
    BuildMI(MBB, It, DL, TII.get(Wind::W_COPY), Wind::FPR).addReg(Size);
    BuildMI(MBB, It, DL, TII.get(Wind::W_ADDI), Wind::FPR)
        .addReg(Wind::FPR)
        .addImm(15);
    emitMovImm64(Dst, ~15ULL);
    BuildMI(MBB, It, DL, TII.get(Wind::W_NANDT), Dst)
        .addReg(Wind::FPR)
        .addReg(Dst);
    BuildMI(MBB, It, DL, TII.get(Wind::W_NANDT), Dst)
        .addReg(Dst)
        .addReg(Dst);
    if (Align <= 16) {
      BuildMI(MBB, It, DL, TII.get(Wind::W_SSUB), Dst)
          .addReg(Wind::TPR)
          .addReg(Dst);
      BuildMI(MBB, It, DL, TII.get(Wind::W_COPY), Wind::TPR).addReg(Dst);
    } else {
      BuildMI(MBB, It, DL, TII.get(Wind::W_SSUB), Wind::FPR)
          .addReg(Wind::TPR)
          .addReg(Dst);
      BuildMI(MBB, It, DL, TII.get(Wind::W_SUBRI), Wind::FPR)
          .addReg(Wind::FPR)
          .addImm((int64_t)(Align - 1));
      uint64_t Mask = ~(Align - 1);
      emitMovImm64(Dst, Mask);
      BuildMI(MBB, It, DL, TII.get(Wind::W_NANDT), Dst)
          .addReg(Wind::FPR)
          .addReg(Dst);
      BuildMI(MBB, It, DL, TII.get(Wind::W_NANDT), Dst)
          .addReg(Dst)
          .addReg(Dst);
      BuildMI(MBB, It, DL, TII.get(Wind::W_COPY), Wind::TPR).addReg(Dst);
    }
    MI.eraseFromParent();
    return;
  }
  if (Opc == Wind::P_FRAMEADDR) {
    Register Dst = MI.getOperand(0).getReg();
    int FI = MI.getOperand(1).getIndex();
    Register FrameReg;
    StackOffset Off = TFI->getFrameIndexReference(MF, FI, FrameReg);
    int64_t Fixed = Off.getFixed();
    if (Dst != FrameReg)
      BuildMI(MBB, It, DL, TII.get(Wind::W_COPY), Dst).addReg(FrameReg);
    if (Fixed > 0)
      emitAddrAdjust(It, Wind::W_ADDI, Dst, Dst, Fixed);
    else if (Fixed < 0)
      emitAddrAdjust(It, Wind::W_SUBRI, Dst, Dst, -Fixed);
    MI.eraseFromParent();
    return;
  }
  if (Opc == Wind::P_STACK_STORE || Opc == Wind::P_STACK_LOAD) {
    bool IsStore = Opc == Wind::P_STACK_STORE;
    Register Reg = MI.getOperand(0).getReg();
    int FI = MI.getOperand(1).getIndex();
    Register FrameReg;
    StackOffset Off = TFI->getFrameIndexReference(MF, FI, FrameReg);
    int64_t Fixed = Off.getFixed();
    // Use FPR as a reserved address scratch register.
    BuildMI(MBB, It, DL, TII.get(Wind::W_COPY), Wind::FPR).addReg(FrameReg);
    if (Fixed > 0)
      emitAddrAdjust(It, Wind::W_ADDI, Wind::FPR, Wind::FPR, Fixed);
    else if (Fixed < 0)
      emitAddrAdjust(It, Wind::W_SUBRI, Wind::FPR, Wind::FPR, -Fixed);
    if (IsStore) {
      BuildMI(MBB, It, DL, TII.get(Wind::W_STORE))
          .addReg(Reg)
          .addReg(Wind::FPR);
    } else {
      BuildMI(MBB, It, DL, TII.get(Wind::W_LOAD), Reg).addReg(Wind::FPR);
    }
    MI.eraseFromParent();
    return;
  }
}

void WindEmitPass::expandPseudos(MachineFunction &MF) {
  for (MachineBasicBlock &MBB : MF) {
    for (auto It = MBB.begin(); It != MBB.end();) {
      MachineInstr &MI = *It++;
      unsigned Opc = MI.getOpcode();
      if (Opc == Wind::P_CALL || Opc == Wind::P_CALLR ||
          Opc == Wind::P_MOVI64 || Opc == Wind::P_DYNALLOC ||
          Opc == Wind::P_FRAMEADDR ||
          Opc == Wind::P_STACK_STORE || Opc == Wind::P_STACK_LOAD) {
        MachineBasicBlock::iterator InsertIt = MI;
        expandOnePseudo(MBB, InsertIt, MI);
      }
    }
  }
}

void WindEmitPass::printOperand(MachineFunction &MF, const MachineInstr &MI,
                                unsigned OpIdx) {
  const MachineOperand &MO = MI.getOperand(OpIdx);
  const TargetRegisterInfo *TRI = MF.getSubtarget().getRegisterInfo();
  if (MO.isReg()) {
    Register R = MO.getReg();
    if (R.isPhysical()) {
      Out << TRI->getName(MCRegister(R));
    } else {
      Out << "v" << R.id();
    }
    return;
  }
  if (MO.isImm()) {
    Out << MO.getImm();
    return;
  }
  if (MO.isMBB()) {
    Out << "LBB" << MF.getFunctionNumber() << "_"
        << MO.getMBB()->getNumber();
    return;
  }
  if (MO.isGlobal()) {
    Out << sanitizeSymbol(MO.getGlobal()->getName());
    if (MO.getOffset() != 0) {
      if (MO.getOffset() > 0)
        Out << "+" << MO.getOffset();
      else
        Out << MO.getOffset();
    }
    return;
  }
  if (MO.isSymbol()) {
    Out << sanitizeSymbol(MO.getSymbolName());
    return;
  }
  if (MO.isFI()) {
    Out << "FI" << MO.getIndex();
    return;
  }
  Out << "<operand>";
}

void WindEmitPass::printInstruction(MachineFunction &MF, const MachineInstr &MI) {
  unsigned Opc = MI.getOpcode();
  if (MI.isDebugInstr() || MI.isKill() || MI.isCFIInstruction() ||
      Opc == TargetOpcode::PHI || Opc == TargetOpcode::KILL ||
      Opc == TargetOpcode::DBG_VALUE || Opc == TargetOpcode::DBG_LABEL ||
      Opc == TargetOpcode::EH_LABEL || Opc == TargetOpcode::IMPLICIT_DEF) {
    if (Opc == TargetOpcode::IMPLICIT_DEF && MI.getNumOperands() > 0 &&
        MI.getOperand(0).isReg()) {
      Register R = MI.getOperand(0).getReg();
      if (R.isPhysical()) {
        const TargetRegisterInfo *TRI = MF.getSubtarget().getRegisterInfo();
        const char *Name = TRI->getName(MCRegister(R));
        Out << "    SSUB " << Name << ", " << Name << " " << Name << "\n";
      }
    }
    return;
  }

  switch (Opc) {
  case TargetOpcode::COPY: {
    Out << "    COPY ";
    printOperand(MF, MI, 1);
    Out << " ";
    printOperand(MF, MI, 0);
    Out << "\n";
    return;
  }
  case Wind::W_COPY:
    Out << "    COPY ";
    printOperand(MF, MI, 1);
    Out << " ";
    printOperand(MF, MI, 0);
    Out << "\n";
    return;
  case Wind::W_SADD:
  case Wind::W_SSUB:
  case Wind::W_NANDT:
  case Wind::W_LGR: {
    const char *Name = Opc == Wind::W_SADD   ? "SADD"
                       : Opc == Wind::W_SSUB ? "SSUB"
                       : Opc == Wind::W_NANDT ? "NANDT"
                                              : "LGR";
    Out << "    " << Name << " ";
    printOperand(MF, MI, 1);
    Out << ", ";
    printOperand(MF, MI, 2);
    Out << " ";
    printOperand(MF, MI, 0);
    Out << "\n";
    return;
  }
  case Wind::W_ADDI:
  case Wind::W_SUBRI:
  case Wind::W_RSUBI: {
    const char *Name = Opc == Wind::W_ADDI   ? "SADD"
                       : Opc == Wind::W_SUBRI ? "SSUB"
                                              : "SSUB";
    Out << "    " << Name << " ";
    if (Opc == Wind::W_ADDI) {
      printOperand(MF, MI, 2);
      Out << ", ";
      printOperand(MF, MI, 1);
    } else if (Opc == Wind::W_SUBRI) {
      printOperand(MF, MI, 1);
      Out << ", ";
      printOperand(MF, MI, 2);
    } else {
      printOperand(MF, MI, 2);
      Out << ", ";
      printOperand(MF, MI, 1);
    }
    Out << " ";
    printOperand(MF, MI, 0);
    Out << "\n";
    return;
  }
  case Wind::W_LSFT:
  case Wind::W_LRSFT:
  case Wind::W_LSFTI:
  case Wind::W_LRSFTI: {
    bool Left = Opc == Wind::W_LSFT || Opc == Wind::W_LSFTI;
    bool Imm = Opc == Wind::W_LSFTI || Opc == Wind::W_LRSFTI;
    Out << "    " << (Left ? "LSFT" : "LRSFT") << " ";
    if (Imm) {
      printOperand(MF, MI, 2);
      Out << ", ";
      printOperand(MF, MI, 1);
    } else {
      printOperand(MF, MI, 1);
      Out << ", ";
      printOperand(MF, MI, 2);
    }
    Out << " ";
    printOperand(MF, MI, 0);
    Out << "\n";
    return;
  }
  case Wind::W_LOAD:
    Out << "    LOAD ";
    printOperand(MF, MI, 1);
    Out << " ";
    printOperand(MF, MI, 0);
    Out << "\n";
    return;
  case Wind::W_STORE:
    Out << "    STR ";
    printOperand(MF, MI, 0);
    Out << " ";
    printOperand(MF, MI, 1);
    Out << "\n";
    return;
  case Wind::W_JMP:
    Out << "    JMP ";
    printOperand(MF, MI, 0);
    Out << "\n";
    return;
  case Wind::W_JMPR:
    Out << "    JMP ";
    printOperand(MF, MI, 0);
    Out << "\n";
    return;
  case Wind::W_JZ:
  case Wind::W_JNZ:
    Out << "    " << (Opc == Wind::W_JZ ? "JZ" : "JNZ") << " ";
    printOperand(MF, MI, 0);
    Out << " ";
    printOperand(MF, MI, 1);
    Out << "\n";
    return;
  case Wind::W_RET:
    Out << "    JMP LR\n";
    return;
  case Wind::P_ADDR: {
    const MachineOperand &Sym = MI.getOperand(1);
    int64_t Offset = 0;
    Out << "    ADDR ";
    if (Sym.isGlobal()) {
      Out << sanitizeSymbol(Sym.getGlobal()->getName());
      Offset = Sym.getOffset();
    } else if (Sym.isSymbol()) {
      Out << sanitizeSymbol(Sym.getSymbolName());
    } else {
      Out << "<symbol>";
    }
    Out << " ";
    printOperand(MF, MI, 0);
    Out << "\n";
    if (Offset > 0) {
      Out << "    SADD " << Offset << ", ";
      printOperand(MF, MI, 0);
      Out << " ";
      printOperand(MF, MI, 0);
      Out << "\n";
    } else if (Offset < 0) {
      Out << "    SSUB ";
      printOperand(MF, MI, 0);
      Out << ", " << -Offset << " ";
      printOperand(MF, MI, 0);
      Out << "\n";
    }
    return;
  }
  default:
    Out << "    // unsupported opcode "
        << MF.getSubtarget().getInstrInfo()->getName(Opc) << "\n";
    return;
  }
}

void WindEmitPass::printFunction(MachineFunction &MF) {
  const Function &F = MF.getFunction();
  std::string Name = sanitizeSymbol(F.getName());
  if (!F.hasLocalLinkage())
    Out << "@[export]\n";
  Out << Name << ":\n";
  auto AliasIt = AliasesByTarget.find(Name);
  if (AliasIt != AliasesByTarget.end()) {
    for (const std::string &AliasName : AliasIt->second) {
      Out << "@[export]\n" << AliasName << ":\n";
    }
  }

  for (MachineBasicBlock &MBB : MF) {
    if (&MBB != &MF.front()) {
      Out << "LBB" << MF.getFunctionNumber() << "_" << MBB.getNumber()
          << ":\n";
    }
    for (const MachineInstr &MI : MBB)
      printInstruction(MF, MI);
  }
  Out << "\n";
}
