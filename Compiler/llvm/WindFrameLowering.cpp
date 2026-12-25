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

bool WindFrameLowering::hasFP(const MachineFunction &MF) const {
  return MF.getFrameInfo().hasVarSizedObjects();
}

void WindFrameLowering::emitPrologue(MachineFunction &MF,
                                     MachineBasicBlock &MBB) const {
  const MachineFrameInfo &MFI = MF.getFrameInfo();
  uint64_t StaticSize = alignTo(MFI.getStackSize(), getStackAlign().value());
  bool UsesFP = MFI.hasVarSizedObjects();
  uint64_t StackSize = StaticSize + (UsesFP ? 16 : 0);
  if (StackSize == 0)
    return;
  const TargetInstrInfo &TII = *STI.getInstrInfo();
  DebugLoc DL = MBB.begin() != MBB.end() ? MBB.begin()->getDebugLoc()
                                         : DebugLoc();
  MachineBasicBlock::iterator InsertPt = MBB.begin();
  BuildMI(MBB, InsertPt, DL, TII.get(Wind::W_SUBRI), Wind::TPR)
      .addReg(Wind::TPR)
      .addImm((int64_t)StackSize)
      .setMIFlag(MachineInstr::FrameSetup);
  if (!UsesFP)
    return;
  // Reserve 16 bytes below the static frame for the saved incoming BPR.
  // BPR is the stable frame base; TPR may move for dynamic stack allocations.
  BuildMI(MBB, InsertPt, DL, TII.get(Wind::W_COPY), Wind::FPR)
      .addReg(Wind::TPR)
      .setMIFlag(MachineInstr::FrameSetup);
  BuildMI(MBB, InsertPt, DL, TII.get(Wind::W_ADDI), Wind::FPR)
      .addReg(Wind::FPR)
      .addImm(8)
      .setMIFlag(MachineInstr::FrameSetup);
  BuildMI(MBB, InsertPt, DL, TII.get(Wind::W_STORE))
      .addReg(Wind::BPR)
      .addReg(Wind::FPR)
      .setMIFlag(MachineInstr::FrameSetup);
  BuildMI(MBB, InsertPt, DL, TII.get(Wind::W_COPY), Wind::BPR)
      .addReg(Wind::TPR)
      .setMIFlag(MachineInstr::FrameSetup);
  BuildMI(MBB, InsertPt, DL, TII.get(Wind::W_ADDI), Wind::BPR)
      .addReg(Wind::BPR)
      .addImm((int64_t)StackSize)
      .setMIFlag(MachineInstr::FrameSetup);
}

void WindFrameLowering::emitEpilogue(MachineFunction &MF,
                                     MachineBasicBlock &MBB) const {
  const MachineFrameInfo &MFI = MF.getFrameInfo();
  uint64_t StaticSize = alignTo(MFI.getStackSize(), getStackAlign().value());
  bool UsesFP = MFI.hasVarSizedObjects();
  uint64_t StackSize = StaticSize + (UsesFP ? 16 : 0);
  if (StackSize == 0)
    return;
  const TargetInstrInfo &TII = *STI.getInstrInfo();
  MachineBasicBlock::iterator ReturnI = MBB.getLastNonDebugInstr();
  if (ReturnI == MBB.end())
    return;
  DebugLoc DL = ReturnI->getDebugLoc();
  if (!UsesFP) {
    BuildMI(MBB, ReturnI, DL, TII.get(Wind::W_ADDI), Wind::TPR)
        .addReg(Wind::TPR)
        .addImm((int64_t)StackSize)
        .setMIFlag(MachineInstr::FrameDestroy);
    return;
  }
  // Restore the incoming stack pointer from BPR, then reload BPR from the
  // slot below the static frame.
  BuildMI(MBB, ReturnI, DL, TII.get(Wind::W_COPY), Wind::TPR)
      .addReg(Wind::BPR)
      .setMIFlag(MachineInstr::FrameDestroy);
  BuildMI(MBB, ReturnI, DL, TII.get(Wind::W_COPY), Wind::FPR)
      .addReg(Wind::BPR)
      .setMIFlag(MachineInstr::FrameDestroy);
  BuildMI(MBB, ReturnI, DL, TII.get(Wind::W_SUBRI), Wind::FPR)
      .addReg(Wind::FPR)
      .addImm((int64_t)(StaticSize + 8))
      .setMIFlag(MachineInstr::FrameDestroy);
  BuildMI(MBB, ReturnI, DL, TII.get(Wind::W_LOAD), Wind::BPR)
      .addReg(Wind::FPR)
      .setMIFlag(MachineInstr::FrameDestroy);
}

StackOffset WindFrameLowering::getFrameIndexReference(
    const MachineFunction &MF, int FI, Register &FrameReg) const {
  const MachineFrameInfo &MFI = MF.getFrameInfo();
  if (MFI.hasVarSizedObjects()) {
    FrameReg = Wind::BPR;
    return StackOffset::getFixed(MFI.getObjectOffset(FI));
  }
  FrameReg = Wind::TPR;
  int64_t StackSize = (int64_t)alignTo(MFI.getStackSize(),
                                       getStackAlign().value());
  return StackOffset::getFixed(MFI.getObjectOffset(FI) + StackSize);
}
