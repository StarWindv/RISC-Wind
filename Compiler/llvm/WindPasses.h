#ifndef LLVM_LIB_TARGET_WIND_WINDPASSES_H
#define LLVM_LIB_TARGET_WIND_WINDPASSES_H

#include "llvm/Pass.h"
#include "llvm/Support/raw_ostream.h"

namespace llvm {
class Module;

FunctionPass *createWindExpandPseudosPass();
FunctionPass *createWindEmitPass(raw_pwrite_stream &Out,
                                 StringRef StartSymbol, uint64_t StackTop);
} // namespace llvm

#endif
