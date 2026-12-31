// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "compiler.h"
#include "machine_code.h"

#include <llvm/Analysis/AliasAnalysis.h>
#include <llvm/Analysis/AssumptionCache.h>
#include <llvm/Analysis/LoopInfo.h>
#include <llvm/Analysis/OptimizationRemarkEmitter.h>
#include <llvm/Analysis/ProfileSummaryInfo.h>
#include <llvm/Analysis/ScalarEvolution.h>
#include <llvm/Analysis/ScalarEvolutionExpressions.h>
#include <llvm/Analysis/TargetLibraryInfo.h>
#include <llvm/Analysis/TargetTransformInfo.h>
#include <llvm/Analysis/TargetTransformInfoImpl.h>
#include <llvm/Analysis/ValueTracking.h>
#include <llvm/IR/Dominators.h>
#include <llvm/IR/InstIterator.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/PassInstrumentation.h>
#include <llvm/IR/PassManager.h>
#include <llvm/Transforms/Scalar/LoopUnrollPass.h>
#include <llvm/Transforms/Scalar/SROA.h>
#include <llvm/Transforms/Utils/LoopUtils.h>
#include <set>

namespace compiler {
namespace {

constexpr uint64_t kMostInstructions = 8192;

// The private variable that an instruction leads into by an index that only the running function knows, which keeps it out of registers.
const llvm::Value *indexedVariable(const llvm::Instruction &instruction) {
    auto *step = llvm::dyn_cast<llvm::GetElementPtrInst>(&instruction);
    auto *variable = step && !step->hasAllConstantIndices() ? llvm::getUnderlyingObject(step) : nullptr;
    return llvm::isa_and_nonnull<llvm::AllocaInst>(variable) ? variable : nullptr;
}

size_t indexedVariables(const llvm::Module &module) {
    std::set<const llvm::Value *> variables;
    for (auto &function : module)
        for (auto &instruction : llvm::instructions(function)) variables.insert(indexedVariable(instruction));
    variables.erase(nullptr);
    return variables.size();
}

// How many times the loops around it that must be unrolled will repeat what is in LOOP.
uint64_t copiesOf(const llvm::Loop *loop, llvm::ScalarEvolution &evolution) {
    uint64_t copies = 1;
    for (; loop; loop = loop->getParentLoop())
        if (llvm::hasUnrollTransformation(loop) == llvm::TM_ForcedByUser) copies = llvm::SaturatingMultiply(copies, uint64_t(std::max(1u, evolution.getSmallConstantTripCount(loop))));
    return copies;
}

// Allows a loop whose counter indexes a private variable all the room that its function has left, where LLVM stops at 150 instructions. MARKED
// is the function's size once the loops that must be unrolled are.
class Unrolling final : public llvm::TargetTransformInfoImplCRTPBase<Unrolling> {
public:
    Unrolling(const llvm::DataLayout &layout, const uint64_t &marked) : TargetTransformInfoImplCRTPBase(layout), marked(marked) {}

    void getUnrollingPreferences(llvm::Loop *loop, llvm::ScalarEvolution &evolution, llvm::TargetTransformInfo::UnrollingPreferences &preferences,
                                 llvm::OptimizationRemarkEmitter *) const override {
        const auto counts = [&](const llvm::SCEV *part) {
            auto *counter = llvm::dyn_cast<llvm::SCEVAddRecExpr>(part);
            return counter && counter->getLoop() == loop;
        };
        const auto indexes = [&](const llvm::Instruction &instruction) {
            return indexedVariable(instruction) && llvm::any_of(llvm::cast<llvm::GetElementPtrInst>(instruction).indices(), [&](const llvm::Use &index) {
                return evolution.isSCEVable(index->getType()) && llvm::SCEVExprContains(evolution.getSCEV(index), counts);
            });
        };
        if (llvm::none_of(loop->blocks(), [&](const llvm::BasicBlock *block) { return llvm::any_of(*block, indexes); })) return;
        const uint64_t size = std::max<uint64_t>(marked, loop->getHeader()->getParent()->getInstructionCount());
        const uint64_t room = (kMostInstructions - std::min(kMostInstructions, size)) / copiesOf(loop, evolution);
        if (room <= preferences.Threshold) return;
        preferences.Threshold = room;
        preferences.MaxPercentThresholdBoost = 100;
    }

private:
    const uint64_t &marked;
};

// Metal's front end marks loops for its back end to unroll. Variables indexed by a loop's counter fit in registers only after that. NIR
// unrolls the short ones. Leaves a function alone that would grow beyond reason (MPS's recurrent networks).
void unrollLoops(llvm::Function &function) {
    uint64_t unrolled = 0;
    llvm::ModuleAnalysisManager modules;
    llvm::FunctionAnalysisManager functions;
    modules.registerPass([] { return llvm::PassInstrumentationAnalysis(); });
    modules.registerPass([] { return llvm::ProfileSummaryAnalysis(); });
    functions.registerPass([] { return llvm::PassInstrumentationAnalysis(); });
    functions.registerPass([&] { return llvm::ModuleAnalysisManagerFunctionProxy(modules); });
    functions.registerPass([] { return llvm::DominatorTreeAnalysis(); });
    functions.registerPass([] { return llvm::LoopAnalysis(); });
    functions.registerPass([] { return llvm::AssumptionAnalysis(); });
    functions.registerPass([] { return llvm::TargetLibraryAnalysis(); });
    functions.registerPass([&] {
        return llvm::TargetIRAnalysis([&](const llvm::Function &f) { return llvm::TargetTransformInfo(std::make_unique<Unrolling>(f.getDataLayout(), unrolled)); });
    });
    functions.registerPass([] { return llvm::ScalarEvolutionAnalysis(); });
    functions.registerPass([] { return llvm::OptimizationRemarkEmitterAnalysis(); });
    functions.registerPass([] { return llvm::AAManager(); });

    auto &loops = functions.getResult<llvm::LoopAnalysis>(function);
    auto &evolution = functions.getResult<llvm::ScalarEvolutionAnalysis>(function);
    for (auto &block : function) unrolled = llvm::SaturatingMultiplyAdd(copiesOf(loops.getLoopFor(&block), evolution), uint64_t(block.size()), unrolled);
    if (unrolled > kMostInstructions) return;

    llvm::FunctionPassManager passes;
    passes.addPass(llvm::LoopUnrollPass(llvm::LoopUnrollOptions(2).setPartial(false).setRuntime(false).setPeeling(false)));
    passes.addPass(llvm::SROAPass(llvm::SROAOptions::PreserveCFG));
    passes.run(function, functions);
}

}  // namespace

struct Compiler::State {
    CodeGenerator generator;
};

Compiler::Compiler(std::unique_ptr<State> state) : state(std::move(state)) {}
Compiler::~Compiler() = default;

std::unique_ptr<Compiler> Compiler::create(std::string &error) try {
    return std::unique_ptr<Compiler>(new Compiler(std::make_unique<State>()));
} catch (const std::exception &e) {
    error = e.what();
    return nullptr;
}

std::variant<std::vector<uint8_t>, std::string> Compiler::compile(std::span<const uint8_t> bitcode, const shader::CompileKey &key,
                                                                  std::span<const uint8_t> libraries, std::string &name) try {
    llvm::LLVMContext context;
    auto module = readModule(bitcode, libraries, context);
    EntryPoint entry = readEntryPoint(*module, name);
    if (entry.stage != key.stage) return "The function is not of the stage its key names";
    if (key.codedTextures && key.stage != shader::Stage::Fragment && key.stage != shader::Stage::Compute)
        return "Textures of video or BGR10_XR are supported only in fragment functions and kernels";
    if (entry.patchVertices != key.tessellation.vertices) return "The function is not made for the pipeline's patches";

    struct Reply {
        std::vector<uint8_t> bytes;
        unsigned privateAccesses;
    };
    shader::CompileKey dispatched = key;               // by an encoder
    if (key.stage == shader::Stage::Compute) dispatched.takesCommands = 0;
    auto translate = [&](const EntryPoint &entry, llvm::Module &module) {
        auto [stages, drawing, stage] = Translator(entry, module, dispatched, state->generator.options()).run();
        Reply reply{std::vector<uint8_t>(sizeof stage)};
        reply.privateAccesses = state->generator.generate(std::move(stages), dispatched, entry.maxTotalThreads, stage, reply.bytes);
        if (!drawing.empty()) {
            shader::CompileKey drawn = dispatched;
            drawn.takesCommands = key.stage == shader::Stage::Mesh;             // each of its draws is a command
            shader::CompiledStage taken{};
            state->generator.generate(std::move(drawing), drawn, 0, taken, reply.bytes);
            std::copy_n(taken.codeBytes, 2, stage.codeBytes + 1);
        }
        memcpy(reply.bytes.data(), &stage, sizeof stage);
        return reply;
    };
    Reply reply = translate(entry, *module);
    if (const size_t before = reply.privateAccesses ? indexedVariables(*module) : 0) try {
        auto shorter = readModule(bitcode, libraries, context);
        const EntryPoint start = readEntryPoint(*shorter, name);
        for (auto &function : *shorter)
            if (!function.isDeclaration()) unrollLoops(function);
        if (indexedVariables(*shorter) < before)
            if (Reply unrolled = translate(start, *shorter); unrolled.privateAccesses < reply.privateAccesses) {
                reply = std::move(unrolled);
                entry = start;
                module = std::move(shorter);
            }
    } catch (const Refusal &) {}                       // unrolled, a function may be more than the back end takes
    if (dispatched != key) {                           // the kernel once more, for commands
        shader::CompiledStage stage;
        memcpy(&stage, reply.bytes.data(), sizeof stage);
        Translator translator(entry, *module, key, state->generator.options());
        translator.stage.threadgroupBytes = stage.threadgroupBytes;
        auto [stages, drawing, taken] = translator.run();
        state->generator.generate(std::move(stages), key, stage.maxTotalThreads, taken, reply.bytes);
        stage.key = key;
        stage.maxTotalThreads = taken.maxTotalThreads;
        stage.codeBytes[1] = taken.codeBytes[0];
        memcpy(reply.bytes.data(), &stage, sizeof stage);
    }
    return std::move(reply.bytes);
} catch (const std::exception &e) {
    return std::string(e.what());
}

}  // namespace compiler
