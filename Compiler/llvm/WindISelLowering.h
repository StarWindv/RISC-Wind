#ifndef LLVM_LIB_TARGET_WIND_WINDISELLOWERING_H
#define LLVM_LIB_TARGET_WIND_WINDISELLOWERING_H

#include "llvm/CodeGen/CallingConvLower.h"
#include "llvm/CodeGen/TargetLowering.h"

namespace llvm {
class WindSubtarget;
class WindTargetMachine;

namespace WindISD {
enum NodeType : unsigned {
  FIRST_NUMBER = ISD::BUILTIN_OP_END,
  CALL,
  RET_GLUE,
  SETCC,
  SELECT,
  SEXT,
  ZEXT,
  ADDR,
};
} // namespace WindISD

class WindTargetLowering : public TargetLowering {
  const WindTargetMachine &TM;
  const WindSubtarget &Subtarget;

public:
  WindTargetLowering(const WindTargetMachine &TM, const WindSubtarget &STI);

  const char *getTargetNodeName(unsigned Opcode) const override;
  LegalizeAction getCustomOperationAction(SDNode &Op) const override {
    if (Op.getOpcode() >= WindISD::FIRST_NUMBER)
      return Legal;
    return TargetLowering::getCustomOperationAction(Op);
  }
  EVT getSetCCResultType(const DataLayout &DL, LLVMContext &Context,
                         EVT VT) const override;

  std::pair<unsigned, const TargetRegisterClass *>
  getRegForInlineAsmConstraint(const TargetRegisterInfo *TRI,
                               StringRef Constraint, MVT VT) const override;

  SDValue LowerOperation(SDValue Op, SelectionDAG &DAG) const override;

  bool CanLowerReturn(CallingConv::ID CallConv, MachineFunction &MF,
                      bool isVarArg,
                      const SmallVectorImpl<ISD::OutputArg> &Outs,
                      LLVMContext &Context) const override;

  SDValue LowerFormalArguments(
      SDValue Chain, CallingConv::ID CallConv, bool isVarArg,
      const SmallVectorImpl<ISD::InputArg> &Ins, const SDLoc &dl,
      SelectionDAG &DAG, SmallVectorImpl<SDValue> &InVals) const override;

  SDValue LowerCall(CallLoweringInfo &CLI,
                    SmallVectorImpl<SDValue> &InVals) const override;

  SDValue LowerReturn(SDValue Chain, CallingConv::ID CallConv, bool isVarArg,
                      const SmallVectorImpl<ISD::OutputArg> &Outs,
                      const SmallVectorImpl<SDValue> &OutVals, const SDLoc &dl,
                      SelectionDAG &DAG) const override;

private:
  SDValue LowerCallResult(SDValue Chain, SDValue InGlue,
                          CallingConv::ID CallConv, bool isVarArg,
                          const SmallVectorImpl<ISD::InputArg> &Ins,
                          const SDLoc &dl, SelectionDAG &DAG,
                          SmallVectorImpl<SDValue> &InVals) const;
  SDValue LowerLibCall(SDValue Op, SelectionDAG &DAG,
                       RTLIB::Libcall LC) const;
  SDValue LowerCTLZ(SDValue Op, SelectionDAG &DAG, bool IsZeroUndef) const;
  SDValue LowerCTTZ(SDValue Op, SelectionDAG &DAG, bool IsZeroUndef) const;
  SDValue LowerCTPOP(SDValue Op, SelectionDAG &DAG) const;
  SDValue LowerBSWAP(SDValue Op, SelectionDAG &DAG) const;
  SDValue LowerRotate(SDValue Op, SelectionDAG &DAG, bool IsRight) const;
  SDValue LowerFunnelShift(SDValue Op, SelectionDAG &DAG, bool IsLeft) const;
};

} // namespace llvm

#endif
