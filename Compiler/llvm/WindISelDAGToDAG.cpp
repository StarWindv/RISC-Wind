#include "WindISelDAGToDAG.h"
#include "WindISelLowering.h"
#include "WindMCTargetDesc.h"
#include "WindSubtarget.h"
#include "WindTargetMachine.h"

#include "llvm/CodeGen/MachineFrameInfo.h"
#include "llvm/CodeGen/MachineFunction.h"
#include "llvm/CodeGen/MachineRegisterInfo.h"
#include "llvm/CodeGen/SelectionDAG.h"
#include "llvm/IR/DataLayout.h"
#include "llvm/IR/Function.h"
#include "llvm/Support/MathExtras.h"
#include "llvm/Support/raw_ostream.h"

#include <algorithm>

using namespace llvm;

char WindDAGToDAGISel::ID = 0;

WindDAGToDAGISel::WindDAGToDAGISel(WindTargetMachine &TM, CodeGenOptLevel OL)
    : SelectionDAGISel(ID, TM, OL) {}

bool WindDAGToDAGISel::runOnMachineFunction(MachineFunction &MF) {
  Subtarget = &MF.getSubtarget<WindSubtarget>();
  return SelectionDAGISel::runOnMachineFunction(MF);
}

namespace {
bool isPassThroughOpcode(unsigned Op) {
  switch (Op) {
  case ISD::EntryToken:
  case ISD::BasicBlock:
  case ISD::Register:
  case ISD::RegisterMask:
  case ISD::HANDLENODE:
  case ISD::MDNODE_SDNODE:
  case ISD::TargetConstant:
  case ISD::TargetConstantFP:
  case ISD::TargetConstantPool:
  case ISD::TargetFrameIndex:
  case ISD::TargetExternalSymbol:
  case ISD::MCSymbol:
  case ISD::TargetBlockAddress:
  case ISD::TargetJumpTable:
  case ISD::TargetGlobalTLSAddress:
  case ISD::TargetGlobalAddress:
  case ISD::TokenFactor:
  case ISD::CopyFromReg:
  case ISD::CopyToReg:
  case ISD::EH_LABEL:
  case ISD::ANNOTATION_LABEL:
  case ISD::LIFETIME_START:
  case ISD::LIFETIME_END:
  case ISD::PSEUDO_PROBE:
    return true;
  default:
    return false;
  }
}
} // namespace

void WindDAGToDAGISel::Select(SDNode *N) {
  SDLoc DL(N);
  if (N->isMachineOpcode()) {
    N->setNodeId(-1);
    return;
  }

  unsigned Opc = N->getOpcode();
  if (isPassThroughOpcode(Opc)) {
    N->setNodeId(-1);
    return;
  }

  switch (Opc) {
  case ISD::AssertSext:
  case ISD::AssertZext:
  case ISD::AssertAlign:
    ReplaceUses(SDValue(N, 0), N->getOperand(0));
    CurDAG->RemoveDeadNode(N);
    return;
  case ISD::FREEZE:
    ReplaceUses(SDValue(N, 0), N->getOperand(0));
    CurDAG->RemoveDeadNode(N);
    return;
  case ISD::UNDEF: {
    if (N->getValueType(0).isInteger()) {
      SDValue Zero = CurDAG->getTargetConstant(0, DL, MVT::i64);
      SDNode *ResNode = CurDAG->getMachineNode(Wind::P_MOVI64, DL, N->getValueType(0), Zero);
      ReplaceUses(SDValue(N, 0), SDValue(ResNode, 0));
      CurDAG->RemoveDeadNode(N);
      return;
    }
    report_fatal_error("Wind: unsupported undef type");
  }
  case ISD::Constant: {
    ConstantSDNode *C = cast<ConstantSDNode>(N);
    if (N->getValueType(0) == MVT::i64) {
      SDValue Imm = CurDAG->getTargetConstant(C->getZExtValue(), DL, MVT::i64);
      SDNode *ResNode = CurDAG->getMachineNode(Wind::P_MOVI64, DL, MVT::i64, Imm);
      ReplaceUses(SDValue(N, 0), SDValue(ResNode, 0));
      CurDAG->RemoveDeadNode(N);
      return;
    }
    report_fatal_error("Wind: non-i64 constant");
  }
  case ISD::FrameIndex: {
    int FI = cast<FrameIndexSDNode>(N)->getIndex();
    EVT VT = N->getValueType(0);
    SDValue TFI = CurDAG->getTargetFrameIndex(FI, VT);
    SDNode *ResNode = CurDAG->getMachineNode(Wind::P_FRAMEADDR, DL, VT, TFI);
    ReplaceUses(SDValue(N, 0), SDValue(ResNode, 0));
    CurDAG->RemoveDeadNode(N);
    return;
  }
  case ISD::DYNAMIC_STACKALLOC: {
    SDValue Chain = N->getOperand(0);
    SDValue Size = N->getOperand(1);
    uint64_t Align = 16;
    if (const auto *AlignNode = dyn_cast<ConstantSDNode>(N->getOperand(2))) {
      if (AlignNode->getZExtValue() != 0)
        Align = std::max<uint64_t>(16, AlignNode->getZExtValue());
    }
    SDValue AlignImm = CurDAG->getTargetConstant((int64_t)Align, DL, MVT::i64);
    SDValue Ops[] = {Size, AlignImm, Chain};
    SDVTList VTs = CurDAG->getVTList(MVT::i64, MVT::Other);
    SDNode *Res = CurDAG->getMachineNode(Wind::P_DYNALLOC, DL, VTs, Ops);
    ReplaceUses(SDValue(N, 0), SDValue(Res, 0));
    ReplaceUses(SDValue(N, 1), SDValue(Res, 1));
    CurDAG->RemoveDeadNode(N);
    return;
  }
  case ISD::ADD: {
    SDNode *ResNode = CurDAG->getMachineNode(Wind::W_SADD, DL, N->getValueType(0),
                                         N->getOperand(0), N->getOperand(1));
    ReplaceUses(SDValue(N, 0), SDValue(ResNode, 0));
    CurDAG->RemoveDeadNode(N);
    return;
  }
  case ISD::SUB: {
    SDNode *ResNode = CurDAG->getMachineNode(Wind::W_SSUB, DL, N->getValueType(0),
                                         N->getOperand(0), N->getOperand(1));
    ReplaceUses(SDValue(N, 0), SDValue(ResNode, 0));
    CurDAG->RemoveDeadNode(N);
    return;
  }
  case ISD::AND: {
    SDNode *ResNode = CurDAG->getMachineNode(Wind::P_AND, DL, N->getValueType(0),
                                         N->getOperand(0), N->getOperand(1));
    ReplaceUses(SDValue(N, 0), SDValue(ResNode, 0));
    CurDAG->RemoveDeadNode(N);
    return;
  }
  case ISD::OR: {
    SDNode *ResNode = CurDAG->getMachineNode(Wind::P_OR, DL, N->getValueType(0),
                                         N->getOperand(0), N->getOperand(1));
    ReplaceUses(SDValue(N, 0), SDValue(ResNode, 0));
    CurDAG->RemoveDeadNode(N);
    return;
  }
  case ISD::XOR: {
    SDNode *ResNode = CurDAG->getMachineNode(Wind::P_XOR, DL, N->getValueType(0),
                                         N->getOperand(0), N->getOperand(1));
    ReplaceUses(SDValue(N, 0), SDValue(ResNode, 0));
    CurDAG->RemoveDeadNode(N);
    return;
  }
  case ISD::SHL: {
    SDNode *ResNode = CurDAG->getMachineNode(Wind::W_LSFT, DL, N->getValueType(0),
                                         N->getOperand(1), N->getOperand(0));
    ReplaceUses(SDValue(N, 0), SDValue(ResNode, 0));
    CurDAG->RemoveDeadNode(N);
    return;
  }
  case ISD::SRL: {
    SDNode *ResNode = CurDAG->getMachineNode(Wind::W_LRSFT, DL, N->getValueType(0),
                                         N->getOperand(1), N->getOperand(0));
    ReplaceUses(SDValue(N, 0), SDValue(ResNode, 0));
    CurDAG->RemoveDeadNode(N);
    return;
  }
  case ISD::BITCAST: {
    if (N->getValueType(0) == N->getOperand(0).getValueType()) {
      SDNode *ResNode = CurDAG->getMachineNode(Wind::W_COPY, DL, N->getValueType(0),
                                           N->getOperand(0));
      ReplaceUses(SDValue(N, 0), SDValue(ResNode, 0));
      CurDAG->RemoveDeadNode(N);
      return;
    }
    report_fatal_error("Wind: unsupported bitcast");
  }
  case ISD::SIGN_EXTEND_INREG: {
    EVT Inner = cast<VTSDNode>(N->getOperand(1))->getVT();
    unsigned Width = Inner.getSizeInBits();
    SDValue WidthImm = CurDAG->getTargetConstant(Width, DL, MVT::i64);
    SDValue Ops[] = {N->getOperand(0), WidthImm};
    SDNode *ResNode = CurDAG->getMachineNode(Wind::P_SEXT, DL,
                                             N->getValueType(0), Ops);
    ReplaceUses(SDValue(N, 0), SDValue(ResNode, 0));
    CurDAG->RemoveDeadNode(N);
    return;
  }
  case ISD::TRUNCATE:
  case ISD::ZERO_EXTEND:
  case ISD::SIGN_EXTEND:
  case ISD::ANY_EXTEND: {
    EVT SrcVT = N->getOperand(0).getValueType();
    EVT DstVT = N->getValueType(0);
    unsigned Bits = std::min<unsigned>(SrcVT.getSizeInBits(), DstVT.getSizeInBits());
    SDValue Width = CurDAG->getTargetConstant(Bits, DL, MVT::i64);
    if (DstVT != SrcVT && Bits < 64) {
      unsigned Pseudo = Wind::P_ZEXT;
      if (Opc == ISD::SIGN_EXTEND)
        Pseudo = Wind::P_SEXT;
      else if (Opc == ISD::TRUNCATE)
        Pseudo = Wind::P_ZEXT;
      SDNode *ResNode = CurDAG->getMachineNode(Pseudo, DL, N->getValueType(0),
                                           N->getOperand(0), Width);
      ReplaceUses(SDValue(N, 0), SDValue(ResNode, 0));
      CurDAG->RemoveDeadNode(N);
      return;
    }
    SDNode *ResNode = CurDAG->getMachineNode(Wind::W_COPY, DL, N->getValueType(0),
                                         N->getOperand(0));
    ReplaceUses(SDValue(N, 0), SDValue(ResNode, 0));
    CurDAG->RemoveDeadNode(N);
    return;
  }
  case ISD::LOAD: {
    LoadSDNode *LD = cast<LoadSDNode>(N);
    EVT VT = N->getValueType(0);
    EVT MemVT = LD->getMemoryVT();
    unsigned Width = MemVT.getStoreSize();
    if (VT != MVT::i64)
      report_fatal_error("Wind: non-i64 load result");
    if (Width == 8) {
      SDValue Ops[] = {LD->getBasePtr(), LD->getChain()};
      SDVTList VTs = CurDAG->getVTList(VT, MVT::Other);
      SDNode *Res = CurDAG->getMachineNode(Wind::W_LOAD, DL, VTs, Ops);
      CurDAG->setNodeMemRefs(cast<MachineSDNode>(Res), {LD->getMemOperand()});
      ReplaceUses(SDValue(N, 0), SDValue(Res, 0));
      ReplaceUses(SDValue(N, 1), SDValue(Res, 1));
      CurDAG->RemoveDeadNode(N);
      return;
    }
    if (Width != 1 && Width != 2 && Width != 4)
      report_fatal_error("Wind: unsupported load width");
    SDValue WidthImm = CurDAG->getTargetConstant(Width, DL, MVT::i64);
    SDValue ExtImm = CurDAG->getTargetConstant((unsigned)LD->getExtensionType(),
                                                DL, MVT::i64);
    SDValue Ops[] = {LD->getBasePtr(), WidthImm, ExtImm, LD->getChain()};
    SDVTList VTs = CurDAG->getVTList(VT, MVT::Other);
    SDNode *Res = CurDAG->getMachineNode(Wind::P_LOAD_SUBWORD, DL, VTs, Ops);
    CurDAG->setNodeMemRefs(cast<MachineSDNode>(Res), {LD->getMemOperand()});
    ReplaceUses(SDValue(N, 0), SDValue(Res, 0));
    ReplaceUses(SDValue(N, 1), SDValue(Res, 1));
    CurDAG->RemoveDeadNode(N);
    return;
  }
  case ISD::STORE: {
    StoreSDNode *ST = cast<StoreSDNode>(N);
    EVT MemVT = ST->getMemoryVT();
    unsigned Width = MemVT.getStoreSize();
    if (Width != 1 && Width != 2 && Width != 4 && Width != 8)
      report_fatal_error("Wind: unsupported store width");
    if (Width == 8 && !ST->isTruncatingStore()) {
      SDValue Ops[] = {ST->getValue(), ST->getBasePtr(), ST->getChain()};
      SDNode *Res = CurDAG->getMachineNode(Wind::W_STORE, DL, MVT::Other, Ops);
      CurDAG->setNodeMemRefs(cast<MachineSDNode>(Res), {ST->getMemOperand()});
      ReplaceUses(SDValue(N, 0), SDValue(Res, 0));
      CurDAG->RemoveDeadNode(N);
      return;
    }
    SDValue WidthImm = CurDAG->getTargetConstant(Width, DL, MVT::i64);
    SDValue Ops[] = {ST->getValue(), ST->getBasePtr(), WidthImm,
                     ST->getChain()};
    SDNode *Res =
        CurDAG->getMachineNode(Wind::P_STORE_SUBWORD, DL, MVT::Other, Ops);
    CurDAG->setNodeMemRefs(cast<MachineSDNode>(Res), {ST->getMemOperand()});
    ReplaceUses(SDValue(N, 0), SDValue(Res, 0));
    CurDAG->RemoveDeadNode(N);
    return;
  }
  case ISD::BR: {
    SDValue Chain = N->getOperand(0);
    SDValue Dest = N->getOperand(1);
    SDValue Ops[] = {Dest, Chain};
    SDNode *Res = CurDAG->getMachineNode(Wind::W_JMP, DL, MVT::Other, Ops);
    ReplaceUses(SDValue(N, 0), SDValue(Res, 0));
    CurDAG->RemoveDeadNode(N);
    return;
  }
  case ISD::BRCOND: {
    SDValue Chain = N->getOperand(0);
    SDValue Cond = N->getOperand(1);
    SDValue Dest = N->getOperand(2);
    SDValue Ops[] = {Cond, Dest, Chain};
    SDNode *Res = CurDAG->getMachineNode(Wind::W_JNZ, DL, MVT::Other, Ops);
    ReplaceUses(SDValue(N, 0), SDValue(Res, 0));
    CurDAG->RemoveDeadNode(N);
    return;
  }
  case WindISD::SETCC: {
    SDValue Ops[] = {N->getOperand(0), N->getOperand(1), N->getOperand(2)};
    SDNode *ResNode =
        CurDAG->getMachineNode(Wind::P_SETCC, DL, N->getValueType(0), Ops);
    ReplaceUses(SDValue(N, 0), SDValue(ResNode, 0));
    CurDAG->RemoveDeadNode(N);
    return;
  }
  case WindISD::SELECT: {
    SDValue Ops[] = {N->getOperand(0), N->getOperand(1), N->getOperand(2)};
    SDNode *ResNode =
        CurDAG->getMachineNode(Wind::P_SELECT, DL, N->getValueType(0), Ops);
    ReplaceUses(SDValue(N, 0), SDValue(ResNode, 0));
    CurDAG->RemoveDeadNode(N);
    return;
  }
  case WindISD::SEXT:
  case WindISD::ZEXT: {
    unsigned Pseudo = Opc == WindISD::SEXT ? Wind::P_SEXT : Wind::P_ZEXT;
    SDValue Ops[] = {N->getOperand(0), N->getOperand(1)};
    SDNode *ResNode = CurDAG->getMachineNode(Pseudo, DL, N->getValueType(0), Ops);
    ReplaceUses(SDValue(N, 0), SDValue(ResNode, 0));
    CurDAG->RemoveDeadNode(N);
    return;
  }
  case WindISD::ADDR: {
    SDValue Sym = N->getOperand(0);
    SDNode *Res = CurDAG->getMachineNode(Wind::P_ADDR, DL, MVT::i64, Sym);
    ReplaceNode(N, Res);
    return;
  }
  case WindISD::CALL: {
    SDValue Chain = N->getOperand(0);
    SDValue Callee = N->getOperand(1);
    unsigned StackCount =
        (unsigned)cast<ConstantSDNode>(N->getOperand(2))->getZExtValue();
    unsigned Idx = 3;
    SmallVector<SDValue, 4> StackVals;
    for (unsigned I = 0; I < StackCount; ++I)
      StackVals.push_back(N->getOperand(Idx++));
    unsigned Last = N->getNumOperands();
    SDValue InGlue;
    if (Last > Idx &&
        N->getOperand(Last - 1).getValueType() == MVT::Glue) {
      InGlue = N->getOperand(Last - 1);
      --Last;
    }
    SmallVector<SDValue, 8> Extra;
    for (unsigned I = Idx; I < Last; ++I)
      Extra.push_back(N->getOperand(I));
    bool Direct = Callee.getOpcode() == ISD::TargetGlobalAddress ||
                  Callee.getOpcode() == ISD::TargetExternalSymbol;
    SmallVector<SDValue, 12> Ops;
    Ops.push_back(Callee);
    Ops.push_back(
        CurDAG->getTargetConstant((int64_t)StackCount, DL, MVT::i64));
    for (SDValue V : StackVals)
      Ops.push_back(V);
    for (SDValue V : Extra)
      Ops.push_back(V);
    Ops.push_back(Chain);
    if (InGlue.getNode())
      Ops.push_back(InGlue);
    SDVTList VTs = CurDAG->getVTList(MVT::Other, MVT::Glue);
    SDNode *Res = CurDAG->getMachineNode(
        Direct ? Wind::P_CALL : Wind::P_CALLR, DL, VTs, Ops);
    ReplaceUses(SDValue(N, 0), SDValue(Res, 0));
    ReplaceUses(SDValue(N, 1), SDValue(Res, 1));
    CurDAG->RemoveDeadNode(N);
    return;
  }
  case ISD::VASTART: {
    SDValue Chain = N->getOperand(0);
    SDValue Valist = N->getOperand(1);
    const MachineFunction &MF = CurDAG->getMachineFunction();
    const Function &F = MF.getFunction();
    const DataLayout &DLayout = F.getParent()->getDataLayout();
    uint64_t Offset = 0;
    for (const Argument &A : F.args()) {
      Type *Ty = A.getType();
      uint64_t Size = DLayout.getTypeAllocSize(Ty).getFixedValue();
      unsigned Align = std::max<unsigned>(8, DLayout.getABITypeAlign(Ty).value());
      uint64_t SlotSize = std::max<uint64_t>(8, alignTo(Size, 8));
      Offset = alignTo(Offset, Align);
      Offset += SlotSize;
    }
    MachineFrameInfo &MFI = CurDAG->getMachineFunction().getFrameInfo();
    int FI = MFI.CreateFixedObject(8, (int64_t)Offset, true);
    SDValue TFI = CurDAG->getTargetFrameIndex(FI, MVT::i64);
    SDNode *AddrNode =
        CurDAG->getMachineNode(Wind::P_FRAMEADDR, DL, MVT::i64, TFI);
    SDValue Ops[] = {SDValue(AddrNode, 0), Valist, Chain};
    SDNode *Res = CurDAG->getMachineNode(Wind::W_STORE, DL, MVT::Other, Ops);
    ReplaceUses(SDValue(N, 0), SDValue(Res, 0));
    CurDAG->RemoveDeadNode(N);
    return;
  }
  case ISD::VAEND: {
    ReplaceUses(SDValue(N, 0), N->getOperand(0));
    CurDAG->RemoveDeadNode(N);
    return;
  }
  case ISD::VACOPY: {
    SDValue Chain = N->getOperand(0);
    SDValue Dst = N->getOperand(1);
    SDValue Src = N->getOperand(2);
    SDVTList LoadVTs = CurDAG->getVTList(MVT::i64, MVT::Other);
    SDValue LoadOps[] = {Src, Chain};
    SDNode *Load =
        CurDAG->getMachineNode(Wind::W_LOAD, DL, LoadVTs, LoadOps);
    SDValue StoreOps[] = {SDValue(Load, 0), Dst, SDValue(Load, 1)};
    SDNode *Store =
        CurDAG->getMachineNode(Wind::W_STORE, DL, MVT::Other, StoreOps);
    ReplaceUses(SDValue(N, 0), SDValue(Store, 0));
    CurDAG->RemoveDeadNode(N);
    return;
  }
  case ISD::INLINEASM: {
    // Wind has no inline assembler; accept an empty template (used as a
    // compiler barrier, e.g. by picolibc's memset_s) when it has no output
    // values.  The chain/glue results are bypassed so ordering around the
    // barrier is preserved.
    if (N->getNumOperands() < 2)
      report_fatal_error("Wind: malformed inline asm");
    const auto *AsmSym = dyn_cast<ExternalSymbolSDNode>(N->getOperand(1));
    if (!AsmSym || !AsmSym->getSymbol() || *AsmSym->getSymbol() != '\0')
      report_fatal_error("Wind: non-empty inline asm is not supported");
    if (N->getNumValues() != 2 || N->getValueType(0) != MVT::Other ||
        N->getValueType(1) != MVT::Glue)
      report_fatal_error("Wind: inline asm with outputs is not supported");
    SDValue InChain = N->getOperand(0);
    ReplaceUses(SDValue(N, 0), InChain);
    if (!SDValue(N, 1).use_empty()) {
      unsigned Last = N->getNumOperands();
      if (Last > 0 && N->getOperand(Last - 1).getValueType() == MVT::Glue)
        ReplaceUses(SDValue(N, 1), N->getOperand(Last - 1));
      else
        report_fatal_error("Wind: inline asm glue has unexpected uses");
    }
    CurDAG->RemoveDeadNode(N);
    return;
  }
  case WindISD::RET_GLUE: {
    SDValue Chain = N->getOperand(0);
    SmallVector<SDValue, 8> Regs;
    SDValue Glue;
    unsigned End = N->getNumOperands();
    if (End > 1 && N->getOperand(End - 1).getValueType() == MVT::Glue) {
      Glue = N->getOperand(End - 1);
      --End;
    }
    for (unsigned I = 1; I < End; ++I)
      Regs.push_back(N->getOperand(I));
    SmallVector<SDValue, 10> Ops;
    for (SDValue V : Regs)
      Ops.push_back(V);
    Ops.push_back(Chain);
    if (Glue.getNode())
      Ops.push_back(Glue);
    SDNode *Res = CurDAG->getMachineNode(Wind::W_RET, DL, MVT::Other, Ops);
    ReplaceUses(SDValue(N, 0), SDValue(Res, 0));
    CurDAG->RemoveDeadNode(N);
    return;
  }
  default:
    errs() << "Wind: cannot select node opcode " << Opc << " ("
           << N->getOperationName(CurDAG) << ")\n";
    report_fatal_error("Wind: cannot select node");
  }
}

FunctionPass *llvm::createWindISelDag(WindTargetMachine &TM,
                                      CodeGenOptLevel OptLevel) {
  return new WindDAGToDAGISel(TM, OptLevel);
}
