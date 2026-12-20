#ifndef LLVM_LIB_TARGET_WIND_WINDMCTARGETDESC_H
#define LLVM_LIB_TARGET_WIND_WINDMCTARGETDESC_H

#include "llvm/MC/MCAsmInfo.h"
#include "llvm/MC/MCInstrInfo.h"
#include "llvm/MC/MCRegisterInfo.h"
#include "llvm/MC/MCSubtargetInfo.h"
#include "llvm/MC/MCTargetOptions.h"
#include "llvm/TargetParser/Triple.h"

#define GET_INSTRINFO_ENUM
#include "WindGenInstrInfo.inc"
#define GET_REGINFO_ENUM
#include "WindGenRegisterInfo.inc"

namespace llvm {

class WindMCAsmInfo : public MCAsmInfo {
public:
  explicit WindMCAsmInfo(StringRef TT);
};

class WindMCInstrInfo : public MCInstrInfo {
public:
  WindMCInstrInfo();
};

class WindMCRegisterInfo : public MCRegisterInfo {
public:
  WindMCRegisterInfo();
};

class WindMCSubtargetInfo : public MCSubtargetInfo {
public:
  WindMCSubtargetInfo(const Triple &TT, StringRef CPU, StringRef FS);
};

MCAsmInfo *createWindMCAsmInfo(const MCRegisterInfo &MRI, const Triple &TT,
                               const MCTargetOptions &);
MCInstrInfo *createWindMCInstrInfo();
MCRegisterInfo *createWindMCRegisterInfo(const Triple &TT);
MCSubtargetInfo *createWindMCSubtargetInfo(const Triple &TT, StringRef CPU,
                                           StringRef FS);

} // namespace llvm

#endif
