// ast.cpp : 構文木
#include "pch.h"
#include "ast.h"

namespace yca {
namespace {

/// <summary>ノードの種類の名前を返す。</summary>
std::string_view kindName(NodeKind kind)
{
	switch (kind) {
	case NodeKind::CompilationUnit: return "CompilationUnit";
	case NodeKind::PackageDeclaration: return "Package";
	case NodeKind::UsingDeclaration: return "Using";
	case NodeKind::ImportDeclaration: return "Import";
	case NodeKind::ExternFunction: return "ExternFunction";
	case NodeKind::Function: return "Function";
	case NodeKind::ParameterList: return "ParameterList";
	case NodeKind::Parameter: return "Parameter";
	case NodeKind::Type: return "Type";
	case NodeKind::Block: return "Block";
	case NodeKind::Variable: return "Variable";
	case NodeKind::ExpressionStatement: return "ExpressionStatement";
	case NodeKind::IfStatement: return "IfStatement";
	case NodeKind::IfExpression: return "IfExpression";
	case NodeKind::While: return "While";
	case NodeKind::Loop: return "Loop";
	case NodeKind::For: return "For";
	case NodeKind::Break: return "Break";
	case NodeKind::Continue: return "Continue";
	case NodeKind::Return: return "Return";
	case NodeKind::IntegerLiteral: return "Integer";
	case NodeKind::FloatLiteral: return "Float";
	case NodeKind::BoolLiteral: return "Bool";
	case NodeKind::StringLiteral: return "String";
	case NodeKind::Name: return "Name";
	case NodeKind::Parenthesized: return "Parenthesized";
	case NodeKind::Prefix: return "Prefix";
	case NodeKind::Postfix: return "Postfix";
	case NodeKind::Binary: return "Binary";
	case NodeKind::Assignment: return "Assignment";
	case NodeKind::Call: return "Call";
	case NodeKind::Index: return "Index";
	case NodeKind::Member: return "Member";
	case NodeKind::Cast: return "Cast";
	case NodeKind::Error: return "Error";
	case NodeKind::Reference: return "Reference";
	case NodeKind::ReferencePackage: return "ReferencePackage";
	case NodeKind::ReferenceFunction: return "ReferenceFunction";
	case NodeKind::Struct: return "Struct";
	case NodeKind::Field: return "Field";
	case NodeKind::Enum: return "Enum";
	case NodeKind::EnumMember: return "EnumMember";
	case NodeKind::StructInitializer: return "StructInitializer";
	case NodeKind::FieldInitializer: return "FieldInitializer";
	case NodeKind::SizeOf: return "SizeOf";
	case NodeKind::AddressOf: return "AddressOf";
	case NodeKind::ReferenceStruct: return "ReferenceStruct";
	case NodeKind::ReferenceEnum: return "ReferenceEnum";
	case NodeKind::Class: return "Class";
	case NodeKind::BaseList: return "BaseList";
	case NodeKind::Property: return "Property";
	case NodeKind::Setter: return "Setter";
	case NodeKind::Constructor: return "Constructor";
	case NodeKind::BaseInitializer: return "BaseInitializer";
	case NodeKind::Destructor: return "Destructor";
	case NodeKind::Method: return "Method";
	case NodeKind::ClassFunction: return "ClassFunction";
	case NodeKind::This: return "This";
	case NodeKind::New: return "New";
	case NodeKind::ArrayLiteral: return "ArrayLiteral";
	case NodeKind::Move: return "Move";
	case NodeKind::Swap: return "Swap";
	case NodeKind::NullLiteral: return "NullLiteral";
	case NodeKind::NullTest: return "NullTest";
	case NodeKind::Throw: return "Throw";
	case NodeKind::Try: return "Try";
	case NodeKind::Catch: return "Catch";
	case NodeKind::Finally: return "Finally";
	case NodeKind::Interface: return "Interface";
	case NodeKind::InterfaceMethod: return "InterfaceMethod";
	case NodeKind::InterfaceProperty: return "InterfaceProperty";
	case NodeKind::ReferenceClass: return "ReferenceClass";
	case NodeKind::ReferenceInterface: return "ReferenceInterface";
	case NodeKind::ReferenceProperty: return "ReferenceProperty";
	case NodeKind::ReferenceConstructor: return "ReferenceConstructor";
	case NodeKind::ReferenceMethod: return "ReferenceMethod";
	case NodeKind::ComInterface: return "ComInterface";
	case NodeKind::ReferenceComInterface: return "ReferenceComInterface";
	case NodeKind::ComOperation: return "ComOperation";
	case NodeKind::FunctionPointer: return "FunctionPointer";
	case NodeKind::ReferenceFunctionPointer: return "ReferenceFunctionPointer";
	case NodeKind::CharacterLiteral: return "CharacterLiteral";
	case NodeKind::Substring: return "Substring";
	}
	return "?";
}

/// <summary>アクセス修飾子の名前を返す。</summary>
std::string_view accessName(Access access)
{
	switch (access) {
	case Access::None: break;
	case Access::Public: return "public";
	case Access::Internal: return "internal";
	case Access::Publicted: return "publicted";
	case Access::Protected: return "protected";
	case Access::Intected: return "intected";
	case Access::Instance: return "instance";
	case Access::Inside: return "inside";
	case Access::Private: return "private";
	case Access::Owner: return "owner";
	}
	return "";
}

/// <summary>文字列を " で囲んで追加する。制御文字は 1 行に収まるように置き換える。</summary>
void appendQuoted(std::string& out, std::string_view text)
{
	constexpr std::string_view hexDigits = "0123456789ABCDEF";
	out += '"';
	for (const char c : text) {
		const auto byte = static_cast<uint8_t>(c);
		if (c == '"' || c == '\\') {
			out += '\\';
			out += c;
		} else if (c == '\n') {
			out += "\\n";
		} else if (c == '\r') {
			out += "\\r";
		} else if (c == '\t') {
			out += "\\t";
		} else if (byte < 0x20 || byte == 0x7F) {
			out += "\\u{";
			out += hexDigits[byte >> 4];
			out += hexDigits[byte & 0x0F];
			out += '}';
		} else {
			out += c;
		}
	}
	out += '"';
}

/// <summary>ノード 1 つ分の内容（子ノードを除く）を追加する。</summary>
void appendNode(std::string& out, const Node& node)
{
	out += kindName(node.kind);
	if (node.access != Access::None) {
		out += ' ';
		out += accessName(node.access);
	}
	if (node.has(NodeFlagStatic)) out += " static";
	if (node.has(NodeFlagReadonly)) out += " readonly";
	if (node.isConst) out += " const";
	if (node.has(NodeFlagOwner)) out += " $";

	const bool isQuoted = node.kind == NodeKind::StringLiteral || node.kind == NodeKind::ImportDeclaration;
	if (isQuoted) {
		out += ' ';
		appendQuoted(out, node.text);
	} else if (!node.text.empty()) {
		out += ' ';
		out += node.text;
	}
	if (node.has(NodeFlagNullable)) out += '?';
	if (!node.detail.empty()) {
		if (node.kind == NodeKind::ExternFunction) {
			out += " as ";
			appendQuoted(out, node.detail);
		} else {
			out += ' ';
			out += node.detail;
		}
	}
	out += " (" + std::to_string(node.position.line) + "," + std::to_string(node.position.column) + ")";
	if (node.type != ValueType::None) {
		out += " : ";
		out += typeName(node.type);
		if (node.convertedType != ValueType::None && node.convertedType != node.type) {
			out += " -> ";
			out += typeName(node.convertedType);
		}
	}
}

} // namespace

NodeKind Node::getKind() const noexcept
{
	return kind;
}

ValueType Node::getType() const noexcept
{
	return type.kind;
}

ValueType Node::getConvertedType() const noexcept
{
	return convertedType == ValueType::None ? type.kind : convertedType.kind;
}

Location Node::getLocation() const noexcept
{
	return { position.line, position.column };
}

Access Node::getAccess() const noexcept
{
	return access;
}

bool Node::isConstant() const noexcept
{
	return isConst;
}

const char* Node::getText(uint32_t* length) const noexcept
{
	if (length) *length = static_cast<uint32_t>(text.size());
	return text.data();
}

const char* Node::getDetail(uint32_t* length) const noexcept
{
	if (length) *length = static_cast<uint32_t>(detail.size());
	return detail.data();
}

uint64_t Node::getIntegerValue() const noexcept
{
	return integerValue;
}

double Node::getFloatValue() const noexcept
{
	return floatValue;
}

const INode* Node::getDeclaration() const noexcept
{
	return declaration;
}

uint32_t Node::getChildCount() const noexcept
{
	return static_cast<uint32_t>(children.size());
}

const INode* Node::getChild(uint32_t index) const noexcept
{
	return index < children.size() ? children[index] : nullptr;
}

Location Node::getEndLocation() const noexcept
{
	const SourcePosition& end = kind == NodeKind::Block ? namePosition : position;
	return { end.line, end.column };
}

const INode* Node::getTypeDeclaration() const noexcept
{
	return type.declaration;
}

uint32_t Node::getFlags() const noexcept
{
	return type.isNullable ? flags | NodeFlagNullable : flags;
}

const INode* Node::getConvertedTypeDeclaration() const noexcept
{
	return convertedType == ValueType::None ? type.declaration : convertedType.declaration;
}

Node* Ast::create(NodeKind kind, const SourcePosition& position, std::string_view text, std::initializer_list<Node*> children)
{
	Node& node = nodes_.emplace_back();
	node.kind = kind;
	node.position = position;
	node.namePosition = position;
	node.text = text;
	node.children = children;
	return &node;
}

std::string Ast::dump() const
{
	struct Item {
		const Node* node;
		size_t depth;
	};

	std::string out;
	std::vector<Item> stack;
	if (root) stack.push_back({ root, 0 });

	// a + b + c + ... のような式は木が深くなるので、再帰を使わない
	while (!stack.empty()) {
		const Item item = stack.back();
		stack.pop_back();
		out.append(item.depth * 2, ' ');
		if (!item.node) {
			out += "(none)\n";
			continue;
		}
		appendNode(out, *item.node);
		out += '\n';
		for (auto child = item.node->children.rbegin(); child != item.node->children.rend(); ++child) {
			stack.push_back({ *child, item.depth + 1 });
		}
	}
	return out;
}

} // namespace yca
