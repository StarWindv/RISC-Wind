#include "WindFrameLowering.h"
#include "WindInstrInfo.h"
#include "WindMCTargetDesc.h"
#include "WindSubtarget.h"

#include "llvm/CodeGen/MachineFrameInfo.h"
#include "llvm/CodeGen/MachineFunction.h"
#include "llvm/CodeGen/MachineInstrBuilder.h"
#include "llvm/Support/MathExtras.h"

using namespace llvm;

WindFrameLowering::WindFrameLowering(const WindSubtarget &STI)
    : TargetFrameLowering(StackGrowsDown, Align(16), 0), STI(STI) {}

bool WindFrameLowering::hasFP(const MachineFunction &) const { return false; }

void WindFrameLowering::emitPrologue(MachineFunction &MF,
                                     MachineBasicBlock &MBB) const {
  const MachineFrameInfo &MFI = MF.getFrameInfo();
  uint64_t StackSize = alignTo(MFI.getStackSize(),
                               getStackAlign().value());
  if (StackSize == 0)
    return;
  const TargetInstrInfo &TII = *STI.getInstrInfo();
  DebugLoc DL = MBB.begin() != MBB.end() ? MBB.begin()->getDebugLoc()
                                         : DebugLoc();
  BuildMI(MBB, MBB.begin(), DL, TII.get(Wind::W_SUBRI), Wind::TPR)
      .addReg(Wind::TPR)
      .addImm((int64_t)StackSize)
      .setMIFlag(MachineInstr::FrameSetup);
}

void WindFrameLowering::emitEpilogue(MachineFunction &MF,
                                     MachineBasicBlock &MBB) const {
  const MachineFrameInfo &MFI = MF.getFrameInfo();
  uint64_t StackSize = alignTo(MFI.getStackSize(),
                               getStackAlign().value());
  if (StackSize == 0)
    return;
  const TargetInstrInfo &TII = *STI.getInstrInfo();
  MachineBasicBlock::iterator ReturnI = MBB.getLastNonDebugInstr();
  if (ReturnI == MBB.end())
    return;
  DebugLoc DL = ReturnI->getDebugLoc();
  BuildMI(MBB, ReturnI, DL, TII.get(Wind::W_ADDI), Wind::TPR)
      .addReg(Wind::TPR)
      .addImm((int64_t)StackSize)
      .setMIFlag(MachineInstr::FrameDestroy);
}

StackOffset WindFrameLowering::getFrameIndexReference(
    const MachineFunction &MF, int FI, Register &FrameReg) const {
  const MachineFrameInfo &MFI = MF.getFrameInfo();
  FrameReg = Wind::TPR;
  int64_t StackSize = (int64_t)alignTo(MFI.getStackSize(),
                                       getStackAlign().value());
  return StackOffset::getFixed(MFI.getObjectOffset(FI) + StackSize);
}
