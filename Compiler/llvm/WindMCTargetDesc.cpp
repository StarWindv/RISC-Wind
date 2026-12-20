#include "WindMCTargetDesc.h"

#include "llvm/Support/raw_ostream.h"

#define GET_INSTRINFO_MC_DESC
#include "WindGenInstrInfo.inc"

#define GET_REGINFO_MC_DESC
#include "WindGenRegisterInfo.inc"

using namespace llvm;

WindMCAsmInfo::WindMCAsmInfo(StringRef TT) : MCAsmInfo() {
  Triple TheTriple(TT);
  if (TheTriple.isOSDarwin()) {
    // nothing special
  }
  CodePointerSize = 8;
  CalleeSaveStackSlotSize = 8;
  PrivateGlobalPrefix = "L";
  PrivateLabelPrefix = "L";
  CommentString = "//";
  Data16bitsDirective = "\t.short\t";
  Data32bitsDirective = "\t.long\t";
  Data64bitsDirective = "\t.quad\t";
  ZeroDirective = "\t.zero\t";
  AsciiDirective = "\t.ascii\t";
  AscizDirective = "\t.asciz\t";
  COMMDirectiveAlignmentIsInBytes = false;
  LCOMMDirectiveAlignmentType = LCOMM::NoAlignment;
  HasDotTypeDotSizeDirective = false;
  HasSingleParameterDotFile = false;
  SupportsDebugInformation = false;
  ExceptionsType = ExceptionHandling::None;
  UseIntegratedAssembler = false;
  // Not used for our text emission path, but keep values sane.
  WeakRefDirective = "\t.weak\t";
}

MCAsmInfo *llvm::createWindMCAsmInfo(const MCRegisterInfo &,
                                     const Triple &TT, const MCTargetOptions &) {
  return new WindMCAsmInfo(TT.str());
}

WindMCInstrInfo::WindMCInstrInfo() { InitWindMCInstrInfo(this); }

MCInstrInfo *llvm::createWindMCInstrInfo() { return new WindMCInstrInfo(); }

WindMCRegisterInfo::WindMCRegisterInfo() {
  InitWindMCRegisterInfo(this, Wind::LR, 0, 0, Wind::NIP);
}

MCRegisterInfo *llvm::createWindMCRegisterInfo(const Triple &) {
  return new WindMCRegisterInfo();
}

WindMCSubtargetInfo::WindMCSubtargetInfo(const Triple &TT, StringRef CPU,
                                         StringRef FS)
    : MCSubtargetInfo(TT, CPU, CPU, FS, {}, {}, nullptr, nullptr, nullptr,
                      nullptr, nullptr, nullptr) {}

MCSubtargetInfo *llvm::createWindMCSubtargetInfo(const Triple &TT,
                                                 StringRef CPU, StringRef FS) {
  return new WindMCSubtargetInfo(TT, CPU, FS);
}
