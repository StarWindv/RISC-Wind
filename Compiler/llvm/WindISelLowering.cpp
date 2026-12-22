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
#include "llvm/Support/raw_ostream.h"

using namespace llvm;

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
  setOperationAction(ISD::SIGN_EXTEND_INREG, MVT::i8, Custom);
  setOperationAction(ISD::SIGN_EXTEND_INREG, MVT::i16, Custom);
  setOperationAction(ISD::SIGN_EXTEND_INREG, MVT::i32, Custom);
  setOperationAction(ISD::CTPOP, MVT::i64, Expand);
  setOperationAction(ISD::CTLZ, MVT::i64, Expand);
  setOperationAction(ISD::CTTZ, MVT::i64, Expand);
  setOperationAction(ISD::BSWAP, MVT::i64, Expand);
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
  for (unsigned I = 0; I < ArgLocs.size(); ++I) {
    CCValAssign &VA = ArgLocs[I];
    SDValue Arg = CLI.OutVals[I];
    if (VA.getValVT() != VA.getLocVT()) {
      if (VA.getValVT().getSizeInBits() < VA.getLocVT().getSizeInBits())
        Arg = DAG.getNode(ISD::ZERO_EXTEND, DL, VA.getLocVT(), Arg);
      else
        Arg = DAG.getNode(ISD::TRUNCATE, DL, VA.getLocVT(), Arg);
    }
    if (VA.isRegLoc()) {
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
  if (!StackArgs.empty())
    OutGlue = SDValue();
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
