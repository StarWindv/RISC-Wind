#include "WindTargetInfo.h"
#include "llvm/MC/TargetRegistry.h"

using namespace llvm;

Target &llvm::getTheWindTarget() {
  static Target TheWindTarget;
  return TheWindTarget;
}

extern "C" LLVM_EXTERNAL_VISIBILITY void LLVMInitializeWindTargetInfo() {
  RegisterTarget<Triple::UnknownArch> X(getTheWindTarget(), "wind",
                                        "RISC-Wind CPU", "Wind");
}
