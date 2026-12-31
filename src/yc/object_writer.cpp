// object_writer.cpp : 最適化と、オブジェクトファイル・インポートライブラリの出力
// LLVM のヘッダーと windows.h のマクロが衝突するので、pch.h を使わない
#include "object_writer.h"

#include <stdlib.h>
#include <vector>

#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Bitcode/BitcodeWriter.h"
#include "llvm/Config/llvm-config.h"
#include "llvm/IR/DiagnosticInfo.h"
#include "llvm/IR/DiagnosticPrinter.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/IR/LegacyPassManager.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Verifier.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Object/COFFImportFile.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Support/ErrorHandling.h"
#include "llvm/Support/SHA256.h"
#include "llvm/Support/TargetSelect.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Target/TargetMachine.h"
#include "llvm/Target/TargetOptions.h"

#include "command_line.h"
#include "errors.h"
#include "program.h"

namespace yc {
namespace {

constexpr const char* targetTriple = "x86_64-pc-windows-msvc";

// コンパイルした PC によって、動かない EXE ができないように、基本の命令だけを使う
constexpr const char* targetCpu = "x86-64";

/// <summary>LLVM が処理を続けられなくなった場合に、メッセージを表示して終了する。</summary>
void handleFatalError(void*, const char* reason, bool)
{
	llvm::errs() << "yc: error: 内部エラーが発生しました（LLVM: " << reason << "）\n";
	llvm::errs().flush();
	// 戻ると LLVM が別の終了コードで終了する
	_exit(static_cast<int>(ExitCode::InternalError));
}

/// <summary>LLVM が報告した最初のエラーを、context が指す文字列に記録する。</summary>
void handleDiagnostic(const llvm::DiagnosticInfo* diagnostic, void* context)
{
	std::string& error = *static_cast<std::string*>(context);
	if (diagnostic->getSeverity() != llvm::DS_Error || !error.empty()) return;
	llvm::raw_string_ostream stream(error);
	llvm::DiagnosticPrinterRawOStream printer(stream);
	diagnostic->print(printer);
}

/// <summary>コード生成の対象（x64 の Windows）を返す。</summary>
const llvm::Target& findTarget()
{
	static const llvm::Target* const target = [] {
		llvm::install_fatal_error_handler(handleFatalError);
		LLVMInitializeX86TargetInfo();
		LLVMInitializeX86Target();
		LLVMInitializeX86TargetMC();
		LLVMInitializeX86AsmPrinter();
		LLVMInitializeX86AsmParser();
		std::string error;
		return llvm::TargetRegistry::lookupTarget(llvm::Triple(targetTriple), error);
	}();
	if (!target) throw FatalError(ExitCode::InternalError, "LLVM が x64 に対応していません");
	return *target;
}

/// <summary>TargetMachine を作る。</summary>
std::unique_ptr<llvm::TargetMachine> createTargetMachine(bool optimize)
{
	return std::unique_ptr<llvm::TargetMachine>(findTarget().createTargetMachine(llvm::Triple(targetTriple), targetCpu, "",
		llvm::TargetOptions(), llvm::Reloc::PIC_, std::nullopt, optimize ? llvm::CodeGenOptLevel::Default : llvm::CodeGenOptLevel::None));
}

} // namespace

struct ObjectModule::Implementation {
	/// <summary>最適化する場合は true。</summary>
	bool optimize;
	/// <summary>LLVM が報告したエラー。</summary>
	std::string error;
	/// <summary>module が使う型や定数の所有者。module より先に作り、後に解放する。</summary>
	llvm::LLVMContext context;
	/// <summary>モジュール。</summary>
	llvm::Module module;
	/// <summary>対象の CPU と OS に応じた処理。</summary>
	std::unique_ptr<llvm::TargetMachine> machine;

	/// <summary>空のモジュールを作る。</summary>
	explicit Implementation(bool optimizeModule)
		: optimize(optimizeModule), module("yc", context), machine(createTargetMachine(optimizeModule))
	{
		context.setDiagnosticHandlerCallBack(handleDiagnostic, &error);
		module.setTargetTriple(llvm::Triple(targetTriple));
		module.setDataLayout(machine->createDataLayout());
	}

	/// <summary>最適化のレベルに応じた、LLVM の標準の処理を行う。</summary>
	void runPasses()
	{
		llvm::LoopAnalysisManager loops;
		llvm::FunctionAnalysisManager functions;
		llvm::CGSCCAnalysisManager components;
		llvm::ModuleAnalysisManager modules;
		llvm::PassBuilder builder(machine.get());
		builder.registerModuleAnalyses(modules);
		builder.registerCGSCCAnalyses(components);
		builder.registerFunctionAnalyses(functions);
		builder.registerLoopAnalyses(loops);
		builder.crossRegisterProxies(loops, functions, components, modules);
		(optimize ? builder.buildPerModuleDefaultPipeline(llvm::OptimizationLevel::O2)
			: builder.buildO0DefaultPipeline(llvm::OptimizationLevel::O0)).run(module, modules);
	}

	/// <summary>LLVM がエラーを報告していた場合は FatalError を投げる。</summary>
	void checkError() const
	{
		if (!error.empty()) throw FatalError(ExitCode::InternalError, "機械語を生成できません（LLVM: " + error + "）");
	}
};

ObjectModule::ObjectModule(bool optimize) : implementation_(std::make_unique<Implementation>(optimize))
{
}

ObjectModule::~ObjectModule() = default;

llvm::Module& ObjectModule::module() noexcept
{
	return implementation_->module;
}

std::string ObjectModule::fingerprint() const
{
	std::string error;
	llvm::raw_string_ostream stream(error);
	if (llvm::verifyModule(implementation_->module, &stream)) {
		throw FatalError(ExitCode::InternalError, "内部エラーが発生しました（生成した LLVM IR に誤りがあります）\n" + error);
	}

	llvm::SmallVector<char, 0> bitcode;
	llvm::raw_svector_ostream bitcodeStream(bitcode);
	llvm::WriteBitcodeToFile(implementation_->module, bitcodeStream);

	llvm::SHA256 hash;
	hash.update(versionText());
	hash.update(LLVM_VERSION_STRING "\n");
	hash.update(targetCpu);
	hash.update(implementation_->optimize ? "\n-O2\n" : "\n-O0\n");
	hash.update(llvm::StringRef(bitcode.data(), bitcode.size()));
	// ファイル名を短くするため、前半だけを使う
	return llvm::toHex(hash.final(), true).substr(0, 32);
}

std::string ObjectModule::compile()
{
	implementation_->runPasses();
	implementation_->checkError();

	llvm::SmallVector<char, 0> object;
	llvm::raw_svector_ostream stream(object);
	llvm::legacy::PassManager passes;
	if (implementation_->machine->addPassesToEmitFile(passes, stream, nullptr, llvm::CodeGenFileType::ObjectFile)) {
		throw FatalError(ExitCode::InternalError, "LLVM がオブジェクトファイルの出力に対応していません");
	}
	passes.run(implementation_->module);
	implementation_->checkError();
	return { object.data(), object.size() };
}

void writeImportLibrary(const std::string& library, const ImportedNames& names, const std::string& path)
{
	std::vector<llvm::object::COFFShortExport> exports;
	for (const auto& [name, isData] : names) {
		llvm::object::COFFShortExport& item = exports.emplace_back();
		// LLVM が名前で例外処理の方式を判断するので、この関数だけは名前を変えない
		item.Name = name == exceptionHandlerName ? name : Program::importSymbol(library, name);
		item.ExportAs = name;
		item.Data = isData;
	}
	if (llvm::Error error = llvm::object::writeImportLibrary(library, path, exports, llvm::COFF::IMAGE_FILE_MACHINE_AMD64, false)) {
		throw FatalError(ExitCode::InternalError, "インポートライブラリ '" + path + "' を作成できません（" + llvm::toString(std::move(error)) + "）");
	}
}

} // namespace yc
