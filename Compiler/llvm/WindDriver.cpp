#include "WindTargetMachine.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/IR/Intrinsics.h"
#include "llvm/IR/LegacyPassManager.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/IR/Module.h"
#include "llvm/IRReader/IRReader.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Support/CodeGen.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/SourceMgr.h"
#include "llvm/Support/TargetSelect.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Target/TargetMachine.h"
#include "llvm/TargetParser/Triple.h"

#include <vector>

extern "C" void LLVMInitializeWindTargetInfo();
extern "C" void LLVMInitializeWindTarget();

using namespace llvm;

static cl::opt<std::string> InputFilename(cl::Positional, cl::desc("<input>"),
                                          cl::Required);
static cl::opt<std::string> OutputFilename("o", cl::desc("Output filename"),
                                           cl::value_desc("filename"),
                                           cl::init("-"));
static cl::opt<std::string> TargetTripleOpt("mtriple",
                                             cl::desc("Target triple"),
                                             cl::init("wind-unknown-none"));
static cl::opt<std::string> StartSymbolOpt("start",
                                           cl::desc("Emit a _start wrapper that calls this symbol"),
                                           cl::init(""));
static cl::opt<uint64_t> StackTopOpt("stack-top",
                                      cl::desc("Stack top used by _start wrapper"),
                                      cl::init(0x1F000));

namespace {

    Function *declareMemHelper(Module &M, StringRef Name, FunctionType *Ty) {
      if (Function *Existing = M.getFunction(Name))
        return Existing;
      Function *F = Function::Create(Ty, GlobalValue::InternalLinkage, Name, &M);
      F->setCallingConv(CallingConv::C);
      return F;
    }

    Function *getMemcpyHelper(Module &M) {
        LLVMContext &Ctx = M.getContext();
        Type *PtrTy = PointerType::get(Ctx, 0);
        Type *I64 = Type::getInt64Ty(Ctx);
        Type *I8 = Type::getInt8Ty(Ctx);
        FunctionType *Ty = FunctionType::get(PtrTy, {PtrTy, PtrTy, I64}, false);
        Function *F = declareMemHelper(M, "__wind_memcpy", Ty);
        if (!F || !F->isDeclaration()) { return F; }
        Value *Dst = F->getArg(0);
        Value *Src = F->getArg(1);
        Value *N = F->getArg(2);
        BasicBlock *Entry = BasicBlock::Create(Ctx, "entry", F);
        BasicBlock *Loop = BasicBlock::Create(Ctx, "loop", F);
        BasicBlock *Done = BasicBlock::Create(Ctx, "done", F);
        IRBuilder<> B(Ctx);
        Value *Zero = ConstantInt::get(I64, 0);
        Value *One = ConstantInt::get(I64, 1);
        B.SetInsertPoint(Entry);
        B.CreateCondBr(B.CreateICmpEQ(N, Zero), Done, Loop);
        B.SetInsertPoint(Loop);
        PHINode *Idx = B.CreatePHI(I64, 2);
        Idx->addIncoming(Zero, Entry);
        Value *SrcPtr = B.CreateGEP(I8, Src, Idx);
        LoadInst *Byte = B.CreateLoad(I8, SrcPtr);
        Value *DstPtr = B.CreateGEP(I8, Dst, Idx);
        B.CreateStore(Byte, DstPtr);
        Value *Next = B.CreateAdd(Idx, One);
        Idx->addIncoming(Next, Loop);
        B.CreateCondBr(B.CreateICmpULT(Next, N), Loop, Done);
        B.SetInsertPoint(Done);
        B.CreateRet(Dst);
        return F;
    }

    Function *getMemsetHelper(Module &M) {
        LLVMContext &Ctx = M.getContext();
        Type *PtrTy = PointerType::get(Ctx, 0);
        Type *I64 = Type::getInt64Ty(Ctx);
        Type *I8 = Type::getInt8Ty(Ctx);
        FunctionType *Ty = FunctionType::get(PtrTy, {PtrTy, I64, I64}, false);
        Function *F = declareMemHelper(M, "__wind_memset", Ty);
        if (!F || !F->isDeclaration()) { return F; }
        Value *Dst = F->getArg(0);
        Value *Val = F->getArg(1);
        Value *N = F->getArg(2);
        BasicBlock *Entry = BasicBlock::Create(Ctx, "entry", F);
        BasicBlock *Loop = BasicBlock::Create(Ctx, "loop", F);
        BasicBlock *Done = BasicBlock::Create(Ctx, "done", F);
        IRBuilder<> B(Ctx);
        Value *Zero = ConstantInt::get(I64, 0);
        Value *One = ConstantInt::get(I64, 1);
        B.SetInsertPoint(Entry);
        B.CreateCondBr(B.CreateICmpEQ(N, Zero), Done, Loop);
        B.SetInsertPoint(Loop);
        PHINode *Idx = B.CreatePHI(I64, 2);
        Idx->addIncoming(Zero, Entry);
        Value *ByteVal = B.CreateTrunc(Val, I8);
        Value *DstPtr = B.CreateGEP(I8, Dst, Idx);
        B.CreateStore(ByteVal, DstPtr);
        Value *Next = B.CreateAdd(Idx, One);
        Idx->addIncoming(Next, Loop);
        B.CreateCondBr(B.CreateICmpULT(Next, N), Loop, Done);
        B.SetInsertPoint(Done);
        B.CreateRet(Dst);
        return F;
    }

    Function *getMemmoveHelper(Module &M) {
        LLVMContext &Ctx = M.getContext();
        Type *PtrTy = PointerType::get(Ctx, 0);
        Type *I64 = Type::getInt64Ty(Ctx);
        Type *I8 = Type::getInt8Ty(Ctx);
        FunctionType *Ty = FunctionType::get(PtrTy, {PtrTy, PtrTy, I64}, false);
        Function *F = declareMemHelper(M, "__wind_memmove", Ty);
        if (!F || !F->isDeclaration()) { return F; }
        Value *Dst = F->getArg(0);
        Value *Src = F->getArg(1);
        Value *N = F->getArg(2);
        BasicBlock *Entry = BasicBlock::Create(Ctx, "entry", F);
        BasicBlock *CheckDir = BasicBlock::Create(Ctx, "checkdir", F);
        BasicBlock *Forward = BasicBlock::Create(Ctx, "forward", F);
        BasicBlock *Backward = BasicBlock::Create(Ctx, "backward", F);
        BasicBlock *Done = BasicBlock::Create(Ctx, "done", F);
        IRBuilder<> B(Ctx);
        Value *Zero = ConstantInt::get(I64, 0);
        Value *One = ConstantInt::get(I64, 1);
        B.SetInsertPoint(Entry);
        Value *NoWork = B.CreateOr(B.CreateICmpEQ(N, Zero),
                                  B.CreateICmpEQ(Dst, Src));
        B.CreateCondBr(NoWork, Done, CheckDir);
        B.SetInsertPoint(CheckDir);
        B.CreateCondBr(B.CreateICmpULT(Dst, Src), Forward, Backward);
        B.SetInsertPoint(Forward);
        PHINode *Idx = B.CreatePHI(I64, 2);
        Idx->addIncoming(Zero, CheckDir);
        Value *SrcPtr = B.CreateGEP(I8, Src, Idx);
        LoadInst *Byte = B.CreateLoad(I8, SrcPtr);
        Value *DstPtr = B.CreateGEP(I8, Dst, Idx);
        B.CreateStore(Byte, DstPtr);
        Value *Next = B.CreateAdd(Idx, One);
        Idx->addIncoming(Next, Forward);
        B.CreateCondBr(B.CreateICmpULT(Next, N), Forward, Done);
        B.SetInsertPoint(Backward);
        PHINode *Pos = B.CreatePHI(I64, 2);
        Pos->addIncoming(N, CheckDir);
        Value *Prev = B.CreateSub(Pos, One);
        Value *SrcPtrB = B.CreateGEP(I8, Src, Prev);
        LoadInst *ByteB = B.CreateLoad(I8, SrcPtrB);
        Value *DstPtrB = B.CreateGEP(I8, Dst, Prev);
        B.CreateStore(ByteB, DstPtrB);
        Pos->addIncoming(Prev, Backward);
        B.CreateCondBr(B.CreateICmpNE(Prev, Zero), Backward, Done);
        B.SetInsertPoint(Done);
        B.CreateRet(Dst);
        return F;
    }

    void lowerMemoryIntrinsics(Module &M) {
      std::vector<CallInst *> Calls;
      for (Function &F : M) {
        for (BasicBlock &BB : F) {
          for (Instruction &I : BB) {
            if (auto *CI = dyn_cast<CallInst>(&I))
              Calls.push_back(CI);
          }
        }
      }
      for (CallInst *CI : Calls) {
        Function *Callee = CI->getCalledFunction();
        if (!Callee || !Callee->isIntrinsic())
          continue;
        Intrinsic::ID ID = Callee->getIntrinsicID();
        Function *Helper = nullptr;
        IRBuilder<> B(CI);
        if (ID == Intrinsic::memcpy || ID == Intrinsic::memcpy_inline) {
          Helper = getMemcpyHelper(M);
          if (Helper) {
            Value *NewCall = B.CreateCall(
                Helper, {CI->getArgOperand(0), CI->getArgOperand(1),
                         CI->getArgOperand(2)});
            CI->replaceAllUsesWith(NewCall);
            CI->eraseFromParent();
          }
        } else if (ID == Intrinsic::memset || ID == Intrinsic::memset_inline) {
          Helper = getMemsetHelper(M);
          if (Helper) {
            Value *Val = B.CreateZExt(CI->getArgOperand(1),
                                      Type::getInt64Ty(M.getContext()));
            Value *NewCall = B.CreateCall(
                Helper, {CI->getArgOperand(0), Val, CI->getArgOperand(2)});
            CI->replaceAllUsesWith(NewCall);
            CI->eraseFromParent();
          }
        } else if (ID == Intrinsic::memmove) {
          Helper = getMemmoveHelper(M);
          if (Helper) {
            Value *NewCall = B.CreateCall(
                Helper, {CI->getArgOperand(0), CI->getArgOperand(1),
                         CI->getArgOperand(2)});
            CI->replaceAllUsesWith(NewCall);
            CI->eraseFromParent();
          }
        }
      }
    }

} // namespace

int main(int argc, char **argv) {
    cl::ParseCommandLineOptions(argc, argv, "Wind LLVM target compiler\n");

    LLVMInitializeWindTargetInfo();
    LLVMInitializeWindTarget();

    LLVMContext Context;
    SMDiagnostic Err;
    std::unique_ptr<Module> M = parseIRFile(InputFilename, Err, Context);
    if (!M) {
      Err.print(argv[0], errs());
      return 1;
    }

    Triple TT(TargetTripleOpt);
    std::string Error;
    const Target *TheTarget = TargetRegistry::lookupTarget(TT.str(), Error);
    if (!TheTarget) {
      errs() << Error << "\n";
      return 1;
    }

    TargetOptions Options;
    std::unique_ptr<TargetMachine> TM(TheTarget->createTargetMachine(
        TT.str(), "", "", Options, Reloc::Static, CodeModel::Small,
        CodeGenOptLevel::Default));
    if (!TM) {
      errs() << "failed to create Wind target machine\n";
      return 1;
    }
    if (auto *WindTM = static_cast<WindTargetMachine *>(TM.get()))
      WindTM->setStartSymbol(StartSymbolOpt, StackTopOpt);

    M->setDataLayout(TM->createDataLayout());
    M->setTargetTriple(TT.str());
    lowerMemoryIntrinsics(*M);

    std::error_code EC;
    raw_fd_ostream OS(OutputFilename, EC, sys::fs::OF_Text);
    if (EC) {
      errs() << "cannot open output file '" << OutputFilename << "': "
             << EC.message() << "\n";
      return 1;
    }

    legacy::PassManager PM;
    if (TM->addPassesToEmitFile(PM, OS, nullptr,
                                CodeGenFileType::AssemblyFile, true)) {
      errs() << "target does not support assembly emission\n";
      return 1;
    }
    PM.run(*M);
    OS.flush();
    return 0;
}
