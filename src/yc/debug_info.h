// debug_info.h : デバッグ情報（CodeView）の作成
// LLVM のヘッダーを使うので、pch.h や windows.h と一緒に使わない
#pragma once
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "llvm/IR/DIBuilder.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Module.h"

#include "code_generator.h"
#include "layout.h"

namespace yc {

/// <summary>ソース 1 つのデバッグ情報。</summary>
class DebugInfo {
public:
	/// <summary>対象のソースを指定して作る。</summary>
	/// <param name="module">デバッグ情報を追加するモジュール。</param>
	/// <param name="source">ソースのパスと内容。</param>
	/// <param name="isOptimized">最適化する場合は true。</param>
	/// <param name="program">コンパイル単位全体の情報。DebugInfo より長く存在すること。</param>
	/// <param name="layouts">構造体の配置。DebugInfo より長く存在すること。</param>
	DebugInfo(llvm::Module& module, const DebugSource& source, bool isOptimized, const Program& program, Layouts& layouts);

	/// <summary>関数の情報を作り、function に付ける。</summary>
	/// <param name="node">関数の行を表すノード。</param>
	/// <param name="name">デバッガーに表示する名前。</param>
	/// <param name="parameters">this を除く引数。</param>
	/// <param name="result">戻り値の型を表すノード。値を返さない場合は nullptr。</param>
	/// <param name="owner">this を受け取る場合は、そのクラス。それ以外は nullptr。</param>
	/// <param name="function">LLVM の関数。リンケージを決めた後のもの。</param>
	/// <returns>関数の直下の有効範囲。</returns>
	llvm::DIScope* addFunction(const yca::INode& node, const std::string& name, const std::vector<const yca::INode*>& parameters,
		const yca::INode* result, const yca::INode* owner, llvm::Function& function);

	/// <summary>this の情報を、builder の位置に追加する。</summary>
	/// <param name="owner">this のクラス。</param>
	/// <param name="node">関数の行を表すノード。</param>
	/// <param name="scope">有効範囲。</param>
	/// <param name="slot">this を置く領域。</param>
	/// <param name="builder">関数の本体を作っている IRBuilder。</param>
	void addThis(const yca::INode& owner, const yca::INode& node, llvm::DIScope* scope, llvm::AllocaInst* slot, llvm::IRBuilder<>& builder);

	/// <summary>静的プロパティの情報を作り、variable に付ける。</summary>
	/// <param name="property">Property のノード。</param>
	/// <param name="name">デバッガーに表示する名前。</param>
	/// <param name="variable">値を置く変数。リンケージを決めた後のもの。</param>
	void addStaticProperty(const yca::INode& property, const std::string& name, llvm::GlobalVariable& variable);

	/// <summary>ブロックの有効範囲を作る。</summary>
	llvm::DIScope* addBlock(const yca::INode& node, llvm::DIScope* parent);

	/// <summary>変数または引数の情報を、builder の位置に追加する。</summary>
	/// <param name="declaration">Variable または Parameter のノード。</param>
	/// <param name="argumentNumber">引数の番号（1 から）。変数の場合は 0。</param>
	/// <param name="scope">有効範囲。</param>
	/// <param name="slot">値を置く領域。</param>
	/// <param name="builder">関数の本体を作っている IRBuilder。</param>
	void addVariable(const yca::INode& declaration, uint32_t argumentNumber, llvm::DIScope* scope, llvm::AllocaInst* slot, llvm::IRBuilder<>& builder);

	/// <summary>別の関数の変数を、アドレスで受け取った引数の情報を、builder の位置に追加する。元の変数と同じ名前で値が見える。</summary>
	/// <param name="declaration">変数または引数の宣言のノード。</param>
	/// <param name="argumentNumber">引数の番号（1 から）。</param>
	/// <param name="scope">有効範囲。</param>
	/// <param name="slot">変数のアドレスを置く領域。</param>
	/// <param name="builder">関数の本体を作っている IRBuilder。</param>
	void addVariableReference(const yca::INode& declaration, uint32_t argumentNumber, llvm::DIScope* scope, llvm::AllocaInst* slot, llvm::IRBuilder<>& builder);

	/// <summary>命令に付ける位置を作る。</summary>
	llvm::DebugLoc locationOf(yca::Location location, llvm::DIScope* scope) const;

	/// <summary>デバッグ情報を完成させる。すべての関数を生成した後に、1 回だけ呼ぶ。</summary>
	void finish();

private:
	/// <summary>式や宣言のノードが表す型の情報を返す。</summary>
	llvm::DIType* typeOf(const yca::INode& node);

	/// <summary>型の情報を返す。</summary>
	/// <param name="declaration">構造体・列挙・クラスの宣言。それ以外の型の場合は nullptr。</param>
	llvm::DIType* typeOf(yca::ValueType type, const yca::INode* declaration = nullptr);

	/// <summary>配列の型の情報を返す。要素数と最初の要素を持つ構造体へのポインタとして表す。</summary>
	/// <param name="node">型が配列のノード。</param>
	llvm::DIType* arrayTypeOf(const yca::INode& node);

	/// <summary>構造体・列挙・クラス・配列ではない型の情報を作る。</summary>
	llvm::DIType* createType(yca::ValueType type);

	/// <summary>構造体またはクラスのオブジェクトの情報を、フィールドの無い状態で作る。</summary>
	llvm::DICompositeType* createStructure(const yca::INode& declaration);

	/// <summary>createStructure で作った情報に、継承元と、フィールドまたはプロパティを追加する。</summary>
	void addFields(const yca::INode& declaration, llvm::DICompositeType* structure);

	/// <summary>列挙の情報を作る。</summary>
	llvm::DIType* createEnumeration(const yca::INode& declaration);

	llvm::LLVMContext& context_;
	llvm::DIBuilder builder_;
	bool isOptimized_;
	llvm::DIFile* file_ = nullptr;
	const Program& program_;
	Layouts& layouts_;
	std::map<std::pair<yca::ValueType, const yca::INode*>, llvm::DIType*> types_;
	std::map<std::string, llvm::DIType*> arrayTypes_; // キーは、要素の型の DLL のファイル名と、配列の型の名前
	std::vector<std::pair<const yca::INode*, llvm::DICompositeType*>> incompleteStructures_;
};

} // namespace yc
