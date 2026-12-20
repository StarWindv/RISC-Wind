#include "WindTargetMachine.h"
#include "WindISelDAGToDAG.h"
#include "WindMCTargetDesc.h"
#include "WindPasses.h"
#include "WindTargetInfo.h"

#include "llvm/CodeGen/MachineModuleInfo.h"
#include "llvm/CodeGen/Passes.h"
#include "llvm/CodeGen/TargetPassConfig.h"
#include "llvm/IR/LegacyPassManager.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Support/CodeGen.h"

using namespace llvm;

static const char *WindDataLayout =
    "e-m:e-p:64:64-i64:64-i32:32-i16:16-i8:8-n32:64-S128";

namespace {
class WindPassConfig : public TargetPassConfig {
public:
  WindPassConfig(WindTargetMachine &TM, PassManagerBase &PM)
      : TargetPassConfig(TM, PM) {
    setEnableTailMerge(false);
  }

  bool addInstSelector() override {
    addPass(createWindISelDag(getTM<WindTargetMachine>(), getOptLevel()));
    return false;
  }

  void addPreRegAlloc() override { addPass(createWindExpandPseudosPass()); }
};
} // namespace

WindTargetMachine::WindTargetMachine(const Target &T, const Triple &TT,
                                     StringRef CPU, StringRef FS,
                                     const TargetOptions &Options,
                                     std::optional<Reloc::Model> RM,
                                     std::optional<CodeModel::Model> CM,
                                     CodeGenOptLevel OL, bool)
    : LLVMTargetMachine(T, WindDataLayout, TT, CPU, FS, Options,
                        RM.value_or(Reloc::Static),
                        CM.value_or(CodeModel::Small), OL),
      Subtarget(TT, CPU, FS, *this) {
  initAsmInfo();
}

TargetPassConfig *WindTargetMachine::createPassConfig(PassManagerBase &PM) {
  return new WindPassConfig(*this, PM);
}

bool WindTargetMachine::addPassesToEmitFile(
    PassManagerBase &PM, raw_pwrite_stream &Out, raw_pwrite_stream *DwoOut,
    CodeGenFileType FileType, bool DisableVerify,
    MachineModuleInfoWrapperPass *MMIWP) {
  if (FileType != CodeGenFileType::AssemblyFile)
    return true;
  if (!MMIWP)
    MMIWP = new MachineModuleInfoWrapperPass(this);
  TargetPassConfig *PassConfig = createPassConfig(PM);
  PassConfig->setDisableVerify(DisableVerify);
  PM.add(PassConfig);
  PM.add(MMIWP);
  if (PassConfig->addISelPasses())
    return true;
  PassConfig->addMachinePasses();
  PassConfig->setInitialized();
  PM.add(createWindEmitPass(Out, StartSymbol, StackTop));
  PM.add(createFreeMachineFunctionPass());
  return false;
}

extern "C" LLVM_EXTERNAL_VISIBILITY void LLVMInitializeWindTarget() {
  RegisterTargetMachine<WindTargetMachine> X(getTheWindTarget());
  RegisterMCAsmInfoFn A(getTheWindTarget(), createWindMCAsmInfo);
  RegisterMCInstrInfoFn B(getTheWindTarget(), createWindMCInstrInfo);
  RegisterMCRegInfoFn C(getTheWindTarget(), createWindMCRegisterInfo);
  RegisterMCSubtargetInfoFn D(getTheWindTarget(), createWindMCSubtargetInfo);
}
