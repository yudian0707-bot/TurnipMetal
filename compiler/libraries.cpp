// SPDX-License-Identifier: BSD-2-Clause-Patent
// Dynamic libraries. The GPU has no call that leaves a program, so what a function takes from a library becomes part of its module.
#include "air.h"

#include <list>
#include <llvm/Bitcode/BitcodeReader.h>
#include <llvm/IR/DebugInfo.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/Endian.h>
#include <llvm/Support/MemoryBuffer.h>
#include <llvm/Transforms/Utils/Cloning.h>
#include <llvm/Transforms/Utils/ModuleUtils.h>

namespace compiler {
namespace {

std::unique_ptr<llvm::Module> parse(llvm::StringRef bitcode, const char *what, llvm::LLVMContext &context) {
    auto module = llvm::parseBitcodeFile(llvm::MemoryBufferRef(bitcode, what), context);
    if (!module) throw Refusal("The bitcode of a " + std::string(what) + " cannot be read: " + llvm::toString(module.takeError()));
    return std::move(*module);
}

// The part of FILE that its header says is bitcode. That of a dynamic library is one module.
llvm::StringRef bitcodeOf(llvm::StringRef file) {
    constexpr size_t start = 72, size = 80, header = 88;
    if (file.size() < header || !file.starts_with("MTLB")) throw Refusal("A dynamic library cannot be read");
    const uint64_t at = llvm::support::endian::read64le(file.data() + start), bytes = llvm::support::endian::read64le(file.data() + size);
    if (at > file.size() || bytes > file.size() - at) throw Refusal("A dynamic library is cut short");
    return file.substr(at, bytes);
}

// Copies out of a library what a module needs of it.
class Library final : llvm::ValueMaterializer {
public:
    Library(std::unique_ptr<llvm::Module> from, llvm::Module &module) : library(std::move(from)), module(module) { llvm::StripDebugInfo(*library); }

    // Whether DECLARED now has the body that it has here.
    bool define(llvm::Function &declared) {
        auto *body = copied.lookup(&declared);
        if (!body && !declared.hasLocalLinkage()) body = exported(library->getFunction(declared.getName()));
        if (!body) return false;
        if (!sameShape(declared.getFunctionType(), body->getFunctionType()))
            throw Refusal("A dynamic library has another " + declared.getName().str());
        for (unsigned i = 0; i < body->arg_size(); ++i) map[body->getArg(i)] = declared.getArg(i);
        map[body] = &declared;
        llvm::SmallVector<llvm::ReturnInst *, 8> returns;
        llvm::CloneFunctionInto(&declared, body, map, llvm::CloneFunctionChangeType::DifferentModule, returns, "", nullptr, nullptr, this);
        initialize();
        return true;
    }
    bool define(llvm::GlobalVariable &declared) {
        auto *value = declared.hasLocalLinkage() ? nullptr : exported(library->getNamedGlobal(declared.getName()));
        if (!value) return false;
        map[value] = &declared;
        declared.setConstant(value->isConstant());
        declared.setInitializer(mapped(value->getInitializer()));
        initialize();
        return true;
    }

    // The samplers that went along keep their states.
    void finish() {
        if (auto *states = library->getNamedMetadata("air.sampler_states"))
            for (auto *node : states->operands())
                if (auto *value = llvm::dyn_cast_or_null<llvm::ValueAsMetadata>(node->getOperand(1)); value && map.count(value->getValue()))
                    module.getOrInsertNamedMetadata("air.sampler_states")->addOperand(llvm::MapMetadata(node, map));
    }

private:
    template <typename Value> static Value *exported(Value *value) {
        return value && !value->isDeclaration() && !value->hasLocalLinkage() ? value : nullptr;
    }
    llvm::Constant *mapped(const llvm::Constant *value) { return llvm::MapValue(value, map, llvm::RF_None, nullptr, this); }

    llvm::Value *materialize(llvm::Value *value) override {
        if (auto *f = llvm::dyn_cast<llvm::Function>(value)) {
            if (f->isDeclaration()) return module.getOrInsertFunction(f->getName(), f->getFunctionType(), f->getAttributes()).getCallee();
            auto *copy = llvm::Function::Create(f->getFunctionType(), llvm::GlobalValue::InternalLinkage, f->getName(), module);
            copied[copy] = f;
            return copy;
        }
        auto *g = llvm::dyn_cast<llvm::GlobalVariable>(value);
        if (!g) return nullptr;
        if (auto *known = g->isDeclaration() ? module.getNamedGlobal(g->getName()) : nullptr) return known;
        const auto linkage = g->isDeclaration() ? llvm::GlobalValue::ExternalLinkage : llvm::GlobalValue::InternalLinkage;
        auto *copy = new llvm::GlobalVariable(module, g->getValueType(), g->isConstant(), linkage, nullptr, g->getName(), nullptr,
                                              llvm::GlobalValue::NotThreadLocal, g->getAddressSpace());
        copy->copyAttributesFrom(g);
        map[g] = copy;
        if (g->hasInitializer()) copy->setInitializer(mapped(g->getInitializer()));
        return copy;
    }

    // The program scope constants that nothing folded.
    void initialize() {
        if (std::exchange(initialized, true)) return;
        if (auto *list = library->getNamedGlobal("llvm.global_ctors"); list && list->hasInitializer())
            for (auto &item : list->getInitializer()->operands())
                if (auto *f = llvm::dyn_cast<llvm::Function>(llvm::cast<llvm::Constant>(item)->getAggregateElement(1)->stripPointerCasts()))
                    llvm::appendToGlobalCtors(module, llvm::cast<llvm::Function>(mapped(f)), 0);
    }

    std::unique_ptr<llvm::Module> library;
    llvm::Module &module;
    llvm::ValueToValueMapTy map;
    llvm::DenseMap<const llvm::Function *, const llvm::Function *> copied;                    // the library's own, which get their bodies later
    bool initialized = false;
};

}  // namespace

// Structures of two modules are different types, by whatever name, and so is what is made of them. Any other type there is once.
bool sameShape(const llvm::Type *one, const llvm::Type *other) {
    if (one == other) return true;
    if (one->getTypeID() != other->getTypeID()) return false;
    if (one->isArrayTy()) {
        if (one->getArrayNumElements() != other->getArrayNumElements()) return false;
    } else if (auto *structure = llvm::dyn_cast<llvm::StructType>(one)) {
        if (structure->isPacked() != llvm::cast<llvm::StructType>(other)->isPacked()) return false;
    } else if (!one->isFunctionTy() || one->isFunctionVarArg() != other->isFunctionVarArg()) return false;
    return std::ranges::equal(one->subtypes(), other->subtypes(), sameShape);
}

std::unique_ptr<llvm::Module> readModule(std::span<const uint8_t> bitcode, std::span<const uint8_t> libraries, llvm::LLVMContext &context) {
    const auto text = [](std::span<const uint8_t> bytes) { return llvm::StringRef(reinterpret_cast<const char *>(bytes.data()), bytes.size()); };
    auto module = parse(text(bitcode), "function", context);
    std::list<Library> all;
    for (uint32_t size; !libraries.empty(); libraries = libraries.subspan(sizeof size + size)) {
        if (libraries.size() < sizeof size || (size = llvm::support::endian::read32le(libraries.data())) > libraries.size() - sizeof size)
            throw Refusal("The dynamic libraries are cut short");
        all.emplace_back(parse(bitcodeOf(text(libraries.subspan(sizeof size, size))), "dynamic library", context), *module);
    }
    if (all.empty()) return module;
    // The first library that has a name wins. A function that is cloned ahead of a global it uses gets a private copy of it, so whatever the
    // functions so far have declared is bound before the next one. What comes along is added at the end of the lists, and gets its turn.
    const auto define = [&](auto &declared) {
        return declared.isDeclaration() && llvm::any_of(all, [&](Library &library) { return library.define(declared); });
    };
    for (bool progress = true; std::exchange(progress, false);)
        for (auto &function : module->functions()) {
            for (auto &global : module->globals()) progress |= define(global);
            progress |= define(function);
        }
    for (auto &library : all) library.finish();
    return module;
}

}  // namespace compiler
