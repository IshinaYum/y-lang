// code_generator.cpp : 構文木から LLVM IR を作る
// LLVM のヘッダーと windows.h のマクロが衝突するので、pch.h を使わない
#include "code_generator.h"

#include <cmath>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "llvm/IR/Constants.h"
#include "llvm/IR/DerivedTypes.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/GlobalVariable.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Module.h"

#include "debug_info.h"
#include "errors.h"
#include "layout.h"

namespace yc {
namespace {

using yca::INode;
using yca::NodeKind;
using yca::ValueType;

constexpr const char* stringEqualsName = "$yc.stringEquals";

// 文字列の値が指す位置より前にある、長さのバイト数
constexpr uint64_t stringHeaderSize = 8;

/// <summary>符号付き整数型かどうかを返す。</summary>
bool isSigned(ValueType type)
{
	return type == ValueType::Int8 || type == ValueType::Int16 || type == ValueType::Int32 || type == ValueType::Int64;
}

/// <summary>浮動小数点型かどうかを返す。</summary>
bool isFloating(ValueType type)
{
	return type == ValueType::Float || type == ValueType::Double;
}

/// <summary>文字列型の 1 単位のビット数を返す。文字列型でない場合は 0。</summary>
uint32_t stringUnitBits(ValueType type)
{
	switch (type) {
	case ValueType::String8: return 8;
	case ValueType::String16: return 16;
	case ValueType::String32: return 32;
	default: return 0;
	}
}

/// <summary>UTF-8 の文字列を、1 単位が指定したビット数の UTF-8・UTF-16・UTF-32 に変換する。</summary>
/// <param name="text">正しい UTF-8（字句解析で検査済み）。</param>
/// <param name="bits">8、16、32 のいずれか。</param>
std::vector<uint32_t> encode(std::string_view text, uint32_t bits)
{
	std::vector<uint32_t> result;
	for (size_t i = 0; i < text.size();) {
		const uint32_t lead = static_cast<unsigned char>(text[i++]);
		if (bits == 8 || lead < 0x80) {
			result.push_back(lead);
			continue;
		}
		uint32_t value = lead >= 0xF0 ? lead & 0x07 : lead >= 0xE0 ? lead & 0x0F : lead & 0x1F;
		while (i < text.size() && (static_cast<unsigned char>(text[i]) & 0xC0) == 0x80) {
			value = value << 6 | (static_cast<unsigned char>(text[i++]) & 0x3F);
		}
		if (bits == 16 && value >= 0x10000) {
			result.push_back(0xD800 + ((value - 0x10000) >> 10));
			result.push_back(0xDC00 + ((value - 0x10000) & 0x3FF));
		} else {
			result.push_back(value);
		}
	}
	return result;
}

/// <summary>かっこを除いた式を返す。</summary>
const INode& withoutParentheses(const INode& node)
{
	const INode* result = &node;
	while (result->getKind() == NodeKind::Parenthesized) result = result->getChild(0);
	return *result;
}

/// <summary>モジュールへの、型・関数・文字列の追加。</summary>
class ModuleGenerator {
public:
	/// <summary>追加するモジュールを指定して作る。</summary>
	ModuleGenerator(llvm::Module& module, const Program& program, const CodeOptions& options)
		: module_(module), program_(program), options_(options)
	{
	}

	/// <summary>LLVM の型と定数の所有者を返す。</summary>
	llvm::LLVMContext& context() const
	{
		return module_.getContext();
	}

	/// <summary>変数や式の値に使う LLVM の型を返す。</summary>
	llvm::Type* typeOf(ValueType type) const
	{
		switch (type) {
		case ValueType::Int8:
		case ValueType::UInt8:
		case ValueType::Char8:
			return llvm::Type::getInt8Ty(context());
		case ValueType::Int16:
		case ValueType::UInt16:
		case ValueType::Char16:
			return llvm::Type::getInt16Ty(context());
		case ValueType::Int32:
		case ValueType::UInt32:
		case ValueType::Char32:
		case ValueType::Enum:
			return llvm::Type::getInt32Ty(context());
		case ValueType::Int64:
		case ValueType::UInt64:
		case ValueType::Handle:
		case ValueType::VariablePointer:
		case ValueType::FunctionPointer:
			return llvm::Type::getInt64Ty(context());
		case ValueType::Float:
			return llvm::Type::getFloatTy(context());
		case ValueType::Double:
			return llvm::Type::getDoubleTy(context());
		case ValueType::Bool:
			return llvm::Type::getInt1Ty(context());
		case ValueType::String8:
		case ValueType::String16:
		case ValueType::String32:
		case ValueType::Struct: // 値を置いた領域へのポインタ
			return llvm::PointerType::getUnqual(context());
		case ValueType::None:
		case ValueType::Unknown:
			break;
		}
		return llvm::Type::getVoidTy(context());
	}

	/// <summary>変数やフィールドの領域に使う LLVM の型を返す。</summary>
	llvm::Type* memoryTypeOf(const INode& node) const
	{
		if (node.getType() == ValueType::Struct) return llvm::ArrayType::get(llvm::Type::getInt8Ty(context()), layouts_.of(node).size);
		// C++ の bool に合わせる。外部関数が 0 と 1 以外を書き込んでも、読むときに直せる
		return node.getType() == ValueType::Bool ? llvm::Type::getInt8Ty(context()) : typeOf(node.getType());
	}

	/// <summary>引数と戻り値に使う LLVM の型を返す。ポインタを通して渡す構造体の場合は nullptr。</summary>
	llvm::Type* abiTypeOf(const INode& node) const
	{
		if (node.getType() != ValueType::Struct) return memoryTypeOf(node);
		// Windows x64 の C 言語の規則。サイズだけで決まり、フィールドの型によらない
		const uint64_t size = layouts_.of(node).size;
		if (size != 1 && size != 2 && size != 4 && size != 8) return nullptr;
		return llvm::Type::getIntNTy(context(), static_cast<uint32_t>(size * 8));
	}

	/// <summary>関数の戻り値を、呼び出し側が用意した領域に書き込むかどうかを返す。</summary>
	bool returnsIndirectly(const INode& function) const
	{
		const INode* const result = function.getChild(1);
		return result && !abiTypeOf(*result);
	}

	/// <summary>Function・ExternFunction・ReferenceFunction の、LLVM の関数の型を返す。</summary>
	/// <remarks>戻り値を領域に書き込む場合は、領域へのポインタが先頭の引数になる。</remarks>
	llvm::FunctionType* functionTypeOf(const INode& function) const
	{
		llvm::Type* const pointer = llvm::PointerType::getUnqual(context());
		const INode& list = *function.getChild(0);
		const bool isIndirect = returnsIndirectly(function);
		std::vector<llvm::Type*> parameters;
		if (isIndirect) parameters.push_back(pointer);
		for (uint32_t i = 0; i < list.getChildCount(); ++i) {
			llvm::Type* const type = abiTypeOf(*list.getChild(i));
			parameters.push_back(type ? type : pointer);
		}
		const INode* const result = function.getChild(1);
		return llvm::FunctionType::get(result && !isIndirect ? abiTypeOf(*result) : llvm::Type::getVoidTy(context()), parameters, false);
	}

	/// <summary>戻り値の領域を表す先頭の引数に付ける属性を返す。</summary>
	llvm::Attribute returnAreaAttribute(const INode& function) const
	{
		return llvm::Attribute::getWithStructRetType(context(), memoryTypeOf(*function.getChild(1)));
	}

	/// <summary>構造体の配置を返す。</summary>
	Layouts& layouts() const
	{
		return layouts_;
	}

	/// <summary>y-lang の関数を返す。まだ無い場合は宣言する。</summary>
	llvm::Function* functionOf(const INode& function) const
	{
		std::string name = program_.symbolOf(function);
		// 組み込み関数と解釈されないように、LLVM の名前の変換を止める
		if (name.starts_with("llvm.")) name.insert(0, 1, '\1');
		if (llvm::Function* existing = module_.getFunction(name)) return existing;
		llvm::Function* const result = createFunction(name, functionTypeOf(function));
		if (returnsIndirectly(function)) result->addParamAttr(0, returnAreaAttribute(function));
		return result;
	}

	/// <summary>関数を宣言し、すべての関数に共通の属性を付ける。</summary>
	llvm::Function* createFunction(const std::string& name, llvm::FunctionType* type) const
	{
		llvm::Function* const function = llvm::Function::Create(type, llvm::GlobalValue::ExternalLinkage, name, module_);
		function->setUWTableKind(llvm::UWTableKind::Default);
		function->setDoesNotThrow();
		// CRT の関数の呼び出しに置き換えさせない
		function->addFnAttr("no-builtins");
		return function;
	}

	/// <summary>別の DLL にある関数（ExternFunction・ReferenceFunction）のアドレスが入る場所を返す。</summary>
	llvm::GlobalVariable* importAddressOf(const INode& function) const
	{
		const std::string name = "__imp_" + program_.symbolOf(function);
		if (llvm::GlobalVariable* existing = module_.getNamedGlobal(name)) return existing;
		// 同じ関数を違う型で宣言できるので、関数ではなくポインタの変数として扱う
		return new llvm::GlobalVariable(module_, llvm::PointerType::getUnqual(context()), true,
			llvm::GlobalValue::ExternalLinkage, nullptr, name);
	}

	/// <summary>文字列を比べる関数を返す。</summary>
	llvm::Function* stringEquals() const
	{
		if (llvm::Function* existing = module_.getFunction(stringEqualsName)) return existing;
		llvm::Type* const pointer = llvm::PointerType::getUnqual(context());
		return createFunction(stringEqualsName, llvm::FunctionType::get(llvm::Type::getInt1Ty(context()),
			{ pointer, pointer, llvm::Type::getInt64Ty(context()) }, false));
	}

	/// <summary>文字列リテラルの値（最初の文字へのポインタ）を返す。</summary>
	llvm::Constant* stringOf(std::string_view text, uint32_t bits)
	{
		llvm::Constant*& result = strings_[{ bits, std::string(text) }];
		if (result) return result;

		std::vector<uint32_t> units = encode(text, bits);
		llvm::Type* const int64 = llvm::Type::getInt64Ty(context());
		llvm::Constant* const length = llvm::ConstantInt::get(int64, units.size());
		units.push_back(0);
		llvm::Constant* characters = nullptr;
		if (bits == 32) {
			characters = llvm::ConstantDataArray::get(context(), units);
		} else if (bits == 16) {
			std::vector<uint16_t> units16(units.begin(), units.end());
			characters = llvm::ConstantDataArray::get(context(), units16);
		} else {
			std::vector<uint8_t> units8(units.begin(), units.end());
			characters = llvm::ConstantDataArray::get(context(), units8);
		}
		llvm::Constant* const data = llvm::ConstantStruct::getAnon({ length, characters });
		auto* const variable = new llvm::GlobalVariable(module_, data->getType(), true, llvm::GlobalValue::PrivateLinkage, data, "$string");
		variable->setAlignment(llvm::Align(stringHeaderSize));
		variable->setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::Global);
		result = llvm::ConstantExpr::getPtrAdd(variable, llvm::ConstantInt::get(int64, stringHeaderSize), llvm::GEPNoWrapFlags::inBounds());
		return result;
	}

	/// <summary>コード生成の指定を返す。</summary>
	const CodeOptions& options() const
	{
		return options_;
	}

private:
	llvm::Module& module_;
	const Program& program_;
	const CodeOptions& options_;
	mutable Layouts layouts_; // 計算した結果を残す
	std::map<std::pair<uint32_t, std::string>, llvm::Constant*> strings_;
};

/// <summary>関数 1 つの本体の生成。</summary>
class FunctionGenerator {
public:
	/// <summary>生成する関数を指定して作る。</summary>
	/// <param name="debug">デバッグ情報。付けない場合は nullptr。</param>
	FunctionGenerator(ModuleGenerator& module, const INode& node, DebugInfo* debug)
		: module_(module), node_(node), debug_(debug), function_(module.functionOf(node)),
		entry_(llvm::BasicBlock::Create(module.context(), "entry", function_)), builder_(module.context())
	{
	}

	/// <summary>本体を生成する。</summary>
	void run()
	{
		if (module_.options().isDll && node_.getAccess() == yca::Access::Public) {
			function_->setDLLStorageClass(llvm::GlobalValue::DLLExportStorageClass);
		} else if (module_.options().isWholeProgram) {
			function_->setLinkage(llvm::GlobalValue::InternalLinkage);
		}

		if (debug_) scope_ = debug_->addFunction(node_, *function_);

		// entry には変数の領域だけを置く。先頭にまとめると、LLVM がレジスターに割り当てられる
		llvm::BasicBlock* const body = createBlock("body");
		builder_.SetInsertPoint(body);
		const INode& parameters = *node_.getChild(0);
		const uint32_t firstArgument = module_.returnsIndirectly(node_) ? 1 : 0;
		for (uint32_t i = 0; i < parameters.getChildCount(); ++i) {
			const INode& parameter = *parameters.getChild(i);
			storeAbi(function_->getArg(firstArgument + i), createVariable(parameter, i + 1), parameter);
		}

		const INode& block = *node_.getChild(2);
		setLocation(block.getLocation());
		llvm::Value* const value = emitStatements(block);
		setLocation(block.getEndLocation());
		if (!node_.getChild(1)) {
			builder_.CreateRetVoid();
		} else if (value) {
			emitReturn(value);
		} else {
			// 値の無い末尾には到達しない（意味解析で検査済み）
			builder_.CreateUnreachable();
		}
		llvm::IRBuilder<>(entry_).CreateBr(body);
	}

private:
	/// <summary>繰り返しの、break と continue の移動先。</summary>
	struct LoopTargets {
		/// <summary>break の移動先。</summary>
		llvm::BasicBlock* breakTarget;
		/// <summary>continue の移動先。</summary>
		llvm::BasicBlock* continueTarget;
	};

	/// <summary>命令に付ける位置と有効範囲を変え、解放するときに元へ戻す。</summary>
	class LocationGuard {
	public:
		/// <summary>位置をノードの先頭にする。</summary>
		LocationGuard(FunctionGenerator& generator, const INode& node)
			: generator_(generator), scope_(generator.scope_), location_(generator.builder_.getCurrentDebugLocation())
		{
			generator_.setLocation(node.getLocation());
		}

		/// <summary>元に戻す。</summary>
		~LocationGuard()
		{
			generator_.scope_ = scope_;
			generator_.builder_.SetCurrentDebugLocation(location_);
		}

		LocationGuard(const LocationGuard&) = delete;
		LocationGuard& operator=(const LocationGuard&) = delete;

	private:
		FunctionGenerator& generator_;
		llvm::DIScope* scope_;
		llvm::DebugLoc location_;
	};

	// ---- 共通の処理 ----

	/// <summary>これから作る命令の位置を決める。</summary>
	void setLocation(yca::Location location)
	{
		if (debug_) builder_.SetCurrentDebugLocation(debug_->locationOf(location, scope_));
	}

	/// <summary>変数の有効範囲を始める。LocationGuard がある間だけ有効。</summary>
	void beginScope(const INode& node)
	{
		if (debug_) scope_ = debug_->addBlock(node, scope_);
	}

	/// <summary>文の終わりで、次に実行する場所へ移動する。</summary>
	void emitBranch(llvm::BasicBlock* target)
	{
		// ソースに対応する文が無いので、位置を付けない。付けると、デバッガーで前の行へ戻って見える
		builder_.CreateBr(target)->setDebugLoc(llvm::DebugLoc());
	}

	/// <summary>基本ブロックを作る。</summary>
	llvm::BasicBlock* createBlock(const char* name)
	{
		return llvm::BasicBlock::Create(module_.context(), name, function_);
	}

	/// <summary>関数の先頭に、ノードの型の値を置く領域を作る。</summary>
	llvm::AllocaInst* createSlot(const INode& node)
	{
		llvm::AllocaInst* const slot = llvm::IRBuilder<>(entry_).CreateAlloca(module_.memoryTypeOf(node));
		if (node.getType() == ValueType::Struct) slot->setAlignment(alignmentOf(node));
		return slot;
	}

	/// <summary>Variable または Parameter の領域を作る。</summary>
	/// <param name="argumentNumber">引数の番号（1 から）。変数の場合は 0。</param>
	llvm::AllocaInst* createVariable(const INode& declaration, uint32_t argumentNumber)
	{
		llvm::AllocaInst* const slot = createSlot(declaration);
		if (debug_) debug_->addVariable(declaration, argumentNumber, scope_, slot, builder_);
		variables_.emplace(&declaration, slot);
		return slot;
	}

	/// <summary>名前が指す変数の領域を返す。</summary>
	llvm::AllocaInst* slotOf(const INode& name) const
	{
		return variables_.at(name.getDeclaration());
	}

	/// <summary>ノードの型のアラインメントを返す。</summary>
	llvm::Align alignmentOf(const INode& node) const
	{
		return llvm::Align(module_.layouts().of(node).alignment);
	}

	/// <summary>領域から値を読む。</summary>
	/// <param name="node">値の型を表すノード。構造体ではないもの。</param>
	llvm::Value* load(llvm::Value* address, const INode& node)
	{
		llvm::Value* const value = builder_.CreateLoad(module_.memoryTypeOf(node), address);
		return node.getType() == ValueType::Bool ? builder_.CreateICmpNE(value, builder_.getInt8(0)) : value;
	}

	/// <summary>領域に値を書く。構造体の場合は複製する。</summary>
	/// <param name="value">値。構造体の場合は、値を置いた領域。</param>
	/// <param name="address">書き込む領域。</param>
	/// <param name="node">値の型を表すノード。</param>
	void store(llvm::Value* value, llvm::Value* address, const INode& node)
	{
		if (node.getType() == ValueType::Struct) {
			const llvm::Align alignment = alignmentOf(node);
			builder_.CreateMemCpy(address, alignment, value, alignment, module_.layouts().of(node).size);
		} else {
			builder_.CreateStore(value->getType()->isIntegerTy(1) ? builder_.CreateZExt(value, builder_.getInt8Ty()) : value, address);
		}
	}

	/// <summary>引数や戻り値として渡された値を、領域に書く。</summary>
	void storeAbi(llvm::Value* value, llvm::Value* address, const INode& node)
	{
		if (node.getType() == ValueType::Struct && module_.abiTypeOf(node)) {
			builder_.CreateAlignedStore(value, address, alignmentOf(node));
		} else if (node.getType() == ValueType::Struct) {
			store(value, address, node);
		} else {
			builder_.CreateStore(value, address);
		}
	}

	/// <summary>式の値を、引数と戻り値に使う形に変える。ポインタを通して渡す構造体の場合は、領域をそのまま返す。</summary>
	llvm::Value* toAbi(llvm::Value* value, const INode& node)
	{
		if (node.getType() != ValueType::Struct) return value->getType()->isIntegerTy(1) ? builder_.CreateZExt(value, builder_.getInt8Ty()) : value;
		llvm::Type* const type = module_.abiTypeOf(node);
		return type ? builder_.CreateAlignedLoad(type, value, alignmentOf(node)) : value;
	}

	/// <summary>関数から戻る。</summary>
	void emitReturn(llvm::Value* value)
	{
		const INode& type = *node_.getChild(1);
		if (module_.returnsIndirectly(node_)) {
			store(value, function_->getArg(0), type);
			builder_.CreateRetVoid();
		} else {
			builder_.CreateRet(toAbi(value, type));
		}
	}

	/// <summary>条件が成り立たない場合に異常終了する。</summary>
	void emitCheck(llvm::Value* condition)
	{
		llvm::BasicBlock* const next = createBlock("ok");
		llvm::BasicBlock* const failure = createBlock("trap");
		builder_.CreateCondBr(condition, next, failure);
		builder_.SetInsertPoint(failure);
		// 異常終了した場所が分かるように、最適化で 1 つにまとめさせない
		builder_.CreateIntrinsicWithoutFolding(llvm::Intrinsic::trap, {})->addFnAttr(llvm::Attribute::NoMerge);
		builder_.CreateUnreachable();
		builder_.SetInsertPoint(next);
	}

	// ---- 文 ----

	/// <summary>有効範囲を持つブロックを生成する。</summary>
	/// <returns>ブロックの値。値が無い場合は nullptr。</returns>
	llvm::Value* emitBlock(const INode& block)
	{
		const LocationGuard guard(*this, block);
		beginScope(block);
		return emitStatements(block);
	}

	/// <summary>ブロックの中の文を生成する。</summary>
	/// <returns>最後の文の値。値が無い場合は nullptr。</returns>
	llvm::Value* emitStatements(const INode& block)
	{
		llvm::Value* value = nullptr;
		for (uint32_t i = 0; i < block.getChildCount(); ++i) {
			value = emitStatement(*block.getChild(i));
		}
		return value;
	}

	/// <summary>文、またはブロックを生成する。</summary>
	/// <returns>文の値。値が無い場合は nullptr。</returns>
	llvm::Value* emitStatement(const INode& node)
	{
		const LocationGuard guard(*this, node);
		switch (node.getKind()) {
		case NodeKind::Block:
			return emitBlock(node);
		case NodeKind::Variable:
			if (node.getType() == ValueType::Struct) {
				// 初期値の式からは、この変数がまだ見えないので、直接書き込める
				emitStructInto(*node.getChild(1), createVariable(node, 0));
			} else {
				llvm::Value* const value = emitValue(*node.getChild(1));
				store(value, createVariable(node, 0), node);
			}
			return nullptr;
		case NodeKind::ExpressionStatement:
			emitValue(*node.getChild(0));
			return nullptr;
		case NodeKind::While:
			emitLoop(node.getChild(0), nullptr, *node.getChild(1));
			return nullptr;
		case NodeKind::Loop:
			emitPostConditionLoop(node);
			return nullptr;
		case NodeKind::For:
			beginScope(node);
			if (node.getChild(0)) emitStatement(*node.getChild(0));
			emitLoop(node.getChild(1), node.getChild(2), *node.getChild(3));
			return nullptr;
		case NodeKind::Break:
			emitJump(loops_.back().breakTarget);
			return nullptr;
		case NodeKind::Continue:
			emitJump(loops_.back().continueTarget);
			return nullptr;
		case NodeKind::Return:
			if (node.getChild(0)) {
				emitReturn(emitValue(*node.getChild(0)));
			} else {
				builder_.CreateRetVoid();
			}
			builder_.SetInsertPoint(createBlock("dead"));
			return nullptr;
		default:
			return emitValue(node);
		}
	}

	/// <summary>他の場所へ移動する。後に続く、到達しない文のために新しいブロックを始める。</summary>
	void emitJump(llvm::BasicBlock* target)
	{
		builder_.CreateBr(target);
		builder_.SetInsertPoint(createBlock("dead"));
	}

	/// <summary>while 文と、for 文の初期化より後を生成する。</summary>
	/// <param name="condition">条件式。無い場合は nullptr。</param>
	/// <param name="update">更新式。無い場合は nullptr。</param>
	/// <param name="body">本体。</param>
	void emitLoop(const INode* condition, const INode* update, const INode& body)
	{
		llvm::BasicBlock* const conditionBlock = createBlock("loop.condition");
		llvm::BasicBlock* const bodyBlock = createBlock("loop.body");
		llvm::BasicBlock* const updateBlock = update ? createBlock("loop.update") : conditionBlock;
		llvm::BasicBlock* const endBlock = createBlock("loop.end");

		builder_.CreateBr(conditionBlock);
		builder_.SetInsertPoint(conditionBlock);
		if (condition) {
			builder_.CreateCondBr(emitValue(*condition), bodyBlock, endBlock);
		} else {
			builder_.CreateBr(bodyBlock);
		}
		builder_.SetInsertPoint(bodyBlock);
		loops_.push_back({ endBlock, updateBlock });
		emitBlock(body);
		loops_.pop_back();
		emitBranch(updateBlock);
		if (update) {
			builder_.SetInsertPoint(updateBlock);
			emitValue(*update);
			emitBranch(conditionBlock);
		}
		builder_.SetInsertPoint(endBlock);
	}

	/// <summary>loop 文を生成する。</summary>
	void emitPostConditionLoop(const INode& node)
	{
		const INode* const condition = node.getChild(1);
		llvm::BasicBlock* const bodyBlock = createBlock("loop.body");
		llvm::BasicBlock* const conditionBlock = condition ? createBlock("loop.condition") : bodyBlock;
		llvm::BasicBlock* const endBlock = createBlock("loop.end");

		builder_.CreateBr(bodyBlock);
		builder_.SetInsertPoint(bodyBlock);
		loops_.push_back({ endBlock, conditionBlock });
		emitBlock(*node.getChild(0));
		loops_.pop_back();
		emitBranch(conditionBlock);
		if (condition) {
			const LocationGuard guard(*this, *condition);
			builder_.SetInsertPoint(conditionBlock);
			builder_.CreateCondBr(emitValue(*condition), bodyBlock, endBlock);
		}
		builder_.SetInsertPoint(endBlock);
	}

	/// <summary>if 文または if 式を生成する。</summary>
	/// <returns>if の値。値が無い場合は nullptr。</returns>
	llvm::Value* emitIf(const INode& node)
	{
		const INode* const elseBody = node.getChild(2);
		llvm::Value* const condition = emitValue(*node.getChild(0));
		llvm::BasicBlock* const thenBlock = createBlock("if.then");
		llvm::BasicBlock* const elseBlock = elseBody ? createBlock("if.else") : nullptr;
		llvm::BasicBlock* const endBlock = createBlock("if.end");
		// 分岐の途中で抜ける場合も同じ方法で扱えるように、領域を通して値を受け渡す
		llvm::AllocaInst* const slot = node.getType() == ValueType::None ? nullptr : createSlot(node);

		builder_.CreateCondBr(condition, thenBlock, elseBlock ? elseBlock : endBlock);
		const auto emitBody = [&](llvm::BasicBlock* block, const INode& body) {
			builder_.SetInsertPoint(block);
			llvm::Value* const value = emitStatement(body);
			if (slot && value) store(value, slot, node);
			emitBranch(endBlock);
		};
		emitBody(thenBlock, *node.getChild(1));
		if (elseBody) emitBody(elseBlock, *elseBody);
		builder_.SetInsertPoint(endBlock);
		if (!slot) return nullptr;
		return node.getType() == ValueType::Struct ? slot : load(slot, node);
	}

	// ---- 式 ----

	/// <summary>式を生成し、必要な場合は暗黙変換する。</summary>
	/// <returns>
	/// 式の値。値を返さない関数の呼び出しなどの場合は nullptr。
	/// 構造体の場合は、評価した時点の値を持つ、他から変更されない領域。
	/// </returns>
	llvm::Value* emitValue(const INode& node)
	{
		if (node.getType() == ValueType::Struct) {
			llvm::Value* const slot = createSlot(node);
			emitStructInto(node, slot);
			return slot;
		}
		llvm::Value* const value = emitExpression(node);
		return value ? convert(value, node.getType(), node.getConvertedType()) : nullptr;
	}

	/// <summary>構造体の式を評価し、領域に書き込む。</summary>
	/// <param name="node">構造体の式。</param>
	/// <param name="destination">書き込む領域。評価中の式から見えないこと。</param>
	void emitStructInto(const INode& node, llvm::Value* destination)
	{
		const LocationGuard guard(*this, node);
		switch (node.getKind()) {
		case NodeKind::Parenthesized:
			emitStructInto(*node.getChild(0), destination);
			break;
		case NodeKind::StructInitializer:
			emitInitializer(node, destination);
			break;
		case NodeKind::Call:
			emitCall(node, destination);
			break;
		case NodeKind::Name:
		case NodeKind::Member:
			store(addressOf(node), destination, node);
			break;
		default:
			store(emitExpression(node), destination, node);
			break;
		}
	}

	/// <summary>構造体の中括弧による初期化を生成する。指定の無いフィールドと余白は 0 にする。</summary>
	void emitInitializer(const INode& node, llvm::Value* destination)
	{
		const INode& structure = *node.getTypeDeclaration();
		builder_.CreateMemSet(destination, builder_.getInt8(0), module_.layouts().of(node).size, alignmentOf(node));
		for (uint32_t i = 0; i < node.getChildCount(); ++i) {
			const INode& item = *node.getChild(i);
			const INode& value = *item.getChild(0);
			llvm::Value* const address = fieldAddress(destination, module_.layouts().offsetOf(structure, *item.getDeclaration()));
			if (item.getType() == ValueType::Struct) {
				emitStructInto(value, address);
			} else {
				store(emitValue(value), address, item);
			}
		}
	}

	/// <summary>構造体の領域の中の、フィールドの領域を返す。</summary>
	llvm::Value* fieldAddress(llvm::Value* structure, uint64_t offset)
	{
		return offset == 0 ? structure : builder_.CreatePtrAdd(structure, builder_.getInt64(offset), "", llvm::GEPNoWrapFlags::inBounds());
	}

	/// <summary>変数またはフィールドの領域を返す。変数から始まらない式の場合は、式の値を置いた領域の中を返す。</summary>
	llvm::Value* addressOf(const INode& target)
	{
		uint64_t offset = 0;
		const INode* node = &withoutParentheses(target);
		while (node->getKind() == NodeKind::Member) {
			const INode& structure = withoutParentheses(*node->getChild(0));
			offset += module_.layouts().offsetOf(*structure.getTypeDeclaration(), *node->getDeclaration());
			node = &structure;
		}
		return fieldAddress(node->getKind() == NodeKind::Name ? slotOf(*node) : emitValue(*node), offset);
	}

	/// <summary>addressof の対象のアドレスを返す。</summary>
	llvm::Value* emitAddressOf(const INode& node)
	{
		const INode& declaration = *node.getDeclaration();
		llvm::Value* address = nullptr;
		switch (declaration.getKind()) {
		case NodeKind::Variable:
			address = variables_.at(&declaration);
			break;
		case NodeKind::Function:
			address = module_.functionOf(declaration);
			break;
		default:
			address = builder_.CreateLoad(builder_.getPtrTy(), module_.importAddressOf(declaration));
			break;
		}
		return builder_.CreatePtrToInt(address, builder_.getInt64Ty());
	}

	/// <summary>式を生成する。値は暗黙変換する前のもの。</summary>
	llvm::Value* emitExpression(const INode& node)
	{
		const LocationGuard guard(*this, node);
		llvm::Type* const type = module_.typeOf(node.getType());
		switch (node.getKind()) {
		case NodeKind::IntegerLiteral:
			return llvm::ConstantInt::get(type, node.getIntegerValue());
		case NodeKind::FloatLiteral:
			return llvm::ConstantFP::get(type, node.getFloatValue());
		case NodeKind::BoolLiteral:
			return builder_.getInt1(textOf(node) == "true");
		case NodeKind::StringLiteral:
			return module_.stringOf(textOf(node), stringUnitBits(node.getType()));
		case NodeKind::Name:
			return load(slotOf(node), node);
		case NodeKind::Member:
			if (node.getDeclaration()->getKind() == NodeKind::EnumMember) {
				return llvm::ConstantInt::get(type, node.getDeclaration()->getIntegerValue());
			}
			return load(addressOf(node), node);
		case NodeKind::SizeOf:
			return llvm::ConstantInt::get(type, module_.layouts().of(*node.getChild(0)).size);
		case NodeKind::AddressOf:
			return emitAddressOf(node);
		case NodeKind::Parenthesized:
			return emitValue(*node.getChild(0));
		case NodeKind::Prefix:
			return emitPrefix(node);
		case NodeKind::Postfix:
			return emitIncrement(node).first;
		case NodeKind::Binary:
			return emitBinaryChain(node);
		case NodeKind::Assignment:
			return emitAssignment(node);
		case NodeKind::Call:
			return emitCall(node, nullptr);
		case NodeKind::Cast:
			return convert(emitValue(*node.getChild(1)), node.getChild(1)->getConvertedType(), node.getType());
		case NodeKind::IfStatement:
		case NodeKind::IfExpression:
			return emitIf(node);
		default:
			// 解析でエラーになるので、ここには来ない
			throw FatalError(ExitCode::InternalError, "内部エラーが発生しました（コード生成に対応していない構文木です）");
		}
	}

	/// <summary>値の型を変換する。暗黙変換と cast の両方に使う。</summary>
	llvm::Value* convert(llvm::Value* value, ValueType from, ValueType to)
	{
		if (from == to) return value;
		llvm::Type* const type = module_.typeOf(to);
		if (isFloating(from)) {
			return isFloating(to) ? builder_.CreateFPCast(value, type) : convertToInteger(value, from, to);
		}
		if (isFloating(to)) {
			return isSigned(from) ? builder_.CreateSIToFP(value, type) : builder_.CreateUIToFP(value, type);
		}
		return builder_.CreateIntCast(value, type, isSigned(from));
	}

	/// <summary>浮動小数を整数に変換する。範囲に収まらない場合と NaN の場合は異常終了する。</summary>
	llvm::Value* convertToInteger(llvm::Value* value, ValueType from, ValueType to)
	{
		llvm::Type* const type = module_.typeOf(to);
		const bool isSignedResult = isSigned(to);
		const uint32_t bits = type->getIntegerBitWidth();
		const auto constant = [&](double number) { return llvm::ConstantFP::get(value->getType(), number); };

		// 順序付きの比較は、NaN の場合に必ず false になる
		llvm::Value* const isBelow = builder_.CreateFCmpOLT(value, constant(std::ldexp(1.0, static_cast<int>(isSignedResult ? bits - 1 : bits))));
		llvm::Value* isAbove = nullptr;
		if (!isSignedResult) {
			isAbove = builder_.CreateFCmpOGT(value, constant(-1.0));
		} else {
			const double minimum = -std::ldexp(1.0, static_cast<int>(bits - 1));
			// 最小値 - 1 を正確に表せない場合、最小値より小さい値は、すべて最小値 - 1 以下になる
			const bool isExact = bits <= (from == ValueType::Float ? 24U : 53U);
			isAbove = isExact ? builder_.CreateFCmpOGT(value, constant(minimum - 1)) : builder_.CreateFCmpOGE(value, constant(minimum));
		}
		emitCheck(builder_.CreateAnd(isAbove, isBelow));
		return isSignedResult ? builder_.CreateFPToSI(value, type) : builder_.CreateFPToUI(value, type);
	}

	/// <summary>前置の単項演算を生成する。</summary>
	llvm::Value* emitPrefix(const INode& node)
	{
		const std::string_view op = textOf(node);
		if (op == "++" || op == "--") return emitIncrement(node).second;
		llvm::Value* const value = emitValue(*node.getChild(0));
		if (op == "+") return value;
		if (op == "-") return isFloating(node.getType()) ? builder_.CreateFNeg(value) : builder_.CreateNeg(value);
		return builder_.CreateNot(value); // ! と ~
	}

	/// <summary>インクリメントまたはデクリメントを生成する。</summary>
	/// <returns>変更する前の値と、変更した後の値。</returns>
	std::pair<llvm::Value*, llvm::Value*> emitIncrement(const INode& node)
	{
		const INode& target = *node.getChild(0);
		llvm::Value* const address = addressOf(target);
		llvm::Value* const before = load(address, target);
		llvm::Value* const one = llvm::ConstantInt::get(before->getType(), 1);
		llvm::Value* const after = textOf(node) == "++" ? builder_.CreateAdd(before, one) : builder_.CreateSub(before, one);
		store(after, address, target);
		return { before, after };
	}

	/// <summary>左に連なる二項演算を生成する。長い式で再帰が深くならないように、左側は繰り返しで処理する。</summary>
	llvm::Value* emitBinaryChain(const INode& node)
	{
		std::vector<const INode*> chain;
		const INode* first = &node;
		while (first->getKind() == NodeKind::Binary) {
			chain.push_back(first);
			first = first->getChild(0);
		}
		llvm::Value* value = emitValue(*first);
		for (auto item = chain.rbegin(); item != chain.rend(); ++item) {
			const INode& operation = **item;
			value = emitOperation(textOf(operation), value, operation.getChild(0)->getConvertedType(), *operation.getChild(1));
			// 全体の値の変換は、呼び出し元で行う
			if (&operation != &node) value = convert(value, operation.getType(), operation.getConvertedType());
		}
		return value;
	}

	/// <summary>二項演算を生成する。</summary>
	/// <param name="op">演算子。複合代入の場合は '=' を除いたもの。</param>
	/// <param name="left">左側の値。</param>
	/// <param name="type">左側の型。</param>
	/// <param name="rightNode">右側の式。</param>
	llvm::Value* emitOperation(std::string_view op, llvm::Value* left, ValueType type, const INode& rightNode)
	{
		if (op == "&&" || op == "||") return emitShortCircuit(op == "&&", left, rightNode);
		llvm::Value* const right = emitValue(rightNode);
		if (op == "+") return isFloating(type) ? builder_.CreateFAdd(left, right) : builder_.CreateAdd(left, right);
		if (op == "-") return isFloating(type) ? builder_.CreateFSub(left, right) : builder_.CreateSub(left, right);
		if (op == "*") return isFloating(type) ? builder_.CreateFMul(left, right) : builder_.CreateMul(left, right);
		if (op == "/") return isFloating(type) ? builder_.CreateFDiv(left, right) : emitIntegerDivision(left, right, isSigned(type));
		if (op == "<<" || op == ">>") return emitShift(op == "<<", left, right, isSigned(type));
		if (op == "&") return builder_.CreateAnd(left, right);
		if (op == "|") return builder_.CreateOr(left, right);
		if (op == "^" || op == "^^") return builder_.CreateXor(left, right);
		return emitComparison(op, left, right, type);
	}

	/// <summary>左側だけで結果が決まる場合に、右側を評価しない論理演算を生成する。</summary>
	llvm::Value* emitShortCircuit(bool isAnd, llvm::Value* left, const INode& rightNode)
	{
		llvm::BasicBlock* const start = builder_.GetInsertBlock();
		llvm::BasicBlock* const rightBlock = createBlock("logical.right");
		llvm::BasicBlock* const endBlock = createBlock("logical.end");
		builder_.CreateCondBr(left, isAnd ? rightBlock : endBlock, isAnd ? endBlock : rightBlock);
		builder_.SetInsertPoint(rightBlock);
		llvm::Value* const right = emitValue(rightNode);
		llvm::BasicBlock* const rightEnd = builder_.GetInsertBlock();
		builder_.CreateBr(endBlock);

		builder_.SetInsertPoint(endBlock);
		llvm::PHINode* const result = builder_.CreatePHI(builder_.getInt1Ty(), 2);
		result->addIncoming(builder_.getInt1(!isAnd), start);
		result->addIncoming(right, rightEnd);
		return result;
	}

	/// <summary>整数の除算を生成する。ゼロ除算と、符号付き整数の最小値 / -1 は異常終了する。</summary>
	llvm::Value* emitIntegerDivision(llvm::Value* left, llvm::Value* right, bool isSignedDivision)
	{
		llvm::Type* const type = left->getType();
		llvm::Value* isValid = builder_.CreateICmpNE(right, llvm::ConstantInt::get(type, 0));
		if (isSignedDivision) {
			llvm::Value* const isMinimum = builder_.CreateICmpEQ(left,
				llvm::ConstantInt::get(type, llvm::APInt::getSignedMinValue(type->getIntegerBitWidth())));
			llvm::Value* const isMinusOne = builder_.CreateICmpEQ(right, llvm::ConstantInt::getAllOnesValue(type));
			isValid = builder_.CreateAnd(isValid, builder_.CreateNot(builder_.CreateAnd(isMinimum, isMinusOne)));
		}
		emitCheck(isValid);
		return isSignedDivision ? builder_.CreateSDiv(left, right) : builder_.CreateUDiv(left, right);
	}

	/// <summary>ビットシフトを生成する。シフト量は、左側のビット数で決まる下位のビットだけを使う。</summary>
	llvm::Value* emitShift(bool isLeft, llvm::Value* left, llvm::Value* amount, bool isSignedShift)
	{
		llvm::Type* const type = left->getType();
		amount = builder_.CreateAnd(amount, llvm::ConstantInt::get(amount->getType(), type->getIntegerBitWidth() - 1));
		amount = builder_.CreateIntCast(amount, type, false);
		if (isLeft) return builder_.CreateShl(left, amount);
		return isSignedShift ? builder_.CreateAShr(left, amount) : builder_.CreateLShr(left, amount);
	}

	/// <summary>比較を生成する。</summary>
	llvm::Value* emitComparison(std::string_view op, llvm::Value* left, llvm::Value* right, ValueType type)
	{
		if (const uint32_t bits = stringUnitBits(type)) {
			llvm::Value* const isEqual = builder_.CreateCall(module_.stringEquals(), { left, right, builder_.getInt64(bits / 8) });
			return op == "==" ? isEqual : builder_.CreateNot(isEqual);
		}
		using Predicate = llvm::CmpInst::Predicate;
		const bool isSignedComparison = isSigned(type);
		if (isFloating(type)) {
			// NaN との比較は、!= だけが true になる
			const Predicate predicate = op == "==" ? Predicate::FCMP_OEQ : op == "!=" ? Predicate::FCMP_UNE : op == "<" ? Predicate::FCMP_OLT
				: op == "<=" ? Predicate::FCMP_OLE : op == ">" ? Predicate::FCMP_OGT : Predicate::FCMP_OGE;
			return builder_.CreateFCmp(predicate, left, right);
		}
		if (op == "==") return builder_.CreateICmpEQ(left, right);
		if (op == "!=") return builder_.CreateICmpNE(left, right);
		if (op == "<") return isSignedComparison ? builder_.CreateICmpSLT(left, right) : builder_.CreateICmpULT(left, right);
		if (op == "<=") return isSignedComparison ? builder_.CreateICmpSLE(left, right) : builder_.CreateICmpULE(left, right);
		if (op == ">") return isSignedComparison ? builder_.CreateICmpSGT(left, right) : builder_.CreateICmpUGT(left, right);
		return isSignedComparison ? builder_.CreateICmpSGE(left, right) : builder_.CreateICmpUGE(left, right);
	}

	/// <summary>代入を生成する。</summary>
	llvm::Value* emitAssignment(const INode& node)
	{
		const std::string_view op = textOf(node);
		const INode& right = *node.getChild(1);
		llvm::Value* const address = addressOf(*node.getChild(0));
		llvm::Value* value = nullptr;
		if (op == "=") {
			value = emitValue(right);
		} else {
			// 左側の値を読んでから、右側を評価する
			value = emitOperation(op.substr(0, op.size() - 1), load(address, node), node.getType(), right);
		}
		store(value, address, node);
		return value;
	}

	/// <summary>関数呼び出しを生成する。</summary>
	/// <param name="destination">構造体の戻り値を書き込む領域。戻り値が構造体でない場合は nullptr。</param>
	/// <returns>戻り値。値を返さない場合と、構造体を返す場合は nullptr。</returns>
	llvm::Value* emitCall(const INode& node, llvm::Value* destination)
	{
		const INode& function = *withoutParentheses(*node.getChild(0)).getDeclaration();
		const bool isIndirect = module_.returnsIndirectly(function);
		std::vector<llvm::Value*> arguments;
		if (isIndirect) arguments.push_back(destination);
		for (uint32_t i = 1; i < node.getChildCount(); ++i) {
			const INode& argument = *node.getChild(i);
			arguments.push_back(toAbi(emitValue(argument), argument));
		}

		llvm::FunctionType* const type = module_.functionTypeOf(function);
		llvm::Value* callee = nullptr;
		if (function.getKind() == NodeKind::ExternFunction || function.getKind() == NodeKind::ReferenceFunction) {
			callee = builder_.CreateLoad(builder_.getPtrTy(), module_.importAddressOf(function));
		} else {
			callee = module_.functionOf(function);
		}
		llvm::CallInst* const call = builder_.CreateCall(type, callee, arguments);
		if (isIndirect) call->addParamAttr(0, module_.returnAreaAttribute(function));
		if (type->getReturnType()->isVoidTy()) return nullptr;
		if (node.getType() == ValueType::Struct) {
			storeAbi(call, destination, node);
			return nullptr;
		}
		return node.getType() == ValueType::Bool ? builder_.CreateICmpNE(call, builder_.getInt8(0)) : call;
	}

	ModuleGenerator& module_;
	const INode& node_;
	DebugInfo* debug_;
	llvm::DIScope* scope_ = nullptr;
	llvm::Function* function_;
	llvm::BasicBlock* entry_;
	llvm::IRBuilder<> builder_;
	std::unordered_map<const INode*, llvm::AllocaInst*> variables_;
	std::vector<LoopTargets> loops_;
};

/// <summary>EXE の開始位置の関数を作る。entrypoint を呼び、戻り値を終了コードにする。</summary>
void generateStart(llvm::Module& module, const ModuleGenerator& generator, const INode& entrypoint)
{
	llvm::LLVMContext& context = module.getContext();
	llvm::Function* const start = generator.createFunction("$yc.start", llvm::FunctionType::get(llvm::Type::getVoidTy(context), false));
	llvm::IRBuilder<> builder(llvm::BasicBlock::Create(context, "entry", start));
	llvm::Value* const result = builder.CreateCall(generator.functionOf(entrypoint));
	const std::string name = "__imp_" + Program::importSymbol("kernel32.dll", "ExitProcess");
	llvm::GlobalVariable* address = module.getNamedGlobal(name);
	if (!address) {
		address = new llvm::GlobalVariable(module, builder.getPtrTy(), true, llvm::GlobalValue::ExternalLinkage, nullptr, name);
	}
	builder.CreateCall(llvm::FunctionType::get(builder.getVoidTy(), { builder.getInt32Ty() }, false),
		builder.CreateLoad(builder.getPtrTy(), address), { result });
	builder.CreateUnreachable();
}

/// <summary>2 つの文字列の長さと内容を比べる関数を作る。</summary>
void generateStringEquals(const ModuleGenerator& generator)
{
	llvm::Function* const function = generator.stringEquals();
	if (generator.options().isWholeProgram) function->setLinkage(llvm::GlobalValue::InternalLinkage);
	llvm::Value* const left = function->getArg(0);
	llvm::Value* const right = function->getArg(1);

	const auto createBlock = [&](const char* name) { return llvm::BasicBlock::Create(generator.context(), name, function); };
	llvm::BasicBlock* const entry = createBlock("entry");
	llvm::BasicBlock* const pointers = createBlock("pointers");
	llvm::BasicBlock* const lengths = createBlock("lengths");
	llvm::BasicBlock* const start = createBlock("start");
	llvm::BasicBlock* const condition = createBlock("condition");
	llvm::BasicBlock* const body = createBlock("body");
	llvm::BasicBlock* const equal = createBlock("equal");
	llvm::BasicBlock* const different = createBlock("different");

	llvm::IRBuilder<> builder(entry);
	builder.CreateCondBr(builder.CreateICmpEQ(left, right), equal, pointers);
	// 構造体の、初期化で指定しなかったフィールドは NULL で、NULL どうしだけが等しい
	builder.SetInsertPoint(pointers);
	builder.CreateCondBr(builder.CreateAnd(builder.CreateIsNotNull(left), builder.CreateIsNotNull(right)), lengths, different);
	builder.SetInsertPoint(lengths);
	const auto lengthOf = [&](llvm::Value* text) {
		return builder.CreateLoad(builder.getInt64Ty(), builder.CreateGEP(builder.getInt8Ty(), text, builder.getInt64(0 - stringHeaderSize)));
	};
	llvm::Value* const length = lengthOf(left);
	builder.CreateCondBr(builder.CreateICmpEQ(length, lengthOf(right)), start, different);

	builder.SetInsertPoint(start);
	llvm::Value* const size = builder.CreateMul(length, function->getArg(2));
	builder.CreateBr(condition);

	builder.SetInsertPoint(condition);
	llvm::PHINode* const index = builder.CreatePHI(builder.getInt64Ty(), 2);
	builder.CreateCondBr(builder.CreateICmpEQ(index, size), equal, body);

	builder.SetInsertPoint(body);
	const auto byteOf = [&](llvm::Value* text) {
		return builder.CreateLoad(builder.getInt8Ty(), builder.CreateGEP(builder.getInt8Ty(), text, index));
	};
	llvm::Value* const isSame = builder.CreateICmpEQ(byteOf(left), byteOf(right));
	index->addIncoming(builder.getInt64(0), start);
	index->addIncoming(builder.CreateAdd(index, builder.getInt64(1)), body);
	builder.CreateCondBr(isSame, condition, different);

	builder.SetInsertPoint(equal);
	builder.CreateRet(builder.getTrue());
	builder.SetInsertPoint(different);
	builder.CreateRet(builder.getFalse());
}

// 大きなスタックを使う関数の先頭で、LLVM が呼び出す関数。
// rax バイトの領域を 1 ページ（4096 バイト）ずつ順に触り、スタックを伸ばす。rax を含むすべてのレジスターを変えない
constexpr const char* stackProbe = R"(
	.text
	.globl __chkstk
	.p2align 4
__chkstk:
	pushq %rcx
	pushq %rax
	cmpq $4096, %rax
	leaq 24(%rsp), %rcx
	jb 1f
2:
	subq $4096, %rcx
	orq $0, (%rcx)
	subq $4096, %rax
	cmpq $4096, %rax
	ja 2b
1:
	subq %rax, %rcx
	orq $0, (%rcx)
	popq %rax
	popq %rcx
	retq
)";

// 構造体の複製などのために、LLVM が呼び出す C の実行時ライブラリの関数。rdi と rsi は呼び出し元に戻すときに元の値にする
constexpr const char* memoryFunctions = R"(
	.text
	.globl memcpy
	.p2align 4
memcpy:
	movq %rdi, %r9
	movq %rsi, %r10
	movq %rcx, %rax
	movq %rcx, %rdi
	movq %rdx, %rsi
	movq %r8, %rcx
	rep movsb
	movq %r9, %rdi
	movq %r10, %rsi
	retq
	.globl memmove
	.p2align 4
memmove:
	movq %rcx, %rax
	subq %rdx, %rax
	cmpq %r8, %rax
	jae memcpy
	movq %rdi, %r9
	movq %rsi, %r10
	movq %rcx, %rax
	leaq -1(%rcx,%r8), %rdi
	leaq -1(%rdx,%r8), %rsi
	movq %r8, %rcx
	std
	rep movsb
	cld
	movq %r9, %rdi
	movq %r10, %rsi
	retq
	.globl memset
	.p2align 4
memset:
	movq %rdi, %r9
	movq %rcx, %r10
	movq %rcx, %rdi
	movzbl %dl, %eax
	movq %r8, %rcx
	rep stosb
	movq %r9, %rdi
	movq %r10, %rax
	retq
)";

} // namespace

void generateSource(llvm::Module& module, const Program& program, size_t sourceIndex, const CodeOptions& options, const DebugSource* debugSource)
{
	ModuleGenerator generator(module, program, options);
	const INode& root = *program.sources()[sourceIndex];
	std::vector<const INode*> functions;
	for (uint32_t i = 0; i < root.getChildCount(); ++i) {
		const INode* const child = root.getChild(i);
		if (child->getKind() != NodeKind::Function) continue;
		functions.push_back(child);
		generator.functionOf(*child);
	}
	// 関数の無いソースには、行も変数も無い
	std::optional<DebugInfo> debug;
	if (debugSource && !functions.empty()) debug.emplace(module, *debugSource, options.isWholeProgram, program, generator.layouts());
	for (const INode* function : functions) {
		FunctionGenerator(generator, *function, debug ? &*debug : nullptr).run();
	}
	if (debug) debug->finish();
}

void generateRuntime(llvm::Module& module, const Program& program, const CodeOptions& options)
{
	const ModuleGenerator generator(module, program, options);
	if (!options.isDll) generateStart(module, generator, *program.entrypoint());
	generateStringEquals(generator);
	module.appendModuleInlineAsm(llvm::StringRef(stackProbe));
	module.appendModuleInlineAsm(llvm::StringRef(memoryFunctions));
	// 浮動小数を使うと、LLVM が参照するシンボル
	new llvm::GlobalVariable(module, llvm::Type::getInt32Ty(module.getContext()), true, llvm::GlobalValue::ExternalLinkage,
		llvm::ConstantInt::get(llvm::Type::getInt32Ty(module.getContext()), 0), "_fltused");
}

} // namespace yc
