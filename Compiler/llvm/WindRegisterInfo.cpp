#include "WindRegisterInfo.h"
#include "WindFrameLowering.h"
#include "WindSubtarget.h"

#include "llvm/ADT/BitVector.h"
#include "llvm/CodeGen/MachineFrameInfo.h"
#include "llvm/CodeGen/MachineFunction.h"

#define GET_REGINFO_TARGET_DESC
#include "WindGenRegisterInfo.inc"

using namespace llvm;

namespace {
const MCPhysReg WindCalleeSaved[] = {
    Wind::NR8, Wind::NR9, Wind::NRA, Wind::BPR, Wind::LR, 0};
const MCPhysReg WindReserved[] = {Wind::TPR, Wind::LR, Wind::NIP, Wind::FPR, 0};
} // namespace

WindRegisterInfo::WindRegisterInfo()
    : WindGenRegisterInfo(Wind::LR, 0, 0, Wind::NIP) {}

const MCPhysReg *
WindRegisterInfo::getCalleeSavedRegs(const MachineFunction *) const {
  return WindCalleeSaved;
}

// Regmask bits set = preserved across call.
const uint32_t *WindRegisterInfo::getCallPreservedMask(const MachineFunction &,
                                                       CallingConv::ID) const {
  // We need one word for NUM_TARGET_REGS (17).  Keep extra words for safety.
  static const uint32_t Mask[4] = {
      (1u << Wind::BPR) | (1u << Wind::FPR) | (1u << Wind::NRA) |
          (1u << Wind::TPR) | (1u << Wind::NR8) | (1u << Wind::NR9),
      0, 0, 0};
  return Mask;
}

BitVector WindRegisterInfo::getReservedRegs(const MachineFunction &MF) const {
  BitVector Reserved(getNumRegs());
  for (const MCPhysReg *R = WindReserved; *R; ++R)
    Reserved.set(*R);
  // Functions with dynamic stack objects use BPR as a stable frame pointer so
  // that TPR can move for alloca while frame slots stay addressable.
  if (MF.getFrameInfo().hasVarSizedObjects())
    Reserved.set(Wind::BPR);
  return Reserved;
}

const TargetRegisterClass *
WindRegisterInfo::getPointerRegClass(const MachineFunction &, unsigned) const {
  return &Wind::GPRRegClass;
}

Register WindRegisterInfo::getFrameRegister(const MachineFunction &MF) const {
  if (MF.getFrameInfo().hasVarSizedObjects())
    return Wind::BPR;
  return Wind::TPR;
}

bool WindRegisterInfo::eliminateFrameIndex(MachineBasicBlock::iterator MI,
                                           int, unsigned,
                                           RegScavenger *) const {
  // Frame indices are lowered by WindEmitPass after PEI has finalized layout.
  return false;
}

