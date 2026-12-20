#include "WindSubtarget.h"
#include "WindISelLowering.h"
#include "WindTargetMachine.h"

using namespace llvm;

WindSubtarget::WindSubtarget(const Triple &TT, StringRef CPU, StringRef FS,
                             const WindTargetMachine &TM)
    : TargetSubtargetInfo(TT, CPU, CPU, FS, {}, {}, nullptr, nullptr, nullptr,
                          nullptr, nullptr, nullptr),
      InstrInfo(*this), RegisterInfo(), FrameLowering(*this) {
  TLInfo = std::make_unique<WindTargetLowering>(TM, *this);
}

WindSubtarget::~WindSubtarget() = default;
