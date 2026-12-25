#include "WindISelLowering.h"
#include "WindISelDAGToDAG.h"
#include "WindMCTargetDesc.h"
#include "WindSubtarget.h"
#include "WindTargetMachine.h"

#include "llvm/CodeGen/MachineFunction.h"
#include "llvm/CodeGen/MachineFrameInfo.h"
#include "llvm/CodeGen/SelectionDAG.h"
#include "llvm/IR/Function.h"
#include "llvm/Support/ErrorHandling.h"
#include "llvm/Support/MathExtras.h"
#include "llvm/Support/raw_ostream.h"

#include <algorithm>

using namespace llvm;

static unsigned windArgAlignment(EVT ArgVT, const ISD::ArgFlagsTy &Flags) {
  uint64_t Align = std::max<uint64_t>(8, Flags.getNonZeroOrigAlign().value());
  if (ArgVT.isSimple()) {
    uint64_t Size = ArgVT.getStoreSize().getFixedValue();
    if (Size > Align)
      Align = Size;
  }
  return (unsigned)Align;
}

static bool CC_Wind(unsigned ValNo, MVT ValVT, MVT LocVT,
                    CCValAssign::LocInfo LocInfo, ISD::ArgFlagsTy ArgFlags,
                    CCState &State) {
  if (ArgFlags.isByVal())
    return true;
  if (ValVT.getSizeInBits() < 64) {
    LocVT = MVT::i64;
    LocInfo = CCValAssign::ZExt;
  }
  static const MCPhysReg ArgRegs[] = {Wind::NR1, Wind::NR2, Wind::NR3,
                                      Wind::NR4, Wind::NR5, Wind::NR6};
  unsigned First = State.getFirstUnallocated(ArgRegs);
  if (First < 6) {
    MCPhysReg Reg = ArgRegs[First];
    State.AllocateReg(Reg);
    State.addLoc(CCValAssign::getReg(ValNo, ValVT, Reg, LocVT, LocInfo));
    return false;
  }
  unsigned Size = LocVT.getStoreSize();
  int64_t Offset = State.AllocateStack(Size, Align(Size));
  State.addLoc(CCValAssign::getMem(ValNo, ValVT, Offset, LocVT, LocInfo));
  return false;
}

WindTargetLowering::WindTargetLowering(const WindTargetMachine &TM,
                                       const WindSubtarget &STI)
    : TargetLowering(TM), TM(TM), Subtarget(STI) {
  addRegisterClass(MVT::i64, &Wind::GPRRegClass);
  computeRegisterProperties(Subtarget.getRegisterInfo());

  setBooleanContents(ZeroOrOneBooleanContent);
  setBooleanVectorContents(ZeroOrOneBooleanContent);
  setStackPointerRegisterToSaveRestore(Wind::TPR);
  setSupportsUnalignedAtomics(true);

  setOperationAction(ISD::MUL, MVT::i64, Custom);
  setOperationAction(ISD::SDIV, MVT::i64, Custom);
  setOperationAction(ISD::UDIV, MVT::i64, Custom);
  setOperationAction(ISD::SREM, MVT::i64, Custom);
  setOperationAction(ISD::UREM, MVT::i64, Custom);
  // These high-multiply/divrem nodes are not selectable; keep generic
  // division-by-constant combine from introducing them instead of the
  // runtime libcalls above.
  setOperationAction(ISD::MULHU, MVT::i64, Expand);
  setOperationAction(ISD::MULHS, MVT::i64, Expand);
  setOperationAction(ISD::UMUL_LOHI, MVT::i64, Expand);
  setOperationAction(ISD::SMUL_LOHI, MVT::i64, Expand);
  setOperationAction(ISD::UDIVREM, MVT::i64, Expand);
  setOperationAction(ISD::SDIVREM, MVT::i64, Expand);
  setOperationAction(ISD::SRA, MVT::i64, Custom);
  setOperationAction(ISD::SETCC, MVT::i64, Custom);
  setOperationAction(ISD::SELECT, MVT::i64, Custom);
  setOperationAction(ISD::SELECT_CC, MVT::i64, Custom);
  setOperationAction(ISD::BR_CC, MVT::i64, Custom);
  setOperationAction(ISD::SIGN_EXTEND_INREG, MVT::i64, Custom);
  setOperationAction(ISD::CTPOP, MVT::i64, Custom);
  setOperationAction(ISD::CTLZ, MVT::i64, Custom);
  setOperationAction(ISD::CTLZ_ZERO_UNDEF, MVT::i64, Custom);
  setOperationAction(ISD::CTTZ, MVT::i64, Custom);
  setOperationAction(ISD::CTTZ_ZERO_UNDEF, MVT::i64, Custom);
  setOperationAction(ISD::BSWAP, MVT::i64, Custom);
  setOperationAction(ISD::ROTL, MVT::i64, Custom);
  setOperationAction(ISD::ROTR, MVT::i64, Custom);
  setOperationAction(ISD::FSHL, MVT::i64, Custom);
  setOperationAction(ISD::FSHR, MVT::i64, Custom);
  setOperationAction(ISD::GlobalAddress, MVT::i64, Custom);
  setOperationAction(ISD::BlockAddress, MVT::i64, Custom);

  setLibcallName(RTLIB::MUL_I64, "__wind_rt_mul64");
  setLibcallName(RTLIB::SDIV_I64, "__wind_rt_sdiv64");
  setLibcallName(RTLIB::UDIV_I64, "__wind_rt_udiv64");
  setLibcallName(RTLIB::SREM_I64, "__wind_rt_smod64");
  setLibcallName(RTLIB::UREM_I64, "__wind_rt_umod64");
  setLibcallName(RTLIB::SRA_I64, "__wind_rt_ashr64");

  setMinFunctionAlignment(Align(8));
  setMinimumJumpTableEntries(UINT_MAX);
}

const char *WindTargetLowering::getTargetNodeName(unsigned Opcode) const {
  switch (Opcode) {
  case WindISD::CALL:
    return "WindISD::CALL";
  case WindISD::RET_GLUE:
    return "WindISD::RET_GLUE";
  case WindISD::SETCC:
    return "WindISD::SETCC";
  case WindISD::SELECT:
    return "WindISD::SELECT";
  case WindISD::SEXT:
    return "WindISD::SEXT";
  case WindISD::ZEXT:
    return "WindISD::ZEXT";
  case WindISD::ADDR:
    return "WindISD::ADDR";
  default:
    return nullptr;
  }
}

EVT WindTargetLowering::getSetCCResultType(const DataLayout &, LLVMContext &,
                                           EVT) const {
  return MVT::i64;
}

std::pair<unsigned, const TargetRegisterClass *>
WindTargetLowering::getRegForInlineAsmConstraint(
    const TargetRegisterInfo *TRI, StringRef Constraint, MVT VT) const {
  if (Constraint == "r" || Constraint == "g")
    return {0, &Wind::GPRRegClass};
  return std::make_pair(0U, (const TargetRegisterClass *)nullptr);
}

SDValue WindTargetLowering::LowerLibCall(SDValue Op, SelectionDAG &DAG,
                                         RTLIB::Libcall LC) const {
  SDLoc DL(Op);
  EVT VT = Op.getValueType();
  Type *Ty = VT.getTypeForEVT(*DAG.getContext());
  TargetLowering::ArgListTy Args;
  for (SDValue V : Op->op_values()) {
    TargetLowering::ArgListEntry Entry;
    Entry.Node = V;
    Entry.Ty = V.getValueType().getTypeForEVT(*DAG.getContext());
    Entry.IsSExt = false;
    Entry.IsZExt = false;
    Args.push_back(Entry);
  }
  const char *Name = getLibcallName(LC);
  if (!Name)
    report_fatal_error("Wind: missing libcall");
  SDValue Callee =
      DAG.getExternalSymbol(Name, getPointerTy(DAG.getDataLayout()));
  TargetLowering::CallLoweringInfo CLI(DAG);
  CLI.setDebugLoc(DL)
      .setChain(DAG.getEntryNode())
      .setLibCallee(getLibcallCallingConv(LC), Ty, Callee, std::move(Args));
  std::pair<SDValue, SDValue> CallInfo = LowerCallTo(CLI);
  return CallInfo.first;
}

// The generic SelectionDAG expansion of bit-counting nodes relies on
// ConstantPool and floating-point nodes that Wind does not support.  Build
// straight-line integer DAGs instead; all operations used here lower to Wind
// instructions.
SDValue WindTargetLowering::LowerCTLZ(SDValue Op, SelectionDAG &DAG,
                                       bool IsZeroUndef) const {
  SDLoc DL(Op);
  EVT VT = Op.getValueType();
  SDValue Orig = Op.getOperand(0);
  SDValue X = Orig;
  SDValue N = DAG.getConstant(0, DL, VT);
  const uint64_t Masks[] = {0xFFFFFFFF00000000ULL, 0xFFFF000000000000ULL,
                            0xFF00000000000000ULL, 0xF000000000000000ULL,
                            0xC000000000000000ULL, 0x8000000000000000ULL};
  const unsigned Shifts[] = {32, 16, 8, 4, 2, 1};
  for (unsigned I = 0; I < 6; ++I) {
    SDValue Mask = DAG.getConstant(Masks[I], DL, VT);
    SDValue And = DAG.getNode(ISD::AND, DL, VT, X, Mask);
    SDValue Zero = DAG.getConstant(0, DL, VT);
    SDValue IsZero = DAG.getSetCC(DL, MVT::i64, And, Zero, ISD::SETEQ);
    SDValue ShiftAmt = DAG.getConstant(Shifts[I], DL, VT);
    SDValue Shifted = DAG.getNode(ISD::SHL, DL, VT, X, ShiftAmt);
    X = DAG.getSelect(DL, VT, IsZero, Shifted, X);
    SDValue NewN = DAG.getNode(ISD::ADD, DL, VT, N, ShiftAmt);
    N = DAG.getSelect(DL, VT, IsZero, NewN, N);
  }
  if (!IsZeroUndef) {
    SDValue Zero = DAG.getConstant(0, DL, VT);
    SDValue IsZero = DAG.getSetCC(DL, MVT::i64, Orig, Zero, ISD::SETEQ);
    SDValue Width = DAG.getConstant(VT.getSizeInBits(), DL, VT);
    N = DAG.getSelect(DL, VT, IsZero, Width, N);
  }
  return N;
}

SDValue WindTargetLowering::LowerCTTZ(SDValue Op, SelectionDAG &DAG,
                                       bool IsZeroUndef) const {
  SDLoc DL(Op);
  EVT VT = Op.getValueType();
  SDValue Orig = Op.getOperand(0);
  SDValue X = Orig;
  SDValue N = DAG.getConstant(0, DL, VT);
  const uint64_t Masks[] = {0x00000000FFFFFFFFULL, 0x000000000000FFFFULL,
                            0x00000000000000FFULL, 0x000000000000000FULL,
                            0x0000000000000003ULL, 0x0000000000000001ULL};
  const unsigned Shifts[] = {32, 16, 8, 4, 2, 1};
  for (unsigned I = 0; I < 6; ++I) {
    SDValue Mask = DAG.getConstant(Masks[I], DL, VT);
    SDValue And = DAG.getNode(ISD::AND, DL, VT, X, Mask);
    SDValue Zero = DAG.getConstant(0, DL, VT);
    SDValue IsZero = DAG.getSetCC(DL, MVT::i64, And, Zero, ISD::SETEQ);
    SDValue ShiftAmt = DAG.getConstant(Shifts[I], DL, VT);
    SDValue Shifted = DAG.getNode(ISD::SRL, DL, VT, X, ShiftAmt);
    X = DAG.getSelect(DL, VT, IsZero, Shifted, X);
    SDValue NewN = DAG.getNode(ISD::ADD, DL, VT, N, ShiftAmt);
    N = DAG.getSelect(DL, VT, IsZero, NewN, N);
  }
  if (!IsZeroUndef) {
    SDValue Zero = DAG.getConstant(0, DL, VT);
    SDValue IsZero = DAG.getSetCC(DL, MVT::i64, Orig, Zero, ISD::SETEQ);
    SDValue Width = DAG.getConstant(VT.getSizeInBits(), DL, VT);
    N = DAG.getSelect(DL, VT, IsZero, Width, N);
  }
  return N;
}

SDValue WindTargetLowering::LowerCTPOP(SDValue Op, SelectionDAG &DAG) const {
  SDLoc DL(Op);
  EVT VT = Op.getValueType();
  SDValue X = Op.getOperand(0);
  auto shr = [&](SDValue V, unsigned Amt) {
    return DAG.getNode(ISD::SRL, DL, VT, V, DAG.getConstant(Amt, DL, VT));
  };
  auto mask = [&](SDValue V, uint64_t M) {
    return DAG.getNode(ISD::AND, DL, VT, V, DAG.getConstant(M, DL, VT));
  };
  // SWAR population count.
  SDValue T = mask(shr(X, 1), 0x5555555555555555ULL);
  X = DAG.getNode(ISD::SUB, DL, VT, X, T);
  T = mask(shr(X, 2), 0x3333333333333333ULL);
  X = DAG.getNode(ISD::ADD, DL, VT, mask(X, 0x3333333333333333ULL), T);
  X = mask(DAG.getNode(ISD::ADD, DL, VT, X, shr(X, 4)),
           0x0F0F0F0F0F0F0F0FULL);
  X = DAG.getNode(ISD::ADD, DL, VT, X, shr(X, 8));
  X = DAG.getNode(ISD::ADD, DL, VT, X, shr(X, 16));
  X = DAG.getNode(ISD::ADD, DL, VT, X, shr(X, 32));
  return mask(X, 0x000000000000007FULL);
}

SDValue WindTargetLowering::LowerBSWAP(SDValue Op, SelectionDAG &DAG) const {
  SDLoc DL(Op);
  EVT VT = Op.getValueType();
  SDValue X = Op.getOperand(0);
  auto shr = [&](SDValue V, unsigned Amt) {
    return DAG.getNode(ISD::SRL, DL, VT, V, DAG.getConstant(Amt, DL, VT));
  };
  auto shl = [&](SDValue V, unsigned Amt) {
    return DAG.getNode(ISD::SHL, DL, VT, V, DAG.getConstant(Amt, DL, VT));
  };
  auto mask = [&](SDValue V, uint64_t M) {
    return DAG.getNode(ISD::AND, DL, VT, V, DAG.getConstant(M, DL, VT));
  };
  auto swap = [&](SDValue V, uint64_t M, unsigned Shift) {
    SDValue Lo = shl(mask(V, M), Shift);
    SDValue Hi = mask(shr(V, Shift), M);
    return DAG.getNode(ISD::OR, DL, VT, Lo, Hi);
  };
  X = swap(X, 0x00FF00FF00FF00FFULL, 8);
  X = swap(X, 0x0000FFFF0000FFFFULL, 16);
  X = swap(X, 0x00000000FFFFFFFFULL, 32);
  return X;
}

SDValue WindTargetLowering::LowerRotate(SDValue Op, SelectionDAG &DAG,
                                         bool IsRight) const {
  SDLoc DL(Op);
  EVT VT = Op.getValueType();
  unsigned Bits = VT.getSizeInBits();
  SDValue X = Op.getOperand(0);
  SDValue Amt = DAG.getNode(ISD::AND, DL, VT, Op.getOperand(1),
                            DAG.getConstant(Bits - 1, DL, VT));
  SDValue Inv = DAG.getNode(ISD::AND, DL, VT,
                            DAG.getNode(ISD::SUB, DL, VT,
                                        DAG.getConstant(Bits, DL, VT), Amt),
                            DAG.getConstant(Bits - 1, DL, VT));
  SDValue Left = DAG.getNode(ISD::SHL, DL, VT, X, Amt);
  SDValue Right = DAG.getNode(ISD::SRL, DL, VT, X, Inv);
  if (IsRight) {
    Left = DAG.getNode(ISD::SRL, DL, VT, X, Amt);
    Right = DAG.getNode(ISD::SHL, DL, VT, X, Inv);
  }
  return DAG.getNode(ISD::OR, DL, VT, Left, Right);
}

SDValue WindTargetLowering::LowerFunnelShift(SDValue Op, SelectionDAG &DAG,
                                             bool IsLeft) const {
  SDLoc DL(Op);
  EVT VT = Op.getValueType();
  unsigned Bits = VT.getSizeInBits();
  SDValue A = Op.getOperand(0);
  SDValue B = Op.getOperand(1);
  SDValue Amt = DAG.getNode(ISD::AND, DL, VT, Op.getOperand(2),
                            DAG.getConstant(Bits - 1, DL, VT));
  SDValue Inv = DAG.getNode(ISD::AND, DL, VT,
                            DAG.getNode(ISD::SUB, DL, VT,
                                        DAG.getConstant(Bits, DL, VT), Amt),
                            DAG.getConstant(Bits - 1, DL, VT));
  SDValue Left = DAG.getNode(ISD::SHL, DL, VT, A, Amt);
  SDValue Right = DAG.getNode(ISD::SRL, DL, VT, B, Inv);
  if (!IsLeft) {
    // fshr(X, Y, Z) = (X << (BW - Z)) | (Y >> Z)
    Left = DAG.getNode(ISD::SHL, DL, VT, A, Inv);
    Right = DAG.getNode(ISD::SRL, DL, VT, B, Amt);
  }
  return DAG.getNode(ISD::OR, DL, VT, Left, Right);
}

SDValue WindTargetLowering::LowerOperation(SDValue Op, SelectionDAG &DAG) const {
  SDLoc DL(Op);
  switch (Op.getOpcode()) {
  default:
    errs() << "Wind: cannot custom lower opcode " << Op.getOpcode() << " "
           << Op.getNode()->getOperationName(&DAG) << " vt="
           << Op.getValueType() << "\n";
    report_fatal_error("Wind: cannot custom lower this operation");
  case ISD::MUL:
    return LowerLibCall(Op, DAG, RTLIB::MUL_I64);
  case ISD::SDIV:
    return LowerLibCall(Op, DAG, RTLIB::SDIV_I64);
  case ISD::UDIV:
    return LowerLibCall(Op, DAG, RTLIB::UDIV_I64);
  case ISD::SREM:
    return LowerLibCall(Op, DAG, RTLIB::SREM_I64);
  case ISD::UREM:
    return LowerLibCall(Op, DAG, RTLIB::UREM_I64);
  case ISD::SRA:
    return LowerLibCall(Op, DAG, RTLIB::SRA_I64);
  case ISD::SETCC: {
    ISD::CondCode CC = cast<CondCodeSDNode>(Op.getOperand(2))->get();
    SDValue Ops[] = {Op.getOperand(0), Op.getOperand(1),
                     DAG.getTargetConstant((int64_t)CC, DL, MVT::i64)};
    return DAG.getNode(WindISD::SETCC, DL, Op.getValueType(), Ops);
  }
  case ISD::SELECT: {
    SDValue Ops[] = {Op.getOperand(0), Op.getOperand(1), Op.getOperand(2)};
    return DAG.getNode(WindISD::SELECT, DL, Op.getValueType(), Ops);
  }
  case ISD::SELECT_CC: {
    ISD::CondCode CC = cast<CondCodeSDNode>(Op.getOperand(4))->get();
    SDValue CmpOps[] = {Op.getOperand(0), Op.getOperand(1),
                        DAG.getTargetConstant((int64_t)CC, DL, MVT::i64)};
    SDValue Cmp = DAG.getNode(WindISD::SETCC, DL, MVT::i64, CmpOps);
    SDValue SelOps[] = {Cmp, Op.getOperand(2), Op.getOperand(3)};
    return DAG.getNode(WindISD::SELECT, DL, Op.getValueType(), SelOps);
  }
  case ISD::BR_CC: {
    SDValue Chain = Op.getOperand(0);
    ISD::CondCode CC = cast<CondCodeSDNode>(Op.getOperand(1))->get();
    SDValue LHS = Op.getOperand(2);
    SDValue RHS = Op.getOperand(3);
    SDValue Dest = Op.getOperand(4);
    SDValue CmpOps[] = {LHS, RHS,
                        DAG.getTargetConstant((int64_t)CC, DL, MVT::i64)};
    SDValue Cmp = DAG.getNode(WindISD::SETCC, DL, MVT::i64, CmpOps);
    return DAG.getNode(ISD::BRCOND, DL, MVT::Other, Chain, Cmp, Dest);
  }
  case ISD::SIGN_EXTEND_INREG: {
    EVT Inner = cast<VTSDNode>(Op.getOperand(1))->getVT();
    unsigned Width = Inner.getSizeInBits();
    SDValue Ops[] = {Op.getOperand(0),
                     DAG.getTargetConstant(Width, DL, MVT::i64)};
    return DAG.getNode(WindISD::SEXT, DL, Op.getValueType(), Ops);
  }
  case ISD::CTLZ:
    return LowerCTLZ(Op, DAG, /*IsZeroUndef=*/false);
  case ISD::CTLZ_ZERO_UNDEF:
    return LowerCTLZ(Op, DAG, /*IsZeroUndef=*/true);
  case ISD::CTTZ:
    return LowerCTTZ(Op, DAG, /*IsZeroUndef=*/false);
  case ISD::CTTZ_ZERO_UNDEF:
    return LowerCTTZ(Op, DAG, /*IsZeroUndef=*/true);
  case ISD::CTPOP:
    return LowerCTPOP(Op, DAG);
  case ISD::BSWAP:
    return LowerBSWAP(Op, DAG);
  case ISD::ROTL:
    return LowerRotate(Op, DAG, /*IsRight=*/false);
  case ISD::ROTR:
    return LowerRotate(Op, DAG, /*IsRight=*/true);
  case ISD::FSHL:
    return LowerFunnelShift(Op, DAG, /*IsLeft=*/true);
  case ISD::FSHR:
    return LowerFunnelShift(Op, DAG, /*IsLeft=*/false);
  case ISD::SIGN_EXTEND:
  case ISD::ZERO_EXTEND:
  case ISD::ANY_EXTEND: {
    unsigned N = Op.getOperand(0).getValueType().getSizeInBits();
    SDValue Width = DAG.getTargetConstant(N, DL, MVT::i64);
    if (Op.getOpcode() == ISD::SIGN_EXTEND) {
      SDValue Ops[] = {Op.getOperand(0), Width};
      return DAG.getNode(WindISD::SEXT, DL, Op.getValueType(), Ops);
    }
    if (Op.getOpcode() == ISD::ZERO_EXTEND) {
      SDValue Ops[] = {Op.getOperand(0), Width};
      return DAG.getNode(WindISD::ZEXT, DL, Op.getValueType(), Ops);
    }
    return Op.getOperand(0);
  }
  case ISD::TRUNCATE: {
    return Op.getOperand(0);
  }
  case ISD::GlobalAddress: {
    const GlobalAddressSDNode *GA = cast<GlobalAddressSDNode>(Op);
    SDValue Sym = DAG.getTargetGlobalAddress(
        GA->getGlobal(), DL, Op.getValueType(), GA->getOffset());
    return DAG.getNode(WindISD::ADDR, DL, Op.getValueType(), Sym);
  }
  case ISD::BlockAddress: {
    const BlockAddressSDNode *BA = cast<BlockAddressSDNode>(Op);
    SDValue Sym = DAG.getTargetBlockAddress(BA->getBlockAddress(),
                                            Op.getValueType(),
                                            BA->getOffset());
    return DAG.getNode(WindISD::ADDR, DL, Op.getValueType(), Sym);
  }
  }
}

bool WindTargetLowering::CanLowerReturn(
    CallingConv::ID CallConv, MachineFunction &MF, bool isVarArg,
    const SmallVectorImpl<ISD::OutputArg> &Outs, LLVMContext &Context) const {
  if (Outs.size() > 1)
    return false;
  SmallVector<CCValAssign, 4> RVLocs;
  CCState CCInfo(CallConv, isVarArg, MF, RVLocs, Context);
  return CCInfo.CheckReturn(Outs, CC_Wind);
}

SDValue WindTargetLowering::LowerFormalArguments(
    SDValue Chain, CallingConv::ID CallConv, bool isVarArg,
    const SmallVectorImpl<ISD::InputArg> &Ins, const SDLoc &dl,
    SelectionDAG &DAG, SmallVectorImpl<SDValue> &InVals) const {
  MachineFunction &MF = DAG.getMachineFunction();
  if (isVarArg) {
    MachineFrameInfo &MFI = MF.getFrameInfo();
    SmallVector<unsigned, 8> OrigAligns;
    for (unsigned I = 0; I < Ins.size(); ++I) {
      if (!Ins[I].isOrigArg())
        continue;
      unsigned Orig = Ins[I].getOrigArgIndex();
      if (OrigAligns.size() <= Orig)
        OrigAligns.resize(Orig + 1, 8);
      OrigAligns[Orig] = std::max(
          OrigAligns[Orig], windArgAlignment(Ins[I].ArgVT, Ins[I].Flags));
    }
    unsigned CurBytes = 0;
    unsigned LastOrig = UINT32_MAX;
    for (unsigned I = 0; I < Ins.size(); ++I) {
      if (Ins[I].isOrigArg()) {
        unsigned Orig = Ins[I].getOrigArgIndex();
        if (Orig != LastOrig) {
          CurBytes = (unsigned)alignTo((uint64_t)CurBytes, OrigAligns[Orig]);
          LastOrig = Orig;
        }
      }
      EVT ValVT = Ins[I].ArgVT;
      if (ValVT.isSimple() && ValVT.getSimpleVT().getSizeInBits() < 64)
        ValVT = MVT::i64;
      int FI = MFI.CreateFixedObject(8, (int64_t)CurBytes, true);
      SDValue FIN = DAG.getFrameIndex(FI, getPointerTy(DAG.getDataLayout()));
      SDValue Load = DAG.getLoad(MVT::i64, dl, Chain, FIN,
                                 MachinePointerInfo::getFixedStack(MF, FI),
                                 Align(8));
      Chain = Load.getValue(1);
      SDValue Val = Load;
      EVT OrigVT = Ins[I].ArgVT;
      if (OrigVT != MVT::i64)
        Val = DAG.getNode(ISD::TRUNCATE, dl, OrigVT.getSimpleVT(), Val);
      InVals.push_back(Val);
      CurBytes += 8;
    }
    return Chain;
  }
  SmallVector<CCValAssign, 16> ArgLocs;
  CCState CCInfo(CallConv, isVarArg, MF, ArgLocs, *DAG.getContext());
  CCInfo.AnalyzeFormalArguments(Ins, CC_Wind);

  for (CCValAssign &VA : ArgLocs) {
    if (VA.isRegLoc()) {
      Register Reg = MF.addLiveIn(VA.getLocReg(), &Wind::GPRRegClass);
      SDValue Copy = DAG.getCopyFromReg(Chain, dl, Reg, VA.getLocVT());
      Chain = Copy.getValue(1);
      SDValue Val = Copy;
      if (VA.getValVT() != VA.getLocVT())
        Val = DAG.getNode(ISD::TRUNCATE, dl, VA.getValVT(), Val);
      InVals.push_back(Val);
    } else {
      MachineFrameInfo &MFI = MF.getFrameInfo();
      int FI = MFI.CreateFixedObject(8, VA.getLocMemOffset(), true);
      SDValue FIN = DAG.getFrameIndex(FI, getPointerTy(DAG.getDataLayout()));
      SDValue Load = DAG.getLoad(VA.getLocVT(), dl, Chain, FIN,
                                 MachinePointerInfo::getFixedStack(MF, FI),
                                 Align(8));
      Chain = Load.getValue(1);
      SDValue Val = Load;
      if (VA.getValVT() != VA.getLocVT())
        Val = DAG.getNode(ISD::TRUNCATE, dl, VA.getValVT(), Val);
      InVals.push_back(Val);
    }
  }
  return Chain;
}

SDValue WindTargetLowering::LowerCall(CallLoweringInfo &CLI,
                                      SmallVectorImpl<SDValue> &InVals) const {
  SelectionDAG &DAG = CLI.DAG;
  SDLoc DL = CLI.DL;
  SDValue Chain = CLI.Chain;
  SDValue Callee = CLI.Callee;
  CallingConv::ID CallConv = CLI.CallConv;
  bool IsVarArg = CLI.IsVarArg;
  CLI.IsTailCall = false;

  MachineFunction &MF = DAG.getMachineFunction();
  SmallVector<CCValAssign, 16> ArgLocs;
  CCState CCInfo(CallConv, IsVarArg, MF, ArgLocs, *DAG.getContext());
  CCInfo.AnalyzeCallOperands(CLI.Outs, CC_Wind);

  if (const GlobalAddressSDNode *G = dyn_cast<GlobalAddressSDNode>(Callee)) {
    Callee = DAG.getTargetGlobalAddress(G->getGlobal(), DL,
                                        getPointerTy(DAG.getDataLayout()),
                                        G->getOffset());
  } else if (const ExternalSymbolSDNode *ES =
                 dyn_cast<ExternalSymbolSDNode>(Callee)) {
    Callee = DAG.getTargetExternalSymbol(ES->getSymbol(),
                                         getPointerTy(DAG.getDataLayout()));
  }

  SDValue InGlue;
  SmallVector<std::pair<MCPhysReg, SDValue>, 8> RegsToPass;
  SmallVector<std::pair<SDValue, int64_t>, 4> StackArgs;
  unsigned StackSlots = 0;
  SmallVector<unsigned, 8> OutOrigAligns;
  if (IsVarArg) {
    for (const ISD::OutputArg &OA : CLI.Outs) {
      if (OA.OrigArgIndex == UINT32_MAX)
        continue;
      if (OutOrigAligns.size() <= OA.OrigArgIndex)
        OutOrigAligns.resize(OA.OrigArgIndex + 1, 8);
      OutOrigAligns[OA.OrigArgIndex] = std::max(
          OutOrigAligns[OA.OrigArgIndex],
          windArgAlignment(OA.ArgVT, OA.Flags));
    }
  }
  unsigned LastOrig = UINT32_MAX;
  for (unsigned I = 0; I < ArgLocs.size(); ++I) {
    CCValAssign &VA = ArgLocs[I];
    SDValue Arg = CLI.OutVals[I];
    if (VA.getValVT() != VA.getLocVT()) {
      if (VA.getValVT().getSizeInBits() < VA.getLocVT().getSizeInBits())
        Arg = DAG.getNode(ISD::ZERO_EXTEND, DL, VA.getLocVT(), Arg);
      else
        Arg = DAG.getNode(ISD::TRUNCATE, DL, VA.getLocVT(), Arg);
    }
    if (IsVarArg) {
      unsigned Orig = CLI.Outs[I].OrigArgIndex;
      if (Orig != UINT32_MAX && Orig != LastOrig) {
        unsigned Align = Orig < OutOrigAligns.size() ? OutOrigAligns[Orig] : 8;
        unsigned CurBytes = StackSlots * 8;
        unsigned Aligned = (unsigned)alignTo((uint64_t)CurBytes, Align);
        while (CurBytes < Aligned) {
          StackArgs.push_back(std::make_pair(
              DAG.getConstant(0, DL, MVT::i64), (int64_t)StackSlots * 8));
          StackSlots++;
          CurBytes += 8;
        }
        LastOrig = Orig;
      }
      StackArgs.push_back(std::make_pair(Arg, (int64_t)StackSlots * 8));
      StackSlots++;
    } else if (VA.isRegLoc()) {
      RegsToPass.push_back(std::make_pair((MCPhysReg)VA.getLocReg(), Arg));
    } else if (VA.isMemLoc()) {
      StackArgs.push_back(std::make_pair(Arg, VA.getLocMemOffset()));
      StackSlots++;
    } else {
      report_fatal_error("Wind: unsupported argument location");
    }
  }

  for (auto &Reg : RegsToPass) {
    Chain = DAG.getCopyToReg(Chain, DL, Reg.first, Reg.second, InGlue);
    InGlue = Chain.getValue(1);
  }

  const TargetRegisterInfo *TRI = Subtarget.getRegisterInfo();
  const uint32_t *Mask = TRI->getCallPreservedMask(MF, CallConv);
  SmallVector<SDValue, 8> Ops;
  Ops.push_back(Chain);
  Ops.push_back(Callee);
  Ops.push_back(DAG.getTargetConstant((int64_t)StackArgs.size(), DL, MVT::i64));
  for (auto &SA : StackArgs)
    Ops.push_back(SA.first);
  for (auto &Reg : RegsToPass)
    Ops.push_back(DAG.getRegister(Reg.first, Reg.second.getValueType()));
  Ops.push_back(DAG.getRegisterMask(Mask));
  if (InGlue.getNode())
    Ops.push_back(InGlue);

  SDVTList NodeTys = DAG.getVTList(MVT::Other, MVT::Glue);
  SDValue CallNode = DAG.getNode(WindISD::CALL, DL, NodeTys, Ops);
  SDValue OutChain = CallNode.getValue(0);
  SDValue OutGlue = CallNode.getValue(1);
  // Keep the glue on the return-value CopyFromReg even with stack arguments so
  // it cannot be scheduled after a later call that clobbers NR1.
  return LowerCallResult(OutChain, OutGlue, CallConv, IsVarArg, CLI.Ins, DL,
                         DAG, InVals);
}

SDValue WindTargetLowering::LowerCallResult(
    SDValue Chain, SDValue InGlue, CallingConv::ID CallConv, bool isVarArg,
    const SmallVectorImpl<ISD::InputArg> &Ins, const SDLoc &dl,
    SelectionDAG &DAG, SmallVectorImpl<SDValue> &InVals) const {
  if (Ins.empty())
    return Chain;
  MachineFunction &MF = DAG.getMachineFunction();
  SmallVector<CCValAssign, 16> RVLocs;
  CCState CCInfo(CallConv, isVarArg, MF, RVLocs, *DAG.getContext());
  CCInfo.AnalyzeCallResult(Ins, CC_Wind);
  for (CCValAssign &VA : RVLocs) {
    if (!VA.isRegLoc())
      report_fatal_error("Wind: stack return values unsupported");
    SDValue Copy =
        DAG.getCopyFromReg(Chain, dl, VA.getLocReg(), VA.getLocVT(), InGlue);
    Chain = Copy.getValue(1);
    InGlue = Copy.getValue(2);
    SDValue Val = Copy;
    if (VA.getValVT() != VA.getLocVT())
      Val = DAG.getNode(ISD::TRUNCATE, dl, VA.getValVT(), Val);
    InVals.push_back(Val);
  }
  return Chain;
}

SDValue WindTargetLowering::LowerReturn(
    SDValue Chain, CallingConv::ID CallConv, bool isVarArg,
    const SmallVectorImpl<ISD::OutputArg> &Outs,
    const SmallVectorImpl<SDValue> &OutVals, const SDLoc &dl,
    SelectionDAG &DAG) const {
  MachineFunction &MF = DAG.getMachineFunction();
  SmallVector<CCValAssign, 16> RVLocs;
  CCState CCInfo(CallConv, isVarArg, MF, RVLocs, *DAG.getContext());
  CCInfo.AnalyzeReturn(Outs, CC_Wind);

  SDValue Glue;
  SmallVector<SDValue, 4> RetOps(1, Chain);
  for (unsigned I = 0; I < RVLocs.size(); ++I) {
    CCValAssign &VA = RVLocs[I];
    SDValue Val = OutVals[I];
    if (VA.getValVT() != VA.getLocVT())
      Val = DAG.getNode(ISD::ZERO_EXTEND, dl, VA.getLocVT(), Val);
    Chain = DAG.getCopyToReg(Chain, dl, VA.getLocReg(), Val, Glue);
    Glue = Chain.getValue(1);
    RetOps.push_back(DAG.getRegister(VA.getLocReg(), VA.getLocVT()));
  }
  RetOps[0] = Chain;
  if (Glue.getNode())
    RetOps.push_back(Glue);
  return DAG.getNode(WindISD::RET_GLUE, dl, MVT::Other, RetOps);
}
