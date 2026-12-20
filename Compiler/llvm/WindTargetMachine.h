#ifndef LLVM_LIB_TARGET_WIND_WINDTARGETMACHINE_H
#define LLVM_LIB_TARGET_WIND_WINDTARGETMACHINE_H

#include "WindSubtarget.h"
#include "llvm/Target/TargetMachine.h"

#include <string>

namespace llvm {

class WindTargetMachine : public LLVMTargetMachine {
  WindSubtarget Subtarget;
  std::string StartSymbol;
  uint64_t StackTop = 0x1F000;

public:
  WindTargetMachine(const Target &T, const Triple &TT, StringRef CPU,
                    StringRef FS, const TargetOptions &Options,
                    std::optional<Reloc::Model> RM,
                    std::optional<CodeModel::Model> CM, CodeGenOptLevel OL,
                    bool JIT);

  void setStartSymbol(StringRef Symbol, uint64_t Top) {
    StartSymbol = Symbol.str();
    StackTop = Top;
  }

  const WindSubtarget *getSubtargetImpl() const { return &Subtarget; }
  const TargetSubtargetInfo *getSubtargetImpl(const Function &) const override {
    return &Subtarget;
  }

  TargetPassConfig *createPassConfig(PassManagerBase &PM) override;
  bool addPassesToEmitFile(PassManagerBase &PM, raw_pwrite_stream &Out,
                           raw_pwrite_stream *DwoOut, CodeGenFileType FileType,
                           bool DisableVerify = true,
                           MachineModuleInfoWrapperPass *MMIWP = nullptr) override;
};

} // namespace llvm

#endif
