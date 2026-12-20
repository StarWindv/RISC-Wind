#ifndef LLVM_LIB_TARGET_WIND_WINDISELDAGTODAG_H
#define LLVM_LIB_TARGET_WIND_WINDISELDAGTODAG_H

#include "llvm/CodeGen/SelectionDAGISel.h"

namespace llvm {
class WindTargetMachine;
class WindSubtarget;

class WindDAGToDAGISel : public SelectionDAGISel {
  const WindSubtarget *Subtarget = nullptr;

public:
  static char ID;
  WindDAGToDAGISel(WindTargetMachine &TM, CodeGenOptLevel OL);
  bool runOnMachineFunction(MachineFunction &MF) override;
  void Select(SDNode *N) override;
  StringRef getPassName() const override { return "Wind DAG->DAG Instruction Selection"; }
};

FunctionPass *createWindISelDag(WindTargetMachine &TM, CodeGenOptLevel OptLevel);

} // namespace llvm

#endif
