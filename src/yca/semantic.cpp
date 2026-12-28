// semantic.cpp : 意味解析
//
// 1 段階目ですべてのソースから関数の宣言を集め、2 段階目で関数の本体を調べる。
#include "pch.h"
#include "semantic.h"

#include <algorithm>
#include <charconv>
#include <clocale>
#include <cmath>
#include <cstdlib>
#include <map>
#include <optional>
#include <unordered_map>
#include <unordered_set>

#include "types.h"

namespace yca {
namespace {

// 式と文の再帰の深さの上限。a()()() のような式は構文解析の上限にかからないため、ここでも調べる
constexpr int maxDepth = 512;

constexpr std::string_view entrypointName = "entrypoint";

/// <summary>関数、外部関数、または参照する DLL の関数の宣言。</summary>
struct FunctionInfo {
	/// <summary>構文木のノード。</summary>
	Node* node = nullptr;
	/// <summary>宣言のあるソースの番号。参照する DLL の関数の場合は使わない。</summary>
	size_t sourceIndex = 0;
	/// <summary>引数の型。</summary>
	std::vector<ValueType> parameters;
	/// <summary>戻り値の型。値を返さない場合は None。</summary>
	ValueType returnType = ValueType::None;
};

/// <summary>パッケージの中の関数。同じ名前がある場合は、最初の宣言だけを入れる。</summary>
using Package = std::unordered_map<std::string_view, const FunctionInfo*>;

/// <summary>参照する DLL の public な関数。</summary>
struct ReferencedFunction {
	/// <summary>宣言。複数の DLL にある場合は、最初の DLL のもの。</summary>
	const FunctionInfo* function = nullptr;
	/// <summary>宣言のある DLL のファイル名。</summary>
	std::string_view library;
	/// <summary>同じパッケージの同じ名前の関数が、複数の DLL にあるかどうか。</summary>
	bool isAmbiguous = false;
};

/// <summary>名前から探した関数。</summary>
struct FunctionMatch {
	/// <summary>見つかった関数。無い場合は nullptr。</summary>
	const FunctionInfo* function = nullptr;
	/// <summary>候補が複数あり、どれを指すか決められないかどうか。</summary>
	bool isAmbiguous = false;
};

/// <summary>変数または引数。</summary>
struct Local {
	/// <summary>宣言のノード。</summary>
	const Node* declaration = nullptr;
	/// <summary>型。</summary>
	ValueType type = ValueType::Unknown;
	/// <summary>const かどうか。</summary>
	bool isConst = false;
	/// <summary>引数かどうか。</summary>
	bool isParameter = false;
};

/// <summary>変数の有効範囲。</summary>
struct Scope {
	/// <summary>宣言済みの変数と引数。</summary>
	std::unordered_map<std::string_view, Local> locals;
	/// <summary>この範囲で宣言される変数（まだ宣言されていないものを含む）。</summary>
	std::unordered_set<std::string_view> all;
};

/// <summary>名前が指すもの。どちらも nullptr の場合は、エラーを報告済み。</summary>
struct Resolved {
	/// <summary>変数または引数。</summary>
	const Local* local = nullptr;
	/// <summary>関数。</summary>
	const FunctionInfo* function = nullptr;
};

/// <summary>文やブロックがどのように終わるか。</summary>
enum class FlowKind {
	None,     // 値を返さずに次へ進む
	Value,    // 値を返す
	Break,    // break で終わる
	Continue, // continue で終わる
	Return,   // return で終わる
	Endless,  // break の無い loop で終わる
};

/// <summary>文やブロックの結果。</summary>
struct Flow {
	/// <summary>終わり方。</summary>
	FlowKind kind = FlowKind::None;
	/// <summary>Value の場合の型。</summary>
	ValueType type = ValueType::None;
	/// <summary>if で、すべての分岐が同じ種類の文で終わる場合の種類。それ以外は None。</summary>
	FlowKind uniformExit = FlowKind::None;
};

/// <summary>break・continue・return で終わるかどうかを返す。</summary>
bool isExit(FlowKind kind)
{
	return kind == FlowKind::Break || kind == FlowKind::Continue || kind == FlowKind::Return;
}

/// <summary>if 文または if 式かどうかを返す。</summary>
bool isIf(const Node& node)
{
	return node.kind == NodeKind::IfStatement || node.kind == NodeKind::IfExpression;
}

/// <summary>式を囲むかっこを外す。</summary>
Node& withoutParentheses(Node& node)
{
	Node* inner = &node;
	while (inner->kind == NodeKind::Parenthesized) {
		inner = inner->children[0];
	}
	return *inner;
}

/// <summary>メッセージに書く型の名前を返す。</summary>
std::string quoted(ValueType type)
{
	return "'" + std::string(typeName(type)) + "'";
}

/// <summary>意味解析器。</summary>
class Analyzer {
public:
	/// <summary>解析の対象を指定して作る。</summary>
	Analyzer(std::vector<SemanticSource>& sources, const std::vector<Reference>& references, const Options& options)
		: sources_(sources), references_(references), options_(options)
	{
	}

	/// <summary>解析する。</summary>
	void run()
	{
		collectReferences();
		for (sourceIndex_ = 0; sourceIndex_ < sources_.size(); ++sourceIndex_) {
			collectDeclarations();
		}
		checkEntrypoints();
		for (FunctionInfo& function : functions_) {
			if (function.node->kind == NodeKind::Function) checkFunction(function);
		}
	}

private:
	// ---- 共通の処理 ----

	/// <summary>再帰の深さを数える。</summary>
	class DepthGuard {
	public:
		/// <summary>深さを 1 増やす。上限を超えた場合は例外を投げる。</summary>
		explicit DepthGuard(int& depth) : depth_(depth)
		{
			if (depth_ >= maxDepth) throw NestingTooDeepError{};
			++depth_;
		}

		/// <summary>深さを元に戻す。</summary>
		~DepthGuard()
		{
			--depth_;
		}

		DepthGuard(const DepthGuard&) = delete;
		DepthGuard& operator=(const DepthGuard&) = delete;

	private:
		int& depth_;
	};

	/// <summary>現在のソースのエラーまたは警告を記録する。</summary>
	void report(ErrorCode code, const SourcePosition& position, std::string message)
	{
		sources_[sourceIndex_].errors.push_back({ code, position, std::move(message) });
	}

	/// <summary>名前のトークンに種類を付ける。</summary>
	void classify(const Node& node, TokenKind kind, uint32_t modifiers = TokenModifierNone)
	{
		std::vector<Token>& tokens = sources_[sourceIndex_].tokens;
		if (node.nameToken >= tokens.size() || tokens[node.nameToken].kind != TokenKind::Identifier) return;
		tokens[node.nameToken].kind = kind;
		tokens[node.nameToken].modifiers = modifiers;
	}

	// ---- 宣言 ----

	/// <summary>参照する DLL の宣言を集める。</summary>
	void collectReferences()
	{
		for (const Reference& reference : references_) {
			for (const Node* package : reference.ast.root->children) {
				auto& functions = referencedPackages_[package->text];
				for (Node* node : package->children) {
					FunctionInfo& function = functions_.emplace_back();
					function.node = node;
					for (const Node* parameter : node->children[0]->children) {
						function.parameters.push_back(parameter->type);
					}
					if (node->children[1]) function.returnType = node->children[1]->type;
					const auto [existing, inserted] = functions.emplace(node->text, ReferencedFunction{ &function, reference.ast.root->text });
					if (!inserted) existing->second.isAmbiguous = true;
				}
			}
		}
	}

	/// <summary>現在のソースの宣言を集める。</summary>
	void collectDeclarations()
	{
		Node& root = *sources_[sourceIndex_].ast.root;
		std::string_view packageName;
		std::vector<std::string_view> visible;
		for (const Node* child : root.children) {
			if (child->kind == NodeKind::PackageDeclaration && packageName.empty()) packageName = child->text;
		}
		visible.push_back(packageName);
		for (const Node* child : root.children) {
			// 存在しないパッケージの扱いは未確定なので、エラーにしない
			if (child->kind == NodeKind::UsingDeclaration
				&& std::find(visible.begin(), visible.end(), child->text) == visible.end()) {
				visible.push_back(child->text);
			}
		}
		visiblePackages_.push_back(std::move(visible));

		Package& package = packages_[packageName];
		for (Node* child : root.children) {
			if (child->kind == NodeKind::Function) {
				declare(packageName, package, *child);
			} else if (child->kind == NodeKind::ImportDeclaration) {
				for (Node* function : child->children) {
					if (function->kind == NodeKind::ExternFunction) declare(packageName, package, *function);
				}
			}
		}
	}

	/// <summary>関数を 1 つ登録し、引数と戻り値の型を決める。</summary>
	void declare(std::string_view packageName, Package& package, Node& node)
	{
		FunctionInfo& function = functions_.emplace_back();
		function.node = &node;
		function.sourceIndex = sourceIndex_;
		for (Node* parameter : node.children[0]->children) {
			parameter->type = resolveType(*parameter->children[0]);
			function.parameters.push_back(parameter->type);
		}
		if (node.children[1]) function.returnType = resolveType(*node.children[1]);
		if (node.kind == NodeKind::ExternFunction && isString(function.returnType)) {
			// DLL が返す文字列には、y-lang の文字列が前に持つ長さが無い
			report(ErrorCode::ExternReturnsString, node.children[1]->position,
				"外部関数の戻り値の型に " + quoted(function.returnType) + " は使えません。handle で受け取ってください");
		}
		checkParameterNames(node);

		// entrypoint の重複は checkEntrypoints で報告する
		const bool isEntrypoint = node.kind == NodeKind::Function && node.text == entrypointName;
		if (isEntrypoint) entrypoints_.push_back(&function);
		const auto [existing, inserted] = package.emplace(node.text, &function);
		if (!inserted && !(isEntrypoint && existing->second->node->kind == NodeKind::Function)) {
			report(ErrorCode::DuplicateDefinition, node.namePosition,
				"'" + node.text + "' は、同じパッケージ内で既に定義されています");
		}
		if (const ReferencedFunction* referenced = inserted ? findReferenced(packageName, node.text) : nullptr) {
			report(ErrorCode::DuplicateDefinition, node.namePosition,
				"'" + node.text + "' は、参照する DLL '" + std::string(referenced->library) + "' の同じパッケージ内で既に定義されています");
		}
	}

	/// <summary>同じ名前の引数が無いことを確認する。</summary>
	void checkParameterNames(const Node& function)
	{
		std::unordered_set<std::string_view> names;
		for (const Node* parameter : function.children[0]->children) {
			if (!names.insert(parameter->text).second) reportDuplicateVariable(*parameter);
		}
	}

	/// <summary>変数や引数の名前の重複を報告する。</summary>
	void reportDuplicateVariable(const Node& node)
	{
		report(ErrorCode::DuplicateVariable, node.namePosition, "'" + node.text + "' は、有効範囲が重なる場所で既に宣言されています");
	}

	/// <summary>型のノードが表す型を返す。</summary>
	ValueType resolveType(Node& node)
	{
		node.type = ValueType::Unknown;
		const std::optional<ValueType> type = findType(resolveAlias(node.text));
		if (!type || node.children[0]) {
			report(ErrorCode::TypeNotFound, node.position,
				type ? "型 '" + node.text + "' に型引数は指定できません" : "型 '" + node.text + "' が見つかりません");
			return node.type;
		}
		node.type = *type;
		return node.type;
	}

	/// <summary>エイリアスの場合は、オプションに従って実際の型の名前を返す。</summary>
	std::string_view resolveAlias(std::string_view name) const
	{
		if (name == "int") return typeName(intType());
		if (name == "uint") return options_.intType == IntType::Int64 ? "uint64" : "uint32";
		if (name == "string") return typeName(stringType());
		if (name == "char") {
			switch (options_.charType) {
			case CharType::Char8: return "char8";
			case CharType::Char16: return "char16";
			case CharType::Char32: return "char32";
			}
		}
		return name;
	}

	/// <summary>int のエイリアス先を返す。</summary>
	ValueType intType() const
	{
		return options_.intType == IntType::Int64 ? ValueType::Int64 : ValueType::Int32;
	}

	/// <summary>string のエイリアス先を返す。</summary>
	ValueType stringType() const
	{
		switch (options_.stringType) {
		case StringType::String8: return ValueType::String8;
		case StringType::String32: return ValueType::String32;
		case StringType::String16: break;
		}
		return ValueType::String16;
	}

	/// <summary>entrypoint の数と宣言を調べる。</summary>
	void checkEntrypoints()
	{
		if (entrypoints_.empty() && options_.requireEntrypoint != 0 && !sources_.empty()) {
			// 対応する位置が無いので、最初のソースの先頭とする
			sourceIndex_ = 0;
			report(ErrorCode::MissingEntrypoint, {}, "entrypoint 関数がありません");
		}
		for (size_t i = 0; i < entrypoints_.size(); ++i) {
			const FunctionInfo& function = *entrypoints_[i];
			const Node& node = *function.node;
			sourceIndex_ = function.sourceIndex;
			if (i != 0) {
				report(ErrorCode::DuplicateEntrypoint, node.namePosition, "entrypoint 関数が複数あります");
			}
			if (!function.parameters.empty()) {
				report(ErrorCode::EntrypointParameter, node.children[0]->children[0]->position, "entrypoint 関数に引数は指定できません");
			}
			if (function.returnType != ValueType::Int32 && function.returnType != ValueType::Unknown) {
				report(ErrorCode::EntrypointReturnType, node.children[1] ? node.children[1]->position : node.namePosition,
					"entrypoint 関数の戻り値の型は int32 でなければなりません");
			}
		}
	}

	// ---- 関数の本体と文 ----

	/// <summary>関数の本体を調べる。</summary>
	void checkFunction(const FunctionInfo& function)
	{
		sourceIndex_ = function.sourceIndex;
		function_ = &function;
		scopes_.clear();
		loops_.clear();
		depth_ = 0;

		scopes_.emplace_back();
		for (const Node* parameter : function.node->children[0]->children) {
			// 重複は宣言を集めるときに報告している
			scopes_.back().locals.insert_or_assign(parameter->text, Local{ parameter, parameter->type, parameter->isConst, true });
		}

		Node& block = *function.node->children[2];
		const Flow flow = checkBlock(block);
		if (flow.kind == FlowKind::Value) {
			checkReturnValue(*block.children.back(), flow.type);
		} else if (function.returnType != ValueType::None && flow.kind != FlowKind::Return && flow.kind != FlowKind::Endless) {
			// 最後の文の位置とする。文が無い場合は閉じかっこの位置
			const SourcePosition& position = block.children.empty() ? block.namePosition : block.children.back()->position;
			report(ErrorCode::MissingReturnValue, position, "戻り値の型がある関数の末尾に、値がありません");
		}
	}

	/// <summary>関数が返す値の型を調べる。</summary>
	void checkReturnValue(Node& value, ValueType type)
	{
		if (type == ValueType::Unknown) return;
		const ValueType expected = function_->returnType;
		if (expected == ValueType::None) {
			report(ErrorCode::UnexpectedReturnValue, value.position, "戻り値の型を省略した関数で、値を返しています");
		} else if (!canConvert(type, expected)) {
			report(ErrorCode::ReturnTypeMismatch, value.position,
				"戻り値の型 " + quoted(expected) + " へ、" + quoted(type) + " から暗黙的に変換できません");
		} else {
			value.convertedType = expected;
		}
	}

	/// <summary>新しい有効範囲を始める。</summary>
	/// <param name="statements">有効範囲に直接含まれる文。nullptr を含んでもよい。</param>
	void beginScope(const std::vector<Node*>& statements)
	{
		Scope& scope = scopes_.emplace_back();
		for (const Node* statement : statements) {
			if (statement && statement->kind == NodeKind::Variable) scope.all.insert(statement->text);
		}
	}

	/// <summary>ブロックを調べる。</summary>
	Flow checkBlock(Node& block)
	{
		beginScope(block.children);
		Flow flow;
		for (Node* statement : block.children) {
			flow = checkStatement(*statement);
		}
		scopes_.pop_back();
		return flow;
	}

	/// <summary>if や繰り返しの本体を調べる。</summary>
	Flow checkBody(Node& body)
	{
		if (body.kind == NodeKind::Block) return checkBlock(body);
		beginScope({ &body });
		const Flow flow = checkStatement(body);
		scopes_.pop_back();
		return flow;
	}

	/// <summary>文を 1 つ調べる。</summary>
	Flow checkStatement(Node& node)
	{
		const DepthGuard guard(depth_);
		switch (node.kind) {
		case NodeKind::Variable:
			checkVariable(node);
			return {};
		case NodeKind::ExpressionStatement:
			checkExpression(*node.children[0]);
			return {};
		case NodeKind::IfStatement:
			return checkIf(node, true);
		case NodeKind::While:
			checkCondition(*node.children[0]);
			checkLoopBody(*node.children[1]);
			return {};
		case NodeKind::Loop:
			return checkLoop(node);
		case NodeKind::For:
			checkFor(node);
			return {};
		case NodeKind::Break:
		case NodeKind::Continue:
			return checkJump(node);
		case NodeKind::Return:
			checkReturn(node);
			return { FlowKind::Return };
		case NodeKind::Error:
			return { FlowKind::Value, ValueType::Unknown };
		default:
			break;
		}
		// セミコロンの無い式。値を返さない関数の呼び出しの場合は、値がない
		const ValueType type = checkExpression(node);
		if (type == ValueType::None) return {};
		return { FlowKind::Value, type };
	}

	/// <summary>変数宣言を調べる。</summary>
	void checkVariable(Node& node)
	{
		const ValueType declared = node.children[0] ? resolveType(*node.children[0]) : ValueType::None;
		const ValueType initial = checkValue(*node.children[1]);
		if (declared != ValueType::None) {
			checkAssignable(*node.children[1], initial, declared);
		}
		node.type = declared != ValueType::None ? declared : initial;

		if (findLocal(node.text)) reportDuplicateVariable(node);
		scopes_.back().locals.insert_or_assign(node.text, Local{ &node, node.type, node.isConst, false });
	}

	/// <summary>代入できる型かどうかを調べる。</summary>
	void checkAssignable(Node& value, ValueType from, ValueType to)
	{
		if (canConvert(from, to)) {
			value.convertedType = to;
			return;
		}
		report(ErrorCode::AssignmentTypeMismatch, value.position,
			"変数の型 " + quoted(to) + " へ、" + quoted(from) + " から暗黙的に変換できません");
	}

	/// <summary>条件式を調べる。</summary>
	void checkCondition(Node& node)
	{
		const ValueType type = checkValue(node);
		if (type != ValueType::Bool && type != ValueType::Unknown) {
			report(ErrorCode::ConditionNotBool, node.position, "条件式の型が " + quoted(type) + " です。bool が必要です");
		}
	}

	/// <summary>繰り返しの本体を調べる。</summary>
	/// <returns>本体に、この繰り返しを終了する break がある場合は true。</returns>
	bool checkLoopBody(Node& body)
	{
		loops_.push_back(false);
		checkBody(body);
		const bool hasBreak = loops_.back();
		loops_.pop_back();
		return hasBreak;
	}

	/// <summary>loop 文を調べる。</summary>
	Flow checkLoop(Node& node)
	{
		const bool hasBreak = checkLoopBody(*node.children[0]);
		if (node.children[1]) {
			checkCondition(*node.children[1]);
			return {};
		}
		return { hasBreak ? FlowKind::None : FlowKind::Endless };
	}

	/// <summary>for 文を調べる。</summary>
	void checkFor(Node& node)
	{
		Node* initializer = node.children[0];
		beginScope({ initializer });
		if (initializer) {
			if (initializer->kind == NodeKind::Variable) {
				checkVariable(*initializer);
			} else {
				checkExpression(*initializer);
			}
		}
		if (node.children[1]) checkCondition(*node.children[1]);
		if (node.children[2]) checkExpression(*node.children[2]);
		checkLoopBody(*node.children[3]);
		scopes_.pop_back();
	}

	/// <summary>break 文または continue 文を調べる。</summary>
	Flow checkJump(const Node& node)
	{
		const bool isBreak = node.kind == NodeKind::Break;
		if (loops_.empty()) {
			report(ErrorCode::JumpOutsideLoop, node.position, std::string(isBreak ? "break" : "continue") + " が繰り返しの中にありません");
		} else if (isBreak) {
			loops_.back() = true;
		}
		return { isBreak ? FlowKind::Break : FlowKind::Continue };
	}

	/// <summary>return 文を調べる。</summary>
	void checkReturn(Node& node)
	{
		if (Node* value = node.children[0]) {
			checkReturnValue(*value, checkValue(*value));
		} else if (function_->returnType != ValueType::None) {
			report(ErrorCode::MissingReturnValue, node.position, "戻り値の型がある関数の return に、値がありません");
		}
	}

	/// <summary>if 文または if 式を調べる。</summary>
	/// <param name="node">対象のノード。</param>
	/// <param name="isHead">else if の続きではなく、先頭の if かどうか。</param>
	Flow checkIf(Node& node, bool isHead)
	{
		const DepthGuard guard(depth_);
		checkCondition(*node.children[0]);
		const Flow thenFlow = checkBody(*node.children[1]);
		Node* elseBody = node.children[2];
		if (!elseBody) {
			if (thenFlow.kind != FlowKind::Value) return {};
			if (thenFlow.type != ValueType::Unknown) {
				report(ErrorCode::IfWithoutElse, node.position, "値を返す if には else が必要です");
			}
			return unknownIfValue(node);
		}

		const bool isElseIf = isIf(*elseBody);
		const Flow elseFlow = isElseIf ? checkIf(*elseBody, false) : checkBody(*elseBody);
		const FlowKind elseExit = isElseIf ? elseFlow.uniformExit : elseFlow.kind;
		if (isExit(thenFlow.kind) && thenFlow.kind == elseExit) {
			if (!isHead) return { FlowKind::None, ValueType::None, elseExit };
			report(ErrorCode::UniformIfExit, node.position,
				"if のすべての分岐が同じ文で終わっています。if の後に 1 つだけ書いてください");
			return unknownIfValue(node);
		}

		const bool thenHasValue = thenFlow.kind == FlowKind::Value;
		const bool elseHasValue = elseFlow.kind == FlowKind::Value;
		if (!thenHasValue && !elseHasValue) return {};
		if (thenHasValue != elseHasValue) {
			const Flow& valued = thenHasValue ? thenFlow : elseFlow;
			const Flow& other = thenHasValue ? elseFlow : thenFlow;
			if (!isExit(other.kind)) {
				if (valued.type != ValueType::Unknown) {
					report(ErrorCode::IfValueMissing, node.children[thenHasValue ? 2 : 1]->position,
						"if と else の一方だけが値を返しています");
				}
				return unknownIfValue(node);
			}
			node.type = valued.type;
			return { FlowKind::Value, node.type };
		}

		const std::optional<ValueType> type = commonType(thenFlow.type, elseFlow.type);
		if (!type) {
			report(ErrorCode::IfTypeMismatch, node.position,
				"if の値の型 " + quoted(thenFlow.type) + " と else の値の型 " + quoted(elseFlow.type) + " を揃えられません");
			return unknownIfValue(node);
		}
		if (thenFlow.type != elseFlow.type && *type != ValueType::Unknown) {
			report(ErrorCode::IfTypeConverted, node.position, "if の値の型 " + quoted(thenFlow.type) + " と else の値の型 "
				+ quoted(elseFlow.type) + " が異なるため、" + quoted(*type) + " に変換して揃えます");
		}
		node.type = *type;
		valueNode(*node.children[1]).convertedType = *type;
		valueNode(*elseBody).convertedType = *type;
		return { FlowKind::Value, node.type };
	}

	/// <summary>値を返す if の本体で、値になるノードを返す。</summary>
	static Node& valueNode(Node& body)
	{
		return body.kind == NodeKind::Block ? *body.children.back() : body;
	}

	/// <summary>エラーのある if の結果を返す。後のエラーを抑えるため、型の分からない値とする。</summary>
	static Flow unknownIfValue(Node& node)
	{
		node.type = ValueType::Unknown;
		return { FlowKind::Value, ValueType::Unknown };
	}

	// ---- 名前 ----

	/// <summary>宣言済みの変数または引数を、内側の有効範囲から順に探す。</summary>
	const Local* findLocal(std::string_view name) const
	{
		for (auto scope = scopes_.rbegin(); scope != scopes_.rend(); ++scope) {
			if (const auto found = scope->locals.find(name); found != scope->locals.end()) return &found->second;
		}
		return nullptr;
	}

	/// <summary>参照する DLL の、パッケージの中の public な関数を探す。</summary>
	const ReferencedFunction* findReferenced(std::string_view packageName, std::string_view name) const
	{
		const auto package = referencedPackages_.find(packageName);
		if (package == referencedPackages_.end()) return nullptr;
		const auto function = package->second.find(name);
		return function == package->second.end() ? nullptr : &function->second;
	}

	/// <summary>パッケージの中の関数を探す。</summary>
	FunctionMatch findFunction(std::string_view packageName, std::string_view name) const
	{
		// ソースと DLL の両方にある場合は、重複を報告済みなので、ソースの定義を使う
		if (const auto package = packages_.find(packageName); package != packages_.end()) {
			if (const auto function = package->second.find(name); function != package->second.end()) return { function->second, false };
		}
		const ReferencedFunction* const referenced = findReferenced(packageName, name);
		return referenced ? FunctionMatch{ referenced->function, referenced->isAmbiguous } : FunctionMatch{};
	}

	/// <summary>参照する DLL の、パッケージの中に internal な関数があるかどうかを返す。</summary>
	bool isInternalOfReference(std::string_view packageName, std::string_view name) const
	{
		return std::any_of(references_.begin(), references_.end(), [&](const Reference& reference) {
			const auto package = reference.internals.find(packageName);
			return package != reference.internals.end() && package->second.contains(name);
		});
	}

	/// <summary>候補が複数あり、名前が指すものを決められないことを報告する。</summary>
	void reportAmbiguous(const Node& node, const std::string& name)
	{
		report(ErrorCode::AmbiguousName, node.position, "'" + name + "' の定義が複数のパッケージまたは DLL にあり、どれを指すか決められません");
	}

	/// <summary>参照する DLL の internal な関数を使っていることを報告する。</summary>
	void reportInaccessible(const Node& node, const std::string& name)
	{
		report(ErrorCode::InaccessibleName, node.position, "'" + name + "' は、参照する DLL の internal な関数なので使えません");
	}

	/// <summary>変数または引数の使用箇所のトークンに種類を付ける。</summary>
	void classifyLocal(const Node& node, const Local& local)
	{
		classify(node, local.isParameter ? TokenKind::Parameter : TokenKind::Variable,
			local.isConst ? TokenModifierReadonly : TokenModifierNone);
	}

	/// <summary>修飾の無い名前が指すものを探す。</summary>
	Resolved resolveName(Node& node)
	{
		if (const Local* local = findLocal(node.text)) {
			classifyLocal(node, *local);
			node.declaration = local->declaration;
			return { local, nullptr };
		}

		const FunctionInfo* found = nullptr;
		for (const std::string_view packageName : visiblePackages_[sourceIndex_]) {
			const FunctionMatch match = findFunction(packageName, node.text);
			if (!match.function) continue;
			if (found || match.isAmbiguous) {
				reportAmbiguous(node, node.text);
				return {};
			}
			found = match.function;
		}
		if (found) {
			classify(node, TokenKind::Function);
			node.declaration = found->node;
			return { nullptr, found };
		}

		const bool isDeclaredLater = std::any_of(scopes_.begin(), scopes_.end(),
			[&](const Scope& scope) { return scope.all.contains(node.text); });
		const std::vector<std::string_view>& packages = visiblePackages_[sourceIndex_];
		if (isDeclaredLater) {
			report(ErrorCode::UsedBeforeDeclaration, node.position, "変数 '" + node.text + "' を宣言より前で使っています");
		} else if (std::any_of(packages.begin(), packages.end(),
			[&](std::string_view packageName) { return isInternalOfReference(packageName, node.text); })) {
			reportInaccessible(node, node.text);
		} else {
			report(ErrorCode::NameNotFound, node.position, "'" + node.text + "' が見つかりません");
		}
		return {};
	}

	/// <summary>「a.b.c」の形の名前が指すものを探す。</summary>
	Resolved resolveMember(Node& node)
	{
		std::vector<const Node*> members;
		Node* base = &node;
		while (base->kind == NodeKind::Member) {
			members.push_back(base);
			base = base->children[0];
		}

		if (base->kind != NodeKind::Name || findLocal(base->text)) {
			// メンバーを持つ型はまだ無い
			if (checkValue(*base) != ValueType::Unknown) {
				report(ErrorCode::NameNotFound, members.back()->namePosition, "メンバー '" + members.back()->text + "' が見つかりません");
			}
			return {};
		}

		std::string packageName = base->text;
		for (size_t i = members.size() - 1; i > 0; --i) {
			packageName += '.';
			packageName += members[i]->text;
		}
		const FunctionMatch match = findFunction(packageName, node.text);
		if (!match.function || match.isAmbiguous) {
			const std::string name = packageName + "." + node.text;
			if (match.isAmbiguous) {
				reportAmbiguous(node, name);
			} else if (isInternalOfReference(packageName, node.text)) {
				reportInaccessible(node, name);
			} else {
				report(ErrorCode::NameNotFound, node.position, "'" + name + "' が見つかりません");
			}
			return {};
		}
		classify(*base, TokenKind::Package);
		for (size_t i = members.size() - 1; i > 0; --i) {
			classify(*members[i], TokenKind::Package);
		}
		classify(node, TokenKind::Function);
		node.declaration = match.function->node;
		return { nullptr, match.function };
	}

	// ---- 式 ----

	/// <summary>値が必要な場所の式を調べる。</summary>
	ValueType checkValue(Node& node)
	{
		if (checkExpression(node) == ValueType::None) {
			report(ErrorCode::NoValue, node.position, "値を返さない関数の呼び出しを、値として使っています");
			node.type = ValueType::Unknown;
		}
		return node.type;
	}

	/// <summary>式を調べ、型を決める。</summary>
	/// <returns>式の型。値を返さない関数の呼び出しの場合は None。</returns>
	ValueType checkExpression(Node& node)
	{
		const DepthGuard guard(depth_);
		node.type = expressionType(node);
		return node.type;
	}

	/// <summary>式の種類ごとの処理を行い、型を返す。</summary>
	ValueType expressionType(Node& node)
	{
		switch (node.kind) {
		case NodeKind::IntegerLiteral:
			return integerLiteralType(node, false);
		case NodeKind::FloatLiteral:
			return floatLiteralType(node);
		case NodeKind::BoolLiteral:
			return ValueType::Bool;
		case NodeKind::StringLiteral:
			if (node.detail.empty()) return stringType();
			return node.detail == "u8" ? ValueType::String8 : node.detail == "u16" ? ValueType::String16 : ValueType::String32;
		case NodeKind::Name:
			return nameType(node, resolveName(node));
		case NodeKind::Member:
			return nameType(node, resolveMember(node));
		case NodeKind::Parenthesized:
			return checkExpression(*node.children[0]);
		case NodeKind::Prefix:
			return prefixType(node);
		case NodeKind::Postfix:
			return incrementType(node);
		case NodeKind::Binary:
			return binaryChainType(node);
		case NodeKind::Assignment:
			return assignmentType(node);
		case NodeKind::Call:
			return callType(node);
		case NodeKind::Cast:
			return castType(node);
		case NodeKind::IfExpression:
			return ifExpressionType(node);
		case NodeKind::Index:
			checkValue(*node.children[0]);
			checkValue(*node.children[1]);
			return ValueType::Unknown; // 未対応の構文として、構文解析で報告済み
		default:
			return ValueType::Unknown;
		}
	}

	/// <summary>整数リテラルの型を返し、値の範囲を調べる。</summary>
	/// <param name="node">リテラルのノード。</param>
	/// <param name="isNegative">直前に単項の - があるかどうか。</param>
	ValueType integerLiteralType(Node& node, bool isNegative)
	{
		uint64_t value = 0;
		const char* end = node.text.data() + node.text.size();
		const auto [suffix, error] = std::from_chars(node.text.data(), end, value);
		ValueType type = intType();
		if (suffix != end) {
			// 接尾辞は i32 や u8 の形
			const std::string name = (*suffix == 'i' ? "int" : "uint") + std::string(suffix + 1, end);
			type = findType(name).value_or(ValueType::Unknown);
			if (type == ValueType::Unknown) return type;
		}

		node.integerValue = value;
		const uint32_t bits = integerBits(type);
		uint64_t limit = isSigned(type) ? (uint64_t{ 1 } << (bits - 1)) - 1 : UINT64_MAX >> (64 - bits);
		if (isNegative) limit = isSigned(type) ? limit + 1 : 0;
		if (error != std::errc{} || value > limit) {
			report(ErrorCode::IntegerOutOfRange, node.position,
				"整数リテラル '" + std::string(isNegative ? "-" : "") + node.text + "' の値が " + quoted(type) + " の範囲に収まりません");
		}
		return type;
	}

	/// <summary>浮動小数リテラルの型を返し、値の範囲を調べる。</summary>
	ValueType floatLiteralType(Node& node)
	{
		// 小数点の文字がロケールで変わらないようにする
		static const _locale_t locale = _create_locale(LC_ALL, "C");
		const size_t suffix = node.text.find('f');
		const std::string digits = node.text.substr(0, suffix);
		const bool isFloat = suffix != std::string::npos && node.text.substr(suffix) == "f32";
		node.floatValue = isFloat ? _strtof_l(digits.c_str(), nullptr, locale) : _strtod_l(digits.c_str(), nullptr, locale);
		const ValueType type = isFloat ? ValueType::Float : ValueType::Double;
		if (std::isinf(node.floatValue)) {
			report(ErrorCode::FloatOutOfRange, node.position, "浮動小数リテラル '" + node.text + "' の値が " + quoted(type) + " の範囲に収まりません");
		}
		return type;
	}

	/// <summary>名前を値として使う式の型を返す。</summary>
	ValueType nameType(const Node& node, const Resolved& resolved)
	{
		if (resolved.local) return resolved.local->type;
		if (resolved.function) {
			report(ErrorCode::NameNotFound, node.position, "'" + node.text + "' は関数なので、変数のように値として使えません");
		}
		return ValueType::Unknown;
	}

	/// <summary>前置の単項演算の型を返す。</summary>
	ValueType prefixType(Node& node)
	{
		const std::string& op = node.text;
		Node& operand = *node.children[0];
		if (op == "++" || op == "--") return incrementType(node);
		if (op == "-" && operand.kind == NodeKind::IntegerLiteral) {
			operand.type = integerLiteralType(operand, true);
			return operand.type;
		}

		const ValueType type = checkValue(operand);
		if (op == "$") return ValueType::Unknown; // 未対応の構文として、構文解析で報告済み
		if (type == ValueType::Unknown) return type;
		if (op == "!") {
			if (type == ValueType::Bool) return type;
			reportOperand(ErrorCode::LogicalOperand, node, "bool", type);
		} else if (op == "~") {
			if (isInteger(type)) return type;
			reportOperand(ErrorCode::BitOperand, node, "整数", type);
		} else {
			if (isNumeric(type)) return type;
			reportOperand(ErrorCode::ArithmeticOperand, node, "整数と浮動小数", type);
		}
		return ValueType::Unknown;
	}

	/// <summary>演算子に使えない型の値を報告する。</summary>
	void reportOperand(ErrorCode code, const Node& node, std::string_view expected, ValueType actual)
	{
		report(code, node.namePosition, "演算子 '" + node.text + "' は" + std::string(expected) + "に使います。" + quoted(actual) + " には使えません");
	}

	/// <summary>両側の型の組み合わせが正しくないことを報告する。</summary>
	void reportOperandPair(ErrorCode code, const Node& node, ValueType left, ValueType right, std::string_view reason)
	{
		report(code, node.namePosition,
			"演算子 '" + node.text + "' の左側の型 " + quoted(left) + " と右側の型 " + quoted(right) + std::string(reason));
	}

	/// <summary>インクリメントまたはデクリメントの型を返す。</summary>
	ValueType incrementType(Node& node)
	{
		const ValueType type = checkTarget(*node.children[0]);
		if (type == ValueType::Unknown || isInteger(type)) return type;
		reportOperand(ErrorCode::IncrementOperand, node, "整数", type);
		return ValueType::Unknown;
	}

	/// <summary>代入や ++・-- の対象を調べ、型を返す。</summary>
	ValueType checkTarget(Node& target)
	{
		Node& node = withoutParentheses(target);
		if (node.kind != NodeKind::Name) {
			if (checkValue(node) != ValueType::Unknown) reportNotAssignable(node);
			return ValueType::Unknown;
		}

		const Resolved resolved = resolveName(node);
		if (resolved.function) reportNotAssignable(node);
		if (!resolved.local) return ValueType::Unknown;
		if (resolved.local->isConst) {
			report(resolved.local->isParameter ? ErrorCode::ConstParameterModified : ErrorCode::ConstVariableModified, node.position,
				std::string("const の") + (resolved.local->isParameter ? "引数" : "変数") + " '" + node.text + "' は変更できません");
		}
		for (Node* outer = &target; outer != &node; outer = outer->children[0]) {
			outer->type = resolved.local->type;
		}
		node.type = resolved.local->type;
		return node.type;
	}

	/// <summary>変更できない式を変更していることを報告する。</summary>
	void reportNotAssignable(const Node& node)
	{
		report(ErrorCode::NotAssignable, node.position, "変更できる式ではありません");
	}

	/// <summary>左に連なる二項演算の型を返す。長い式で再帰が深くならないように、左側は繰り返しで処理する。</summary>
	ValueType binaryChainType(Node& node)
	{
		std::vector<Node*> chain;
		Node* first = &node;
		while (first->kind == NodeKind::Binary) {
			chain.push_back(first);
			first = first->children[0];
		}
		ValueType type = checkValue(*first);
		for (auto item = chain.rbegin(); item != chain.rend(); ++item) {
			const ValueType right = checkValue(*(*item)->children[1]);
			type = binaryType(**item, (*item)->text, type, right);
			(*item)->type = type;
		}
		return type;
	}

	/// <summary>二項演算の型を返す。</summary>
	/// <param name="node">Binary または Assignment のノード。</param>
	/// <param name="op">演算子。複合代入の場合は '=' を除いたもの。</param>
	/// <param name="left">左側の型。</param>
	/// <param name="right">右側の型。</param>
	ValueType binaryType(const Node& node, std::string_view op, ValueType left, ValueType right)
	{
		if (op == "<<" || op == ">>") return shiftType(node, left, right);
		if (op == "==" || op == "!=") {
			if (left != right && left != ValueType::Unknown && right != ValueType::Unknown) {
				reportOperandPair(ErrorCode::EqualityTypeMismatch, node, left, right, " が異なります");
			}
			return ValueType::Bool;
		}
		if (op == "&&" || op == "||" || op == "^^") {
			checkOperands(ErrorCode::LogicalOperand, node, "bool", left, right, [](ValueType type) { return type == ValueType::Bool; });
			return ValueType::Bool;
		}
		if (op == "&" || op == "|" || op == "^") {
			if (!checkOperands(ErrorCode::BitOperand, node, "整数", left, right, isInteger)) return ValueType::Unknown;
			if (left == right) return left;
			reportOperandPair(ErrorCode::BitTypeMismatch, node, left, right, " が異なります");
			return ValueType::Unknown;
		}

		const bool isComparison = op == "<" || op == "<=" || op == ">" || op == ">=";
		const ValueType failed = isComparison ? ValueType::Bool : ValueType::Unknown;
		if (!checkOperands(isComparison ? ErrorCode::ComparisonOperand : ErrorCode::ArithmeticOperand, node, "整数と浮動小数",
			left, right, isNumeric)) {
			return failed;
		}
		const std::optional<ValueType> type = commonType(left, right);
		if (!type) {
			reportOperandPair(isComparison ? ErrorCode::ComparisonTypeMismatch : ErrorCode::ArithmeticTypeMismatch, node,
				left, right, " を揃えられません");
			return failed;
		}
		node.children[0]->convertedType = *type;
		node.children[1]->convertedType = *type;
		return isComparison ? ValueType::Bool : *type;
	}

	/// <summary>両側の値を演算子に使えるかどうかを調べる。使えない場合は 1 件だけ報告する。</summary>
	/// <returns>両側の型が決まっていて、どちらも使える場合は true。</returns>
	template <typename Predicate>
	bool checkOperands(ErrorCode code, const Node& node, std::string_view expected, ValueType left, ValueType right, Predicate isAllowed)
	{
		for (const ValueType type : { left, right }) {
			if (type != ValueType::Unknown && !isAllowed(type)) {
				reportOperand(code, node, expected, type);
				return false;
			}
		}
		return left != ValueType::Unknown && right != ValueType::Unknown;
	}

	/// <summary>ビットシフトの型を返す。</summary>
	ValueType shiftType(const Node& node, ValueType left, ValueType right)
	{
		if (left != ValueType::Unknown && !isInteger(left)) {
			reportOperand(ErrorCode::BitOperand, node, "整数", left);
			left = ValueType::Unknown;
		}
		Node& amount = *node.children[1];
		if (right != ValueType::Unknown && (!isInteger(right) || isSigned(right))) {
			report(ErrorCode::ShiftAmountType, amount.position, "シフト量の型が " + quoted(right) + " です。符号なし整数が必要です");
		} else if (left != ValueType::Unknown) {
			const std::optional<uint64_t> value = constantShiftAmount(amount);
			if (value && *value >= integerBits(left)) {
				report(ErrorCode::ShiftAmountTooLarge, amount.position,
					"シフト量が、左側の型 " + quoted(left) + " のビット数以上です");
			}
		}
		return left;
	}

	/// <summary>シフト量が整数リテラルの場合に、その値を返す。</summary>
	static std::optional<uint64_t> constantShiftAmount(Node& amount)
	{
		const Node& node = withoutParentheses(amount);
		if (node.kind != NodeKind::IntegerLiteral) return std::nullopt;
		uint64_t value = 0;
		const auto result = std::from_chars(node.text.data(), node.text.data() + node.text.size(), value);
		// 範囲外の値は、リテラルのエラーとして報告済み
		if (result.ec != std::errc{} || value > UINT64_MAX >> (64 - integerBits(node.type))) return std::nullopt;
		return value;
	}

	/// <summary>代入の型を返す。</summary>
	ValueType assignmentType(Node& node)
	{
		const ValueType left = checkTarget(*node.children[0]);
		const ValueType right = checkValue(*node.children[1]);
		if (node.text == "=") {
			checkAssignable(*node.children[1], right, left);
			return left;
		}
		const std::string_view op = std::string_view(node.text).substr(0, node.text.size() - 1);
		const ValueType result = binaryType(node, op, left, right);
		// 論理演算の結果は必ず bool で、左側が bool でない場合は報告済み
		if (result != ValueType::Bool && !canConvert(result, left)) {
			report(ErrorCode::CompoundAssignmentTypeMismatch, node.namePosition,
				"演算した結果の型 " + quoted(result) + " を、左側の型 " + quoted(left) + " へ暗黙的に変換できません");
		}
		return left;
	}

	/// <summary>関数呼び出しの型を返す。</summary>
	ValueType callType(Node& node)
	{
		Node& callee = withoutParentheses(*node.children[0]);
		const FunctionInfo* function = nullptr;
		if (callee.kind == NodeKind::Name || callee.kind == NodeKind::Member) {
			const Resolved resolved = callee.kind == NodeKind::Name ? resolveName(callee) : resolveMember(callee);
			function = resolved.function;
			if (resolved.local) reportNotFunction(callee);
		} else if (checkValue(callee) != ValueType::Unknown) {
			reportNotFunction(callee);
		}

		const size_t count = node.children.size() - 1;
		const bool isCountCorrect = function && function->parameters.size() == count;
		for (size_t i = 0; i < count; ++i) {
			Node& argument = *node.children[i + 1];
			const ValueType type = checkValue(argument);
			if (!isCountCorrect) continue;
			if (canConvert(type, function->parameters[i])) {
				argument.convertedType = function->parameters[i];
			} else {
				report(ErrorCode::ArgumentTypeMismatch, argument.position,
					"引数の型 " + quoted(function->parameters[i]) + " へ、" + quoted(type) + " から暗黙的に変換できません");
			}
		}
		if (!function) return ValueType::Unknown;
		if (!isCountCorrect) {
			report(ErrorCode::ArgumentCountMismatch, node.position, "関数 '" + function->node->text + "' の引数は "
				+ std::to_string(function->parameters.size()) + " 個ですが、" + std::to_string(count) + " 個指定されています");
		}
		return function->returnType;
	}

	/// <summary>関数ではないものを呼び出していることを報告する。</summary>
	void reportNotFunction(const Node& node)
	{
		report(ErrorCode::NotFunction, node.position, "関数ではないものを呼び出しています");
	}

	/// <summary>cast の型を返す。</summary>
	ValueType castType(Node& node)
	{
		const ValueType to = resolveType(*node.children[0]);
		const ValueType from = checkValue(*node.children[1]);
		if (!canCast(from, to)) {
			report(ErrorCode::InvalidCast, node.position, quoted(from) + " から " + quoted(to) + " へは変換できません");
		}
		return to;
	}

	/// <summary>if 式の型を返す。</summary>
	ValueType ifExpressionType(Node& node)
	{
		const Flow flow = checkIf(node, true);
		if (flow.kind == FlowKind::Value) return flow.type;
		report(ErrorCode::IfExpressionWithoutValue, node.position, "値を返さない if を、式の中で値として使っています");
		return ValueType::Unknown;
	}

	std::vector<SemanticSource>& sources_;
	const std::vector<Reference>& references_;
	const Options& options_;
	std::deque<FunctionInfo> functions_;
	std::map<std::string_view, Package, std::less<>> packages_;
	std::map<std::string_view, std::unordered_map<std::string_view, ReferencedFunction>, std::less<>> referencedPackages_;
	std::vector<std::vector<std::string_view>> visiblePackages_;
	std::vector<const FunctionInfo*> entrypoints_;

	// 処理中のソースと関数の状態
	size_t sourceIndex_ = 0;
	const FunctionInfo* function_ = nullptr;
	std::vector<Scope> scopes_;
	std::vector<bool> loops_; // 繰り返しごとの、それを終了する break があるかどうか
	int depth_ = 0;
};

} // namespace

void analyzeSemantics(std::vector<SemanticSource>& sources, const std::vector<Reference>& references, const Options& options)
{
	Analyzer(sources, references, options).run();
}

} // namespace yca
