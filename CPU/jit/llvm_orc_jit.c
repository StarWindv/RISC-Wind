#include "./llvm_ir_bridge.h"

#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>

#include <llvm/Analysis/CGSCCPassManager.h>
#include <llvm/Analysis/LoopAnalysisManager.h>
#include <llvm/ExecutionEngine/Orc/Core.h>
#include <llvm/ExecutionEngine/Orc/ExecutionUtils.h>
#include <llvm/ExecutionEngine/Orc/IRTransformLayer.h>
#include <llvm/ExecutionEngine/Orc/JITTargetMachineBuilder.h>
#include <llvm/ExecutionEngine/Orc/LLJIT.h>
#include <llvm/ExecutionEngine/Orc/Mangling.h>
#include <llvm/ExecutionEngine/Orc/ThreadSafeModule.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Verifier.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/Transforms/InstCombine/InstCombine.h>
#include <llvm/Transforms/Scalar/GVN.h>
#include <llvm/Transforms/Scalar/SimplifyCFG.h>

using namespace llvm;
using namespace llvm::orc;

namespace {

std::once_flag g_llvm_init_once;

void init_llvm_native_once() {
    std::call_once(g_llvm_init_once, []() {
        InitializeNativeTarget();
        InitializeNativeTargetAsmPrinter();
        InitializeNativeTargetAsmParser();
    });
}

struct OrcEngine {
    WindCpuLayout_t layout;
    std::unique_ptr<LLJIT> jit;
    JITDylib *main_jd = nullptr;
    JITDylib *active_jd = nullptr;
    uint64_t current_gen = 0;
    std::atomic<uint64_t> block_seq{0};
    bool dump_ir = false;
    bool verify_ir = false;

    LoopAnalysisManager lam;
    FunctionAnalysisManager fam;
    CGSCCAnalysisManager cgam;
    ModuleAnalysisManager mam;
};

// Helpers for typed GEP/load/store using opaque LLVM 18 `ptr`
Value *gep_bytes(IRBuilder<> &B, Value *base, uint64_t off) {
    if (off == 0) {
        return base;
    }
    return B.CreateConstInBoundsGEP1_8(B.getInt8Ty(), base, off);
}

Value *load_i64_off(IRBuilder<> &B, Value *base, uint64_t off, const Twine &name = "") {
    Value *p = gep_bytes(B, base, off);
    return B.CreateLoad(B.getInt64Ty(), p, name);
}

Value *load_i32_off(IRBuilder<> &B, Value *base, uint64_t off, const Twine &name = "") {
    Value *p = gep_bytes(B, base, off);
    return B.CreateLoad(B.getInt32Ty(), p, name);
}

Value *load_i8_off(IRBuilder<> &B, Value *base, uint64_t off, const Twine &name = "") {
    Value *p = gep_bytes(B, base, off);
    return B.CreateLoad(B.getInt8Ty(), p, name);
}

Value *load_ptr_off(IRBuilder<> &B, Value *base, uint64_t off, const Twine &name = "") {
    Value *p = gep_bytes(B, base, off);
    return B.CreateLoad(B.getPtrTy(), p, name);
}

void store_i64_off(IRBuilder<> &B, Value *base, uint64_t off, Value *val) {
    B.CreateStore(val, gep_bytes(B, base, off));
}

void store_i8_off(IRBuilder<> &B, Value *base, uint64_t off, Value *val) {
    B.CreateStore(val, gep_bytes(B, base, off));
}

void store_ptr_off(IRBuilder<> &B, Value *base, uint64_t off, Value *val) {
    B.CreateStore(val, gep_bytes(B, base, off));
}

// Emit "is JIT still allowed to keep executing (not halted/waiting/fault/IE=1/gen or ver changed)?"
Value *emit_runtime_state_ok(
    IRBuilder<> &B,
    const WindCpuLayout_t &L,
    Value *cpu,
    Value *rt,
    uint64_t expected_gen,
    uint32_t expected_ver,
    const Twine &prefix
) {
    auto *i8Ty = B.getInt8Ty();
    auto *i32Ty = B.getInt32Ty();
    auto *i64Ty = B.getInt64Ty();
    auto *ptrTy = B.getPtrTy();

    Value *halt = load_i8_off(B, cpu, L.is_halt_off, prefix + ".halt");
    Value *wait = load_i8_off(B, cpu, L.is_waiting_off, prefix + ".wait");
    Value *fault = load_i8_off(B, cpu, L.is_fault_off, prefix + ".fault");
    Value *status = load_i64_off(B, cpu, L.csr_status_off, prefix + ".status");
    Value *mmu_ver = load_i32_off(B, cpu, L.mmu_region_version_off, prefix + ".mver");
    Value *rt_gen = load_i64_off(B, rt, L.rt_generation_off, prefix + ".rgen");

    Value *ok1 = B.CreateAnd(
        B.CreateICmpEQ(halt, ConstantInt::get(i8Ty, 0)),
        B.CreateICmpEQ(wait, ConstantInt::get(i8Ty, 0)),
        prefix + ".ok1");
    Value *ok2 = B.CreateAnd(
        ok1,
        B.CreateICmpEQ(fault, ConstantInt::get(i8Ty, 0)),
        prefix + ".ok2");
    Value *ie_bit = B.CreateAnd(status, ConstantInt::get(i64Ty, L.status_ie));
    Value *ok3 = B.CreateAnd(
        ok2,
        B.CreateICmpEQ(ie_bit, ConstantInt::get(i64Ty, 0)),
        prefix + ".ok3");
    Value *ok4 = B.CreateAnd(
        ok3,
        B.CreateICmpEQ(mmu_ver, ConstantInt::get(i32Ty, expected_ver)),
        prefix + ".ok4");
    Value *ok5 = B.CreateAnd(
        ok4,
        B.CreateICmpEQ(rt_gen, ConstantInt::get(i64Ty, expected_gen)),
        prefix + ".ok5");
    (void)ptrTy;
    return ok5;
}

void emit_flush_dirty_regs(
    IRBuilder<> &B,
    const WindCpuLayout_t &L,
    Value *cpu,
    Value *reg_val[16],
    uint16_t dirty_mask
) {
    for (uint8_t r = 0; r < 16U; r++) {
        if (r == L.reg_nip) {
            continue;
        }
        if ((dirty_mask & (1U << r)) != 0 && reg_val[r] != nullptr) {
            store_i64_off(B, cpu, L.reg_s_off + (uint64_t)r * 8ULL, reg_val[r]);
        }
    }
}

Value *emit_load_guest_reg(
    IRBuilder<> &B,
    const WindCpuLayout_t &L,
    Value *cpu,
    Value *reg_val[16],
    uint8_t reg,
    uint64_t inst_pc
) {
    if (reg == L.reg_nip) {
        return ConstantInt::get(B.getInt64Ty(), inst_pc + 8ULL);
    }
    if (reg_val[reg] == nullptr) {
        reg_val[reg] = load_i64_off(B, cpu, L.reg_s_off + (uint64_t)reg * 8ULL, "r_in");
    }
    return reg_val[reg];
}

// Emit inline data-page fast check; returns (fast_ok, host_page_ptr)
void emit_data_fast_probe(
    IRBuilder<> &B,
    const WindCpuLayout_t &L,
    Value *cpu,
    Value *rt,
    Value *addr,
    uint8_t req_perm,
    Value **fast_ok_out,
    Value **host_ptr_out,
    Value **page_num_out
) {
    auto *i8Ty = B.getInt8Ty();
    auto *i32Ty = B.getInt32Ty();
    auto *i64Ty = B.getInt64Ty();
    auto *ptrTy = B.getPtrTy();

    Value *mmu_size = load_i64_off(B, cpu, L.mmu_size_off, "mmu_sz");
    Value *status = load_i64_off(B, cpu, L.csr_status_off, "csr_st");

    // 1. aligned (addr & 7) == 0
    Value *al = B.CreateICmpEQ(
        B.CreateAnd(addr, ConstantInt::get(i64Ty, 7ULL)),
        ConstantInt::get(i64Ty, 0), "al");
    // 2. in bounds: addr < mmu_size && addr <= mmu_size - 8
    Value *sz_ok = B.CreateAnd(
        B.CreateICmpUGE(mmu_size, ConstantInt::get(i64Ty, 8ULL)),
        B.CreateICmpULE(addr, B.CreateSub(mmu_size, ConstantInt::get(i64Ty, 8ULL))),
        "sz_ok");
    // 3. Supervisor mode and IE == 0: (status & (IE | MODE)) == MODE
    Value *sm = B.CreateICmpEQ(
        B.CreateAnd(status, ConstantInt::get(i64Ty, L.status_ie | L.status_mode)),
        ConstantInt::get(i64Ty, L.status_mode), "sm");

    Value *base_ok = B.CreateAnd(B.CreateAnd(al, sz_ok), sm, "base_ok");

    // 4. Probe 64-entry direct-mapped JIT data page cache in `rt->data_cache`
    //    Layout of WindJitDataPageEntry_t (24 bytes):
    //      +0:  uint64_t key
    //      +8:  uint8_t *host
    //      +16: uint32_t version
    //      +20: uint8_t allow_mask
    const uint64_t entry_size = sizeof(WindJitDataPageEntry_t);
    const uint64_t off_key = offsetof(WindJitDataPageEntry_t, key);
    const uint64_t off_host = offsetof(WindJitDataPageEntry_t, host);
    const uint64_t off_ver = offsetof(WindJitDataPageEntry_t, version);
    const uint64_t off_allow = offsetof(WindJitDataPageEntry_t, allow_mask);

    Value *page_num = B.CreateLShr(addr, ConstantInt::get(i64Ty, L.page_shift), "pgnum");
    Value *slot_idx = B.CreateAnd(page_num, ConstantInt::get(i64Ty, L.data_cache_mask), "dslot");
    Value *byte_off = B.CreateAdd(
        ConstantInt::get(i64Ty, L.rt_data_cache_off),
        B.CreateMul(slot_idx, ConstantInt::get(i64Ty, entry_size)));
    Value *entry_ptr = B.CreateInBoundsGEP(i8Ty, rt, byte_off, "dentry");

    Value *c_key = load_i64_off(B, entry_ptr, off_key, "dc_key");
    Value *c_host = load_ptr_off(B, entry_ptr, off_host, "dc_host");
    Value *c_ver = load_i32_off(B, entry_ptr, off_ver, "dc_ver");
    Value *c_allow = load_i8_off(B, entry_ptr, off_allow, "dc_allow");
    Value *cur_ver = load_i32_off(B, cpu, L.mmu_region_version_off, "mmu_ver");

    Value *hit1 = B.CreateICmpEQ(c_key, page_num, "hit_key");
    Value *hit2 = B.CreateICmpNE(c_host, ConstantPointerNull::get(cast<PointerType>(ptrTy)), "hit_host");
    Value *hit3 = B.CreateICmpEQ(c_ver, cur_ver, "hit_ver");
    Value *hit4 = B.CreateICmpNE(
        B.CreateAnd(c_allow, ConstantInt::get(i8Ty, req_perm)),
        ConstantInt::get(i8Ty, 0), "hit_perm");

    Value *fast_ok = B.CreateAnd(base_ok, B.CreateAnd(B.CreateAnd(hit1, hit2), B.CreateAnd(hit3, hit4)), "fast_ok");
    *fast_ok_out = fast_ok;
    *host_ptr_out = c_host;
    *page_num_out = page_num;
}

// Emit chain attempt at a block exit.
//   - If is_reg == false: uses direct slot `slot_off` inside `rt->direct_slots` + `musttail call`
//   - If is_reg == true:  probes `rt->chain_pc/chain_fn` + `musttail call`
// Always terminates the current basic block (either tail-calling next block or returning `const_steps`).
void emit_block_exit(
    IRBuilder<> &B,
    const WindCpuLayout_t &L,
    Function *Fn,
    Value *cpu,
    Value *chain_budget,
    Value *rt,
    Value *reg_val[16],
    uint16_t dirty_mask,
    uint64_t const_steps,
    uint64_t expected_gen,
    uint32_t expected_ver,
    bool target_is_reg,
    Value *dyn_target_pc,
    uint64_t const_target_pc,
    uint32_t direct_slot_off
) {
    auto &Ctx = Fn->getContext();
    auto *i8Ty = B.getInt8Ty();
    auto *i32Ty = B.getInt32Ty();
    auto *i64Ty = B.getInt64Ty();
    auto *ptrTy = B.getPtrTy();

    // 1. Flush dirty registers to CPU_t so next block sees up-to-date registers
    emit_flush_dirty_regs(B, L, cpu, reg_val, dirty_mask);

    Value *target_pc = target_is_reg
        ? dyn_target_pc
        : ConstantInt::get(i64Ty, const_target_pc);

    // 2. Check whether chaining is allowed:
    //    (const_steps < chain_budget) && runtime_state_ok
    Value *step_const = ConstantInt::get(i64Ty, const_steps);
    Value *budget_ok = B.CreateAnd(
        B.CreateICmpNE(chain_budget, ConstantInt::get(i64Ty, 0)),
        B.CreateICmpULT(step_const, chain_budget),
        "bud_ok");
    Value *state_ok = emit_runtime_state_ok(B, L, cpu, rt, expected_gen, expected_ver, "ex");
    Value *can_chain = B.CreateAnd(budget_ok, state_ok, "can_chain");

    BasicBlock *chain_try_bb = BasicBlock::Create(Ctx, "chain_try", Fn);
    BasicBlock *slow_exit_bb = BasicBlock::Create(Ctx, "slow_exit", Fn);
    B.CreateCondBr(can_chain, chain_try_bb, slow_exit_bb);

    // chain_try_bb
    B.SetInsertPoint(chain_try_bb);
    Value *rem = B.CreateSub(chain_budget, step_const, "rem_bud");
    if (!target_is_reg) {
        // Direct mutable slot inside rt->direct_slots
        Value *slot_ptr = gep_bytes(B, rt, direct_slot_off);
        // WindJitDirectSlot_t: +0 target_pc (i64), +8 target_fn (ptr)
        Value *fn_raw = B.CreateLoad(ptrTy, gep_bytes(B, slot_ptr, 8ULL), "d_fn");
        Value *fn_ptr = B.CreateBitCast(fn_raw, ptrTy, "d_fn_p");
        Value *has_fn = B.CreateICmpNE(fn_ptr, ConstantPointerNull::get(cast<PointerType>(ptrTy)), "has_dfn");

        BasicBlock *tail_call_bb = BasicBlock::Create(Ctx, "tail_dir", Fn);
        B.CreateCondBr(has_fn, tail_call_bb, slow_exit_bb);

        B.SetInsertPoint(tail_call_bb);
        CallInst *tc = B.CreateCall(Fn->getFunctionType(), fn_ptr, {cpu, rem, rt}, "tc_dir");
        tc->setTailCallKind(CallInst::TCK_MustTail);
        B.CreateRet(tc);
    } else {
        // Direct-mapped chain table lookup in rt->chain_pc / rt->chain_fn
        Value *idx = B.CreateAnd(
            B.CreateLShr(target_pc, ConstantInt::get(i64Ty, 3ULL)),
            ConstantInt::get(i64Ty, L.chain_mask), "ch_idx");
        Value *off8 = B.CreateMul(idx, ConstantInt::get(i64Ty, 8ULL));
        Value *pc_ptr = B.CreateInBoundsGEP(
            i8Ty, rt, B.CreateAdd(ConstantInt::get(i64Ty, L.rt_chain_pc_off), off8));
        Value *fn_slot_ptr = B.CreateInBoundsGEP(
            i8Ty, rt, B.CreateAdd(ConstantInt::get(i64Ty, L.rt_chain_fn_off), off8));

        LoadInst *key_ld = B.CreateLoad(i64Ty, pc_ptr, "ch_key");
        key_ld->setAtomic(AtomicOrdering::Acquire);
        Value *hit = B.CreateICmpEQ(key_ld, target_pc, "ch_hit");

        BasicBlock *tail_reg_bb = BasicBlock::Create(Ctx, "tail_reg", Fn);
        B.CreateCondBr(hit, tail_reg_bb, slow_exit_bb);

        B.SetInsertPoint(tail_reg_bb);
        LoadInst *fn_ld = B.CreateLoad(ptrTy, fn_slot_ptr, "ch_fn");
        fn_ld->setAtomic(AtomicOrdering::Acquire);
        CallInst *tc = B.CreateCall(Fn->getFunctionType(), fn_ld, {cpu, rem, rt}, "tc_reg");
        tc->setTailCallKind(CallInst::TCK_MustTail);
        B.CreateRet(tc);
    }

    // slow_exit_bb
    B.SetInsertPoint(slow_exit_bb);
    store_i64_off(B, cpu, L.reg_s_off + (uint64_t)L.reg_nip * 8ULL, target_pc);
    B.CreateRet(step_const);
}

void emit_helper_call_exit_or_merge(
    IRBuilder<> &B,
    const WindCpuLayout_t &L,
    Function *Fn,
    Value *cpu,
    Value *rt,
    Value *reg_val[16],
    uint16_t dirty_mask,
    uint64_t inst_pc,
    uint64_t steps_after,
    uint64_t expected_gen,
    uint32_t expected_ver,
    Value *call_ok_val,
    bool writes_rd,
    uint8_t rd_reg,
    Value *loaded_val,
    BasicBlock *merge_bb
) {
    auto &Ctx = Fn->getContext();
    auto *i32Ty = B.getInt32Ty();
    auto *i64Ty = B.getInt64Ty();

    Value *failed = B.CreateICmpEQ(call_ok_val, ConstantInt::get(i32Ty, 0), "h_fail");
    BasicBlock *fail_bb = BasicBlock::Create(Ctx, "h_fault", Fn);
    BasicBlock *ok_bb = BasicBlock::Create(Ctx, "h_ok", Fn);
    B.CreateCondBr(failed, fail_bb, ok_bb);

    // Fault path: do NOT overwrite NIP (cpu_raise_exception already set it!) and do NOT write rd
    B.SetInsertPoint(fail_bb);
    B.CreateRet(ConstantInt::get(i64Ty, steps_after));

    // Success path: check whether runtime state changed (halt/wait/IE/gen/region_version)
    B.SetInsertPoint(ok_bb);
    Value *state_ok = emit_runtime_state_ok(B, L, cpu, rt, expected_gen, expected_ver, "h");
    BasicBlock *chg_bb = BasicBlock::Create(Ctx, "h_chg", Fn);
    B.CreateCondBr(state_ok, merge_bb, chg_bb);

    // State changed after helper: commit loaded value (if any) and next PC, exit immediately
    B.SetInsertPoint(chg_bb);
    if (writes_rd && loaded_val != nullptr) {
        if (rd_reg == L.reg_nip) {
            store_i64_off(B, cpu, L.reg_s_off + (uint64_t)L.reg_nip * 8ULL, loaded_val);
        } else {
            store_i64_off(B, cpu, L.reg_s_off + (uint64_t)rd_reg * 8ULL, loaded_val);
            store_i64_off(B, cpu, L.reg_s_off + (uint64_t)L.reg_nip * 8ULL, ConstantInt::get(i64Ty, inst_pc + 8ULL));
        }
    } else {
        store_i64_off(B, cpu, L.reg_s_off + (uint64_t)L.reg_nip * 8ULL, ConstantInt::get(i64Ty, inst_pc + 8ULL));
    }
    B.CreateRet(ConstantInt::get(i64Ty, steps_after));
    (void)reg_val;
    (void)dirty_mask;
}

FunctionCallee get_decl_helper(
    Module &M,
    const char *name,
    FunctionType *fty
) {
    Function *f = M.getFunction(name);
    if (f == nullptr) {
        f = Function::Create(fty, Function::ExternalLinkage, name, M);
    }
    return FunctionCallee(fty, f);
}

} // namespace

struct WindOrcJit {
    OrcEngine eng;
};

extern "C" {

WindOrcJit_t *wind_orc_create(const WindCpuLayout_t *layout, bool dump_ir) {
    if (layout == nullptr) {
        return nullptr;
    }
    try {
        init_llvm_native_once();
        auto eng = std::make_unique<OrcEngine>();
        eng->layout = *layout;
        eng->dump_ir = dump_ir;
        eng->verify_ir = false;

        auto jtmb_exp = JITTargetMachineBuilder::detectHost();
        if (!jtmb_exp) {
            consumeError(jtmb_exp.takeError());
            return nullptr;
        }
        JTMB = std::move(*jtmb_exp);
        JTMB.setRelocationModel(Reloc::PIC_);
        JTMB.setCodeGenOptLevel(CodeGenOptLevel::Default);
        JTMB.getOptions().EmulatedTLS = false;

        LLJITBuilder builder;
        builder.setJITTargetMachineBuilder(std::move(JTMB))
            .setLinkProcessSymbolsByDefault(false)
            .setPlatformSetUp(setUpInactivePlatform);
        auto jit_exp = builder.create();
        if (!jit_exp) {
            consumeError(jit_exp.takeError());
            return nullptr;
        }
        eng->jit = std::move(*jit_exp);
        eng->main_jd = &eng->jit->getMainJITDylib();

        // Register C runtime helpers explicitly via absoluteSymbols (no -rdynamic dependency!)
        auto &ES = eng->jit->getExecutionSession();
        MangleAndInterner mangle(ES, eng->jit->getDataLayout());
        JITSymbolFlags callable_flags = JITSymbolFlags::Exported | JITSymbolFlags::Callable;

        SymbolMap syms;
        syms[mangle("wind_jit_helper_read_u64")] = ExecutorSymbolDef(
            ExecutorAddr::fromPtr(&wind_jit_helper_read_u64), callable_flags);
        syms[mangle("wind_jit_helper_write_u64")] = ExecutorSymbolDef(
            ExecutorAddr::fromPtr(&wind_jit_helper_write_u64), callable_flags);
        syms[mangle("wind_jit_helper_aload")] = ExecutorSymbolDef(
            ExecutorAddr::fromPtr(&wind_jit_helper_aload), callable_flags);
        syms[mangle("wind_jit_helper_stra")] = ExecutorSymbolDef(
            ExecutorAddr::fromPtr(&wind_jit_helper_stra), callable_flags);
        syms[mangle("wind_jit_helper_notify_write")] = ExecutorSymbolDef(
            ExecutorAddr::fromPtr(&wind_jit_helper_notify_write), callable_flags);
        if (auto err = eng->main_jd->define(absoluteSymbols(std::move(syms)))) {
            consumeError(std::move(err));
            return nullptr;
        }

        // Register lightweight scalar IR optimization pipeline
        PassBuilder PB;
        PB.registerModuleAnalyses(eng->mam);
        PB.registerCGSCCAnalyses(eng->cgam);
        PB.registerFunctionAnalyses(eng->fam);
        PB.registerLoopAnalyses(eng->lam);
        PB.crossRegisterProxies(eng->lam, eng->fam, eng->cgam, eng->mam);

        OrcEngine *eng_ptr = eng.get();
        eng->jit->getIRTransformLayer().setTransform(
            [eng_ptr](ThreadSafeModule tsm, MaterializationResponsibility &R) -> Expected<ThreadSafeModule> {
                (void)R;
                tsm.withModuleDo([eng_ptr](Module &M) {
                    Function *fn = nullptr;
                    for (Function &F : M) {
                        if (!F.isDeclaration()) {
                            fn = &F;
                            break;
                        }
                    }
                    if (fn == nullptr) {
                        return;
                    }
                    if (eng_ptr->verify_ir) {
                        if (verifyFunction(*fn, &errs())) {
                            fprintf(stderr, "[WIND-JIT] LLVM IR verification failed before opts\n");
                        }
                    }
                    FunctionPassManager FPM;
                    FPM.addPass(InstCombinePass());
                    FPM.addPass(GVNPass());
                    FPM.addPass(SimplifyCFGPass());
                    FPM.run(*fn, eng_ptr->fam);
                });
                return std::move(tsm);
            }
        );

        return new WindOrcJit{std::move(*eng)};
    } catch (...) {
        return nullptr;
    }
}

void wind_orc_destroy(WindOrcJit_t *orc) {
    if (orc == nullptr) {
        return;
    }
    try {
        delete orc;
    } catch (...) {
    }
}

bool wind_orc_begin_generation(WindOrcJit_t *orc, uint64_t generation) {
    if (orc == nullptr || !orc->eng.jit) {
        return false;
    }
    try {
        OrcEngine &E = orc->eng;
        auto &ES = E.jit->getExecutionSession();
        if (E.active_jd != nullptr) {
            if (auto err = ES.removeJITDylib(*E.active_jd)) {
                consumeError(std::move(err));
                return false;
            }
            E.active_jd = nullptr;
        }
        std::string jd_name = "wind_g_" + std::to_string(generation);
        auto jd_exp = ES.createBareJITDylib(jd_name);
        if (!jd_exp) {
            consumeError(jd_exp.takeError());
            return false;
        }
        E.active_jd = &(*jd_exp);
        E.active_jd->addToLinkOrder(*E.main_jd, JITDylibLookupFlags::MatchExportedSymbolsOnly);
        E.current_gen = generation;
        return true;
    } catch (...) {
        return false;
    }
}

bool wind_orc_compile_block(
    WindOrcJit_t *orc,
    const WindJitBlockDesc_t *desc,
    WindJitBlockFn *fn_out
) {
    if (orc == nullptr || desc == nullptr || fn_out == nullptr || orc->eng.active_jd == nullptr) {
        return false;
    }
    try {
        OrcEngine &E = orc->eng;
        const WindCpuLayout_t &L = E.layout;
        uint64_t seq = E.block_seq.fetch_add(1, std::memory_order_relaxed);
        std::string sym = "wb_" + std::to_string(desc->block_generation)
            + "_" + std::to_string(desc->start_pc) + "_" + std::to_string(seq);

        auto Ctx = std::make_unique<LLVMContext>();
        auto M = std::make_unique<Module>(sym, *Ctx);
        M->setDataLayout(E.jit->getDataLayout());
        M->setTargetTriple(E.jit->getTargetTriple().str());

        IRBuilder<> B(*Ctx);
        auto *i8Ty = B.getInt8Ty();
        auto *i32Ty = B.getInt32Ty();
        auto *i64Ty = B.getInt64Ty();
        auto *ptrTy = B.getPtrTy();

        // Block signature: uint64_t(CPU_t *cpu, uint64_t chain_budget, void *runtime)
        FunctionType *fnTy = FunctionType::get(i64Ty, {ptrTy, i64Ty, ptrTy}, false);
        Function *Fn = Function::Create(fnTy, Function::ExternalLinkage, sym, M.get());
        Value *cpu = Fn->getArg(0);
        Value *chain_budget = Fn->getArg(1);
        Value *rt = Fn->getArg(2);
        cpu->setName("cpu");
        chain_budget->setName("budget");
        rt->setName("rt");

        // Declare C helpers
        FunctionType *readTy = FunctionType::get(i32Ty, {ptrTy, ptrTy, i64Ty, ptrTy}, false);
        FunctionType *writeTy = FunctionType::get(i32Ty, {ptrTy, ptrTy, i64Ty, i64Ty}, false);
        FunctionType *aloadTy = FunctionType::get(i32Ty, {ptrTy, ptrTy, i64Ty, ptrTy}, false);
        FunctionType *straTy = FunctionType::get(i32Ty, {ptrTy, ptrTy, i64Ty, i64Ty}, false);
        FunctionType *notifyTy = FunctionType::get(i32Ty, {ptrTy, i64Ty, i64Ty}, false);
        FunctionCallee fn_read = get_decl_helper(*M, "wind_jit_helper_read_u64", readTy);
        FunctionCallee fn_write = get_decl_helper(*M, "wind_jit_helper_write_u64", writeTy);
        FunctionCallee fn_aload = get_decl_helper(*M, "wind_jit_helper_aload", aloadTy);
        FunctionCallee fn_stra = get_decl_helper(*M, "wind_jit_helper_stra", straTy);
        FunctionCallee fn_notify = get_decl_helper(*M, "wind_jit_helper_notify_write", notifyTy);

        BasicBlock *entry = BasicBlock::Create(*Ctx, "entry", Fn);
        B.SetInsertPoint(entry);

        Value *reg_val[16] = {nullptr};
        uint16_t dirty_mask = 0;

        // Pre-scan which guest registers are read before written so we don't load dead regs
        uint16_t need_load_mask = 0;
        uint16_t written_so_far = 0;
        for (uint32_t i = 0; i < desc->inst_count; i++) {
            const WindJitDecodedOp_t &op = desc->ops[i];
            switch (op.kind) {
                case WIND_JOP_COPY:
                    if (op.s1 != L.reg_nip && ((written_so_far & (1U << op.s1)) == 0)) {
                        need_load_mask |= (uint16_t)(1U << op.s1);
                    }
                    if (op.rd != L.reg_nip) written_so_far |= (uint16_t)(1U << op.rd);
                    break;
                case WIND_JOP_ALU:
                    if ((op.flags & 0x01U) == 0 && op.s1 != L.reg_nip && ((written_so_far & (1U << op.s1)) == 0)) {
                        need_load_mask |= (uint16_t)(1U << op.s1);
                    }
                    if ((op.flags & 0x02U) == 0 && op.s2 != L.reg_nip && ((written_so_far & (1U << op.s2)) == 0)) {
                        need_load_mask |= (uint16_t)(1U << op.s2);
                    }
                    if (op.rd != L.reg_nip) written_so_far |= (uint16_t)(1U << op.rd);
                    break;
                case WIND_JOP_LOAD:
                case WIND_JOP_ALOAD:
                    if (op.s1 != L.reg_nip && ((written_so_far & (1U << op.s1)) == 0)) {
                        need_load_mask |= (uint16_t)(1U << op.s1);
                    }
                    if (op.rd != L.reg_nip) written_so_far |= (uint16_t)(1U << op.rd);
                    break;
                case WIND_JOP_STR:
                case WIND_JOP_ASTR:
                    if (op.s1 != L.reg_nip && ((written_so_far & (1U << op.s1)) == 0)) {
                        need_load_mask |= (uint16_t)(1U << op.s1);
                    }
                    if (op.rd != L.reg_nip && ((written_so_far & (1U << op.rd)) == 0)) {
                        need_load_mask |= (uint16_t)(1U << op.rd);
                    }
                    break;
                case WIND_JOP_STRA:
                    if (op.s1 != L.reg_nip && ((written_so_far & (1U << op.s1)) == 0)) {
                        need_load_mask |= (uint16_t)(1U << op.s1);
                    }
                    if (op.rd != L.reg_nip && ((written_so_far & (1U << op.rd)) == 0)) {
                        need_load_mask |= (uint16_t)(1U << op.rd);
                    }
                    break;
                case WIND_JOP_STRAI:
                    if (op.rd != L.reg_nip && ((written_so_far & (1U << op.rd)) == 0)) {
                        need_load_mask |= (uint16_t)(1U << op.rd);
                    }
                    break;
                case WIND_JOP_JMP:
                    if ((op.flags & 0x04U) != 0 && op.target_reg != L.reg_nip && ((written_so_far & (1U << op.target_reg)) == 0)) {
                        need_load_mask |= (uint16_t)(1U << op.target_reg);
                    }
                    break;
                case WIND_JOP_JZ:
                case WIND_JOP_JNZ:
                    if (op.s1 != L.reg_nip && ((written_so_far & (1U << op.s1)) == 0)) {
                        need_load_mask |= (uint16_t)(1U << op.s1);
                    }
                    if ((op.flags & 0x04U) != 0 && op.target_reg != L.reg_nip && ((written_so_far & (1U << op.target_reg)) == 0)) {
                        need_load_mask |= (uint16_t)(1U << op.target_reg);
                    }
                    break;
                default:
                    break;
            }
        }
        for (uint8_t r = 0; r < 16U; r++) {
            if (r != L.reg_nip && (need_load_mask & (1U << r)) != 0) {
                reg_val[r] = load_i64_off(B, cpu, L.reg_s_off + (uint64_t)r * 8ULL, "r");
            }
        }

        uint32_t slot_base_off = L.rt_direct_slots_off + desc->slot_pair_id * 2U * (uint32_t)sizeof(WindJitDirectSlot_t);
        uint32_t slot0_off = slot_base_off;
        uint32_t slot1_off = slot_base_off + (uint32_t)sizeof(WindJitDirectSlot_t);

        bool block_done = false;

        for (uint32_t idx = 0; idx < desc->inst_count && !block_done; idx++) {
            const WindJitDecodedOp_t &op = desc->ops[idx];
            uint64_t steps_after = (uint64_t)idx + 1ULL;

            switch (op.kind) {
                case WIND_JOP_HALT: {
                    emit_flush_dirty_regs(B, L, cpu, reg_val, dirty_mask);
                    store_i64_off(B, cpu, L.reg_s_off + (uint64_t)L.reg_nip * 8ULL, ConstantInt::get(i64Ty, op.pc + 8ULL));
                    store_i8_off(B, cpu, L.is_halt_off, ConstantInt::get(i8Ty, 1));
                    B.CreateRet(ConstantInt::get(i64Ty, steps_after));
                    block_done = true;
                    break;
                }
                case WIND_JOP_COPY: {
                    Value *v = emit_load_guest_reg(B, L, cpu, reg_val, op.s1, op.pc);
                    if (op.rd == L.reg_nip) {
                        emit_block_exit(
                            B, L, Fn, cpu, chain_budget, rt, reg_val, dirty_mask,
                            steps_after, desc->block_generation, desc->block_region_version,
                            true, v, 0, slot0_off);
                        block_done = true;
                    } else {
                        if (op.s1 != op.rd) {
                            reg_val[op.rd] = v;
                            dirty_mask |= (uint16_t)(1U << op.rd);
                        }
                    }
                    break;
                }
                case WIND_JOP_ALU: {
                    Value *lv = (op.flags & 0x01U) != 0
                        ? ConstantInt::get(i64Ty, op.imm1)
                        : emit_load_guest_reg(B, L, cpu, reg_val, op.s1, op.pc);
                    Value *rv = (op.flags & 0x02U) != 0
                        ? ConstantInt::get(i64Ty, op.imm2)
                        : emit_load_guest_reg(B, L, cpu, reg_val, op.s2, op.pc);
                    Value *res = nullptr;
                    switch (op.sub_op) {
                        case WIND_ALU_SADD:
                            res = B.CreateAdd(lv, rv, "add");
                            break;
                        case WIND_ALU_SSUB:
                            res = B.CreateSub(lv, rv, "sub");
                            break;
                        case WIND_ALU_NANDT: {
                            Value *a = B.CreateAnd(lv, rv);
                            res = B.CreateXor(a, ConstantInt::get(i64Ty, UINT64_MAX), "nandt");
                            break;
                        }
                        case WIND_ALU_LGR: {
                            Value *cmp = B.CreateICmpUGT(lv, rv);
                            res = B.CreateZExt(cmp, i64Ty, "lgr");
                            break;
                        }
                        case WIND_ALU_LSFT:
                        case WIND_ALU_LRSFT: {
                            // Wind ISA: shift >= 64 yields 0 (guard against LLVM shift poison!)
                            Value *ok = B.CreateICmpULT(lv, ConstantInt::get(i64Ty, 64ULL));
                            Value *safe_amt = B.CreateSelect(ok, lv, ConstantInt::get(i64Ty, 0));
                            Value *shifted = (op.sub_op == WIND_ALU_LSFT)
                                ? B.CreateShl(rv, safe_amt)
                                : B.CreateLShr(rv, safe_amt);
                            res = B.CreateSelect(ok, shifted, ConstantInt::get(i64Ty, 0), "sh");
                            break;
                        }
                        default:
                            return false;
                    }
                    if (op.rd == L.reg_nip) {
                        emit_block_exit(
                            B, L, Fn, cpu, chain_budget, rt, reg_val, dirty_mask,
                            steps_after, desc->block_generation, desc->block_region_version,
                            true, res, 0, slot0_off);
                        block_done = true;
                    } else {
                        reg_val[op.rd] = res;
                        dirty_mask |= (uint16_t)(1U << op.rd);
                    }
                    break;
                }
                case WIND_JOP_LOAD: {
                    Value *addr = emit_load_guest_reg(B, L, cpu, reg_val, op.s1, op.pc);
                    Value *fast_ok = nullptr;
                    Value *host_page = nullptr;
                    Value *page_num = nullptr;
                    emit_data_fast_probe(B, L, cpu, rt, addr, L.perm_read, &fast_ok, &host_page, &page_num);

                    BasicBlock *fast_bb = BasicBlock::Create(*Ctx, "ld_fast", Fn);
                    BasicBlock *slow_bb = BasicBlock::Create(*Ctx, "ld_slow", Fn);
                    BasicBlock *merge_bb = BasicBlock::Create(*Ctx, "ld_mrg", Fn);
                    B.CreateCondBr(fast_ok, fast_bb, slow_bb);

                    // Fast path: direct host load
                    B.SetInsertPoint(fast_bb);
                    Value *pg_off = B.CreateAnd(addr, ConstantInt::get(i64Ty, L.page_mask), "ld_off");
                    Value *h_addr = B.CreateInBoundsGEP(i8Ty, host_page, pg_off);
                    Value *fast_val = B.CreateLoad(i64Ty, h_addr, "ld_v");
                    BasicBlock *fast_end_bb = B.GetInsertBlock();
                    B.CreateBr(merge_bb);

                    // Slow path: flush dirty regs, set NIP = pc+8, call cpu_guest_read_u64
                    B.SetInsertPoint(slow_bb);
                    emit_flush_dirty_regs(B, L, cpu, reg_val, dirty_mask);
                    store_i64_off(B, cpu, L.reg_s_off + (uint64_t)L.reg_nip * 8ULL, ConstantInt::get(i64Ty, op.pc + 8ULL));
                    Value *tmp_slot = B.CreateAlloca(i64Ty, nullptr, "ld_tmp");
                    Value *ok_i32 = B.CreateCall(fn_read, {cpu, rt, addr, tmp_slot}, "rd_ok");
                    Value *slow_val = B.CreateLoad(i64Ty, tmp_slot, "rd_v");
                    emit_helper_call_exit_or_merge(
                        B, L, Fn, cpu, rt, reg_val, dirty_mask, op.pc, steps_after,
                        desc->block_generation, desc->block_region_version,
                        ok_i32, true, op.rd, slow_val, merge_bb);
                    BasicBlock *slow_done_bb = B.GetInsertBlock();
                    B.CreateBr(merge_bb);

                    // Merge
                    B.SetInsertPoint(merge_bb);
                    PHINode *merged = B.CreatePHI(i64Ty, 2, "ld_res");
                    merged->addIncoming(fast_val, fast_end_bb);
                    merged->addIncoming(slow_val, slow_done_bb);

                    if (op.rd == L.reg_nip) {
                        emit_block_exit(
                            B, L, Fn, cpu, chain_budget, rt, reg_val, dirty_mask,
                            steps_after, desc->block_generation, desc->block_region_version,
                            true, merged, 0, slot0_off);
                        block_done = true;
                    } else {
                        reg_val[op.rd] = merged;
                        dirty_mask |= (uint16_t)(1U << op.rd);
                    }
                    break;
                }
                case WIND_JOP_STR:
                case WIND_JOP_ASTR:
                case WIND_JOP_STRAI: {
                    // In Wind ISA STR/ASTR/STRAI: address is in op.rd, value is in op.s1 (or op.imm2 for STRAI)
                    Value *addr = emit_load_guest_reg(B, L, cpu, reg_val, op.rd, op.pc);
                    Value *val = (op.kind == WIND_JOP_STRAI)
                        ? ConstantInt::get(i64Ty, op.imm2)
                        : emit_load_guest_reg(B, L, cpu, reg_val, op.s1, op.pc);

                    Value *fast_ok = nullptr;
                    Value *host_page = nullptr;
                    Value *page_num = nullptr;
                    emit_data_fast_probe(B, L, cpu, rt, addr, L.perm_write, &fast_ok, &host_page, &page_num);

                    BasicBlock *fast_bb = BasicBlock::Create(*Ctx, "st_fast", Fn);
                    BasicBlock *slow_bb = BasicBlock::Create(*Ctx, "st_slow", Fn);
                    BasicBlock *merge_bb = BasicBlock::Create(*Ctx, "st_mrg", Fn);
                    B.CreateCondBr(fast_ok, fast_bb, slow_bb);

                    // Fast path: store + self-modifying code_pages[page_num] check!
                    B.SetInsertPoint(fast_bb);
                    Value *pg_off = B.CreateAnd(addr, ConstantInt::get(i64Ty, L.page_mask), "st_off");
                    Value *h_addr = B.CreateInBoundsGEP(i8Ty, host_page, pg_off);
                    B.CreateStore(val, h_addr);

                    // Check rt->code_pages[page_num] != 0
                    Value *code_pages = load_ptr_off(B, rt, L.rt_code_pages_off, "cpages");
                    Value *cp_ptr = B.CreateInBoundsGEP(i8Ty, code_pages, page_num);
                    Value *cp_byte = B.CreateLoad(i8Ty, cp_ptr, "cp_b");
                    Value *is_code = B.CreateICmpNE(cp_byte, ConstantInt::get(i8Ty, 0), "is_code");

                    BasicBlock *smc_bb = BasicBlock::Create(*Ctx, "st_smc", Fn);
                    B.CreateCondBr(is_code, smc_bb, merge_bb);

                    // Self-modifying code detected -> notify_write and exit chain immediately!
                    B.SetInsertPoint(smc_bb);
                    emit_flush_dirty_regs(B, L, cpu, reg_val, dirty_mask);
                    B.CreateCall(fn_notify, {cpu, addr, ConstantInt::get(i64Ty, 8ULL)});
                    store_i64_off(B, cpu, L.reg_s_off + (uint64_t)L.reg_nip * 8ULL, ConstantInt::get(i64Ty, op.pc + 8ULL));
                    B.CreateRet(ConstantInt::get(i64Ty, steps_after));

                    // Slow path: flush dirty regs, set NIP = pc+8, call cpu_guest_write_u64
                    B.SetInsertPoint(slow_bb);
                    emit_flush_dirty_regs(B, L, cpu, reg_val, dirty_mask);
                    store_i64_off(B, cpu, L.reg_s_off + (uint64_t)L.reg_nip * 8ULL, ConstantInt::get(i64Ty, op.pc + 8ULL));
                    Value *ok_i32 = B.CreateCall(fn_write, {cpu, rt, addr, val}, "wr_ok");
                    emit_helper_call_exit_or_merge(
                        B, L, Fn, cpu, rt, reg_val, dirty_mask, op.pc, steps_after,
                        desc->block_generation, desc->block_region_version,
                        ok_i32, false, 0, nullptr, merge_bb);
                    B.CreateBr(merge_bb);

                    B.SetInsertPoint(merge_bb);
                    break;
                }
                case WIND_JOP_ALOAD: {
                    Value *addr = emit_load_guest_reg(B, L, cpu, reg_val, op.s1, op.pc);
                    emit_flush_dirty_regs(B, L, cpu, reg_val, dirty_mask);
                    store_i64_off(B, cpu, L.reg_s_off + (uint64_t)L.reg_nip * 8ULL, ConstantInt::get(i64Ty, op.pc + 8ULL));
                    Value *tmp_slot = B.CreateAlloca(i64Ty, nullptr, "ald_tmp");
                    Value *ok_i32 = B.CreateCall(fn_aload, {cpu, rt, addr, tmp_slot}, "ald_ok");
                    Value *val = B.CreateLoad(i64Ty, tmp_slot, "ald_v");
                    BasicBlock *merge_bb = BasicBlock::Create(*Ctx, "ald_mrg", Fn);
                    emit_helper_call_exit_or_merge(
                        B, L, Fn, cpu, rt, reg_val, dirty_mask, op.pc, steps_after,
                        desc->block_generation, desc->block_region_version,
                        ok_i32, true, op.rd, val, merge_bb);
                    B.CreateBr(merge_bb);
                    B.SetInsertPoint(merge_bb);
                    if (op.rd == L.reg_nip) {
                        emit_block_exit(
                            B, L, Fn, cpu, chain_budget, rt, reg_val, dirty_mask,
                            steps_after, desc->block_generation, desc->block_region_version,
                            true, val, 0, slot0_off);
                        block_done = true;
                    } else {
                        reg_val[op.rd] = val;
                        dirty_mask |= (uint16_t)(1U << op.rd);
                    }
                    break;
                }
                case WIND_JOP_STRA: {
                    Value *src_addr = emit_load_guest_reg(B, L, cpu, reg_val, op.s1, op.pc);
                    Value *dst_addr = emit_load_guest_reg(B, L, cpu, reg_val, op.rd, op.pc);
                    emit_flush_dirty_regs(B, L, cpu, reg_val, dirty_mask);
                    store_i64_off(B, cpu, L.reg_s_off + (uint64_t)L.reg_nip * 8ULL, ConstantInt::get(i64Ty, op.pc + 8ULL));
                    Value *ok_i32 = B.CreateCall(fn_stra, {cpu, rt, src_addr, dst_addr}, "stra_ok");
                    BasicBlock *merge_bb = BasicBlock::Create(*Ctx, "stra_mrg", Fn);
                    emit_helper_call_exit_or_merge(
                        B, L, Fn, cpu, rt, reg_val, dirty_mask, op.pc, steps_after,
                        desc->block_generation, desc->block_region_version,
                        ok_i32, false, 0, nullptr, merge_bb);
                    B.CreateBr(merge_bb);
                    B.SetInsertPoint(merge_bb);
                    break;
                }
                case WIND_JOP_JMP: {
                    if ((op.flags & 0x04U) != 0) {
                        Value *tval = emit_load_guest_reg(B, L, cpu, reg_val, op.target_reg, op.pc);
                        emit_block_exit(
                            B, L, Fn, cpu, chain_budget, rt, reg_val, dirty_mask,
                            steps_after, desc->block_generation, desc->block_region_version,
                            true, tval, 0, slot0_off);
                    } else {
                        emit_block_exit(
                            B, L, Fn, cpu, chain_budget, rt, reg_val, dirty_mask,
                            steps_after, desc->block_generation, desc->block_region_version,
                            false, nullptr, op.imm1, slot0_off);
                    }
                    block_done = true;
                    break;
                }
                case WIND_JOP_JZ:
                case WIND_JOP_JNZ: {
                    bool is_zero_branch = (op.kind == WIND_JOP_JZ);
                    bool cond_const = (op.s1 == L.reg_nip);
                    bool cond_val_const = ((op.pc + 8ULL) == 0ULL);

                    if (cond_const) {
                        bool take = is_zero_branch ? cond_val_const : !cond_val_const;
                        if (take) {
                            if ((op.flags & 0x04U) != 0) {
                                Value *tval = emit_load_guest_reg(B, L, cpu, reg_val, op.target_reg, op.pc);
                                emit_block_exit(
                                    B, L, Fn, cpu, chain_budget, rt, reg_val, dirty_mask,
                                    steps_after, desc->block_generation, desc->block_region_version,
                                    true, tval, 0, slot0_off);
                            } else {
                                emit_block_exit(
                                    B, L, Fn, cpu, chain_budget, rt, reg_val, dirty_mask,
                                    steps_after, desc->block_generation, desc->block_region_version,
                                    false, nullptr, op.imm1, slot0_off);
                            }
                        } else {
                            emit_block_exit(
                                B, L, Fn, cpu, chain_budget, rt, reg_val, dirty_mask,
                                steps_after, desc->block_generation, desc->block_region_version,
                                false, nullptr, op.pc + 8ULL, slot1_off);
                        }
                        block_done = true;
                        break;
                    }

                    Value *cval = emit_load_guest_reg(B, L, cpu, reg_val, op.s1, op.pc);
                    Value *take_cond = is_zero_branch
                        ? B.CreateICmpEQ(cval, ConstantInt::get(i64Ty, 0), "jz")
                        : B.CreateICmpNE(cval, ConstantInt::get(i64Ty, 0), "jnz");

                    BasicBlock *taken_bb = BasicBlock::Create(*Ctx, "br_taken", Fn);
                    BasicBlock *fall_bb = BasicBlock::Create(*Ctx, "br_fall", Fn);
                    B.CreateCondBr(take_cond, taken_bb, fall_bb);

                    // Taken edge (slot0)
                    B.SetInsertPoint(taken_bb);
                    if ((op.flags & 0x04U) != 0) {
                        Value *tval = emit_load_guest_reg(B, L, cpu, reg_val, op.target_reg, op.pc);
                        emit_block_exit(
                            B, L, Fn, cpu, chain_budget, rt, reg_val, dirty_mask,
                            steps_after, desc->block_generation, desc->block_region_version,
                            true, tval, 0, slot0_off);
                    } else {
                        emit_block_exit(
                            B, L, Fn, cpu, chain_budget, rt, reg_val, dirty_mask,
                            steps_after, desc->block_generation, desc->block_region_version,
                            false, nullptr, op.imm1, slot0_off);
                    }

                    // Fallthrough edge (slot1)
                    B.SetInsertPoint(fall_bb);
                    emit_block_exit(
                        B, L, Fn, cpu, chain_budget, rt, reg_val, dirty_mask,
                        steps_after, desc->block_generation, desc->block_region_version,
                        false, nullptr, op.pc + 8ULL, slot1_off);
                    block_done = true;
                    break;
                }
                default:
                    return false;
            }
        }

        // Fallthrough exit if block ended without an explicit terminator
        if (!block_done) {
            emit_block_exit(
                B, L, Fn, cpu, chain_budget, rt, reg_val, dirty_mask,
                (uint64_t)desc->inst_count, desc->block_generation, desc->block_region_version,
                false, nullptr, desc->fallthrough_pc, slot0_off);
        }

        if (E.dump_ir) {
            errs() << "===== WIND JIT IR " << sym << " =====\n" << *M << "\n";
        }

        ThreadSafeModule TSM(std::move(M), std::move(Ctx));
        if (auto err = E.jit->addIRModule(*E.active_jd, std::move(TSM))) {
            errs() << "addIRModule failed: " << err << "\n";
            consumeError(std::move(err));
            return false;
        }
        auto addr_exp = E.jit->lookup(*E.active_jd, sym);
        if (!addr_exp) {
            errs() << "lookup failed for " << sym << ": " << addr_exp.takeError() << "\n";
            return false;
        }
        *fn_out = addr_exp->toPtr<WindJitBlockFn>();
        return true;
    } catch (...) {
        return false;
    }
}

bool wind_orc_verify_ir(const WindOrcJit_t *orc) {
    return orc != nullptr && orc->eng.verify_ir;
}

void wind_orc_set_verify_ir(WindOrcJit_t *orc, bool enable) {
    if (orc != nullptr) {
        orc->eng.verify_ir = enable;
    }
}

} // extern "C"