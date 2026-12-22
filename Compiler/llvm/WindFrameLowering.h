#ifndef LLVM_LIB_TARGET_WIND_WINDFRAMELOWERING_H
#define LLVM_LIB_TARGET_WIND_WINDFRAMELOWERING_H

#include "llvm/CodeGen/TargetFrameLowering.h"

namespace llvm {
class WindSubtarget;

class WindFrameLowering : public TargetFrameLowering {
  const WindSubtarget &STI;

public:
  explicit WindFrameLowering(const WindSubtarget &STI);

  bool hasFP(const MachineFunction &MF) const override;
  void emitPrologue(MachineFunction &MF, MachineBasicBlock &MBB) const override;
  void emitEpilogue(MachineFunction &MF, MachineBasicBlock &MBB) const override;
  StackOffset getFrameIndexReference(const MachineFunction &MF, int FI,
                                     Register &FrameReg) const override;
};

} // namespace llvm

#endif
