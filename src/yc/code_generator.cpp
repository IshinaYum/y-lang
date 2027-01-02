// code_generator.cpp : 構文木から LLVM IR を作る
// LLVM のヘッダーと windows.h のマクロが衝突するので、pch.h を使わない
#include "code_generator.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "llvm/IR/Constants.h"
#include "llvm/IR/DerivedTypes.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/GlobalVariable.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Module.h"
#include "llvm/Transforms/Utils/ModuleUtils.h"

#include "debug_info.h"
#include "errors.h"
#include "layout.h"

namespace yc {
namespace {

using yca::INode;
using yca::NodeKind;
using yca::ValueType;

constexpr const char* stringEqualsName = "$yc.stringEquals";
constexpr const char* stringLengthName = "$yc.stringLength";
constexpr const char* newStringName = "$yc.newString";
constexpr const char* concatStringsName = "$yc.concatStrings";
constexpr const char* copyStringName = "$yc.copyString";
constexpr const char* copyMemoryName = "$yc.copyMemory";
constexpr const char* copyTerminatedName = "$yc.copyTerminated"; // 後ろに、1 単位のビット数が付く
constexpr const char* substringName = "$yc.substring";
constexpr const char* freeStringName = "$yc.freeString";
constexpr const char* allocateName = "$yc.allocate";
constexpr const char* freeName = "$yc.free";
constexpr const char* destroyName = "$yc.destroy";
constexpr const char* destroyInterfaceName = "$yc.destroyInterface";
constexpr const char* releaseComName = "$yc.releaseCom"; // COM 参照を解放する

// COM インタフェースの vtable の中での、IUnknown のメソッドの番号
constexpr uint32_t comQuerySlot = 0;
constexpr uint32_t comAddRefSlot = 1;
constexpr uint32_t comReleaseSlot = 2;
constexpr const char* newArrayName = "$yc.newArray";
constexpr const char* arrayTypeName = "$yc.array$$type";
constexpr const char* objectArrayTypeName = "$yc.array.object$$type";
constexpr const char* interfaceArrayTypeName = "$yc.array.interface$$type";
constexpr const char* stringArrayTypeName = "$yc.array.string$$type"; // 文字列を所有する配列
constexpr const char* dropStringArrayName = "$yc.array.string$$drop";
constexpr const char* dropObjectArrayName = "$yc.array.object$$drop";
constexpr const char* dropInterfaceArrayName = "$yc.array.interface$$drop";
constexpr const char* dropPartName = "$yc.dropPart";
constexpr const char* terminateName = "$yc.terminate";
constexpr const char* throwName = "$yc.throw";
constexpr const char* catchExceptionName = "$yc.catchException";

// y-lang の例外を表す、Windows の例外コード（0xE0 と「YLX」）
constexpr uint32_t exceptionCode = 0xE0594C58;

// 型の情報の中での位置
constexpr uint64_t typeBaseOffset = 8;
constexpr uint64_t typeIdentifierOffset = 16;

// 組み込みの Exception の識別子（Program::builtinIdentifierOf）
constexpr auto exceptionIdentifier = static_cast<uint32_t>(BuiltinException::Exception);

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

/// <summary>式の評価の途中で、return など、または例外によって、式から抜けることがあるかどうかを返す。</summary>
bool canLeave(const INode& node)
{
	std::vector<const INode*> stack{ &node };
	while (!stack.empty()) {
		const INode& current = *stack.back();
		stack.pop_back();
		switch (current.getKind()) {
		case NodeKind::IntegerLiteral:
		case NodeKind::FloatLiteral:
		case NodeKind::BoolLiteral:
		case NodeKind::StringLiteral:
		case NodeKind::CharacterLiteral:
		case NodeKind::NullLiteral:
		case NodeKind::This:
		case NodeKind::SizeOf:
		case NodeKind::AddressOf:
			continue;
		case NodeKind::Name:
		case NodeKind::Member:
			// 関数を通して読むプロパティでは、例外が発生することがある
			if (const INode* const declaration = current.getDeclaration(); declaration && isProperty(*declaration)) return true;
			break;
		case NodeKind::Binary:
			if (textOf(current) == "/" || textOf(current) == "%" || isString(current.getType())) return true;
			break;
		case NodeKind::Parenthesized:
		case NodeKind::Prefix:
		case NodeKind::Postfix:
		case NodeKind::Move:
		case NodeKind::NullTest:
		case NodeKind::StructInitializer:
		case NodeKind::FieldInitializer:
			break;
		default:
			return true;
		}
		for (uint32_t i = 0; i < current.getChildCount(); ++i) {
			if (current.getChild(i)) stack.push_back(current.getChild(i));
		}
	}
	return false;
}

/// <summary>値と一緒に、オブジェクトまたは文字列の所有権を渡す式かどうかを返す。</summary>
/// <param name="node">型がオブジェクトまたは文字列の式、またはその値を返すブロック。</param>
bool givesOwnership(const INode& node)
{
	std::vector<const INode*> stack{ &node };
	while (!stack.empty()) {
		const INode& current = withoutParentheses(*stack.back());
		stack.pop_back();
		switch (current.getKind()) {
		case NodeKind::Move:
		case NodeKind::New:
		case NodeKind::ArrayLiteral:
			return true;
		case NodeKind::Binary:
			if (hasFlag(current, yca::NodeFlagOwner)) return true;
			break;
		case NodeKind::ComOperation:
			if (textOf(current) == "adopt" || textOf(current) == "addRef") return true;
			break;
		case NodeKind::Block:
			if (current.getChildCount() != 0) stack.push_back(current.getChild(current.getChildCount() - 1));
			break;
		case NodeKind::Try:
			stack.push_back(current.getChild(0));
			break;
		case NodeKind::IfStatement:
		case NodeKind::IfExpression:
			// 値が null の分岐では分からないので、すべての分岐を調べる
			stack.push_back(current.getChild(1));
			if (current.getChild(2)) stack.push_back(current.getChild(2));
			break;
		default:
			break;
		}
	}
	return false;
}

/// <summary>関数・メソッド・アクセサ・コンストラクタの、引数と戻り値。</summary>
struct Signature {
	/// <summary>先頭の引数として this を受け取るかどうか。</summary>
	bool hasThis = false;
	/// <summary>this を除く引数。</summary>
	std::vector<const INode*> parameters;
	/// <summary>戻り値の型を表すノード。値を返さない場合は nullptr。</summary>
	const INode* result = nullptr;
	/// <summary>COM メソッドかどうか。構造体の戻り値を、サイズに関係なく、呼び出し側が用意した領域に書き込む。</summary>
	bool isCom = false;
};

/// <summary>関数を表す宣言の、引数と戻り値を返す。</summary>
/// <param name="function">
/// 関数・メソッド・コンストラクタ。Property の場合は get、Setter の場合は set、
/// Class の場合は、コンストラクタを省略したときに yc が作るコンストラクタを表す。
/// </param>
Signature signatureOf(const INode& function)
{
	Signature result;
	const auto addParameters = [&] {
		const INode& list = *function.getChild(0);
		for (uint32_t i = 0; i < list.getChildCount(); ++i) result.parameters.push_back(list.getChild(i));
	};
	switch (function.getKind()) {
	case NodeKind::Property:
	case NodeKind::InterfaceProperty:
	case NodeKind::ReferenceProperty:
		result.hasThis = !hasFlag(function, yca::NodeFlagStatic);
		result.result = function.getChild(0);
		break;
	case NodeKind::Setter:
		result.hasThis = !hasFlag(function, yca::NodeFlagStatic);
		result.parameters.push_back(function.getChild(0));
		break;
	case NodeKind::Class:
		result.hasThis = true;
		break;
	case NodeKind::Constructor:
	case NodeKind::ReferenceConstructor:
		result.hasThis = true;
		addParameters();
		break;
	case NodeKind::Method:
	case NodeKind::InterfaceMethod:
	case NodeKind::ReferenceMethod:
		result.hasThis = !hasFlag(function, yca::NodeFlagStatic);
		[[fallthrough]];
	default:
		addParameters();
		result.result = function.getChild(1);
		break;
	}
	return result;
}

/// <summary>クラスまたはインタフェースのメンバーを使う関数の、引数と戻り値を返す。</summary>
/// <param name="member">メソッドまたはプロパティ。</param>
/// <param name="kind">関数の種類。</param>
Signature signatureOf(const INode& member, MemberFunction kind)
{
	if (kind != MemberFunction::Setter) return signatureOf(member);
	if (const INode* const setter = member.getChild(3)) return signatureOf(*setter);
	return { true, { &member }, nullptr };
}

/// <summary>別の DLL にある関数かどうかを返す。</summary>
bool isImported(const INode& function)
{
	switch (function.getKind()) {
	case NodeKind::ExternFunction:
	case NodeKind::ReferenceFunction:
	case NodeKind::ReferenceProperty:
	case NodeKind::ReferenceConstructor:
	case NodeKind::ReferenceMethod:
		return true;
	case NodeKind::Setter:
		return !function.getChild(1);
	default:
		return false;
	}
}

/// <summary>引数の無いコンストラクタを表す宣言を返す。コンストラクタを省略している場合は、クラスの宣言を返す。</summary>
const INode& defaultConstructorOf(const INode& declaration)
{
	for (uint32_t i = 1; i < declaration.getChildCount(); ++i) {
		const INode& member = *declaration.getChild(i);
		const bool isConstructor = member.getKind() == NodeKind::Constructor || member.getKind() == NodeKind::ReferenceConstructor;
		if (isConstructor && member.getChild(0)->getChildCount() == 0) return member;
	}
	return declaration;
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
		case ValueType::NamedFunctionPointer:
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
		case ValueType::Class: // オブジェクトへのポインタ
		case ValueType::Interface:
		case ValueType::ComInterface: // COM インタフェースポインタ
		case ValueType::Array:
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
	bool returnsIndirectly(const Signature& signature) const
	{
		if (!signature.result) return false;
		return signature.isCom ? signature.result->getType() == ValueType::Struct : !abiTypeOf(*signature.result);
	}

	/// <summary>LLVM の関数の型を返す。</summary>
	/// <remarks>引数は、this、戻り値を書き込む領域へのポインタ、ソースに書いた引数の順に並べる。</remarks>
	llvm::FunctionType* functionTypeOf(const Signature& signature) const
	{
		llvm::Type* const pointer = llvm::PointerType::getUnqual(context());
		const bool isIndirect = returnsIndirectly(signature);
		std::vector<llvm::Type*> parameters;
		if (signature.hasThis) parameters.push_back(pointer);
		if (isIndirect) parameters.push_back(pointer);
		for (const INode* parameter : signature.parameters) {
			llvm::Type* const type = abiTypeOf(*parameter);
			parameters.push_back(type ? type : pointer);
		}
		return llvm::FunctionType::get(signature.result && !isIndirect ? abiTypeOf(*signature.result) : llvm::Type::getVoidTy(context()), parameters, false);
	}

	/// <summary>戻り値の領域を表す引数に付ける属性を返す。</summary>
	llvm::Attribute returnAreaAttribute(const Signature& signature) const
	{
		return llvm::Attribute::getWithStructRetType(context(), memoryTypeOf(*signature.result));
	}

	/// <summary>構造体の配置を返す。</summary>
	Layouts& layouts() const
	{
		return layouts_;
	}

	/// <summary>y-lang の関数を返す。まだ無い場合は宣言する。</summary>
	/// <param name="function">関数を表す宣言（signatureOf を参照）。</param>
	llvm::Function* functionOf(const INode& function) const
	{
		return functionOf(program_.symbolOf(function), signatureOf(function));
	}

	/// <summary>名前から y-lang の関数を返す。まだ無い場合は宣言する。</summary>
	/// <param name="name">シンボル名。</param>
	/// <param name="signature">引数と戻り値。</param>
	llvm::Function* functionOf(std::string name, const Signature& signature) const
	{
		// 組み込み関数と解釈されないように、LLVM の名前の変換を止める
		if (name.starts_with("llvm.")) name.insert(0, 1, '\1');
		if (llvm::Function* existing = module_.getFunction(name)) return existing;
		llvm::Function* const result = createFunction(name, functionTypeOf(signature));
		if (returnsIndirectly(signature)) result->addParamAttr(signature.hasThis ? 1 : 0, returnAreaAttribute(signature));
		return result;
	}

	/// <summary>yc が作る、ポインタを 1 つ受け取って値を返さない関数を返す。まだ無い場合は宣言する。</summary>
	llvm::Function* pointerFunction(const std::string& name) const
	{
		if (llvm::Function* existing = module_.getFunction(name)) return existing;
		return createFunction(name, llvm::FunctionType::get(llvm::Type::getVoidTy(context()), { llvm::PointerType::getUnqual(context()) }, false));
	}

	/// <summary>pointerFunction と同じ関数を、例外を外に出さないものとして返す。</summary>
	llvm::Function* safePointerFunction(const std::string& name) const
	{
		llvm::Function* const result = pointerFunction(name);
		result->setDoesNotThrow();
		return result;
	}

	/// <summary>基底クラスの部分だけを破棄する関数を返す。引数は、オブジェクトと、破棄する関数。</summary>
	llvm::Function* dropPart() const
	{
		if (llvm::Function* existing = module_.getFunction(dropPartName)) return existing;
		llvm::Type* const pointer = llvm::PointerType::getUnqual(context());
		llvm::Function* const result = createFunction(dropPartName, llvm::FunctionType::get(llvm::Type::getVoidTy(context()), { pointer, pointer }, false));
		result->setDoesNotThrow();
		return result;
	}

	/// <summary>例外を外に出さない境界の判定関数を返す。例外を巻き戻す前に、プロセスを異常終了させる。</summary>
	llvm::Function* terminate() const
	{
		if (llvm::Function* existing = module_.getFunction(terminateName)) return existing;
		llvm::Type* const pointer = llvm::PointerType::getUnqual(context());
		llvm::Function* const result = createFunction(terminateName, llvm::FunctionType::get(llvm::Type::getInt32Ty(context()), { pointer, pointer }, false));
		result->setDoesNotThrow();
		return result;
	}

	/// <summary>例外オブジェクトが catch に当てはまる場合に、所有者の領域に入れる関数を返す。引数は、EXCEPTION_POINTERS、クラスの型の情報、領域。</summary>
	llvm::Function* catchException() const
	{
		if (llvm::Function* existing = module_.getFunction(catchExceptionName)) return existing;
		llvm::Type* const pointer = llvm::PointerType::getUnqual(context());
		llvm::Function* const result = createFunction(catchExceptionName, llvm::FunctionType::get(llvm::Type::getInt32Ty(context()), { pointer, pointer, pointer }, false));
		result->setDoesNotThrow();
		return result;
	}

	/// <summary>例外オブジェクトを受け取って送出する関数を返す。</summary>
	llvm::Function* throwObject() const
	{
		return asThrower(pointerFunction(throwName));
	}

	/// <summary>組み込みの例外を生成して送出する関数を返す。</summary>
	llvm::Function* throwBuiltin(BuiltinException kind) const
	{
		const std::string name = std::string(throwName) + std::string(textOf(program_.builtinClassOf(kind)));
		if (llvm::Function* existing = module_.getFunction(name)) return existing;
		return asThrower(createFunction(name, llvm::FunctionType::get(llvm::Type::getVoidTy(context()), false)));
	}

	/// <summary>Windows の構造化例外処理で、関数ごとの処理を選ぶ関数を返す。</summary>
	llvm::Function* exceptionHandler() const
	{
		if (llvm::Function* existing = module_.getFunction(exceptionHandlerName)) return existing;
		return llvm::Function::Create(llvm::FunctionType::get(llvm::Type::getInt32Ty(context()), true), llvm::GlobalValue::ExternalLinkage, exceptionHandlerName, module_);
	}

	/// <summary>0 で埋めたメモリを確保する関数を返す。</summary>
	llvm::Function* allocate() const
	{
		if (llvm::Function* existing = module_.getFunction(allocateName)) return existing;
		return createFunction(allocateName, llvm::FunctionType::get(llvm::PointerType::getUnqual(context()), { llvm::Type::getInt64Ty(context()) }, false));
	}

	/// <summary>要素が 0 で埋まった配列を作る関数を返す。引数は、型の情報、要素数、要素のサイズ。</summary>
	llvm::Function* newArray() const
	{
		if (llvm::Function* existing = module_.getFunction(newArrayName)) return existing;
		llvm::Type* const pointer = llvm::PointerType::getUnqual(context());
		llvm::Type* const int64 = llvm::Type::getInt64Ty(context());
		return createFunction(newArrayName, llvm::FunctionType::get(pointer, { pointer, int64, int64 }, false));
	}

	/// <summary>配列の型の情報を返す。まだ無い場合は宣言する。</summary>
	/// <param name="element">要素の型。</param>
	/// <param name="isOwner">要素が値を所有するかどうか。オブジェクトの場合は、必ず true。</param>
	llvm::GlobalVariable* arrayType(ValueType element, bool isOwner) const
	{
		if (isOwner && isString(element)) return typeInformation(stringArrayTypeName);
		const char* const name = element == ValueType::Class ? objectArrayTypeName : element == ValueType::Interface ? interfaceArrayTypeName : arrayTypeName;
		return typeInformation(name);
	}

	/// <summary>クラスの型の情報を返す。まだ無い場合は宣言する。別の DLL のクラスには使わない。</summary>
	llvm::GlobalVariable* classType(const INode& declaration) const
	{
		return typeInformation(classSymbolOf(declaration, "$$type"));
	}

	/// <summary>別の DLL のクラスの、型の情報のアドレスが入る場所を返す。</summary>
	llvm::GlobalVariable* importedClassType(const INode& declaration) const
	{
		return importAddressOf(program_.importedTypeSymbolOf(declaration));
	}

	/// <summary>型の情報の内容を決める。</summary>
	/// <param name="type">arrayType または classType の結果。</param>
	/// <param name="destroy">オブジェクトを破棄する関数。</param>
	/// <param name="base">基底クラスの型の情報のアドレスが入る場所。基底クラスがない場合は nullptr。</param>
	/// <param name="identifier">組み込みの例外クラスの識別子。それ以外は 0。</param>
	void defineType(llvm::GlobalVariable& type, llvm::Function* destroy, llvm::Constant* base, uint64_t identifier) const
	{
		llvm::PointerType* const pointer = llvm::PointerType::getUnqual(context());
		type.setInitializer(llvm::ConstantStruct::getAnon({ destroy, base ? base : llvm::ConstantPointerNull::get(pointer),
			llvm::ConstantInt::get(llvm::Type::getInt64Ty(context()), identifier) }));
	}

	/// <summary>COM インタフェースの IID を置いた、読み取り専用のデータを返す。</summary>
	llvm::GlobalVariable* iidData(const INode& declaration) const
	{
		constexpr uint64_t alignment = 4; // GUID のアラインメント
		llvm::Constant* const data = llvm::ConstantDataArray::getString(context(), iidOf(declaration), false);
		auto* const result = new llvm::GlobalVariable(module_, data->getType(), true, llvm::GlobalValue::PrivateLinkage, data, "$iid");
		result->setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::Global);
		result->setAlignment(llvm::Align(alignment));
		return result;
	}

	/// <summary>定数を並べた、読み取り専用のデータを返す。</summary>
	/// <param name="values">1 つ以上の、同じ型の定数。</param>
	llvm::GlobalVariable* constantArray(const std::vector<llvm::Constant*>& values) const
	{
		llvm::Constant* const data = llvm::ConstantArray::get(llvm::ArrayType::get(values.front()->getType(), values.size()), values);
		auto* const result = new llvm::GlobalVariable(module_, data->getType(), true, llvm::GlobalValue::PrivateLinkage, data, "$array");
		result->setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::Global);
		return result;
	}

	/// <summary>クラスごとに yc が作る関数またはデータの名前を返す。</summary>
	/// <param name="suffix">$$drop など。</param>
	std::string classSymbolOf(const INode& declaration, std::string_view suffix) const
	{
		return program_.declaredNameOf(declaration) + std::string(suffix);
	}

	/// <summary>クラスが使う、インタフェースの表の名前を返す。</summary>
	std::string tableNameOf(const INode& declaration, const INode& target) const
	{
		return classSymbolOf(declaration, "$$table$") + program_.declaredNameOf(target);
	}

	/// <summary>値を保持する静的プロパティの変数を返す。まだ無い場合は宣言する。別の DLL にある場合は使わない。</summary>
	llvm::GlobalVariable* staticPropertyOf(const INode& property) const
	{
		const std::string& name = program_.symbolOf(property);
		if (llvm::GlobalVariable* existing = module_.getNamedGlobal(name)) return existing;
		return new llvm::GlobalVariable(module_, memoryTypeOf(property), false, llvm::GlobalValue::ExternalLinkage, nullptr, name);
	}

	/// <summary>この DLL の外から見えるようにするか、最適化のために隠すかを決める。</summary>
	/// <param name="isExposed">別のコンパイル単位から参照できるかどうか。</param>
	void setVisibility(llvm::GlobalValue& value, bool isExposed) const
	{
		if (options_.isDll && isExposed) {
			value.setDLLStorageClass(llvm::GlobalValue::DLLExportStorageClass);
		} else if (options_.isWholeProgram) {
			value.setLinkage(llvm::GlobalValue::InternalLinkage);
		}
	}

	/// <summary>コンパイル単位全体の情報を返す。</summary>
	const Program& program() const
	{
		return program_;
	}

	/// <summary>追加先のモジュールを返す。</summary>
	llvm::Module& module() const
	{
		return module_;
	}

	/// <summary>関数を宣言し、すべての関数に共通の属性を付ける。</summary>
	llvm::Function* createFunction(const std::string& name, llvm::FunctionType* type) const
	{
		llvm::Function* const function = llvm::Function::Create(type, llvm::GlobalValue::ExternalLinkage, name, module_);
		function->setUWTableKind(llvm::UWTableKind::Default);
		// CRT の関数の呼び出しに置き換えさせない
		function->addFnAttr("no-builtins");
		return function;
	}

	/// <summary>別の DLL にある関数または静的プロパティの、アドレスが入る場所を返す。</summary>
	llvm::GlobalVariable* importAddressOf(const INode& function) const
	{
		return importAddressOf(program_.symbolOf(function));
	}

	/// <summary>別の DLL にあるもののシンボル名から、アドレスが入る場所を返す。</summary>
	llvm::GlobalVariable* importAddressOf(const std::string& symbol) const
	{
		const std::string name = "__imp_" + symbol;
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
		llvm::Function* const result = createFunction(stringEqualsName, llvm::FunctionType::get(llvm::Type::getInt1Ty(context()),
			{ pointer, pointer, llvm::Type::getInt64Ty(context()) }, false));
		result->setDoesNotThrow();
		return result;
	}

	/// <summary>文字列を作る関数と、文字列の長さを返す関数の、共通の宣言を返す。まだ無い場合は宣言する。</summary>
	/// <param name="name">関数の名前。</param>
	/// <param name="result">戻り値の型。</param>
	/// <param name="parameters">引数の型。</param>
	llvm::Function* stringFunction(const char* name, llvm::Type* result, const std::vector<llvm::Type*>& parameters) const
	{
		if (llvm::Function* existing = module_.getFunction(name)) return existing;
		return createFunction(name, llvm::FunctionType::get(result, parameters, false));
	}

	/// <summary>文字列の長さを返す関数を返す。引数は、文字列。null の場合は 0 を返す。</summary>
	llvm::Function* stringLength() const
	{
		llvm::Function* const result = stringFunction(stringLengthName, llvm::Type::getInt64Ty(context()), { llvm::PointerType::getUnqual(context()) });
		result->setDoesNotThrow();
		return result;
	}

	/// <summary>内容が 0 で埋まった文字列を作る関数を返す。引数は、長さと、1 単位のバイト数。</summary>
	llvm::Function* newString() const
	{
		llvm::Type* const int64 = llvm::Type::getInt64Ty(context());
		return stringFunction(newStringName, llvm::PointerType::getUnqual(context()), { int64, int64 });
	}

	/// <summary>2 つの文字列をつなぐ関数を返す。引数は、左側、右側、1 単位のバイト数。</summary>
	llvm::Function* concatStrings() const
	{
		llvm::Type* const pointer = llvm::PointerType::getUnqual(context());
		return stringFunction(concatStringsName, pointer, { pointer, pointer, llvm::Type::getInt64Ty(context()) });
	}

	/// <summary>文字列を複製する関数を返す。引数は、文字列と、1 単位のバイト数。</summary>
	llvm::Function* copyString() const
	{
		llvm::Type* const pointer = llvm::PointerType::getUnqual(context());
		return stringFunction(copyStringName, pointer, { pointer, llvm::Type::getInt64Ty(context()) });
	}

	/// <summary>メモリの内容から文字列を作る関数を返す。引数は、アドレス、長さ、1 単位のバイト数。</summary>
	llvm::Function* copyMemory() const
	{
		llvm::Type* const pointer = llvm::PointerType::getUnqual(context());
		llvm::Type* const int64 = llvm::Type::getInt64Ty(context());
		return stringFunction(copyMemoryName, pointer, { pointer, int64, int64 });
	}

	/// <summary>NUL で終わるメモリの内容から文字列を作る関数を返す。引数は、アドレス。</summary>
	/// <param name="bits">1 単位のビット数。</param>
	llvm::Function* copyTerminated(uint32_t bits) const
	{
		llvm::Type* const pointer = llvm::PointerType::getUnqual(context());
		return stringFunction((copyTerminatedName + std::to_string(bits)).c_str(), pointer, { pointer });
	}

	/// <summary>部分文字列を作る関数を返す。引数は、文字列、開始位置、長さ、1 単位のバイト数。</summary>
	llvm::Function* substring() const
	{
		llvm::Type* const pointer = llvm::PointerType::getUnqual(context());
		llvm::Type* const int64 = llvm::Type::getInt64Ty(context());
		return stringFunction(substringName, pointer, { pointer, int64, int64, int64 });
	}

	/// <summary>例外を外に出さずに関数を呼び出す。例外が外に出る場合は、巻き戻す前に異常終了する。</summary>
	/// <param name="builder">追加する位置。呼び出しから戻った後の位置に変わる。</param>
	llvm::InvokeInst* createGuardedCall(llvm::IRBuilder<>& builder, llvm::FunctionType* type, llvm::Value* callee, const std::vector<llvm::Value*>& arguments) const
	{
		llvm::Function* const function = builder.GetInsertBlock()->getParent();
		const auto createBlock = [&](const char* name) { return llvm::BasicBlock::Create(context(), name, function); };
		llvm::BasicBlock* const next = createBlock("next");
		llvm::BasicBlock* const dispatch = createBlock("catch.dispatch");
		llvm::BasicBlock* const enter = createBlock("catch.enter");
		llvm::BasicBlock* const dead = createBlock("dead");
		function->setPersonalityFn(exceptionHandler());
		llvm::InvokeInst* const result = builder.CreateInvoke(type, callee, next, dispatch, arguments);
		builder.SetInsertPoint(dispatch);
		llvm::CatchSwitchInst* const choice = builder.CreateCatchSwitch(llvm::ConstantTokenNone::get(context()), nullptr, 1);
		choice->addHandler(enter);
		builder.SetInsertPoint(enter);
		builder.CreateCatchRet(builder.CreateCatchPad(choice, { terminate() }), dead);
		builder.SetInsertPoint(dead);
		builder.CreateUnreachable();
		builder.SetInsertPoint(next);
		return result;
	}

	/// <summary>外部のコードが呼び出すための、例外を外に出さない中継の関数を返す。まだ無い場合は作る。</summary>
	/// <param name="function">this の無い関数の宣言。</param>
	llvm::Function* externalOf(const INode& function) const
	{
		const std::string& symbol = program_.symbolOf(function);
		const std::string name = symbol + "$$external";
		if (llvm::Function* existing = module_.getFunction(name)) return existing;
		const Signature signature = signatureOf(function);
		llvm::Function* const result = createFunction(name, functionTypeOf(signature));
		if (options_.isWholeProgram) {
			result->setLinkage(llvm::GlobalValue::InternalLinkage);
		} else {
			// 関数を使うソースごとに作るが、アドレスが同じになるように、リンカーに 1 つだけ残させる
			result->setLinkage(llvm::GlobalValue::LinkOnceODRLinkage);
			result->setComdat(module_.getOrInsertComdat(name));
		}
		llvm::IRBuilder<> builder(llvm::BasicBlock::Create(context(), "entry", result));
		std::vector<llvm::Value*> arguments;
		for (llvm::Argument& argument : result->args()) arguments.push_back(&argument);
		llvm::Value* callee = nullptr;
		if (isImported(function)) {
			callee = builder.CreateLoad(builder.getPtrTy(), importAddressOf(function));
		} else {
			callee = functionOf(function);
		}
		llvm::InvokeInst* const call = createGuardedCall(builder, result->getFunctionType(), callee, arguments);
		if (returnsIndirectly(signature)) {
			result->addParamAttr(0, returnAreaAttribute(signature));
			call->addParamAttr(0, returnAreaAttribute(signature));
		}
		if (call->getType()->isVoidTy()) {
			builder.CreateRetVoid();
		} else {
			builder.CreateRet(call);
		}
		return result;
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
	/// <summary>型の情報を返す。まだ無い場合は宣言する。</summary>
	llvm::GlobalVariable* typeInformation(const std::string& name) const
	{
		if (llvm::GlobalVariable* existing = module_.getNamedGlobal(name)) return existing;
		llvm::Type* const pointer = llvm::PointerType::getUnqual(context());
		auto* const result = new llvm::GlobalVariable(module_, llvm::StructType::get(context(), { pointer, pointer, llvm::Type::getInt64Ty(context()) }), true,
			llvm::GlobalValue::ExternalLinkage, nullptr, name);
		result->setAlignment(llvm::Align(8));
		return result;
	}

	/// <summary>必ず例外を送出する関数の属性を付ける。</summary>
	static llvm::Function* asThrower(llvm::Function* function)
	{
		function->setDoesNotReturn();
		function->addFnAttr(llvm::Attribute::NoInline);
		function->addFnAttr(llvm::Attribute::Cold);
		return function;
	}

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
	/// <param name="module">追加先。</param>
	/// <param name="function">本体を追加する関数。</param>
	/// <param name="signature">引数と戻り値。</param>
	/// <param name="debug">デバッグ情報。付けない場合は nullptr。</param>
	/// <param name="owner">関数が属するクラス。クラスの外の関数の場合は nullptr。</param>
	FunctionGenerator(ModuleGenerator& module, llvm::Function* function, Signature signature, DebugInfo* debug, const INode* owner)
		: module_(module), signature_(std::move(signature)), debug_(debug), owner_(owner), function_(function),
		entry_(llvm::BasicBlock::Create(module.context(), "entry", function_)), builder_(module.context())
	{
	}

	/// <summary>関数・メソッド・アクセサの本体を生成する。</summary>
	/// <param name="node">デバッグ情報に使う、宣言のノード。</param>
	/// <param name="name">デバッグ情報に使う名前。</param>
	/// <param name="block">本体。</param>
	void generate(const INode& node, const std::string& name, const INode& block)
	{
		llvm::BasicBlock* const body = begin(node, name);
		setLocation(block.getLocation());
		llvm::Value* const value = emitStatements(block);
		setLocation(block.getEndLocation());
		emitCleanups(0);
		if (!signature_.result) {
			builder_.CreateRetVoid();
		} else if (value) {
			emitReturn(value);
		} else {
			// 値の無い末尾には到達しない（意味解析で検査済み）
			builder_.CreateUnreachable();
		}
		finish(body);
	}

	/// <summary>finally の本体を、別の関数として生成する。引数は、this がある場合は this、続けて captured の領域のアドレス。</summary>
	/// <param name="parent">finally を書いた関数。</param>
	/// <param name="block">finally の本体。</param>
	/// <param name="captured">本体で使う、外側の変数の宣言。</param>
	void generateFinally(const FunctionGenerator& parent, const INode& block, const std::vector<const INode*>& captured)
	{
		isConstruction_ = parent.isConstruction_;
		if (debug_) scope_ = debug_->addFunction(block, function_->getName().str(), captured, nullptr, parent.this_ ? owner_ : nullptr, *function_);
		llvm::BasicBlock* const body = createBlock("body");
		builder_.SetInsertPoint(body);
		uint32_t argument = 0;
		if (parent.this_) beginThis(block, function_->getArg(argument++));
		for (const INode* declaration : captured) {
			llvm::Argument* const address = function_->getArg(argument++);
			variables_.emplace(declaration, address);
			if (!debug_) continue;
			llvm::AllocaInst* const slot = llvm::IRBuilder<>(entry_).CreateAlloca(builder_.getPtrTy());
			debug_->addVariableReference(*declaration, argument, scope_, slot, builder_);
			builder_.CreateStore(address, slot);
		}
		setLocation(block.getLocation());
		emitStatements(block);
		setLocation(block.getEndLocation());
		emitCleanups(0);
		builder_.CreateRetVoid();
		finish(body);
	}

	/// <summary>コンストラクタの本体を生成する。</summary>
	/// <param name="node">Constructor。省略されている場合は Class。</param>
	/// <param name="name">デバッグ情報に使う名前。</param>
	void generateConstructor(const INode& node, const std::string& name)
	{
		isConstruction_ = true;
		const INode* const base = baseClassOf(*owner_);
		if (base && needsDrop(*base)) {
			llvm::IRBuilder<> entry(entry_);
			hasBase_ = entry.CreateAlloca(entry.getInt8Ty());
			entry.CreateStore(entry.getInt8(0), hasBase_);
		}
		// 途中で例外が発生した場合は、引数と変数の後に、初期化が済んでいる部分を破棄する
		if (hasBase_ || hasOwnedProperty(*owner_)) cleanups_.push_back({ .kind = CleanupKind::Construction });
		llvm::BasicBlock* const body = begin(node, name);
		setLocation(node.getLocation());
		if (base) {
			emitBaseConstructor(*base, node.getKind() == NodeKind::Constructor ? node.getChild(1) : nullptr);
			if (hasBase_) builder_.CreateStore(builder_.getInt8(1), hasBase_);
		}
		emitTypeStore();
		for (uint32_t i = 1; i < owner_->getChildCount(); ++i) {
			const INode& property = *owner_->getChild(i);
			if (!isStoredProperty(property) || !property.getChild(1)) continue;
			setLocation(property.getLocation());
			llvm::Value* const address = fieldAddress(this_, module_.layouts().propertyOffset(*owner_, property));
			emitInitialValue(*property.getChild(1), address, property);
		}
		if (node.getKind() == NodeKind::Constructor) {
			const INode& block = *node.getChild(2);
			setLocation(block.getLocation());
			emitStatements(block);
			setLocation(block.getEndLocation());
		}
		emitCleanups(0);
		builder_.CreateRetVoid();
		finish(body);
	}

	/// <summary>デストラクタを実行し、プロパティが所有するオブジェクトを破棄する関数の本体を生成する。</summary>
	/// <param name="destructor">デストラクタ。省略されている場合は nullptr。</param>
	/// <param name="name">デバッグ情報に使う名前。</param>
	void generateDrop(const INode* destructor, const std::string& name)
	{
		isConstruction_ = true;
		llvm::BasicBlock* const body = begin(destructor ? *destructor : *owner_, name);
		setLocation((destructor ? *destructor : *owner_).getLocation());
		emitTypeStore();
		if (destructor) {
			// 本体の return は、プロパティの破棄に進む
			exitBlock_ = createBlock("properties");
			const INode& block = *destructor->getChild(0);
			setLocation(block.getLocation());
			emitStatements(block);
			setLocation(block.getEndLocation());
			emitCleanups(0);
			builder_.CreateBr(exitBlock_);
			builder_.SetInsertPoint(exitBlock_);
		}
		emitPropertyDestruction();
		if (const INode* const base = baseClassOf(*owner_)) {
			builder_.CreateCall(llvm::FunctionType::get(builder_.getVoidTy(), { builder_.getPtrTy() }, false), baseDropOf(*base), { this_ });
		}
		builder_.CreateRetVoid();
		finish(body);
	}

	/// <summary>値を保持するプロパティを読み書きする関数の本体を生成する。表を通して使う。</summary>
	/// <param name="property">プロパティ。基底クラスのものでもよい。</param>
	/// <param name="isSetter">書き込む関数かどうか。</param>
	void generatePropertyAccess(const INode& property, bool isSetter)
	{
		builder_.SetInsertPoint(entry_);
		llvm::Value* const address = fieldAddress(function_->getArg(0), module_.layouts().propertyOffset(*owner_, property));
		if (isSetter) {
			llvm::Value* const previous = hasFlag(property, yca::NodeFlagOwner) ? load(address, property) : nullptr;
			storeAbi(function_->getArg(1), address, property);
			if (previous) emitDestroy(previous, property.getType());
			builder_.CreateRetVoid();
			return;
		}
		if (module_.returnsIndirectly(signature_)) returnArea_ = function_->getArg(1);
		emitReturn(property.getType() == ValueType::Struct ? address : load(address, property));
	}

	/// <summary>同じ引数で別の関数を呼び出す関数の本体を生成する。</summary>
	/// <param name="target">呼び出す関数を表す宣言（signatureOf を参照）。</param>
	void generateForward(const INode& target)
	{
		builder_.SetInsertPoint(entry_);
		std::vector<llvm::Value*> arguments;
		for (llvm::Argument& argument : function_->args()) arguments.push_back(&argument);
		llvm::CallInst* const call = builder_.CreateCall(function_->getFunctionType(), calleeOf(target), arguments);
		if (module_.returnsIndirectly(signature_)) call->addParamAttr(signature_.hasThis ? 1 : 0, module_.returnAreaAttribute(signature_));
		if (call->getType()->isVoidTy()) {
			builder_.CreateRetVoid();
		} else {
			builder_.CreateRet(call);
		}
	}

	/// <summary>静的プロパティの初期値を、実行せずに求める。</summary>
	/// <param name="property">値を保持する静的プロパティ。</param>
	llvm::Constant* evaluate(const INode& property)
	{
		constantName_ = textOf(property);
		llvm::BasicBlock* const body = createBlock("body");
		builder_.SetInsertPoint(body);
		llvm::Value* value = emitValue(*property.getChild(1));
		if (value->getType()->isIntegerTy(1)) value = builder_.CreateZExt(value, builder_.getInt8Ty());
		auto* const constant = llvm::dyn_cast<llvm::Constant>(value);
		if (!constant) throw FatalError(ExitCode::InternalError, "内部エラーが発生しました（静的プロパティの初期値を計算できません）");
		return constant;
	}

private:
	/// <summary>繰り返しの、break と continue の移動先。</summary>
	struct LoopTargets {
		/// <summary>break の移動先。</summary>
		llvm::BasicBlock* breakTarget;
		/// <summary>continue の移動先。</summary>
		llvm::BasicBlock* continueTarget;
		/// <summary>繰り返しの本体を始めたときの、cleanups_ の数。</summary>
		size_t cleanupCount;
	};

	/// <summary>有効範囲を抜けるときに行う処理の種類。</summary>
	enum class CleanupKind {
		Object, // オブジェクトの破棄
		Finally, // finally の実行
		Catch, // 例外の場合だけ、catch を選ぶ
		Memory, // 例外の場合だけ、生成中のオブジェクトのメモリを解放する
		Construction, // 例外の場合だけ、コンストラクタで初期化が済んでいる部分を破棄する
	};

	/// <summary>有効範囲を抜けるときに行う処理。</summary>
	struct Cleanup {
		/// <summary>種類。</summary>
		CleanupKind kind = CleanupKind::Object;
		/// <summary>Object の場合は、オブジェクトへのポインタを置いた領域。所有していない場合は 0 が入る。Catch の場合は、例外オブジェクトを入れる領域。</summary>
		llvm::AllocaInst* slot = nullptr;
		/// <summary>Object の場合は、値の型。破棄する方法が決まる。</summary>
		ValueType type = ValueType::Class;
		/// <summary>式の途中の値かどうか。評価されない場合に備えて、使わない間は 0 にしておく。</summary>
		bool isTemporary = false;
		/// <summary>Finally の場合は、本体の関数。</summary>
		llvm::Function* function = nullptr;
		/// <summary>Finally の場合は、本体の関数の引数。Memory の場合は、メモリのアドレス。</summary>
		std::vector<llvm::Value*> arguments = {};
		/// <summary>Catch の場合は、catch と、その本体を始めるブロック。</summary>
		std::vector<std::pair<const INode*, llvm::BasicBlock*>> handlers = {};
		/// <summary>例外が発生した場合の処理を始めるブロック。まだ使っていない場合は nullptr。</summary>
		llvm::BasicBlock* pad = nullptr;
	};

	/// <summary>後で呼び出しに渡すために、領域に入れてある引数。</summary>
	struct HeldArgument {
		/// <summary>引数の番号。</summary>
		size_t index;
		/// <summary>オブジェクトを入れた領域。</summary>
		llvm::AllocaInst* slot;
	};

	/// <summary>値を読み書きする対象。</summary>
	struct Place {
		/// <summary>値を置いた領域。関数を通して読み書きするプロパティの場合は nullptr。</summary>
		llvm::Value* address = nullptr;
		/// <summary>関数を通して読み書きするプロパティ。それ以外は nullptr。</summary>
		const INode* property = nullptr;
		/// <summary>プロパティを持つオブジェクト（objectOf を参照）。静的プロパティの場合は nullptr。</summary>
		llvm::Value* object = nullptr;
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

	/// <summary>関数の先頭で、引数を変数の領域に入れる。</summary>
	/// <param name="node">デバッグ情報に使う、宣言のノード。</param>
	/// <param name="name">デバッグ情報に使う名前。</param>
	/// <returns>本体の最初のブロック。</returns>
	llvm::BasicBlock* begin(const INode& node, const std::string& name)
	{
		if (debug_) scope_ = debug_->addFunction(node, name, signature_.parameters, signature_.result, signature_.hasThis ? owner_ : nullptr, *function_);

		// entry には変数の領域だけを置く。先頭にまとめると、LLVM がレジスターに割り当てられる
		llvm::BasicBlock* const body = createBlock("body");
		builder_.SetInsertPoint(body);
		uint32_t firstArgument = 0;
		uint32_t firstNumber = 1;
		if (signature_.hasThis) {
			beginThis(node, function_->getArg(firstArgument++));
			++firstNumber;
		}
		if (module_.returnsIndirectly(signature_)) returnArea_ = function_->getArg(firstArgument++);
		for (uint32_t i = 0; i < signature_.parameters.size(); ++i) {
			const INode& parameter = *signature_.parameters[i];
			llvm::AllocaInst* const slot = createVariable(parameter, firstNumber + i);
			storeAbi(function_->getArg(firstArgument + i), slot, parameter);
			if (hasFlag(parameter, yca::NodeFlagOwner)) cleanups_.push_back({ .slot = slot, .type = parameter.getType() });
		}
		return body;
	}

	/// <summary>this を使えるようにする。</summary>
	/// <param name="node">デバッグ情報の行に使うノード。</param>
	void beginThis(const INode& node, llvm::Value* object)
	{
		this_ = object;
		if (!debug_) return;
		llvm::AllocaInst* const slot = llvm::IRBuilder<>(entry_).CreateAlloca(builder_.getPtrTy());
		debug_->addThis(*owner_, node, scope_, slot, builder_);
		builder_.CreateStore(this_, slot);
	}

	/// <summary>本体の生成が終わった後で、変数の領域を置いたブロックを完成させる。</summary>
	/// <param name="body">本体の最初のブロック。</param>
	void finish(llvm::BasicBlock* body)
	{
		llvm::IRBuilder<> entry(entry_);
		// catch の判定関数が、番号で参照できるようにする
		if (!exceptionSlots_.empty()) entry.CreateIntrinsicWithoutFolding(llvm::Intrinsic::localescape, exceptionSlots_);
		entry.CreateBr(body);
	}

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
	llvm::Value* slotOf(const INode& name) const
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
		const INode& type = *signature_.result;
		if (returnArea_) {
			store(value, returnArea_, type);
			builder_.CreateRetVoid();
		} else {
			builder_.CreateRet(toAbi(value, type));
		}
	}

	/// <summary>条件が成り立たない場合に、組み込みの例外を送出する。</summary>
	void emitCheck(llvm::Value* condition, BuiltinException kind)
	{
		if (!constantName_.empty()) {
			const auto* const constant = llvm::dyn_cast<llvm::ConstantInt>(condition);
			if (constant && constant->isOne()) return;
			throw FatalError(ExitCode::InternalError, "静的プロパティ '" + std::string(constantName_) + "' の初期値が、変換先の型の範囲に収まりません");
		}
		llvm::BasicBlock* const next = createBlock("ok");
		llvm::BasicBlock* const failure = createBlock("failure");
		builder_.CreateCondBr(condition, next, failure);
		builder_.SetInsertPoint(failure);
		emitThrowingCall(module_.throwBuiltin(kind), {});
		builder_.SetInsertPoint(next);
	}

	// ---- 例外 ----

	/// <summary>例外が発生することのある関数を呼び出す。</summary>
	llvm::CallBase* createCall(llvm::FunctionType* type, llvm::Value* callee, const std::vector<llvm::Value*>& arguments)
	{
		return createCall(type, callee, arguments, unwindTarget(cleanups_.size()));
	}

	/// <summary>例外が発生することのある関数を呼び出す。</summary>
	/// <param name="target">例外が発生した場合の移動先。関数の外に出るだけの場合は nullptr。</param>
	llvm::CallBase* createCall(llvm::FunctionType* type, llvm::Value* callee, const std::vector<llvm::Value*>& arguments, llvm::BasicBlock* target)
	{
		if (!target) return builder_.CreateCall(type, callee, arguments);
		llvm::BasicBlock* const next = createBlock("next");
		llvm::InvokeInst* const result = builder_.CreateInvoke(type, callee, next, target, arguments);
		builder_.SetInsertPoint(next);
		return result;
	}

	/// <summary>必ず例外を送出する関数を呼び出す。後ろには命令を追加できない。</summary>
	void emitThrowingCall(llvm::Function* function, const std::vector<llvm::Value*>& arguments)
	{
		// 例外が発生した場所が分かるように、最適化で 1 つにまとめさせない
		createCall(function->getFunctionType(), function, arguments)->addFnAttr(llvm::Attribute::NoMerge);
		builder_.CreateUnreachable();
	}

	/// <summary>例外が発生した場合の移動先を返す。無い場合は nullptr。</summary>
	/// <param name="count">例外が発生したときに有効な、cleanups_ の先頭からの数。</param>
	llvm::BasicBlock* unwindTarget(size_t count)
	{
		size_t first = count;
		while (first > 0 && !cleanups_[first - 1].pad) --first;
		llvm::BasicBlock* target = first > 0 ? cleanups_[first - 1].pad : nullptr;
		for (; first < count; ++first) target = cleanups_[first].pad = createPad(cleanups_[first], target);
		return target;
	}

	/// <summary>例外が発生した場合の処理を始めるブロックを作る。</summary>
	/// <param name="outer">次に行う処理のブロック。関数の外に出る場合は nullptr。</param>
	llvm::BasicBlock* createPad(const Cleanup& cleanup, llvm::BasicBlock* outer)
	{
		const llvm::IRBuilder<>::InsertPointGuard guard(builder_);
		function_->setPersonalityFn(module_.exceptionHandler());
		llvm::Value* const none = llvm::ConstantTokenNone::get(module_.context());
		if (cleanup.kind == CleanupKind::Catch) {
			const auto index = static_cast<uint32_t>(std::find(exceptionSlots_.begin(), exceptionSlots_.end(), cleanup.slot) - exceptionSlots_.begin());
			// catchswitch には catch を 1 つしか書けないので、後ろの catch から順につなぐ
			for (auto item = cleanup.handlers.rbegin(); item != cleanup.handlers.rend(); ++item) {
				llvm::BasicBlock* const dispatch = createBlock("catch.dispatch");
				llvm::BasicBlock* const enter = createBlock("catch.enter");
				builder_.SetInsertPoint(dispatch);
				llvm::CatchSwitchInst* const choice = builder_.CreateCatchSwitch(none, outer, 1);
				choice->addHandler(enter);
				builder_.SetInsertPoint(enter);
				builder_.CreateCatchRet(builder_.CreateCatchPad(choice, { createFilter(*item->first, index) }), item->second);
				outer = dispatch;
			}
			return outer;
		}
		llvm::BasicBlock* const block = createBlock("cleanup");
		builder_.SetInsertPoint(block);
		llvm::CleanupPadInst* const pad = builder_.CreateCleanupPad(none);
		funclet_ = pad;
		switch (cleanup.kind) {
		case CleanupKind::Object:
			// 繰り返しで同じ領域をもう一度使うことがあるので、0 に戻す
			emitDestroy(takeObject(cleanup.slot), cleanup.type);
			break;
		case CleanupKind::Finally:
			emitFinallyInPad(cleanup);
			break;
		case CleanupKind::Memory:
			createSafeCall(module_.safePointerFunction(freeName), cleanup.arguments);
			break;
		default:
			emitPartialDestruction();
			break;
		}
		funclet_ = nullptr;
		builder_.CreateCleanupRet(pad, outer);
		return block;
	}

	/// <summary>例外を出さない関数を呼び出す。例外の処理の中でも使える。</summary>
	void createSafeCall(llvm::Function* function, const std::vector<llvm::Value*>& arguments)
	{
		std::vector<llvm::OperandBundleDef> bundles;
		if (funclet_) bundles.emplace_back("funclet", funclet_);
		builder_.CreateCall(function, arguments, bundles);
	}

	/// <summary>例外の処理の中で、finally の本体の関数を呼び出す。</summary>
	void emitFinallyInPad(const Cleanup& cleanup)
	{
		if (!guard_) {
			llvm::IRBuilder<> entry(entry_);
			guard_ = entry.CreateAlloca(entry.getInt8Ty());
			entry.CreateStore(entry.getInt8(0), guard_, true);
		}
		// finally が必ず例外を送出する場合に、cleanupret が最適化で取り除かれ、外側の catch とのつながりが失われるのを防ぐ
		llvm::BasicBlock* const run = createBlock("finally.run");
		llvm::BasicBlock* const end = createBlock("finally.end");
		builder_.CreateCondBr(builder_.CreateIsNull(builder_.CreateLoad(builder_.getInt8Ty(), guard_, true)), run, end);
		builder_.SetInsertPoint(run);
		createSafeCall(cleanup.function, cleanup.arguments);
		builder_.CreateBr(end);
		builder_.SetInsertPoint(end);
	}

	/// <summary>catch に当てはまるかどうかの判定関数を作る。</summary>
	/// <param name="clause">Catch のノード。</param>
	/// <param name="slotIndex">例外オブジェクトを入れる領域の、exceptionSlots_ の番号。</param>
	llvm::Function* createFilter(const INode& clause, uint32_t slotIndex)
	{
		llvm::Type* const pointer = builder_.getPtrTy();
		llvm::Function* const filter = module_.createFunction(function_->getName().str() + "$filter" + std::to_string(filterCount_++),
			llvm::FunctionType::get(builder_.getInt32Ty(), { pointer, pointer }, false));
		filter->setLinkage(llvm::GlobalValue::InternalLinkage);
		filter->setDoesNotThrow();
		llvm::IRBuilder<> builder(llvm::BasicBlock::Create(module_.context(), "entry", filter));
		llvm::Value* const frame = builder.CreateIntrinsicWithoutFolding(llvm::Intrinsic::eh_recoverfp, { function_, filter->getArg(1) });
		llvm::Value* const slot = builder.CreateIntrinsicWithoutFolding(llvm::Intrinsic::localrecover, { function_, frame, builder.getInt32(slotIndex) });
		const INode* const declaration = clause.getTypeDeclaration();
		const INode& caught = declaration ? *declaration : module_.program().builtinClassOf(BuiltinException::Exception);
		llvm::Value* type = nullptr;
		if (caught.getKind() == NodeKind::ReferenceClass) {
			type = builder.CreateLoad(pointer, module_.importedClassType(caught));
		} else {
			type = module_.classType(caught);
		}
		builder.CreateRet(builder.CreateCall(module_.catchException(), { filter->getArg(0), type, slot }));
		return filter;
	}

	/// <summary>throw 文を生成する。</summary>
	void emitThrow(const INode& node)
	{
		const INode* const value = node.getChild(0);
		llvm::Value* const object = value ? emitFullValue(*value) : takeObject(variables_.at(node.getDeclaration()));
		emitThrowingCall(module_.throwObject(), { object });
		builder_.SetInsertPoint(createBlock("dead"));
	}

	/// <summary>try 文または try 式を生成する。</summary>
	/// <returns>try の値。値が無い場合は nullptr。</returns>
	llvm::Value* emitTry(const INode& node)
	{
		uint32_t catchEnd = node.getChildCount();
		const size_t first = cleanups_.size();
		if (const INode& last = *node.getChild(catchEnd - 1); last.getKind() == NodeKind::Finally) {
			cleanups_.push_back(createFinally(*last.getChild(0)));
			--catchEnd;
		}
		llvm::AllocaInst* const slot = node.getType() == ValueType::None ? nullptr : createSlot(node);
		llvm::BasicBlock* const endBlock = createBlock("try.end");
		llvm::AllocaInst* exception = nullptr;
		std::vector<std::pair<const INode*, llvm::BasicBlock*>> handlers;
		for (uint32_t i = 1; i < catchEnd; ++i) handlers.emplace_back(node.getChild(i), createBlock("catch"));
		if (!handlers.empty()) {
			exception = createObjectSlot();
			exceptionSlots_.push_back(exception);
			// 例外オブジェクトは、catch の変数の後、finally の前に破棄する。finally で置き換えられた例外が残っている場合もある
			cleanups_.push_back({ .slot = exception, .isTemporary = true });
			cleanups_.push_back({ .kind = CleanupKind::Catch, .slot = exception, .handlers = handlers });
		}

		llvm::Value* const value = emitBlock(*node.getChild(0));
		if (slot && value) store(value, slot, node);
		emitBranch(endBlock);
		if (exception) cleanups_.pop_back();
		for (const auto& [clause, block] : handlers) {
			builder_.SetInsertPoint(block);
			emitCatch(*clause, exception);
			emitBranch(endBlock);
		}
		builder_.SetInsertPoint(endBlock);
		const bool isOwner = slot && isOwnable(node.getType()) && givesOwnership(node);
		emitCleanups(first, isOwner ? slot : nullptr, node.getType());
		cleanups_.resize(first);
		if (!slot) return nullptr;
		return node.getType() == ValueType::Struct ? slot : load(slot, node);
	}

	/// <summary>catch の本体を生成する。</summary>
	/// <param name="exception">例外オブジェクトの領域。</param>
	void emitCatch(const INode& clause, llvm::AllocaInst* exception)
	{
		const LocationGuard guard(*this, clause);
		beginScope(clause);
		variables_.emplace(&clause, exception);
		if (debug_ && !textOf(clause).empty()) debug_->addVariable(clause, 0, scope_, exception, builder_);
		emitBlock(*clause.getChild(1));
	}

	/// <summary>finally の本体を別の関数として生成し、それを呼び出す処理を返す。</summary>
	/// <remarks>例外の処理の中では、本体の try や、例外が発生した場合の破棄を扱えないため。</remarks>
	Cleanup createFinally(const INode& block)
	{
		Cleanup result{ .kind = CleanupKind::Finally };
		if (this_) result.arguments.push_back(this_);
		std::vector<const INode*> captured;
		std::unordered_set<const INode*> found;
		std::vector<const INode*> stack{ &block };
		while (!stack.empty()) {
			const INode& node = *stack.back();
			stack.pop_back();
			if (const auto variable = variables_.find(node.getDeclaration()); variable != variables_.end() && found.insert(variable->first).second) {
				captured.push_back(variable->first);
				result.arguments.push_back(variable->second);
			}
			for (uint32_t i = node.getChildCount(); i > 0; --i) {
				if (node.getChild(i - 1)) stack.push_back(node.getChild(i - 1));
			}
		}
		const std::vector<llvm::Type*> parameters(result.arguments.size(), builder_.getPtrTy());
		result.function = module_.createFunction(function_->getName().str() + "$finally" + std::to_string(finallyCount_++),
			llvm::FunctionType::get(builder_.getVoidTy(), parameters, false));
		result.function->setLinkage(llvm::GlobalValue::InternalLinkage);
		FunctionGenerator(module_, result.function, {}, debug_, owner_).generateFinally(*this, block, captured);
		return result;
	}

	/// <summary>コンストラクタの途中で例外が発生した場合に、初期化が済んでいる部分を破棄する。</summary>
	/// <remarks>オブジェクトのメモリは 0 で埋めてあるので、まだ初期化していないプロパティでは何も起きない。</remarks>
	void emitPartialDestruction()
	{
		emitPropertyDestruction();
		if (!hasBase_) return;
		llvm::BasicBlock* const drop = createBlock("base.drop");
		llvm::BasicBlock* const end = createBlock("base.end");
		builder_.CreateCondBr(builder_.CreateIsNull(builder_.CreateLoad(builder_.getInt8Ty(), hasBase_)), end, drop);
		builder_.SetInsertPoint(drop);
		createSafeCall(module_.dropPart(), { this_, baseDropOf(*baseClassOf(*owner_)) });
		builder_.CreateBr(end);
		builder_.SetInsertPoint(end);
	}

	/// <summary>値を所有するプロパティかどうかを返す。組み込みの Exception の message は、「$」が付いていなくても、渡された文字列の複製を所有する。</summary>
	/// <param name="declaration">プロパティを宣言したクラス。</param>
	bool ownsValue(const INode& declaration, const INode& property) const
	{
		return isStoredProperty(property) && (hasFlag(property, yca::NodeFlagOwner) || module_.program().builtinIdentifierOf(declaration) == exceptionIdentifier);
	}

	/// <summary>オブジェクトか文字列を所有するプロパティがあるクラスかどうかを返す。基底クラスのものは含まない。</summary>
	bool hasOwnedProperty(const INode& declaration) const
	{
		for (uint32_t i = 1; i < declaration.getChildCount(); ++i) {
			if (ownsValue(declaration, *declaration.getChild(i))) return true;
		}
		return false;
	}

	/// <summary>メモリの解放のほかに、破棄するときに行う処理があるクラスかどうかを返す。</summary>
	bool needsDrop(const INode& declaration) const
	{
		for (const INode* current = &declaration; current; current = baseClassOf(*current)) {
			// 別の DLL のクラスの場合は、デストラクタの有無が分からない
			if (current->getKind() == NodeKind::ReferenceClass || hasOwnedProperty(*current)) return true;
			for (uint32_t i = 1; i < current->getChildCount(); ++i) {
				if (current->getChild(i)->getKind() == NodeKind::Destructor) return true;
			}
		}
		return false;
	}

	// ---- オブジェクト ----

	/// <summary>オブジェクトに、このクラスの型の情報と、すべてのインタフェースの表を書く。</summary>
	void emitTypeStore()
	{
		builder_.CreateStore(module_.classType(*owner_), this_);
		for (const INode* current = owner_; current; current = baseClassOf(*current)) {
			for (const INode* target : newInterfacesOf(*current)) {
				llvm::Value* const address = fieldAddress(this_, module_.layouts().interfaceOffset(*owner_, *target));
				builder_.CreateStore(module_.module().getNamedGlobal(module_.tableNameOf(*owner_, *target)), address);
			}
		}
	}

	/// <summary>値を保持するプロパティを、表を通さずに読み書きするかどうかを返す。</summary>
	/// <param name="node">プロパティを指す Name または Member。</param>
	/// <remarks>自分のクラスのコンストラクタとデストラクタの間は、派生クラスの部分が無いので、置き換えられることがない。</remarks>
	bool isDirect(const INode& node) const
	{
		const bool isSelf = node.getKind() == NodeKind::Name || withoutParentheses(*node.getChild(0)).getKind() == NodeKind::This;
		return isConstruction_ && isSelf && &module_.program().memberOwnerOf(*node.getDeclaration()) == owner_;
	}

	/// <summary>関数を通して読み書きするプロパティを指す式の場合に、プロパティの宣言を返す。それ以外は nullptr。</summary>
	const INode* accessorOf(const INode& node) const
	{
		if (node.getKind() != NodeKind::Name && node.getKind() != NodeKind::Member) return nullptr;
		const INode& declaration = *node.getDeclaration();
		if (hasFlag(declaration, yca::NodeFlagAccessor)) return &declaration;
		return isStoredProperty(declaration) && module_.program().isImplementation(declaration) && !isDirect(node) ? &declaration : nullptr;
	}

	/// <summary>表へのポインタから、インタフェースの表の項目を読む。</summary>
	/// <param name="type">項目の型。64 ビットの整数またはポインタ。</param>
	llvm::Value* loadTable(llvm::Value* table, uint32_t index, llvm::Type* type)
	{
		return builder_.CreateLoad(type, fieldAddress(table, uint64_t{ index } * 8));
	}

	/// <summary>COM インタフェースポインタの vtable から、メソッドのアドレスを読む。</summary>
	llvm::Value* loadComMethod(llvm::Value* object, uint32_t slot)
	{
		return loadTable(builder_.CreateLoad(builder_.getPtrTy(), object), slot, builder_.getPtrTy());
	}

	/// <summary>COM の組み込み操作を生成する。</summary>
	llvm::Value* emitComOperation(const INode& node)
	{
		const std::string_view name = textOf(node);
		llvm::Type* const pointer = builder_.getPtrTy();
		llvm::Type* const int64 = builder_.getInt64Ty();
		if (name == "iid") return builder_.CreatePtrToInt(module_.iidData(*node.getChild(0)->getTypeDeclaration()), int64);

		llvm::Value* const value = emitValue(*node.getChild(1));
		if (name == "adopt" || name == "borrow") return builder_.CreateIntToPtr(value, pointer);
		if (name == "pointer") return builder_.CreatePtrToInt(value, int64);
		if (name == "addRef") {
			createCall(llvm::FunctionType::get(builder_.getInt32Ty(), { pointer }, false), loadComMethod(value, comAddRefSlot), { value }, nullptr);
			return value;
		}
		llvm::Value* const output = builder_.CreateIntToPtr(emitValue(*node.getChild(2)), pointer);
		// 失敗しても出力先を書き換えない実装に備えて、先に NULL にしておく
		builder_.CreateStore(builder_.getInt64(0), output);
		return createCall(llvm::FunctionType::get(builder_.getInt32Ty(), { pointer, pointer, pointer }, false), loadComMethod(value, comQuerySlot),
			{ value, module_.iidData(*node.getChild(0)->getTypeDeclaration()), output }, nullptr);
	}

	/// <summary>オブジェクトへのポインタを、変換先のクラスまたはインタフェースの値にする。</summary>
	/// <param name="value">変換する値。</param>
	/// <param name="from">変換する前の型の宣言。</param>
	/// <param name="to">変換した後の型の宣言。</param>
	/// <param name="isNullable">値が null（0）のことがあるかどうか。null は、変換しても null のままにする。</param>
	llvm::Value* convertObject(llvm::Value* value, const INode& from, const INode& to, bool isNullable)
	{
		// 基底クラスのオブジェクトは先頭にあるので、クラスどうしの変換では値が変わらない
		if (&from == &to || !isInterface(to)) return value;
		if (isNullable) {
			llvm::BasicBlock* const start = builder_.GetInsertBlock();
			llvm::BasicBlock* const object = createBlock("convert.object");
			llvm::BasicBlock* const end = createBlock("convert.end");
			builder_.CreateCondBr(builder_.CreateIsNull(value), end, object);
			builder_.SetInsertPoint(object);
			llvm::Value* const converted = convertObject(value, from, to, false);
			llvm::BasicBlock* const objectEnd = builder_.GetInsertBlock();
			builder_.CreateBr(end);
			builder_.SetInsertPoint(end);
			llvm::PHINode* const result = builder_.CreatePHI(builder_.getPtrTy(), 2);
			result->addIncoming(llvm::ConstantPointerNull::get(builder_.getPtrTy()), start);
			result->addIncoming(converted, objectEnd);
			return result;
		}
		if (!isInterface(from)) return fieldAddress(value, module_.layouts().interfaceOffset(from, to));
		const std::vector<const INode*> bases = interfacesOf(from);
		const auto index = static_cast<uint32_t>(std::find(bases.begin(), bases.end(), &to) - bases.begin());
		llvm::Value* const table = builder_.CreateLoad(builder_.getPtrTy(), value);
		return builder_.CreatePtrAdd(value, loadTable(table, 1 + index, builder_.getInt64Ty()));
	}

	/// <summary>クラスまたはインタフェースのメンバーを使う関数を呼び出す。</summary>
	/// <param name="member">メソッドまたはプロパティ。</param>
	/// <param name="kind">関数の種類。</param>
	/// <param name="object">メンバーを持つオブジェクト（objectOf を参照）。無い場合は nullptr。</param>
	/// <param name="values">this を除く引数。</param>
	/// <param name="destination">構造体の戻り値を書き込む領域。戻り値が構造体でない場合は nullptr。</param>
	/// <returns>戻り値。値を返さない場合と、構造体を返す場合は nullptr。</returns>
	llvm::Value* emitMemberCall(const INode& member, MemberFunction kind, llvm::Value* object, const std::vector<llvm::Value*>& values, llvm::Value* destination)
	{
		if (const std::optional<uint32_t> slot = module_.program().comSlotOf(member)) {
			Signature signature = signatureOf(member, kind);
			signature.isCom = true;
			// COM メソッドからは、y-lang の例外が伝わらない
			return emitInvoke(signature, loadComMethod(object, *slot), object, values, destination, false);
		}
		const std::optional<Dispatch> dispatch = module_.program().dispatchOf(member);
		if (!dispatch) return emitCallTo(kind == MemberFunction::Setter ? *member.getChild(3) : member, object, values, destination);
		llvm::Value* const address = dispatch->owner ? fieldAddress(object, module_.layouts().interfaceOffset(*dispatch->owner, *dispatch->target)) : object;
		llvm::Value* const table = builder_.CreateLoad(builder_.getPtrTy(), address);
		llvm::Value* const callee = loadTable(table, dispatch->index + (kind == MemberFunction::Setter ? 1 : 0), builder_.getPtrTy());
		llvm::Value* const self = dispatch->owner ? object : builder_.CreatePtrAdd(address, builder_.CreateNeg(loadTable(table, 0, builder_.getInt64Ty())));
		return emitInvoke(signatureOf(member, kind), callee, self, values, destination);
	}

	/// <summary>this の基底クラスの部分を、基底クラスのコンストラクタで初期化する。</summary>
	/// <param name="base">基底クラス。</param>
	/// <param name="initializer">BaseInitializer。省略されている場合は nullptr。</param>
	void emitBaseConstructor(const INode& base, const INode* initializer)
	{
		const INode* const selected = initializer ? initializer->getDeclaration() : nullptr;
		const INode& constructor = selected ? *selected : defaultConstructorOf(base);
		const size_t first = cleanups_.size();
		std::vector<llvm::Value*> arguments;
		if (initializer) {
			setLocation(initializer->getLocation());
			emitArguments(*initializer, 0, signatureOf(constructor), arguments);
		}
		if (initializer && initializer->getChildCount() != 0 && module_.program().builtinIdentifierOf(*owner_) == static_cast<uint32_t>(BuiltinException::OutOfMemory)) {
			// OutOfMemoryException の message を複製できない場合は、別の OutOfMemoryException を送出せずに、異常終了する
			llvm::Function* const function = module_.functionOf(constructor);
			arguments.insert(arguments.begin(), this_);
			module_.createGuardedCall(builder_, function->getFunctionType(), function, arguments);
		} else {
			emitCallTo(constructor, this_, arguments, nullptr);
		}
		endCleanups(first);
	}

	/// <summary>基底クラスの部分を破棄する関数のアドレスを返す。その関数は、メモリを解放しない。</summary>
	llvm::Value* baseDropOf(const INode& base)
	{
		if (base.getKind() == NodeKind::ReferenceClass) return builder_.CreateLoad(builder_.getPtrTy(), module_.importAddressOf(base));
		return module_.pointerFunction(module_.classSymbolOf(base, "$$drop"));
	}

	/// <summary>自分のクラスのプロパティが所有するオブジェクトを、宣言と逆の順に破棄する。</summary>
	void emitPropertyDestruction()
	{
		for (uint32_t i = owner_->getChildCount(); i > 1; --i) {
			const INode& property = *owner_->getChild(i - 1);
			if (!ownsValue(*owner_, property)) continue;
			emitDestroy(load(fieldAddress(this_, module_.layouts().propertyOffset(*owner_, property)), property), property.getType());
		}
	}

	/// <summary>オブジェクトまたは文字列を破棄する。ポインタが 0 の場合は何もしない。</summary>
	/// <param name="type">値の型。COM インタフェースの場合は、COM 参照を解放する。</param>
	void emitDestroy(llvm::Value* object, ValueType type)
	{
		const char* const name = type == ValueType::Interface ? destroyInterfaceName : type == ValueType::ComInterface ? releaseComName
			: isString(type) ? freeStringName : destroyName;
		createSafeCall(module_.safePointerFunction(name), { object });
	}

	/// <summary>例外以外で有効範囲を抜けるときに、cleanups_ の、指定した番号以降の処理を、後に加えた順に行う。cleanups_ は変えない。</summary>
	/// <param name="result">有効範囲の外に渡すオブジェクトを入れた領域。finally で例外が発生した場合に破棄する。無い場合は nullptr。</param>
	/// <param name="resultType">result の値の型。</param>
	void emitCleanups(size_t first, llvm::AllocaInst* result = nullptr, ValueType resultType = ValueType::Class)
	{
		for (size_t i = cleanups_.size(); i > first; --i) {
			if (cleanups_[i - 1].kind == CleanupKind::Object) {
				const Cleanup& cleanup = cleanups_[i - 1];
				emitDestroy(cleanup.isTemporary ? takeObject(cleanup.slot) : builder_.CreateLoad(builder_.getPtrTy(), cleanup.slot), cleanup.type);
			} else if (cleanups_[i - 1].kind == CleanupKind::Finally) {
				llvm::BasicBlock* target = unwindTarget(i - 1);
				if (result) target = createPad({ .slot = result, .type = resultType }, target);
				llvm::Function* const function = cleanups_[i - 1].function;
				createCall(function->getFunctionType(), function, cleanups_[i - 1].arguments, target);
			}
		}
	}

	/// <summary>有効範囲または式全体の終わりで、その中で加えたものを破棄する。</summary>
	/// <param name="first">始まりでの cleanups_ の数。</param>
	void endCleanups(size_t first)
	{
		emitCleanups(first);
		cleanups_.resize(first);
	}

	/// <summary>領域からオブジェクトへのポインタを取り出し、領域を 0 にする。</summary>
	llvm::Value* takeObject(llvm::Value* address)
	{
		llvm::Value* const object = builder_.CreateLoad(builder_.getPtrTy(), address);
		builder_.CreateStore(llvm::ConstantPointerNull::get(builder_.getPtrTy()), address);
		return object;
	}

	/// <summary>オブジェクトを所有する領域を、0 を入れて作る。</summary>
	llvm::AllocaInst* createObjectSlot()
	{
		llvm::IRBuilder<> entry(entry_);
		llvm::AllocaInst* const slot = entry.CreateAlloca(entry.getPtrTy());
		entry.CreateStore(llvm::ConstantPointerNull::get(entry.getPtrTy()), slot);
		return slot;
	}

	/// <summary>オブジェクトを、式全体の評価が終わるまで所有する領域に入れる。</summary>
	/// <param name="type">値の型。</param>
	llvm::AllocaInst* holdObject(llvm::Value* object, ValueType type)
	{
		// 評価されない場合や、途中で抜ける場合があるので、先に 0 にしておく
		llvm::AllocaInst* const slot = createObjectSlot();
		builder_.CreateStore(object, slot);
		cleanups_.push_back({ .slot = slot, .type = type, .isTemporary = true });
		return slot;
	}

	/// <summary>他の式に含まれない式を生成し、途中で受け取られなかったオブジェクトを破棄する。</summary>
	/// <returns>式の値。値を返さない場合は nullptr。</returns>
	llvm::Value* emitFullValue(const INode& node)
	{
		const size_t first = cleanups_.size();
		llvm::Value* const value = emitValue(node);
		endCleanups(first);
		return value;
	}

	/// <summary>変数またはプロパティの初期値を生成し、領域に書く。</summary>
	/// <param name="value">初期値の式。</param>
	/// <param name="address">変数またはプロパティの領域。値の式からは見えないこと。</param>
	/// <param name="declaration">変数またはプロパティの宣言。</param>
	void emitInitialValue(const INode& value, llvm::Value* address, const INode& declaration)
	{
		const size_t first = cleanups_.size();
		if (declaration.getType() == ValueType::Struct) {
			emitStructInto(value, address);
		} else {
			store(emitValue(value), address, declaration);
		}
		endCleanups(first);
	}

	/// <summary>メンバーを持つオブジェクトを返す。インタフェースのメンバーの場合は、それを宣言したインタフェースの値を返す。</summary>
	/// <param name="node">インスタンスのメンバーを指す Name または Member。</param>
	llvm::Value* objectOf(const INode& node)
	{
		if (node.getKind() == NodeKind::Name) return this_;
		llvm::Value* const object = emitValue(*node.getChild(0));
		const INode& type = *withoutParentheses(*node.getChild(0)).getTypeDeclaration();
		return isInterface(type) ? convertObject(object, type, module_.program().memberOwnerOf(*node.getDeclaration()), false) : object;
	}

	/// <summary>値を保持するプロパティの領域を返す。</summary>
	/// <param name="node">プロパティを指す Name または Member。</param>
	llvm::Value* propertyAddress(const INode& node)
	{
		const INode& property = *node.getDeclaration();
		if (hasFlag(property, yca::NodeFlagStatic)) {
			if (!isImported(property)) return module_.staticPropertyOf(property);
			return builder_.CreateLoad(builder_.getPtrTy(), module_.importAddressOf(property));
		}
		const INode& owner = node.getKind() == NodeKind::Name ? *owner_ : *withoutParentheses(*node.getChild(0)).getTypeDeclaration();
		return fieldAddress(objectOf(node), module_.layouts().propertyOffset(owner, property));
	}

	/// <summary>代入や ++・-- の対象を返す。対象のオブジェクトの式は、ここで 1 回だけ評価する。</summary>
	Place placeOf(const INode& target)
	{
		const INode& node = withoutParentheses(target);
		const INode* const property = accessorOf(node);
		if (!property) return { addressOf(node) };
		return { nullptr, property, hasFlag(*property, yca::NodeFlagStatic) ? nullptr : objectOf(node) };
	}

	/// <summary>対象から値を読む。構造体ではないものに使う。</summary>
	llvm::Value* readPlace(const Place& place, const INode& node)
	{
		return place.address ? load(place.address, node) : emitMemberCall(*place.property, MemberFunction::Getter, place.object, {}, nullptr);
	}

	/// <summary>対象に値を書く。所有者の場合は、元のオブジェクトを後で破棄する。</summary>
	void writePlace(const Place& place, llvm::Value* value, const INode& node)
	{
		if (!place.address) {
			emitMemberCall(*place.property, MemberFunction::Setter, place.object, { toAbi(value, node) }, nullptr);
			return;
		}
		const INode& target = withoutParentheses(node);
		const bool isElement = target.getKind() == NodeKind::Index;
		if (!isElement && owner_ && isString(node.getType()) && isProperty(*target.getDeclaration()) && module_.program().builtinIdentifierOf(*owner_) == exceptionIdentifier) {
			// Exception のコンストラクタの「message = text」では、複製を所有する
			if (!llvm::isa<llvm::ConstantPointerNull>(value)) value = emitStringCall(module_.copyString(), { value, unitSizeOf(node) });
		}
		const bool isOwner = isOwnable(node.getType()) && hasFlag(isElement ? elementOf(withoutParentheses(*target.getChild(0))) : *target.getDeclaration(), yca::NodeFlagOwner);
		llvm::Value* const previous = isOwner ? builder_.CreateLoad(builder_.getPtrTy(), place.address) : nullptr;
		store(value, place.address, node);
		if (previous) emitDestroy(previous, node.getType());
	}

	/// <summary>配列を作る。要素は 0 で埋まっている。</summary>
	/// <param name="node">型が配列のノード。</param>
	/// <param name="count">要素数。int64。</param>
	llvm::Value* emitNewArray(const INode& node, llvm::Value* count)
	{
		const INode& element = elementOf(node);
		llvm::Function* const create = module_.newArray();
		return createCall(create->getFunctionType(), create, { module_.arrayType(element.getType(), hasFlag(element, yca::NodeFlagOwner)), count, builder_.getInt64(module_.layouts().of(element).size) });
	}

	/// <summary>配列の要素を、先頭から順に、引数なしのコンストラクタで生成する。</summary>
	/// <param name="node">配列を作る New のノード。</param>
	/// <param name="array">要素が 0 で埋まっている配列。</param>
	/// <param name="count">要素数。int64。</param>
	void emitNewElements(const INode& node, llvm::Value* array, llvm::Value* count)
	{
		llvm::BasicBlock* const entry = builder_.GetInsertBlock();
		llvm::BasicBlock* const condition = createBlock("elements");
		llvm::BasicBlock* const body = createBlock("element");
		llvm::BasicBlock* const end = createBlock("created");
		builder_.CreateBr(condition);
		builder_.SetInsertPoint(condition);
		llvm::PHINode* const index = builder_.CreatePHI(builder_.getInt64Ty(), 2);
		index->addIncoming(builder_.getInt64(0), entry);
		builder_.CreateCondBr(builder_.CreateICmpULT(index, count), body, end);
		builder_.SetInsertPoint(body);
		llvm::Value* const object = emitNewObject(*elementOf(node).getTypeDeclaration(), node.getDeclaration(), {}, {});
		builder_.CreateStore(object, builder_.CreateInBoundsGEP(builder_.getPtrTy(), fieldAddress(array, arrayHeaderSize), { index }));
		index->addIncoming(builder_.CreateAdd(index, builder_.getInt64(1)), builder_.GetInsertBlock());
		builder_.CreateBr(condition);
		builder_.SetInsertPoint(end);
	}

	/// <summary>配列リテラルを生成する。</summary>
	llvm::Value* emitArrayLiteral(const INode& node)
	{
		const INode& element = elementOf(node);
		const uint64_t size = module_.layouts().of(element).size;
		const uint32_t count = node.getChildCount();
		llvm::Value* const array = emitNewArray(node, builder_.getInt64(count));
		// 要素の式の途中で抜けることがある場合は、作りかけの配列を破棄できるようにする
		bool isInterrupted = false;
		for (uint32_t i = 0; i < count && !isInterrupted; ++i) isInterrupted = canLeave(*node.getChild(i));
		llvm::AllocaInst* const slot = isInterrupted ? holdObject(array, ValueType::Array) : nullptr;
		const auto addressAt = [&](uint64_t index) { return fieldAddress(array, arrayHeaderSize + index * size); };

		std::vector<llvm::Constant*> constants; // まだ書いていない、直前の要素までの定数
		const auto writeConstants = [&](uint32_t end) {
			constexpr size_t minimumCopyCount = 4;
			const uint64_t begin = end - constants.size();
			if (constants.size() < minimumCopyCount) {
				for (size_t i = 0; i < constants.size(); ++i) builder_.CreateStore(constants[i], addressAt(begin + i));
			} else {
				const llvm::Align alignment = alignmentOf(element);
				llvm::GlobalVariable* const data = module_.constantArray(constants);
				data->setAlignment(alignment);
				builder_.CreateMemCpy(addressAt(begin), alignment, data, alignment, constants.size() * size);
			}
			constants.clear();
		};
		for (uint32_t i = 0; i < count; ++i) {
			const INode& item = *node.getChild(i);
			if (element.getType() == ValueType::Struct) {
				emitStructInto(item, addressAt(i));
				continue;
			}
			llvm::Value* const value = toAbi(emitValue(item), element);
			if (auto* const constant = llvm::dyn_cast<llvm::Constant>(value)) {
				constants.push_back(constant);
				continue;
			}
			writeConstants(i);
			builder_.CreateStore(value, addressAt(i));
		}
		writeConstants(count);
		return slot ? takeObject(slot) : array;
	}

	/// <summary>配列の要素数を読む。</summary>
	llvm::Value* emitArrayLength(llvm::Value* array)
	{
		return builder_.CreateLoad(builder_.getInt64Ty(), fieldAddress(array, arrayLengthOffset));
	}

	/// <summary>配列の要素の領域を返す。添え字が範囲の外の場合は、例外を送出する。</summary>
	/// <param name="node">Index のノード。</param>
	llvm::Value* elementAddress(const INode& node)
	{
		llvm::Value* const array = emitValue(*node.getChild(0));
		llvm::Value* const index = emitValue(*node.getChild(1));
		// 符号なしで比べるので、負の添え字も範囲の外になる
		emitCheck(builder_.CreateICmpULT(index, emitArrayLength(array)), BuiltinException::IndexOutOfRange);
		const uint64_t size = module_.layouts().of(elementOf(withoutParentheses(*node.getChild(0)))).size;
		return builder_.CreatePtrAdd(fieldAddress(array, arrayHeaderSize), builder_.CreateMul(index, builder_.getInt64(size)), "", llvm::GEPNoWrapFlags::inBounds());
	}

	/// <summary>文字列の 1 単位のバイト数を返す。</summary>
	/// <param name="node">型が文字列のノード。</param>
	llvm::ConstantInt* unitSizeOf(const INode& node)
	{
		return builder_.getInt64(stringUnitBits(node.getType()) / 8);
	}

	/// <summary>文字列を作る関数を呼び出す。</summary>
	llvm::Value* emitStringCall(llvm::Function* function, const std::vector<llvm::Value*>& arguments)
	{
		return createCall(function->getFunctionType(), function, arguments);
	}

	/// <summary>文字列の長さを読む。null の場合は 0 になる。</summary>
	llvm::Value* emitStringLength(llvm::Value* text)
	{
		return builder_.CreateCall(module_.stringLength(), { text });
	}

	/// <summary>文字列を作る new() を生成する。</summary>
	llvm::Value* emitNewString(const INode& node)
	{
		const INode& source = *node.getChild(0);
		llvm::Value* const value = emitValue(source);
		if (isString(source.getConvertedType())) return emitStringCall(module_.copyString(), { value, unitSizeOf(node) });
		llvm::Value* const length = node.getChildCount() > 1 ? emitValue(*node.getChild(1)) : nullptr;
		llvm::Value* const address = builder_.CreateIntToPtr(value, builder_.getPtrTy());
		if (!length) return emitStringCall(module_.copyTerminated(stringUnitBits(node.getType())), { address });
		return emitStringCall(module_.copyMemory(), { address, length, unitSizeOf(node) });
	}

	/// <summary>substring を生成する。所有権は、呼び出し元が受け取る。</summary>
	llvm::Value* emitSubstring(const INode& node)
	{
		llvm::Value* const text = emitValue(*node.getChild(0));
		llvm::Value* const start = emitValue(*node.getChild(1));
		llvm::Value* const length = emitValue(*node.getChild(2));
		return emitStringCall(module_.substring(), { text, start, length, unitSizeOf(node) });
	}

	/// <summary>文字列の文字を読む。添え字が範囲の外の場合は、例外を送出する。</summary>
	/// <param name="node">Index のノード。</param>
	llvm::Value* emitStringElement(const INode& node)
	{
		llvm::Value* const text = emitValue(*node.getChild(0));
		llvm::Value* const index = emitValue(*node.getChild(1));
		// 符号なしで比べるので、負の添え字も範囲の外になる
		emitCheck(builder_.CreateICmpULT(index, emitStringLength(text)), BuiltinException::IndexOutOfRange);
		llvm::Type* const type = module_.typeOf(node.getType());
		return builder_.CreateLoad(type, builder_.CreateInBoundsGEP(type, text, { index }));
	}

	/// <summary>new() を生成する。</summary>
	llvm::Value* emitNew(const INode& node)
	{
		if (isString(node.getType())) return emitNewString(node);
		if (node.getType() == ValueType::Array) {
			if (node.getChildCount() == 0) return emitNewArray(node, builder_.getInt64(0));
			llvm::Value* const count = emitValue(*node.getChild(0));
			llvm::Value* const array = emitNewArray(node, count);
			const INode& element = elementOf(node);
			if (element.getType() != ValueType::Class || hasFlag(element, yca::NodeFlagNullable)) return array;
			// 要素の生成の途中で例外が発生した場合に、作りかけの配列を破棄できるようにする
			llvm::AllocaInst* const slot = holdObject(array, ValueType::Array);
			emitNewElements(node, array, count);
			return takeObject(slot);
		}
		const INode& declaration = *node.getTypeDeclaration();
		std::vector<llvm::Value*> arguments;
		std::vector<HeldArgument> held;
		emitArguments(node, 0, signatureOf(node.getDeclaration() ? *node.getDeclaration() : declaration), arguments, &held);
		return emitNewObject(declaration, node.getDeclaration(), arguments, held);
	}

	/// <summary>クラスのオブジェクトのメモリを確保し、コンストラクタを呼び出す。</summary>
	/// <param name="declaration">クラス。</param>
	/// <param name="constructor">コンストラクタ。クラスがコンストラクタを省略している場合は nullptr。</param>
	/// <param name="arguments">コンストラクタの引数。</param>
	/// <param name="held">領域に入れてある引数。メモリを確保できなかった場合は、破棄する。</param>
	llvm::Value* emitNewObject(const INode& declaration, const INode* constructor, std::vector<llvm::Value*> arguments, const std::vector<HeldArgument>& held)
	{
		llvm::Function* const allocate = module_.allocate();
		llvm::Value* const object = createCall(allocate->getFunctionType(), allocate, { builder_.getInt64(module_.layouts().ofObject(declaration).size) });
		for (const HeldArgument& item : held) arguments[item.index] = takeObject(item.slot);
		cleanups_.push_back({ .kind = CleanupKind::Memory, .arguments = { object } });
		emitCallTo(constructor ? *constructor : declaration, object, arguments, nullptr);
		cleanups_.pop_back();
		return object;
	}

	/// <summary>「$x」または「$f()」を生成する。</summary>
	llvm::Value* emitMove(const INode& node)
	{
		const INode& operand = *node.getChild(0);
		if (operand.getKind() == NodeKind::Substring) return emitSubstring(operand);
		return operand.getKind() == NodeKind::Call ? emitCall(operand, nullptr) : takeObject(addressOf(operand));
	}

	// ---- 文 ----

	/// <summary>有効範囲を持つブロックを生成する。</summary>
	/// <returns>ブロックの値。値が無い場合は nullptr。</returns>
	llvm::Value* emitBlock(const INode& block)
	{
		const LocationGuard guard(*this, block);
		beginScope(block);
		const size_t first = cleanups_.size();
		llvm::Value* const value = emitStatements(block);
		setLocation(block.getEndLocation());
		endCleanups(first);
		return value;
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
			emitVariable(node);
			return nullptr;
		case NodeKind::ExpressionStatement:
			emitFullValue(*node.getChild(0));
			return nullptr;
		case NodeKind::While:
			emitLoop(node.getChild(0), nullptr, *node.getChild(1));
			return nullptr;
		case NodeKind::Loop:
			emitPostConditionLoop(node);
			return nullptr;
		case NodeKind::For:
			emitFor(node);
			return nullptr;
		case NodeKind::Break:
			emitCleanups(loops_.back().cleanupCount);
			emitJump(loops_.back().breakTarget);
			return nullptr;
		case NodeKind::Continue:
			emitCleanups(loops_.back().cleanupCount);
			emitJump(loops_.back().continueTarget);
			return nullptr;
		case NodeKind::Return:
			emitReturnStatement(node);
			return nullptr;
		case NodeKind::Throw:
			emitThrow(node);
			return nullptr;
		default:
			return emitFullValue(node);
		}
	}

	/// <summary>変数宣言を生成する。</summary>
	void emitVariable(const INode& node)
	{
		const INode& initializer = *node.getChild(1);
		llvm::AllocaInst* slot = nullptr;
		if (node.getType() == ValueType::Struct) {
			// 初期値の式からは、この変数がまだ見えないので、直接書き込める
			slot = createVariable(node, 0);
			emitInitialValue(initializer, slot, node);
			return;
		}
		llvm::Value* const value = emitFullValue(initializer);
		slot = createVariable(node, 0);
		store(value, slot, node);
		if (hasFlag(node, yca::NodeFlagOwner)) cleanups_.push_back({ .slot = slot, .type = node.getType() });
	}

	/// <summary>return 文を生成する。</summary>
	void emitReturnStatement(const INode& node)
	{
		const INode* const result = node.getChild(0);
		llvm::Value* value = result ? emitFullValue(*result) : nullptr;
		const bool hasFinally = std::any_of(cleanups_.begin(), cleanups_.end(), [](const Cleanup& cleanup) { return cleanup.kind == CleanupKind::Finally; });
		if (value && hasFinally && isOwnable(result->getType()) && givesOwnership(*result)) {
			// finally で例外が発生した場合に、返すはずだったオブジェクトを破棄できるようにする
			llvm::AllocaInst* const slot = createObjectSlot();
			builder_.CreateStore(value, slot);
			emitCleanups(0, slot, result->getConvertedType());
			value = takeObject(slot);
		} else {
			emitCleanups(0);
		}
		if (value) {
			emitReturn(value);
		} else if (exitBlock_) {
			builder_.CreateBr(exitBlock_);
		} else {
			builder_.CreateRetVoid();
		}
		builder_.SetInsertPoint(createBlock("dead"));
	}

	/// <summary>for 文を生成する。</summary>
	void emitFor(const INode& node)
	{
		beginScope(node);
		const size_t first = cleanups_.size();
		const INode* const initializer = node.getChild(0);
		if (initializer) {
			// 式の場合は、値を使わない
			if (initializer->getKind() == NodeKind::Variable) emitStatement(*initializer);
			else emitFullValue(*initializer);
		}
		emitLoop(node.getChild(1), node.getChild(2), *node.getChild(3));
		endCleanups(first);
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
			llvm::Value* const value = emitFullValue(*condition);
			builder_.CreateCondBr(value, bodyBlock, endBlock);
		} else {
			builder_.CreateBr(bodyBlock);
		}
		builder_.SetInsertPoint(bodyBlock);
		loops_.push_back({ endBlock, updateBlock, cleanups_.size() });
		emitBlock(body);
		loops_.pop_back();
		emitBranch(updateBlock);
		if (update) {
			builder_.SetInsertPoint(updateBlock);
			emitFullValue(*update);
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
		loops_.push_back({ endBlock, conditionBlock, cleanups_.size() });
		emitBlock(*node.getChild(0));
		loops_.pop_back();
		emitBranch(conditionBlock);
		if (condition) {
			const LocationGuard guard(*this, *condition);
			builder_.SetInsertPoint(conditionBlock);
			llvm::Value* const value = emitFullValue(*condition);
			builder_.CreateCondBr(value, bodyBlock, endBlock);
		}
		builder_.SetInsertPoint(endBlock);
	}

	/// <summary>if 文または if 式を生成する。</summary>
	/// <returns>if の値。値が無い場合は nullptr。</returns>
	llvm::Value* emitIf(const INode& node)
	{
		const INode* const elseBody = node.getChild(2);
		llvm::Value* const condition = emitFullValue(*node.getChild(0));
		llvm::BasicBlock* const thenBlock = createBlock("if.then");
		llvm::BasicBlock* const elseBlock = elseBody ? createBlock("if.else") : nullptr;
		llvm::BasicBlock* const endBlock = createBlock("if.end");
		// 分岐の途中で抜ける場合も同じ方法で扱えるように、領域を通して値を受け渡す
		llvm::AllocaInst* const slot = node.getType() == ValueType::None ? nullptr : createSlot(node);

		builder_.CreateCondBr(condition, thenBlock, elseBlock ? elseBlock : endBlock);
		const auto emitBody = [&](llvm::BasicBlock* block, const INode& body) {
			builder_.SetInsertPoint(block);
			const size_t first = cleanups_.size();
			llvm::Value* const value = emitStatement(body);
			if (slot && value) store(value, slot, node);
			endCleanups(first);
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
		if (!value) return nullptr;
		if (isClassOrInterface(node.getType())) return convertObject(value, *node.getTypeDeclaration(), *node.getConvertedTypeDeclaration(), hasFlag(node, yca::NodeFlagNullable));
		return convert(value, node.getType(), node.getConvertedType());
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
			if (const INode* const property = accessorOf(node)) {
				emitMemberCall(*property, MemberFunction::Getter, hasFlag(*property, yca::NodeFlagStatic) ? nullptr : objectOf(node), {}, destination);
			} else {
				store(addressOf(node), destination, node);
			}
			break;
		case NodeKind::Index:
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

	/// <summary>変数・プロパティ・配列の要素、またはそれらのフィールドの領域を返す。それらから始まらない式の場合は、式の値を置いた領域の中を返す。</summary>
	llvm::Value* addressOf(const INode& target)
	{
		uint64_t offset = 0;
		const INode* node = &withoutParentheses(target);
		while (node->getKind() == NodeKind::Member && node->getDeclaration()->getKind() == NodeKind::Field) {
			const INode& structure = withoutParentheses(*node->getChild(0));
			offset += module_.layouts().offsetOf(*structure.getTypeDeclaration(), *node->getDeclaration());
			node = &structure;
		}
		if (node->getKind() == NodeKind::Index) return fieldAddress(elementAddress(*node), offset);
		const bool isNamed = node->getKind() == NodeKind::Name || node->getKind() == NodeKind::Member;
		if (!isNamed || accessorOf(*node)) return fieldAddress(emitValue(*node), offset);
		return fieldAddress(isProperty(*node->getDeclaration()) ? propertyAddress(*node) : slotOf(*node), offset);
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
		case NodeKind::ExternFunction:
			address = builder_.CreateLoad(builder_.getPtrTy(), module_.importAddressOf(declaration));
			break;
		default:
			// 外部のコードへ例外を出さないように、中継の関数を通す
			address = module_.program().usesExceptions() ? module_.externalOf(declaration) : module_.functionOf(declaration);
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
		case NodeKind::CharacterLiteral:
			return llvm::ConstantInt::get(type, node.getIntegerValue());
		case NodeKind::Name:
		case NodeKind::Member:
			// 宣言が無いのは、配列と文字列の length と handle だけ
			if (!node.getDeclaration()) {
				llvm::Value* const array = emitValue(*node.getChild(0));
				if (isString(node.getChild(0)->getType())) return node.getType() == ValueType::Handle ? builder_.CreatePtrToInt(array, type) : emitStringLength(array);
				return node.getType() == ValueType::Handle ? builder_.CreatePtrToInt(fieldAddress(array, arrayHeaderSize), type) : emitArrayLength(array);
			}
			if (node.getDeclaration()->getKind() == NodeKind::EnumMember) {
				return llvm::ConstantInt::get(type, node.getDeclaration()->getIntegerValue());
			}
			return readPlace(placeOf(node), node);
		case NodeKind::Index:
			if (isString(node.getChild(0)->getType())) return emitStringElement(node);
			return readPlace(placeOf(node), node);
		case NodeKind::ArrayLiteral:
			return emitArrayLiteral(node);
		case NodeKind::This:
			return this_;
		case NodeKind::New:
			return emitNew(node);
		case NodeKind::Move:
			return emitMove(node);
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
		case NodeKind::Swap:
			emitSwap(node);
			return nullptr;
		case NodeKind::NullLiteral:
			return llvm::Constant::getNullValue(type);
		case NodeKind::NullTest: {
			llvm::Value* const value = emitValue(*node.getChild(0));
			return textOf(node) == "is null" ? builder_.CreateIsNull(value) : builder_.CreateIsNotNull(value);
		}
		case NodeKind::Call: {
			llvm::Value* const value = emitCall(node, nullptr);
			// $ の無い呼び出しで返されたオブジェクトと文字列は、式全体の評価が終わった後に破棄する
			if (isOwnable(node.getType()) && hasFlag(*withoutParentheses(*node.getChild(0)).getDeclaration(), yca::NodeFlagOwner)) holdObject(value, node.getType());
			return value;
		}
		case NodeKind::Substring: {
			llvm::Value* const value = emitSubstring(node);
			holdObject(value, node.getType());
			return value;
		}
		case NodeKind::ComOperation:
			return emitComOperation(node);
		case NodeKind::Cast:
			if (isClassOrInterface(node.getType())) {
				const INode& operand = *node.getChild(1);
				return convertObject(emitValue(operand), *operand.getConvertedTypeDeclaration(), *node.getTypeDeclaration(), hasFlag(operand, yca::NodeFlagNullable));
			}
			return convert(emitValue(*node.getChild(1)), node.getChild(1)->getConvertedType(), node.getType());
		case NodeKind::IfStatement:
		case NodeKind::IfExpression:
			return emitIf(node);
		case NodeKind::Try:
			return emitTry(node);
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

	/// <summary>浮動小数を整数に変換する。範囲に収まらない場合と NaN の場合は例外を送出する。</summary>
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
		emitCheck(builder_.CreateAnd(isAbove, isBelow), BuiltinException::Overflow);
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
		const Place place = placeOf(target);
		llvm::Value* const before = readPlace(place, target);
		llvm::Value* const one = llvm::ConstantInt::get(before->getType(), 1);
		llvm::Value* const after = textOf(node) == "++" ? builder_.CreateAdd(before, one) : builder_.CreateSub(before, one);
		writePlace(place, after, target);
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
			// 連結した文字列を受け取る先が無い場合は、式全体の評価が終わった後に破棄する
			if (isString(operation.getType()) && !hasFlag(operation, yca::NodeFlagOwner)) holdObject(value, operation.getType());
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
		if (op == "+" && isString(type)) return emitStringCall(module_.concatStrings(), { left, right, builder_.getInt64(stringUnitBits(type) / 8) });
		if (op == "+") return isFloating(type) ? builder_.CreateFAdd(left, right) : builder_.CreateAdd(left, right);
		if (op == "-") return isFloating(type) ? builder_.CreateFSub(left, right) : builder_.CreateSub(left, right);
		if (op == "*") return isFloating(type) ? builder_.CreateFMul(left, right) : builder_.CreateMul(left, right);
		if (op == "/") return isFloating(type) ? builder_.CreateFDiv(left, right) : emitIntegerDivision(left, right, isSigned(type));
		if (op == "%") return emitRemainder(left, right, isSigned(type));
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

	/// <summary>整数の除算を生成する。ゼロ除算と、符号付き整数の最小値 / -1 では例外を送出する。</summary>
	llvm::Value* emitIntegerDivision(llvm::Value* left, llvm::Value* right, bool isSignedDivision)
	{
		llvm::Type* const type = left->getType();
		emitCheck(builder_.CreateICmpNE(right, llvm::ConstantInt::get(type, 0)), BuiltinException::DivideByZero);
		if (isSignedDivision) {
			llvm::Value* const isMinimum = builder_.CreateICmpEQ(left,
				llvm::ConstantInt::get(type, llvm::APInt::getSignedMinValue(type->getIntegerBitWidth())));
			llvm::Value* const isMinusOne = builder_.CreateICmpEQ(right, llvm::ConstantInt::getAllOnesValue(type));
			emitCheck(builder_.CreateNot(builder_.CreateAnd(isMinimum, isMinusOne)), BuiltinException::Overflow);
		}
		return isSignedDivision ? builder_.CreateSDiv(left, right) : builder_.CreateUDiv(left, right);
	}

	/// <summary>整数の剰余を生成する。右側が 0 の場合は例外を送出する。符号付き整数の最小値 % -1 は 0 になる。</summary>
	llvm::Value* emitRemainder(llvm::Value* left, llvm::Value* right, bool isSignedRemainder)
	{
		llvm::Type* const type = left->getType();
		emitCheck(builder_.CreateICmpNE(right, llvm::ConstantInt::get(type, 0)), BuiltinException::DivideByZero);
		if (!isSignedRemainder) return builder_.CreateURem(left, right);
		// srem は最小値 % -1 の結果が不定になる。-1 で割った余りは必ず 0 なので、1 で割った余りに置き換える
		llvm::Value* const isMinusOne = builder_.CreateICmpEQ(right, llvm::ConstantInt::getAllOnesValue(type));
		return builder_.CreateSRem(left, builder_.CreateSelect(isMinusOne, llvm::ConstantInt::get(type, 1), right));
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
		const Place place = placeOf(*node.getChild(0));
		llvm::Value* value = nullptr;
		if (op == "=") {
			value = emitValue(right);
		} else {
			// 左側の値を読んでから、右側を評価する
			value = emitOperation(op.substr(0, op.size() - 1), readPlace(place, node), node.getType(), right);
		}
		writePlace(place, value, *node.getChild(0));
		return value;
	}

	/// <summary>所有者どうしのオブジェクトの交換を生成する。</summary>
	void emitSwap(const INode& node)
	{
		llvm::Value* const left = placeOf(*node.getChild(0)).address;
		llvm::Value* const right = placeOf(*node.getChild(1)).address;
		llvm::Value* const object = builder_.CreateLoad(builder_.getPtrTy(), left);
		builder_.CreateStore(builder_.CreateLoad(builder_.getPtrTy(), right), left);
		builder_.CreateStore(object, right);
	}

	/// <summary>関数呼び出しを生成する。</summary>
	/// <param name="destination">構造体の戻り値を書き込む領域。戻り値が構造体でない場合は nullptr。</param>
	/// <returns>戻り値。値を返さない場合と、構造体を返す場合は nullptr。</returns>
	llvm::Value* emitCall(const INode& node, llvm::Value* destination)
	{
		const INode& callee = withoutParentheses(*node.getChild(0));
		if (callee.getType() == ValueType::NamedFunctionPointer) return emitPointerCall(node, callee, destination);
		const INode& function = *callee.getDeclaration();
		const Signature signature = signatureOf(function);
		llvm::Value* const object = signature.hasThis ? objectOf(callee) : nullptr;
		std::vector<llvm::Value*> arguments;
		emitArguments(node, 1, signature, arguments);
		return object ? emitMemberCall(function, MemberFunction::Method, object, arguments, destination) : emitCallTo(function, nullptr, arguments, destination);
	}

	/// <summary>関数ポインタを通した呼び出しを生成する。</summary>
	/// <param name="node">Call のノード。</param>
	/// <param name="callee">呼び出す式。型は、null を許さない関数ポインタ型。</param>
	/// <param name="destination">構造体の戻り値を書き込む領域。戻り値が構造体でない場合は nullptr。</param>
	/// <returns>戻り値。値を返さない場合と、構造体を返す場合は nullptr。</returns>
	llvm::Value* emitPointerCall(const INode& node, const INode& callee, llvm::Value* destination)
	{
		const Signature signature = signatureOf(*callee.getTypeDeclaration());
		llvm::Value* const address = builder_.CreateIntToPtr(emitValue(callee), builder_.getPtrTy());
		std::vector<llvm::Value*> arguments;
		emitArguments(node, 1, signature, arguments);
		// addressof で得たアドレスは、例外を外に出さない中継の関数を指す
		return emitInvoke(signature, address, nullptr, arguments, destination, false);
	}

	/// <summary>呼び出しの引数を、左から順に評価する。</summary>
	/// <param name="node">引数を子ノードに持つノード。</param>
	/// <param name="first">最初の引数の、子ノードの番号。</param>
	/// <param name="signature">呼び出す関数の引数と戻り値。</param>
	/// <param name="arguments">評価した引数を加える先。</param>
	/// <param name="remaining">所有者の引数を、すべて領域に入れたままにする場合に、その領域を加える先。呼び出す側が、呼び出しの直前に取り出す。</param>
	void emitArguments(const INode& node, uint32_t first, const Signature& signature, std::vector<llvm::Value*>& arguments, std::vector<HeldArgument>* remaining = nullptr)
	{
		// この番号より前の引数の後では、式の途中で抜けることがある
		uint32_t leaveEnd = node.getChildCount();
		while (leaveEnd > first && !canLeave(*node.getChild(leaveEnd - 1))) --leaveEnd;

		std::vector<HeldArgument> held;
		for (uint32_t i = first; i < node.getChildCount(); ++i) {
			const INode& argument = *node.getChild(i);
			llvm::Value* const value = emitValue(argument);
			if (hasFlag(*signature.parameters[i - first], yca::NodeFlagOwner) && (remaining || i + 1 < leaveEnd)) {
				held.push_back({ arguments.size(), holdObject(value, argument.getConvertedType()) });
			}
			arguments.push_back(toAbi(value, argument));
		}
		if (remaining) {
			*remaining = std::move(held);
			return;
		}
		for (const HeldArgument& item : held) arguments[item.index] = takeObject(item.slot);
	}

	/// <summary>関数を呼び出す。</summary>
	/// <param name="function">関数を表す宣言（signatureOf を参照）。</param>
	/// <param name="object">this として渡すオブジェクト。無い場合は nullptr。</param>
	/// <param name="values">this を除く引数。</param>
	/// <param name="destination">構造体の戻り値を書き込む領域。戻り値が構造体でない場合は nullptr。</param>
	/// <returns>戻り値。値を返さない場合と、構造体を返す場合は nullptr。</returns>
	llvm::Value* emitCallTo(const INode& function, llvm::Value* object, const std::vector<llvm::Value*>& values, llvm::Value* destination)
	{
		// 外部関数からは、y-lang の例外が伝わらない
		return emitInvoke(signatureOf(function), calleeOf(function), object, values, destination, function.getKind() != NodeKind::ExternFunction);
	}

	/// <summary>直接呼び出す関数のアドレスを返す。</summary>
	/// <param name="function">関数を表す宣言（signatureOf を参照）。</param>
	llvm::Value* calleeOf(const INode& function)
	{
		if (!isImported(function)) return module_.functionOf(function);
		return builder_.CreateLoad(builder_.getPtrTy(), module_.importAddressOf(function));
	}

	/// <summary>アドレスの分かっている関数を呼び出す。</summary>
	/// <param name="signature">関数の引数と戻り値。</param>
	/// <param name="callee">関数のアドレス。</param>
	/// <param name="object">this として渡すオブジェクト。無い場合は nullptr。</param>
	/// <param name="values">this を除く引数。</param>
	/// <param name="destination">構造体の戻り値を書き込む領域。戻り値が構造体でない場合は nullptr。</param>
	/// <param name="canThrow">例外が発生することがあるかどうか。</param>
	/// <returns>戻り値。値を返さない場合と、構造体を返す場合は nullptr。</returns>
	llvm::Value* emitInvoke(const Signature& signature, llvm::Value* callee, llvm::Value* object, const std::vector<llvm::Value*>& values, llvm::Value* destination, bool canThrow = true)
	{
		const bool isIndirect = module_.returnsIndirectly(signature);
		std::vector<llvm::Value*> arguments;
		if (signature.hasThis) arguments.push_back(object);
		if (isIndirect) arguments.push_back(destination);
		arguments.insert(arguments.end(), values.begin(), values.end());

		llvm::FunctionType* const type = module_.functionTypeOf(signature);
		llvm::CallBase* const call = createCall(type, callee, arguments, canThrow ? unwindTarget(cleanups_.size()) : nullptr);
		if (isIndirect) call->addParamAttr(signature.hasThis ? 1 : 0, module_.returnAreaAttribute(signature));
		if (type->getReturnType()->isVoidTy()) return nullptr;
		if (signature.result->getType() == ValueType::Struct) {
			storeAbi(call, destination, *signature.result);
			return nullptr;
		}
		return signature.result->getType() == ValueType::Bool ? builder_.CreateICmpNE(call, builder_.getInt8(0)) : call;
	}

	ModuleGenerator& module_;
	Signature signature_;
	DebugInfo* debug_;
	const INode* owner_;
	llvm::DIScope* scope_ = nullptr;
	llvm::Function* function_;
	llvm::BasicBlock* entry_;
	llvm::IRBuilder<> builder_;
	std::unordered_map<const INode*, llvm::Value*> variables_; // 変数・引数・Catch の領域。finally の中では、外側の変数のアドレス
	std::vector<LoopTargets> loops_;
	std::vector<Cleanup> cleanups_; // 外側の有効範囲が先頭
	std::vector<llvm::Value*> exceptionSlots_; // catch のある try ごとの、例外オブジェクトの領域
	llvm::Value* funclet_ = nullptr; // 生成中の、例外の処理。それ以外は nullptr
	llvm::AllocaInst* guard_ = nullptr; // 常に 0 が入る領域（emitFinallyInPad を参照）
	llvm::AllocaInst* hasBase_ = nullptr; // 基底クラスのコンストラクタが終わったかどうか。破棄するものが無い場合は nullptr
	uint32_t filterCount_ = 0;
	uint32_t finallyCount_ = 0;
	llvm::Value* this_ = nullptr;
	llvm::Value* returnArea_ = nullptr; // 戻り値を書き込む領域。直接返す場合は nullptr
	llvm::BasicBlock* exitBlock_ = nullptr; // return の移動先。関数から戻る場合は nullptr
	bool isConstruction_ = false; // コンストラクタまたは $$drop かどうか
	std::string_view constantName_; // 初期値を計算している静的プロパティの名前。それ以外は空
};

/// <summary>クラス 1 つのメソッドなどと、型の情報を生成する。</summary>
class ClassGenerator {
public:
	/// <summary>対象のクラスを指定して作る。</summary>
	/// <param name="debug">デバッグ情報。付けない場合は nullptr。</param>
	ClassGenerator(ModuleGenerator& module, const INode& node, DebugInfo* debug)
		: module_(module), node_(node), debug_(debug), name_(module.classSymbolOf(node, "."))
	{
	}

	/// <summary>生成する。</summary>
	void run()
	{
		const INode* destructor = nullptr;
		bool hasConstructor = false;
		for (uint32_t i = 1; i < node_.getChildCount(); ++i) {
			if (node_.getChild(i)->getKind() == NodeKind::Destructor) destructor = node_.getChild(i);
		}
		generateTables();
		generateDestruction(destructor);
		for (const InheritedImplementation& item : module_.program().inheritedImplementationsOf(node_)) generateInherited(item);
		for (uint32_t i = 1; i < node_.getChildCount(); ++i) {
			const INode& member = *node_.getChild(i);
			switch (member.getKind()) {
			case NodeKind::Constructor:
				hasConstructor = true;
				generateConstructor(member, member.getAccess());
				break;
			case NodeKind::Method:
			case NodeKind::ClassFunction:
				generateFunction(member, member, textOf(member), *member.getChild(2), module_.program().isImplementation(member));
				break;
			case NodeKind::Property:
				generateProperty(member);
				break;
			default:
				break;
			}
		}
		if (!hasConstructor) generateConstructor(node_, yca::Access::Public);
	}

	/// <summary>標準ライブラリの、関数だけを持つクラスのうち、使う関数と静的プロパティだけを生成する。</summary>
	void runUsed()
	{
		for (uint32_t i = 1; i < node_.getChildCount(); ++i) {
			const INode& member = *node_.getChild(i);
			if (!module_.program().usesLibrary(member)) continue;
			if (isProperty(member)) generateProperty(member);
			if (member.getKind() == NodeKind::ClassFunction) generateFunction(member, member, textOf(member), *member.getChild(2), false);
		}
	}

private:
	/// <summary>別のコンパイル単位から参照できるメンバーかどうかを返す。</summary>
	bool isExposed(yca::Access access) const
	{
		// 組み込みクラスと標準ライブラリの実体は、EXE と DLL のそれぞれが持つ
		const Program& program = module_.program();
		return node_.getAccess() == yca::Access::Public && isVisibleOutside(access) && program.builtinIdentifierOf(node_) == 0 && !program.isLibraryClass(node_);
	}

	/// <summary>クラスと基底クラスが実装した、すべてのインタフェースの表を生成する。</summary>
	void generateTables()
	{
		Layouts& layouts = module_.layouts();
		llvm::Type* const int64 = llvm::Type::getInt64Ty(module_.context());
		llvm::PointerType* const pointer = llvm::PointerType::getUnqual(module_.context());
		for (const INode* current = &node_; current; current = baseClassOf(*current)) {
			for (const INode* target : newInterfacesOf(*current)) {
				const uint64_t offset = layouts.interfaceOffset(node_, *target);
				std::vector<llvm::Constant*> items{ llvm::ConstantInt::get(int64, offset) };
				for (const INode* base : interfacesOf(*target)) items.push_back(llvm::ConstantInt::get(int64, layouts.interfaceOffset(node_, *base) - offset));
				for (const TableFunction& function : module_.program().tableOf(node_, *target)) items.push_back(tableFunctionOf(function, pointer));
				llvm::Constant* const data = llvm::ConstantStruct::getAnon(items);
				auto* const table = new llvm::GlobalVariable(module_.module(), data->getType(), true, llvm::GlobalValue::InternalLinkage, data,
					module_.tableNameOf(node_, *target));
				table->setAlignment(llvm::Align(8));
			}
		}
	}

	/// <summary>インタフェースの表に入れる、関数のアドレスを返す。</summary>
	llvm::Constant* tableFunctionOf(const TableFunction& function, llvm::PointerType* pointer) const
	{
		if (!function.member) return llvm::ConstantPointerNull::get(pointer);
		// 別の DLL の関数の場合は、インポートライブラリにある中継の関数になる。呼び出す側が型を決めるので、宣言の型は使わない
		return module_.functionOf(function.symbol, function.isImported ? Signature{} : signatureOf(*function.member, function.kind));
	}

	/// <summary>インタフェースの表に入れる関数の、公開するかどうかを決める。別の DLL の派生クラスが使うので、アクセス修飾子によらない。</summary>
	llvm::Function* implementationFunction(const INode& member, MemberFunction kind)
	{
		llvm::Function* const function = module_.functionOf(module_.program().functionNameOf(node_, member, kind), signatureOf(member, kind));
		module_.setVisibility(*function, isExposed(yca::Access::Public));
		return function;
	}

	/// <summary>基底クラスから継承したメンバーを使う関数を、このクラスの実装として生成する。</summary>
	void generateInherited(const InheritedImplementation& item)
	{
		const INode& member = *item.member;
		if (isStoredProperty(member)) {
			generatePropertyAccess(member, item.hasSetter);
			return;
		}
		const auto generate = [&](MemberFunction kind, const INode& target) {
			FunctionGenerator(module_, implementationFunction(member, kind), signatureOf(member, kind), nullptr, &node_).generateForward(target);
		};
		generate(isProperty(member) ? MemberFunction::Getter : MemberFunction::Method, member);
		if (item.hasSetter) generate(MemberFunction::Setter, *member.getChild(3));
	}

	/// <summary>値を保持するプロパティを読み書きする関数を生成する。</summary>
	void generatePropertyAccess(const INode& property, bool hasSetter)
	{
		FunctionGenerator(module_, implementationFunction(property, MemberFunction::Getter), signatureOf(property, MemberFunction::Getter), nullptr, &node_)
			.generatePropertyAccess(property, false);
		if (!hasSetter) return;
		FunctionGenerator(module_, implementationFunction(property, MemberFunction::Setter), signatureOf(property, MemberFunction::Setter), nullptr, &node_)
			.generatePropertyAccess(property, true);
	}

	/// <summary>破棄する関数と、型の情報を生成する。</summary>
	void generateDestruction(const INode* destructor)
	{
		llvm::Function* const drop = module_.pointerFunction(module_.classSymbolOf(node_, "$$drop"));
		module_.setVisibility(*drop, isExposed(yca::Access::Public));
		llvm::Function* const destroy = module_.pointerFunction(module_.classSymbolOf(node_, "$$destroy"));
		destroy->setLinkage(llvm::GlobalValue::InternalLinkage);
		llvm::IRBuilder<> builder(llvm::BasicBlock::Create(module_.context(), "entry", destroy));
		builder.CreateCall(drop, { destroy->getArg(0) });
		builder.CreateCall(module_.safePointerFunction(freeName), { destroy->getArg(0) });
		builder.CreateRetVoid();

		llvm::GlobalVariable* baseAddress = nullptr;
		if (const INode* const base = baseClassOf(node_); base && base->getKind() == NodeKind::ReferenceClass) {
			// 別の DLL のアドレスは、起動時に Windows が書き込む
			baseAddress = module_.importedClassType(*base);
		} else if (base) {
			baseAddress = new llvm::GlobalVariable(module_.module(), llvm::PointerType::getUnqual(module_.context()), true, llvm::GlobalValue::InternalLinkage,
				module_.classType(*base), module_.classSymbolOf(node_, "$$base"));
		}
		llvm::GlobalVariable* const type = module_.classType(node_);
		module_.defineType(*type, destroy, baseAddress, module_.program().builtinIdentifierOf(node_));
		module_.setVisibility(*type, isExposed(yca::Access::Public));

		FunctionGenerator(module_, drop, { true, {}, nullptr }, debug_, &node_).generateDrop(destructor, name_ + "~" + std::string(textOf(node_)));
	}

	/// <summary>コンストラクタを生成する。</summary>
	/// <param name="node">Constructor。省略されている場合は Class。</param>
	void generateConstructor(const INode& node, yca::Access access)
	{
		llvm::Function* const function = module_.functionOf(node);
		module_.setVisibility(*function, isExposed(access));
		FunctionGenerator(module_, function, signatureOf(node), debug_, &node_).generateConstructor(node, name_ + std::string(textOf(node_)));
	}

	/// <summary>メソッド・関数・アクセサを生成する。</summary>
	/// <param name="function">関数を表す宣言（signatureOf を参照）。</param>
	/// <param name="node">デバッグ情報の行に使うノード。</param>
	/// <param name="name">デバッグ情報に使う、クラスの中での名前。</param>
	/// <param name="block">本体。</param>
	/// <param name="isImplementation">インタフェースを実装したメンバーの関数かどうか。別の DLL の派生クラスが使うので、アクセス修飾子によらずに公開する。</param>
	void generateFunction(const INode& function, const INode& node, std::string_view name, const INode& block, bool isImplementation)
	{
		llvm::Function* const result = module_.functionOf(function);
		module_.setVisibility(*result, isExposed(isImplementation ? yca::Access::Public : function.getAccess()));
		FunctionGenerator(module_, result, signatureOf(function), debug_, &node_).generate(node, name_ + std::string(name), block);
	}

	/// <summary>プロパティのアクセサと、静的プロパティの変数を生成する。</summary>
	void generateProperty(const INode& property)
	{
		const std::string name(textOf(property));
		const bool isImplementation = module_.program().isImplementation(property);
		if (hasFlag(property, yca::NodeFlagAccessor)) {
			generateFunction(property, *property.getChild(2), "get." + name, *property.getChild(2), isImplementation);
			if (const INode* const setter = property.getChild(3)) generateFunction(*setter, *setter, "set." + name, *setter->getChild(1), isImplementation);
			return;
		}
		if (isImplementation) generatePropertyAccess(property, isSettable(property));
		if (!hasFlag(property, yca::NodeFlagStatic)) return;
		llvm::GlobalVariable* const variable = module_.staticPropertyOf(property);
		llvm::Function* const scratch = module_.createFunction("$yc.constant", llvm::FunctionType::get(llvm::Type::getVoidTy(module_.context()), false));
		variable->setInitializer(FunctionGenerator(module_, scratch, {}, nullptr, &node_).evaluate(property));
		scratch->eraseFromParent();
		variable->setAlignment(llvm::Align(module_.layouts().of(property).alignment));
		variable->setConstant(hasFlag(property, yca::NodeFlagReadonly));
		module_.setVisibility(*variable, isExposed(property.getAccess()));
		if (debug_) debug_->addStaticProperty(property, name_ + name, *variable);
	}

	ModuleGenerator& module_;
	const INode& node_;
	DebugInfo* debug_;
	std::string name_; // デバッグ情報に使う「パッケージ名.クラス名.」
};

/// <summary>kernel32.dll の関数を呼び出す。</summary>
llvm::Value* callSystem(llvm::Module& module, llvm::IRBuilder<>& builder, std::string_view function, llvm::Type* returnType, const std::vector<llvm::Value*>& arguments)
{
	const std::string name = "__imp_" + Program::importSymbol("kernel32.dll", function);
	llvm::GlobalVariable* address = module.getNamedGlobal(name);
	if (!address) {
		address = new llvm::GlobalVariable(module, builder.getPtrTy(), true, llvm::GlobalValue::ExternalLinkage, nullptr, name);
	}
	std::vector<llvm::Type*> types;
	for (const llvm::Value* argument : arguments) types.push_back(argument->getType());
	return builder.CreateCall(llvm::FunctionType::get(returnType, types, false), builder.CreateLoad(builder.getPtrTy(), address), arguments);
}

/// <summary>EXE の開始位置の関数を作る。entrypoint を呼び、戻り値を終了コードにする。</summary>
void generateStart(llvm::Module& module, const ModuleGenerator& generator, const INode& entrypoint)
{
	llvm::LLVMContext& context = module.getContext();
	llvm::Function* const start = generator.createFunction("$yc.start", llvm::FunctionType::get(llvm::Type::getVoidTy(context), false));
	llvm::IRBuilder<> builder(llvm::BasicBlock::Create(context, "entry", start));
	llvm::Function* const function = generator.functionOf(entrypoint);
	llvm::Value* result = nullptr;
	if (generator.program().usesExceptions()) {
		// 境界が無いと、Windows がスレッドの開始処理で例外を受け取り、finally と破棄を実行してしまう
		result = generator.createGuardedCall(builder, function->getFunctionType(), function, {});
	} else {
		result = builder.CreateCall(function);
	}
	callSystem(module, builder, "ExitProcess", builder.getVoidTy(), { result });
	builder.CreateUnreachable();
}

/// <summary>オブジェクトのメモリを確保・解放する関数と、オブジェクトを破棄する関数を作る。</summary>
void generateObjectFunctions(llvm::Module& module, const ModuleGenerator& generator)
{
	constexpr uint32_t zeroMemory = 8; // HEAP_ZERO_MEMORY
	const auto begin = [&](llvm::Function* function) {
		generator.setVisibility(*function, false);
		return llvm::BasicBlock::Create(generator.context(), "entry", function);
	};

	llvm::Function* const allocate = generator.allocate();
	llvm::IRBuilder<> builder(begin(allocate));
	llvm::Value* const memory = callSystem(module, builder, "HeapAlloc", builder.getPtrTy(),
		{ callSystem(module, builder, "GetProcessHeap", builder.getPtrTy(), {}), builder.getInt32(zeroMemory), allocate->getArg(0) });
	llvm::BasicBlock* const failure = llvm::BasicBlock::Create(generator.context(), "failure", allocate);
	llvm::BasicBlock* const success = llvm::BasicBlock::Create(generator.context(), "ok", allocate);
	builder.CreateCondBr(builder.CreateIsNull(memory), failure, success);
	builder.SetInsertPoint(failure);
	builder.CreateCall(generator.throwBuiltin(BuiltinException::OutOfMemory));
	builder.CreateUnreachable();
	builder.SetInsertPoint(success);
	builder.CreateRet(memory);

	llvm::Function* const free = generator.safePointerFunction(freeName);
	builder.SetInsertPoint(begin(free));
	callSystem(module, builder, "HeapFree", builder.getInt32Ty(),
		{ callSystem(module, builder, "GetProcessHeap", builder.getPtrTy(), {}), builder.getInt32(0), free->getArg(0) });
	builder.CreateRetVoid();

	// オブジェクトの先頭の「型の情報」から、実際のクラスの破棄する関数を読んで呼び出す
	llvm::Function* const destroy = generator.safePointerFunction(destroyName);
	builder.SetInsertPoint(begin(destroy));
	llvm::Value* const object = destroy->getArg(0);
	llvm::BasicBlock* const owned = llvm::BasicBlock::Create(generator.context(), "owned", destroy);
	llvm::BasicBlock* const end = llvm::BasicBlock::Create(generator.context(), "end", destroy);
	builder.CreateCondBr(builder.CreateIsNull(object), end, owned);
	builder.SetInsertPoint(owned);
	llvm::Value* const type = builder.CreateLoad(builder.getPtrTy(), object);
	generator.createGuardedCall(builder, destroy->getFunctionType(), builder.CreateLoad(builder.getPtrTy(), type), { object });
	builder.CreateBr(end);
	builder.SetInsertPoint(end);
	builder.CreateRetVoid();

	llvm::Function* const dropPart = generator.dropPart();
	builder.SetInsertPoint(begin(dropPart));
	generator.createGuardedCall(builder, destroy->getFunctionType(), dropPart->getArg(1), { dropPart->getArg(0) });
	builder.CreateRetVoid();

	// インタフェース型の値の場合は、表にある「先頭までの距離」を引いて、オブジェクトの先頭を求める
	llvm::Function* const destroyInterface = generator.safePointerFunction(destroyInterfaceName);
	builder.SetInsertPoint(begin(destroyInterface));
	llvm::Value* const value = destroyInterface->getArg(0);
	llvm::BasicBlock* const ownedInterface = llvm::BasicBlock::Create(generator.context(), "owned", destroyInterface);
	llvm::BasicBlock* const endInterface = llvm::BasicBlock::Create(generator.context(), "end", destroyInterface);
	builder.CreateCondBr(builder.CreateIsNull(value), endInterface, ownedInterface);
	builder.SetInsertPoint(ownedInterface);
	llvm::Value* const distance = builder.CreateLoad(builder.getInt64Ty(), builder.CreateLoad(builder.getPtrTy(), value));
	builder.CreateCall(destroy, { builder.CreatePtrAdd(value, builder.CreateNeg(distance)) });
	builder.CreateBr(endInterface);
	builder.SetInsertPoint(endInterface);
	builder.CreateRetVoid();

	// COM インタフェースポインタの場合は、IUnknown の Release を呼び出す。メモリは、COM オブジェクトが管理する
	llvm::Function* const releaseCom = generator.safePointerFunction(releaseComName);
	builder.SetInsertPoint(begin(releaseCom));
	llvm::Value* const reference = releaseCom->getArg(0);
	llvm::BasicBlock* const ownedReference = llvm::BasicBlock::Create(generator.context(), "owned", releaseCom);
	llvm::BasicBlock* const endReference = llvm::BasicBlock::Create(generator.context(), "end", releaseCom);
	builder.CreateCondBr(builder.CreateIsNull(reference), endReference, ownedReference);
	builder.SetInsertPoint(ownedReference);
	llvm::Value* const table = builder.CreateLoad(builder.getPtrTy(), reference);
	llvm::Value* const release = builder.CreateLoad(builder.getPtrTy(), builder.CreatePtrAdd(table, builder.getInt64(uint64_t{ comReleaseSlot } * 8)));
	builder.CreateCall(llvm::FunctionType::get(builder.getInt32Ty(), { builder.getPtrTy() }, false), release, { reference });
	builder.CreateBr(endReference);
	builder.SetInsertPoint(endReference);
	builder.CreateRetVoid();
}

/// <summary>例外を送出する関数と、捕捉するかどうかを判定する関数を作る。</summary>
void generateExceptionFunctions(llvm::Module& module, const ModuleGenerator& generator)
{
	const auto createBlock = [&](const char* name, llvm::Function* function) { return llvm::BasicBlock::Create(generator.context(), name, function); };
	const auto begin = [&](llvm::Function* function) {
		generator.setVisibility(*function, false);
		return createBlock("entry", function);
	};

	// 例外が境界に届いた場合に、EXCEPTION_POINTERS の内容を渡して、その場でプロセスを終了する
	llvm::Function* const terminate = generator.terminate();
	llvm::IRBuilder<> builder(begin(terminate));
	const auto field = [&](llvm::Value* address, uint64_t offset, llvm::Type* type) { return builder.CreateLoad(type, builder.CreatePtrAdd(address, builder.getInt64(offset))); };
	const auto failFast = [&](llvm::Value* record, llvm::Value* registers) {
		callSystem(module, builder, "RaiseFailFastException", builder.getVoidTy(), { record, registers, builder.getInt32(0) });
	};
	failFast(field(terminate->getArg(0), 0, builder.getPtrTy()), field(terminate->getArg(0), 8, builder.getPtrTy()));
	builder.CreateRet(builder.getInt32(1));

	llvm::Function* const throwObject = generator.throwObject();
	builder.SetInsertPoint(begin(throwObject));
	llvm::AllocaInst* const argument = builder.CreateAlloca(builder.getPtrTy());
	builder.CreateStore(throwObject->getArg(0), argument);
	constexpr uint32_t noncontinuable = 1; // EXCEPTION_NONCONTINUABLE
	callSystem(module, builder, "RaiseException", builder.getVoidTy(), { builder.getInt32(exceptionCode), builder.getInt32(noncontinuable), builder.getInt32(1), argument });
	builder.CreateUnreachable();

	for (const BuiltinException kind : { BuiltinException::Argument, BuiltinException::IndexOutOfRange, BuiltinException::DivideByZero, BuiltinException::Overflow, BuiltinException::OutOfMemory }) {
		llvm::Function* const function = generator.throwBuiltin(kind);
		builder.SetInsertPoint(begin(function));
		const INode& declaration = generator.program().builtinClassOf(kind);
		llvm::Value* const size = builder.getInt64(generator.layouts().ofObject(declaration).size);
		llvm::Value* object = nullptr;
		if (kind == BuiltinException::OutOfMemory) {
			// $yc.allocate を使うと、もう一度ここに来る。確保できない場合は、その場で終了する
			constexpr uint32_t zeroMemory = 8; // HEAP_ZERO_MEMORY
			object = callSystem(module, builder, "HeapAlloc", builder.getPtrTy(),
				{ callSystem(module, builder, "GetProcessHeap", builder.getPtrTy(), {}), builder.getInt32(zeroMemory), size });
			llvm::BasicBlock* const failure = createBlock("failure", function);
			llvm::BasicBlock* const success = createBlock("ok", function);
			builder.CreateCondBr(builder.CreateIsNull(object), failure, success);
			builder.SetInsertPoint(failure);
			llvm::Value* const null = llvm::ConstantPointerNull::get(builder.getPtrTy());
			failFast(null, null);
			builder.CreateUnreachable();
			builder.SetInsertPoint(success);
		} else {
			object = builder.CreateCall(generator.allocate(), { size });
		}
		builder.CreateCall(generator.functionOf(defaultConstructorOf(declaration)), { object });
		builder.CreateCall(throwObject, { object });
		builder.CreateUnreachable();
	}

	// 例外オブジェクトのクラスから、基底クラスを順に調べる
	llvm::Function* const catchException = generator.catchException();
	builder.SetInsertPoint(begin(catchException));
	llvm::Value* const expected = catchException->getArg(1);
	llvm::Value* const slot = catchException->getArg(2);
	llvm::BasicBlock* const known = createBlock("known", catchException);
	llvm::BasicBlock* const compare = createBlock("compare", catchException);
	llvm::BasicBlock* const identify = createBlock("identify", catchException);
	llvm::BasicBlock* const next = createBlock("next", catchException);
	llvm::BasicBlock* const base = createBlock("base", catchException);
	llvm::BasicBlock* const matched = createBlock("matched", catchException);
	llvm::BasicBlock* const different = createBlock("different", catchException);
	llvm::Value* const record = field(catchException->getArg(0), 0, builder.getPtrTy());
	builder.CreateCondBr(builder.CreateICmpEQ(field(record, 0, builder.getInt32Ty()), builder.getInt32(exceptionCode)), known, different);
	builder.SetInsertPoint(known);
	constexpr uint64_t parameterOffset = 32; // EXCEPTION_RECORD の ExceptionInformation[0]
	llvm::Value* const object = field(record, parameterOffset, builder.getPtrTy());
	llvm::Value* const actual = field(object, 0, builder.getPtrTy());
	llvm::Value* const identifier = field(expected, typeIdentifierOffset, builder.getInt64Ty());
	builder.CreateBr(compare);
	builder.SetInsertPoint(compare);
	llvm::PHINode* const type = builder.CreatePHI(builder.getPtrTy(), 2);
	type->addIncoming(actual, known);
	builder.CreateCondBr(builder.CreateICmpEQ(type, expected), matched, identify);
	builder.SetInsertPoint(identify);
	// 組み込みクラスの型の情報は、EXE と DLL のそれぞれにある
	llvm::Value* const isSame = builder.CreateICmpEQ(field(type, typeIdentifierOffset, builder.getInt64Ty()), identifier);
	builder.CreateCondBr(builder.CreateAnd(builder.CreateIsNotNull(identifier), isSame), matched, next);
	builder.SetInsertPoint(next);
	llvm::Value* const baseAddress = field(type, typeBaseOffset, builder.getPtrTy());
	builder.CreateCondBr(builder.CreateIsNull(baseAddress), different, base);
	builder.SetInsertPoint(base);
	type->addIncoming(builder.CreateLoad(builder.getPtrTy(), baseAddress), base);
	builder.CreateBr(compare);
	builder.SetInsertPoint(matched);
	// 残っているのは、finally で発生した別の例外に置き換えられた例外で、もう使われない
	builder.CreateCall(generator.safePointerFunction(destroyName), { builder.CreateLoad(builder.getPtrTy(), slot) });
	builder.CreateStore(object, slot);
	builder.CreateRet(builder.getInt32(1));
	builder.SetInsertPoint(different);
	builder.CreateRet(builder.getInt32(0));
}

/// <summary>オブジェクトまたは文字列を所有する配列の、すべての要素を後ろから順に破棄し、メモリを解放する関数を作る。</summary>
/// <param name="name">作る関数の名前。</param>
/// <param name="destroyElementName">要素を破棄する関数の名前。</param>
llvm::Function* generateArrayDrop(const ModuleGenerator& generator, const char* name, const char* destroyElementName)
{
	llvm::Function* const drop = generator.safePointerFunction(name);
	generator.setVisibility(*drop, false);
	const auto createBlock = [&](const char* blockName) { return llvm::BasicBlock::Create(generator.context(), blockName, drop); };
	llvm::BasicBlock* const entry = createBlock("entry");
	llvm::BasicBlock* const condition = createBlock("condition");
	llvm::BasicBlock* const body = createBlock("body");
	llvm::BasicBlock* const end = createBlock("end");
	llvm::IRBuilder<> builder(entry);
	llvm::Value* const array = drop->getArg(0);
	llvm::Value* const elements = builder.CreatePtrAdd(array, builder.getInt64(arrayHeaderSize));
	llvm::Value* const count = builder.CreateLoad(builder.getInt64Ty(), builder.CreatePtrAdd(array, builder.getInt64(arrayLengthOffset)));
	builder.CreateBr(condition);
	builder.SetInsertPoint(condition);
	llvm::PHINode* const remaining = builder.CreatePHI(builder.getInt64Ty(), 2);
	remaining->addIncoming(count, entry);
	builder.CreateCondBr(builder.CreateIsNull(remaining), end, body);
	builder.SetInsertPoint(body);
	llvm::Value* const index = builder.CreateSub(remaining, builder.getInt64(1));
	builder.CreateCall(generator.safePointerFunction(destroyElementName), { builder.CreateLoad(builder.getPtrTy(), builder.CreateInBoundsGEP(builder.getPtrTy(), elements, { index })) });
	remaining->addIncoming(index, body);
	builder.CreateBr(condition);
	builder.SetInsertPoint(end);
	builder.CreateCall(generator.safePointerFunction(freeName), { array });
	builder.CreateRetVoid();
	return drop;
}

/// <summary>配列を作る関数と、配列の型の情報を作る。</summary>
void generateArrayFunctions(const ModuleGenerator& generator)
{
	llvm::Function* const create = generator.newArray();
	generator.setVisibility(*create, false);
	const auto createBlock = [&](const char* name) { return llvm::BasicBlock::Create(generator.context(), name, create); };
	llvm::IRBuilder<> builder(createBlock("entry"));
	llvm::BasicBlock* const success = createBlock("ok");
	llvm::BasicBlock* const failure = createBlock("failure");
	llvm::BasicBlock* const negative = createBlock("negative");
	llvm::BasicBlock* const tooLarge = createBlock("tooLarge");
	llvm::Value* const count = create->getArg(1);
	llvm::Value* const size = create->getArg(2);
	// 符号なしで比べるので、負の要素数も範囲の外になる。要素のサイズは 1 以上
	llvm::Value* const maximum = builder.CreateUDiv(builder.getInt64(static_cast<uint64_t>(INT64_MAX) - arrayHeaderSize), size);
	builder.CreateCondBr(builder.CreateICmpULE(count, maximum), success, failure);
	builder.SetInsertPoint(failure);
	builder.CreateCondBr(builder.CreateICmpSLT(count, builder.getInt64(0)), negative, tooLarge);
	builder.SetInsertPoint(negative);
	builder.CreateCall(generator.throwBuiltin(BuiltinException::Argument));
	builder.CreateUnreachable();
	builder.SetInsertPoint(tooLarge);
	builder.CreateCall(generator.throwBuiltin(BuiltinException::OutOfMemory));
	builder.CreateUnreachable();
	builder.SetInsertPoint(success);
	llvm::Value* const array = builder.CreateCall(generator.allocate(), { builder.CreateAdd(builder.CreateMul(count, size), builder.getInt64(arrayHeaderSize)) });
	builder.CreateStore(create->getArg(0), array);
	builder.CreateStore(count, builder.CreatePtrAdd(array, builder.getInt64(arrayLengthOffset)));
	builder.CreateRet(array);

	const auto defineType = [&](ValueType element, bool isOwner, llvm::Function* drop) {
		llvm::GlobalVariable* const type = generator.arrayType(element, isOwner);
		generator.defineType(*type, drop, nullptr, 0);
		generator.setVisibility(*type, false);
	};
	// 要素が何も所有しない配列は、メモリを解放するだけで破棄できる
	defineType(ValueType::Int8, false, generator.safePointerFunction(freeName));
	defineType(ValueType::Class, true, generateArrayDrop(generator, dropObjectArrayName, destroyName));
	defineType(ValueType::String16, true, generateArrayDrop(generator, dropStringArrayName, freeStringName));
	defineType(ValueType::Interface, true, generateArrayDrop(generator, dropInterfaceArrayName, destroyInterfaceName));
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

/// <summary>文字列の長さを返す関数を作る。</summary>
void generateStringLength(const ModuleGenerator& generator)
{
	llvm::Function* const function = generator.stringLength();
	generator.setVisibility(*function, false);
	const auto createBlock = [&](const char* name) { return llvm::BasicBlock::Create(generator.context(), name, function); };
	llvm::IRBuilder<> builder(createBlock("entry"));
	llvm::BasicBlock* const some = createBlock("some");
	llvm::BasicBlock* const none = createBlock("none");
	llvm::Value* const text = function->getArg(0);
	builder.CreateCondBr(builder.CreateIsNull(text), none, some);
	builder.SetInsertPoint(some);
	builder.CreateRet(builder.CreateLoad(builder.getInt64Ty(), builder.CreatePtrAdd(text, builder.getInt64(0 - stringHeaderSize))));
	builder.SetInsertPoint(none);
	builder.CreateRet(builder.getInt64(0));
}

/// <summary>文字列を作る関数と、破棄する関数を作る。</summary>
void generateStringFunctions(const ModuleGenerator& generator)
{
	llvm::IRBuilder<> builder(generator.context());
	llvm::Function* function = nullptr;
	const auto createBlock = [&](const char* name) { return llvm::BasicBlock::Create(generator.context(), name, function); };
	const auto begin = [&](llvm::Function* target) {
		function = target;
		generator.setVisibility(*function, false);
		builder.SetInsertPoint(createBlock("entry"));
	};
	// 条件が成り立たない場合に、例外を送出する
	const auto check = [&](llvm::Value* condition, BuiltinException kind) {
		llvm::BasicBlock* const success = createBlock("ok");
		llvm::BasicBlock* const failure = createBlock("failure");
		builder.CreateCondBr(condition, success, failure);
		builder.SetInsertPoint(failure);
		builder.CreateCall(generator.throwBuiltin(kind));
		builder.CreateUnreachable();
		builder.SetInsertPoint(success);
	};
	// ポインタが null の場合に、null を返す
	const auto returnNull = [&](llvm::Value* pointer) {
		llvm::BasicBlock* const some = createBlock("some");
		llvm::BasicBlock* const none = createBlock("none");
		builder.CreateCondBr(builder.CreateIsNull(pointer), none, some);
		builder.SetInsertPoint(none);
		builder.CreateRet(llvm::ConstantPointerNull::get(builder.getPtrTy()));
		builder.SetInsertPoint(some);
	};
	const auto copy = [&](llvm::Value* destination, llvm::Value* source, llvm::Value* length, llvm::Value* unit) {
		builder.CreateMemCpy(destination, llvm::Align(1), source, llvm::Align(1), builder.CreateMul(length, unit));
	};
	const auto lengthOf = [&](llvm::Value* text) { return builder.CreateCall(generator.stringLength(), { text }); };

	// 長さ、文字の並び、NUL の順に置く
	llvm::Function* const create = generator.newString();
	begin(create);
	{
		llvm::Value* const length = create->getArg(0);
		llvm::Value* const unit = create->getArg(1);
		constexpr uint64_t overhead = stringHeaderSize + sizeof(uint32_t); // 最も大きい NUL を含む
		check(builder.CreateICmpULE(length, builder.CreateUDiv(builder.getInt64(static_cast<uint64_t>(INT64_MAX) - overhead), unit)), BuiltinException::OutOfMemory);
		llvm::Value* const size = builder.CreateAdd(builder.CreateMul(length, unit), builder.CreateAdd(unit, builder.getInt64(stringHeaderSize)));
		llvm::Value* const memory = builder.CreateCall(generator.allocate(), { size });
		builder.CreateStore(length, memory);
		builder.CreateRet(builder.CreatePtrAdd(memory, builder.getInt64(stringHeaderSize)));
	}

	begin(generator.concatStrings());
	{
		llvm::Value* const left = function->getArg(0);
		llvm::Value* const right = function->getArg(1);
		llvm::Value* const unit = function->getArg(2);
		llvm::Value* const leftLength = lengthOf(left);
		llvm::Value* const rightLength = lengthOf(right);
		llvm::Value* const result = builder.CreateCall(create, { builder.CreateAdd(leftLength, rightLength), unit });
		copy(result, left, leftLength, unit);
		copy(builder.CreatePtrAdd(result, builder.CreateMul(leftLength, unit)), right, rightLength, unit);
		builder.CreateRet(result);
	}

	begin(generator.copyString());
	{
		llvm::Value* const text = function->getArg(0);
		llvm::Value* const unit = function->getArg(1);
		returnNull(text);
		llvm::Value* const length = lengthOf(text);
		llvm::Value* const result = builder.CreateCall(create, { length, unit });
		copy(result, text, length, unit);
		builder.CreateRet(result);
	}

	llvm::Function* const copyMemory = generator.copyMemory();
	begin(copyMemory);
	{
		llvm::Value* const source = function->getArg(0);
		llvm::Value* const length = function->getArg(1);
		llvm::Value* const unit = function->getArg(2);
		check(builder.CreateICmpSGE(length, builder.getInt64(0)), BuiltinException::Argument);
		returnNull(source);
		llvm::Value* const result = builder.CreateCall(create, { length, unit });
		copy(result, source, length, unit);
		builder.CreateRet(result);
	}

	for (const uint32_t bits : { 8u, 16u, 32u }) {
		begin(generator.copyTerminated(bits));
		llvm::Value* const source = function->getArg(0);
		llvm::Type* const unitType = builder.getIntNTy(bits);
		returnNull(source);
		llvm::BasicBlock* const entry = builder.GetInsertBlock();
		llvm::BasicBlock* const condition = createBlock("condition");
		llvm::BasicBlock* const end = createBlock("end");
		builder.CreateBr(condition);
		builder.SetInsertPoint(condition);
		llvm::PHINode* const index = builder.CreatePHI(builder.getInt64Ty(), 2);
		index->addIncoming(builder.getInt64(0), entry);
		// 奇数のアドレスなどを渡されることもある
		llvm::Value* const value = builder.CreateAlignedLoad(unitType, builder.CreateGEP(unitType, source, { index }), llvm::Align(1));
		index->addIncoming(builder.CreateAdd(index, builder.getInt64(1)), condition);
		builder.CreateCondBr(builder.CreateIsNull(value), end, condition);
		builder.SetInsertPoint(end);
		builder.CreateRet(builder.CreateCall(copyMemory, { source, index, builder.getInt64(bits / 8) }));
	}

	begin(generator.substring());
	{
		llvm::Value* const text = function->getArg(0);
		llvm::Value* const start = function->getArg(1);
		llvm::Value* const length = function->getArg(2);
		llvm::Value* const unit = function->getArg(3);
		// 符号なしで比べるので、負の値も範囲の外になる
		llvm::Value* const whole = lengthOf(text);
		check(builder.CreateICmpULE(start, whole), BuiltinException::IndexOutOfRange);
		check(builder.CreateICmpULE(length, builder.CreateSub(whole, start)), BuiltinException::IndexOutOfRange);
		llvm::Value* const result = builder.CreateCall(create, { length, unit });
		copy(result, builder.CreatePtrAdd(text, builder.CreateMul(start, unit)), length, unit);
		builder.CreateRet(result);
	}

	begin(generator.safePointerFunction(freeStringName));
	{
		llvm::Value* const text = function->getArg(0);
		llvm::BasicBlock* const owned = createBlock("owned");
		llvm::BasicBlock* const end = createBlock("end");
		builder.CreateCondBr(builder.CreateIsNull(text), end, owned);
		builder.SetInsertPoint(owned);
		builder.CreateCall(generator.safePointerFunction(freeName), { builder.CreatePtrAdd(text, builder.getInt64(0 - stringHeaderSize)) });
		builder.CreateBr(end);
		builder.SetInsertPoint(end);
		builder.CreateRetVoid();
	}
}

/// <summary>標準ライブラリのうち、利用者のソースが使うものを生成する。</summary>
void generateLibrary(ModuleGenerator& generator)
{
	const Program& program = generator.program();
	for (const INode* source : program.libraries()) {
		for (uint32_t i = 0; i < source->getChildCount(); ++i) {
			const INode& child = *source->getChild(i);
			if (child.getKind() == NodeKind::Class) {
				ClassGenerator definition(generator, child, nullptr);
				if (program.builtinIdentifierOf(child) == 0) definition.runUsed();
				else if (program.usesLibrary(child)) definition.run();
			} else if (child.getKind() == NodeKind::Function && program.usesLibrary(child)) {
				llvm::Function* const function = generator.functionOf(child);
				generator.setVisibility(*function, false);
				FunctionGenerator(generator, function, signatureOf(child), nullptr, nullptr).generate(child, function->getName().str(), *child.getChild(2));
			}
		}
	}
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
	std::vector<const INode*> definitions;
	for (uint32_t i = 0; i < root.getChildCount(); ++i) {
		const INode* const child = root.getChild(i);
		if (child->getKind() == NodeKind::Function) generator.functionOf(*child);
		if (child->getKind() == NodeKind::Function || child->getKind() == NodeKind::Class) definitions.push_back(child);
	}
	// 関数もクラスも無いソースには、行も変数も無い
	std::optional<DebugInfo> debug;
	if (debugSource && !definitions.empty()) debug.emplace(module, *debugSource, options.isWholeProgram, program, generator.layouts());
	DebugInfo* const debugInfo = debug ? &*debug : nullptr;
	for (const INode* definition : definitions) {
		if (definition->getKind() == NodeKind::Class) {
			ClassGenerator(generator, *definition, debugInfo).run();
			continue;
		}
		llvm::Function* const function = generator.functionOf(*definition);
		generator.setVisibility(*function, definition->getAccess() == yca::Access::Public);
		FunctionGenerator(generator, function, signatureOf(*definition), debugInfo, nullptr).generate(*definition, function->getName().str(), *definition->getChild(2));
	}
	if (debug) debug->finish();
}

void generateRuntime(llvm::Module& module, const Program& program, const CodeOptions& options)
{
	ModuleGenerator generator(module, program, options);
	if (!options.isDll) generateStart(module, generator, *program.entrypoint());
	generateStringEquals(generator);
	generateStringLength(generator);
	if (program.usesExceptions()) {
		generateStringFunctions(generator);
		generateObjectFunctions(module, generator);
		generateExceptionFunctions(module, generator);
		for (uint32_t i = 0; i < program.builtin().getChildCount(); ++i) {
			const INode& child = *program.builtin().getChild(i);
			if (child.getKind() == NodeKind::Class) ClassGenerator(generator, child, nullptr).run();
		}
	}
	if (program.usesArrays()) generateArrayFunctions(generator);
	generateLibrary(generator);
	if (!options.abiId.empty()) {
		llvm::Type* const type = llvm::Type::getInt8Ty(module.getContext());
		auto* const abi = new llvm::GlobalVariable(module, type, true, llvm::GlobalValue::ExternalLinkage, llvm::ConstantInt::get(type, 0), abiSymbolOf(options.abiId));
		abi->setDLLStorageClass(llvm::GlobalValue::DLLExportStorageClass);
	}
	module.appendModuleInlineAsm(llvm::StringRef(stackProbe));
	module.appendModuleInlineAsm(llvm::StringRef(memoryFunctions));
	// 浮動小数を使うと、LLVM が参照するシンボル
	new llvm::GlobalVariable(module, llvm::Type::getInt32Ty(module.getContext()), true, llvm::GlobalValue::ExternalLinkage,
		llvm::ConstantInt::get(llvm::Type::getInt32Ty(module.getContext()), 0), "_fltused");
}

std::set<std::string> importAbis(llvm::Module& module, const Program& program)
{
	std::set<std::string> result;
	for (const auto& [library, abi] : program.abis()) {
		const std::string prefix = Program::importSymbol(library, "");
		const auto isUsed = [&](const llvm::GlobalValue& value) {
			llvm::StringRef name = value.getName();
			name.consume_front("__imp_");
			return !value.use_empty() && name.starts_with(prefix);
		};
		if (std::none_of(module.begin(), module.end(), isUsed) && std::none_of(module.global_begin(), module.global_end(), isUsed)) continue;
		auto* const address = new llvm::GlobalVariable(module, llvm::PointerType::getUnqual(module.getContext()), true, llvm::GlobalValue::ExternalLinkage, nullptr,
			"__imp_" + Program::importSymbol(library, abiSymbolOf(abi.id)));
		llvm::appendToUsed(module, { address });
		result.insert(library);
	}
	return result;
}

} // namespace yc
