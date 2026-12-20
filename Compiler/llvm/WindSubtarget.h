#ifndef LLVM_LIB_TARGET_WIND_WINDSUBTARGET_H
#define LLVM_LIB_TARGET_WIND_WINDSUBTARGET_H

#include "WindFrameLowering.h"
#include "WindISelLowering.h"
#include "WindInstrInfo.h"
#include "WindRegisterInfo.h"
#include "llvm/CodeGen/TargetSubtargetInfo.h"
#include <memory>

namespace llvm {
class WindTargetMachine;

class WindSubtarget : public TargetSubtargetInfo {
  WindInstrInfo InstrInfo;
  WindRegisterInfo RegisterInfo;
  WindFrameLowering FrameLowering;
  std::unique_ptr<const WindTargetLowering> TLInfo;

public:
  WindSubtarget(const Triple &TT, StringRef CPU, StringRef FS,
                const WindTargetMachine &TM);
  ~WindSubtarget() override;

  const TargetInstrInfo *getInstrInfo() const override { return &InstrInfo; }
  const TargetRegisterInfo *getRegisterInfo() const override {
    return &RegisterInfo;
  }
  const TargetFrameLowering *getFrameLowering() const override {
    return &FrameLowering;
  }
  const WindTargetLowering *getTargetLowering() const override {
    return TLInfo.get();
  }
  const TargetLowering *getTLI() const { return TLInfo.get(); }
};

} // namespace llvm

#endif
