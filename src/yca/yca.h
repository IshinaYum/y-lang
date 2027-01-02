// yca.h : yca.dll の公開 API
//
// 文字列はすべて UTF-8 で、ポインタと長さ（バイト数）の組で受け渡す。終端の '\0' には頼らない。
// 設計は docs/implementation/yca-api.md を参照。
#pragma once
#include <cstdint>

#ifdef YCA_EXPORTS
#define YCA_API __declspec(dllexport)
#else
#define YCA_API __declspec(dllimport)
#endif

/// <summary>公開 API のバージョン。ycaCreateAnalyzer に渡す。</summary>
#define YCA_API_VERSION 2u

namespace yca {

/// <summary>呼び出しの結果。ソースコードの誤りは Status ではなく Diagnostic で伝える。</summary>
enum class Status : int32_t {
	Ok = 0,                 // 成功
	InvalidArgument = 1,    // 引数が正しくない
	UnsupportedVersion = 2, // 対応していない API バージョン
	InvalidState = 3,       // 呼び出しの順序が正しくない
	OutOfMemory = 4,        // メモリ不足
	NestingTooDeep = 5,     // ソースコードの入れ子が、解析できる深さを超えている
	InternalError = 6,      // 内部エラー
	InvalidMetadata = 7,    // 参照する DLL のメタデータが壊れている
	UnsupportedMetadata = 8, // 参照する DLL のメタデータが、対応していないバージョンである
	AbiMismatch = 9,        // 参照する DLL の間で、ABI ID が合わない
};

/// <summary>int がどの型のエイリアスになるか（--int-type）。</summary>
enum class IntType : uint32_t {
	Int32 = 0,
	Int64 = 1,
};

/// <summary>char がどの型のエイリアスになるか（--char-type）。</summary>
enum class CharType : uint32_t {
	Char16 = 0,
	Char8 = 1,
	Char32 = 2,
};

/// <summary>string がどの型のエイリアスになるか（--string-type）。</summary>
enum class StringType : uint32_t {
	String16 = 0,
	String8 = 1,
	String32 = 2,
};

/// <summary>文字列リテラルの行継続で文字列に含める改行（--string-newline）。</summary>
enum class StringNewline : uint32_t {
	Lf = 0,
	CrLf = 1,
};

/// <summary>解析の指定。メンバーの追加は末尾だけに行う。</summary>
struct Options {
	/// <summary>この構造体のサイズ。</summary>
	uint32_t size = sizeof(Options);
	/// <summary>int のエイリアス先。</summary>
	IntType intType = IntType::Int32;
	/// <summary>char のエイリアス先。</summary>
	CharType charType = CharType::Char16;
	/// <summary>string のエイリアス先。</summary>
	StringType stringType = StringType::String16;
	/// <summary>文字列リテラルに含める改行。</summary>
	StringNewline stringNewline = StringNewline::Lf;
	/// <summary>0 以外の場合、字句エラーや構文エラーがあっても意味解析を続ける。意味エラーは報告しない。</summary>
	uint32_t continueOnSyntaxError = 0;
	/// <summary>0 以外の場合、entrypoint 関数がないことをエラーにする（--target=exe）。</summary>
	uint32_t requireEntrypoint = 0;
};

/// <summary>診断の種類。</summary>
enum class Severity : uint32_t {
	Error = 0,
	Warning = 1,
};

/// <summary>診断 1 件。</summary>
struct Diagnostic {
	/// <summary>ソースの番号（addSource を呼んだ順。0 から）。</summary>
	uint32_t sourceIndex;
	/// <summary>診断コード（docs/specs/errors.md の code）。</summary>
	uint32_t code;
	/// <summary>種類。</summary>
	Severity severity;
	/// <summary>行（1 から）。</summary>
	uint32_t line;
	/// <summary>列（1 から。Unicode コードポイント数）。</summary>
	uint32_t column;
	/// <summary>メッセージの長さ（バイト数）。</summary>
	uint32_t messageLength;
	/// <summary>メッセージ。</summary>
	const char* message;
};

/// <summary>トークンの種類。値を追加することがあるので、未知の値は Identifier と同じように扱うこと。</summary>
enum class TokenKind : uint32_t {
	Unknown = 0,
	Comment = 1,
	Keyword = 2,
	PrimitiveType = 3,
	Number = 4,
	String = 5,
	Operator = 6,
	Punctuation = 7,
	Identifier = 8,
	Package = 9,
	Class = 10,
	Struct = 11,
	Interface = 12,
	Enum = 13,
	Function = 14,
	Method = 15,
	Property = 16,
	Variable = 17,
	Parameter = 18,
	EnumMember = 19,
};

/// <summary>トークンの修飾。ビットを組み合わせて使う。</summary>
enum TokenModifier : uint32_t {
	TokenModifierNone = 0,
	TokenModifierDeclaration = 1,
	TokenModifierReadonly = 2,
	TokenModifierStatic = 4,
};

/// <summary>トークン 1 件。配列で返すため、メンバーを追加しない。</summary>
struct Token {
	/// <summary>ソースの先頭からの位置（UTF-8 のバイト数。BOM を含む）。</summary>
	uint32_t offset;
	/// <summary>長さ（UTF-8 のバイト数）。</summary>
	uint32_t length;
	/// <summary>種類。</summary>
	TokenKind kind;
	/// <summary>修飾（TokenModifier の組み合わせ）。</summary>
	uint32_t modifiers;
};

/// <summary>解析がどこまで終わったか。</summary>
enum class AnalysisStage : uint32_t {
	Syntax = 0,   // 構文解析まで
	Semantic = 1, // 意味解析まで（字句エラーと構文エラーがない場合だけ）
};

/// <summary>式の型。エイリアス（int など）は解決済みの型で表す。</summary>
enum class ValueType : uint32_t {
	None = 0, // 値がない
	Unknown = 1, // エラーのため決まらない（後のエラーを抑えるため、どの検査も通す）
	Int8 = 2,
	Int16 = 3,
	Int32 = 4,
	Int64 = 5,
	UInt8 = 6,
	UInt16 = 7,
	UInt32 = 8,
	UInt64 = 9,
	Float = 10,
	Double = 11,
	Bool = 12,
	Char8 = 13,
	Char16 = 14,
	Char32 = 15,
	String8 = 16,
	String16 = 17,
	String32 = 18,
	Handle = 19,
	Struct = 20, // 構造体。宣言は INode::getTypeDeclaration
	Enum = 21, // 列挙。値は uint32。宣言は INode::getTypeDeclaration
	VariablePointer = 22, // addressof（変数）の結果
	FunctionPointer = 23, // addressof（関数）の結果。受け取り先が関数ポインタ型の場合は、NamedFunctionPointer
	Class = 24, // クラス。値はオブジェクトへのポインタ。宣言は INode::getTypeDeclaration
	Interface = 25, // インタフェース
	Array = 26, // 配列。値はオブジェクトへのポインタ。INode::getTypeDeclaration は、要素の型を子ノードに持つ Type
	ComInterface = 27, // COM インタフェース。値は COM インタフェースポインタ。宣言は INode::getTypeDeclaration
	NamedFunctionPointer = 28, // 名前を宣言した関数ポインタ型。値は関数のアドレス。宣言は INode::getTypeDeclaration
};

/// <summary>
/// ノードの種類。コメントは「text の内容 [子ノードの並び]」を表す。
/// 「?」の付いた子ノードは省略可能で、省略した場合は nullptr が入る（子ノードの番号は変わらない）。
/// 値を追加することはあるが、既存の値と、既存の種類の子ノードの意味は変えない。
/// </summary>
enum class NodeKind : uint32_t {
	CompilationUnit = 0, // [宣言...]
	PackageDeclaration = 1, // パッケージ名
	UsingDeclaration = 2, // パッケージ名
	ImportDeclaration = 3, // DLL のパス [ExternFunction...]
	ExternFunction = 4, // 関数名 [ParameterList, 戻り値の型?]。detail は as で指定した DLL 内の名前（省略した場合は空）
	Function = 5, // 関数名 [ParameterList, 戻り値の型?, Block]。「$」付きの場合は NodeFlagOwner
	ParameterList = 6, // [Parameter...]
	Parameter = 7, // 引数名 [型]。「$」付きの場合は NodeFlagOwner
	Type = 8, // 型名 [型引数?]。配列は、「T[]」と書いた場合も「array」 [要素の型]。要素の const は isConstant、「$」は NodeFlagOwner
	Block = 9, // [文...]。末尾が式そのもの（ExpressionStatement でない）の場合は、それがブロックの値
	Variable = 10, // 変数名 [型?, 初期値]。「$」付きの場合は NodeFlagOwner
	ExpressionStatement = 11, // [式]。セミコロンで終わる式
	IfStatement = 12, // [条件式, 本体, else の本体?]
	IfExpression = 13, // [条件式, 値, else の値?]
	While = 14, // [条件式, 本体]
	Loop = 15, // [本体, 後置の条件式?]
	For = 16, // [初期化?, 条件式?, 更新式?, 本体]
	Break = 17,
	Continue = 18,
	Return = 19, // [式?]
	IntegerLiteral = 20, // 接尾辞を含む文字列
	FloatLiteral = 21, // 接尾辞を含む文字列
	BoolLiteral = 22, // true / false
	StringLiteral = 23, // 内容。detail は接尾辞
	Name = 24, // 名前
	Parenthesized = 25, // [式]
	Prefix = 26, // 演算子 [式]
	Postfix = 27, // 演算子 [式]
	Binary = 28, // 演算子 [左, 右]。文字列を連結し、所有権を受け取り先に渡す場合は NodeFlagOwner
	Assignment = 29, // 演算子 [左, 右]
	Call = 30, // [呼び出す式, 引数...]。関数ポインタを通した呼び出しの場合は、呼び出す式の型が NamedFunctionPointer
	Index = 31, // [配列または文字列, 添え字]
	Member = 32, // メンバー名 [式]。配列と文字列の length・handle の場合、getDeclaration は nullptr
	Cast = 33, // [型, 式]
	Error = 34, // 解析できなかった部分
	Reference = 35, // 参照する DLL のファイル名 [ReferencePackage...]。detail は、小文字の UUID で表した ABI ID（無い場合は空）
	ReferencePackage = 36, // パッケージ名 [ReferenceFunction・ReferenceStruct・ReferenceEnum・ReferenceClass...]。public な定義だけを含む
	ReferenceFunction = 37, // 関数名 [ParameterList, 戻り値の型?]
	Struct = 38, // 構造体名 [継承元の型?, Field...]
	Field = 39, // フィールド名 [型]
	Enum = 40, // 列挙名 [EnumMember...]
	EnumMember = 41, // メンバー名 [値の式?]。getIntegerValue は、自動採番した後の値
	StructInitializer = 42, // [FieldInitializer...]。書いた順
	FieldInitializer = 43, // フィールド名 [値]
	SizeOf = 44, // [型]
	AddressOf = 45, // [Name]
	ReferenceStruct = 46, // 構造体名 [継承元の型?, Field...]
	ReferenceEnum = 47, // 列挙名 [EnumMember...]
	Class = 48, // クラス名 [BaseList?, メンバー...]。メンバーは Property・Constructor・Destructor・Method・ClassFunction
	BaseList = 49, // [型...]。継承元のクラスは先頭。ReferenceClass では、インタフェースの型の getIntegerValue が、オブジェクトの先頭から表へのポインタまでの位置
	Property = 50, // プロパティ名 [型, 初期値?, get の Block?, Setter?]。get がある場合は NodeFlagAccessor
	Setter = 51, // [Parameter（value）, Block?]。参照する DLL の宣言には Block が無い
	Constructor = 52, // クラス名 [ParameterList, BaseInitializer?, Block]
	BaseInitializer = 53, // [引数...]。getDeclaration は、呼び出す基底クラスのコンストラクタ。基底クラスがコンストラクタを省略している場合は nullptr
	Destructor = 54, // クラス名 [Block]
	Method = 55, // メソッド名 [ParameterList, 戻り値の型?, Block]
	ClassFunction = 56, // 関数名 [ParameterList, 戻り値の型?, Block]
	This = 57,
	New = 58, // [引数...]。getDeclaration は、呼び出すコンストラクタ。クラスがコンストラクタを省略している場合は nullptr。型が Array の場合は、要素数 1 つを引数に持ち（要素のない配列を作る場合は、引数を持たないことがある）、getDeclaration は要素ごとに呼び出すコンストラクタ。型が文字列の場合は、複製する文字列 1 つか、handle と省略可能な長さを引数に持ち、getDeclaration は nullptr
	Move = 59, // [式]。所有権を移す「$x」（Name または Member）と、所有権を受け取る「$f()」（Call または Substring）
	Interface = 60, // インタフェース名 [BaseList?, InterfaceMethod・InterfaceProperty...]
	InterfaceMethod = 61, // メソッド名 [ParameterList, 戻り値の型?]
	InterfaceProperty = 62, // プロパティ名 [型, nullptr, nullptr, Setter?]。必ず NodeFlagAccessor
	ReferenceClass = 63, // クラス名 [BaseList?, ReferenceProperty・ReferenceConstructor・ReferenceMethod...]。getIntegerValue は、オブジェクトのサイズ
	ReferenceInterface = 64, // インタフェース名 [BaseList?, ReferenceProperty・ReferenceMethod...]
	ReferenceProperty = 65, // プロパティ名 [型, nullptr, nullptr, Setter?]。getIntegerValue は、オブジェクトの先頭からの位置
	ReferenceConstructor = 66, // クラス名 [ParameterList]
	ReferenceMethod = 67, // メソッド名または関数名 [ParameterList, 戻り値の型?]。クラスの関数の場合は NodeFlagStatic
	ArrayLiteral = 68, // [要素...]。要素が無いこともある
	Swap = 69, // [左, 右]。所有者どうしのオブジェクトを交換する「a $$ b」。値は無い
	NullLiteral = 70, // null
	NullTest = 71, // 「is null」または「is not null」 [式]
	Throw = 72, // [式?, 型?]。型は、「throw<型名> new(...)」の場合だけ。式が無い場合は、捕捉した例外の再送出
	Try = 73, // [Block, Catch..., Finally?]。値を返す場合は、最初の Block の値が Try の値
	Catch = 74, // 変数名 [型?, Block]。変数を省略した場合は、名前が空で、型は nullptr。getType は捕捉する型。「$」付きの場合は NodeFlagOwner
	Finally = 75, // [Block]
	ComInterface = 76, // COM インタフェース名 [nullptr, InterfaceMethod...]。detail は、小文字にした IID（8-4-4-4-12 桁）。メソッドは vtable のスロット 3 から順に並ぶ
	ReferenceComInterface = 77, // COM インタフェース名 [nullptr, ReferenceMethod...]。detail は ComInterface と同じ
	ComOperation = 78, // COM の組み込み操作の名前（adopt・borrow・pointer・iid・addRef・query） [型引数?, 引数...]
	FunctionPointer = 79, // 関数ポインタ型の名前 [ParameterList, 戻り値の型?]
	ReferenceFunctionPointer = 80, // 関数ポインタ型の名前 [ParameterList, 戻り値の型?]
	CharacterLiteral = 81, // 内容（UTF-8）。detail は接尾辞。getIntegerValue は、文字のコードポイント
	Substring = 82, // 文字列の substring の呼び出し [文字列, 開始位置, 長さ]
};

/// <summary>アクセス修飾子。Publicted 以降は、クラスのメンバーだけに使う。</summary>
enum class Access : uint32_t {
	None = 0,
	Public = 1,
	Internal = 2,
	Publicted = 3,
	Protected = 4,
	Intected = 5,
	Instance = 6,
	Inside = 7,
	Private = 8,
	Owner = 9,
};

/// <summary>宣言の修飾。ビットを組み合わせて使う。</summary>
enum NodeFlag : uint32_t {
	NodeFlagNone = 0,
	NodeFlagOwner = 1, // 名前に「$」が付いている。Binary の場合は、NodeKind を参照
	NodeFlagStatic = 2, // インスタンスに属さない（Property・Setter・ReferenceProperty・ReferenceMethod）
	NodeFlagReadonly = 4,
	NodeFlagOverride = 8, // 基底クラスの、インタフェースの実装を置き換える
	NodeFlagAccessor = 16, // 値を保持せず、get と set で読み書きするプロパティ
	NodeFlagNullable = 32, // 型に「?」が付いている。式の場合は、値が null のことがある。文字列型には付けない
};

/// <summary>ソースの中の行と列（1 から。列は Unicode コードポイント数）。</summary>
struct Location {
	/// <summary>行。</summary>
	uint32_t line;
	/// <summary>列。</summary>
	uint32_t column;
};

/// <summary>型の付いた構文木のノード。IAnalyzer が所有し、IAnalyzer::release() まで有効。</summary>
class INode {
public:
	/// <summary>種類を返す。</summary>
	virtual NodeKind getKind() const noexcept = 0;

	/// <summary>式の型を返す。型の無いノードの場合は None。</summary>
	virtual ValueType getType() const noexcept = 0;

	/// <summary>暗黙変換した後の型を返す。変換しない場合は getType と同じ。</summary>
	virtual ValueType getConvertedType() const noexcept = 0;

	/// <summary>開始位置を返す。参照する DLL の宣言の場合は、行・列とも 0。</summary>
	virtual Location getLocation() const noexcept = 0;

	/// <summary>関数・型・クラスのメンバーと、Setter のアクセス修飾子を返す。省略した Setter の場合は、プロパティと同じ値。</summary>
	virtual Access getAccess() const noexcept = 0;

	/// <summary>const の変数または引数かどうかを返す。</summary>
	virtual bool isConstant() const noexcept = 0;

	/// <summary>名前・演算子・リテラルなどを返す。意味は NodeKind を参照。</summary>
	virtual const char* getText(uint32_t* length) const noexcept = 0;

	/// <summary>追加の文字列を返す。意味は NodeKind を参照。</summary>
	virtual const char* getDetail(uint32_t* length) const noexcept = 0;

	/// <summary>
	/// 整数リテラルと EnumMember の値を返す。リテラルの直前の単項 - は含まない。
	/// ReferenceClass と ReferenceProperty の場合は、サイズと位置（NodeKind を参照）。
	/// </summary>
	virtual uint64_t getIntegerValue() const noexcept = 0;

	/// <summary>浮動小数リテラルの値を返す。float の場合は、float に丸めた値を返す。</summary>
	virtual double getFloatValue() const noexcept = 0;

	/// <summary>
	/// Name・Member・AddressOf が指す宣言（変数、引数、catch、関数、フィールド、列挙のメンバー、プロパティ、メソッド）を返す。
	/// 式の無い Throw の場合は、送出する例外を捕捉した Catch を返す。
	/// FieldInitializer の場合は Field、New と BaseInitializer の場合はコンストラクタを返す。無い場合は nullptr。
	/// </summary>
	virtual const INode* getDeclaration() const noexcept = 0;

	/// <summary>子ノードの数を返す。</summary>
	virtual uint32_t getChildCount() const noexcept = 0;

	/// <summary>子ノードを返す。省略された場合と、番号が範囲の外の場合は nullptr。</summary>
	virtual const INode* getChild(uint32_t index) const noexcept = 0;

	/// <summary>Block の、閉じかっこの位置を返す。それ以外は getLocation と同じ。</summary>
	virtual Location getEndLocation() const noexcept = 0;

	/// <summary>
	/// 型が Struct・Enum・Class・Interface の場合に、その宣言（Struct・ReferenceStruct・Enum・ReferenceEnum・Class・ReferenceClass・Interface・ReferenceInterface）を返す。ComInterface の場合は、ComInterface または ReferenceComInterface を返す。NamedFunctionPointer の場合は、FunctionPointer または ReferenceFunctionPointer を返す。
	/// Array の場合は、配列の型を書いた Type を返す。同じ型でも、書いた場所によって違うノードになるので、ポインタで比べてはならない。それ以外は nullptr。
	/// </summary>
	virtual const INode* getTypeDeclaration() const noexcept = 0;

	/// <summary>宣言の修飾（NodeFlag の組み合わせ）を返す。</summary>
	virtual uint32_t getFlags() const noexcept = 0;

	/// <summary>暗黙変換した後の型の宣言を返す。変換しない場合は getTypeDeclaration と同じ。</summary>
	virtual const INode* getConvertedTypeDeclaration() const noexcept = 0;

protected:
	~INode() = default;
};

/// <summary>解析結果。IAnalyzer が所有し、IAnalyzer::release() まで有効。</summary>
class IResult {
public:
	/// <summary>診断の一覧を取得する。ソースの番号、位置の順に並ぶ。</summary>
	virtual Status getDiagnostics(const Diagnostic** diagnostics, uint32_t* count) const noexcept = 0;

	/// <summary>ソースのトークンの一覧を取得する。</summary>
	virtual Status getTokens(uint32_t sourceIndex, const Token** tokens, uint32_t* count) const noexcept = 0;

	/// <summary>ソースの構文木を文字列にしたものを取得する。形式の互換性は保証しない。</summary>
	virtual Status getAstDump(uint32_t sourceIndex, const char** text, uint64_t* length) const noexcept = 0;

	/// <summary>解析がどこまで終わったかを返す。</summary>
	virtual AnalysisStage getCompletedStage() const noexcept = 0;

	/// <summary>ソースの構文木の根を取得する。意味解析まで終わっていない場合は InvalidState。</summary>
	virtual Status getRoot(uint32_t sourceIndex, const INode** root) const noexcept = 0;

	/// <summary>参照する DLL の宣言の根（NodeKind::Reference）を取得する。意味解析まで終わっていない場合は InvalidState。</summary>
	/// <param name="referenceIndex">addReference が成功した順の番号（0 から）。</param>
	/// <param name="root">宣言の根。</param>
	virtual Status getReferenceRoot(uint32_t referenceIndex, const INode** root) const noexcept = 0;

	/// <summary>組み込みの例外クラスの構文木の根（NodeKind::CompilationUnit）を取得する。意味解析まで終わっていない場合は InvalidState。</summary>
	/// <param name="root">パッケージ system の宣言の根。</param>
	virtual Status getBuiltinRoot(const INode** root) const noexcept = 0;

	/// <summary>コンパイラに組み込まれた標準ライブラリの、ソースの数を返す。</summary>
	virtual uint32_t getLibraryCount() const noexcept = 0;

	/// <summary>標準ライブラリのソース 1 つの、構文木の根（NodeKind::CompilationUnit）を取得する。意味解析まで終わっていない場合は InvalidState。</summary>
	/// <param name="libraryIndex">標準ライブラリのソースの番号（0 から）。</param>
	/// <param name="root">構文木の根。</param>
	virtual Status getLibraryRoot(uint32_t libraryIndex, const INode** root) const noexcept = 0;

protected:
	~IResult() = default;
};

/// <summary>1 つのコンパイル単位の解析。複数のスレッドから同時に使わないこと。</summary>
class IAnalyzer {
public:
	/// <summary>自身と、解析結果をすべて解放する。</summary>
	virtual void release() noexcept = 0;

	/// <summary>ソースを追加する。文字列は yca がコピーする。analyze の後は呼び出せない。</summary>
	virtual Status addSource(const char* name, uint32_t nameLength, const char* text, uint32_t textLength) noexcept = 0;

	/// <summary>解析する。1 つの IAnalyzer につき 1 回だけ呼び出せる。</summary>
	virtual Status analyze(const IResult** result) noexcept = 0;

	/// <summary>参照する DLL を追加する。文字列とメタデータは yca がコピーする。analyze の後は呼び出せない。</summary>
	/// <remarks>
	/// メタデータを読めない場合は InvalidMetadata か UnsupportedMetadata を返し、その DLL は追加しない。
	/// 追加済みの DLL と ABI ID が合わない場合は AbiMismatch を返し、その DLL は追加しない。内容は ycaGetAbiConflict で取得する。
	/// 失敗した後も、IAnalyzer は使い続けられる。
	/// </remarks>
	/// <param name="name">DLL のファイル名。</param>
	/// <param name="nameLength">DLL のファイル名の長さ（バイト数）。</param>
	/// <param name="metadata">DLL のリソース YLANG_METADATA の内容。</param>
	/// <param name="metadataLength">メタデータの長さ（バイト数）。</param>
	virtual Status addReference(const char* name, uint32_t nameLength, const void* metadata, uint32_t metadataLength) noexcept = 0;

protected:
	~IAnalyzer() = default;
};

/// <summary>編集後の再解析を行う。追加・編集・削除の後、以前の IResult とその参照は無効になる。</summary>
class IEditableAnalyzer : public IAnalyzer {
public:
	/// <summary>解析済みのコンパイル単位にもソースを追加する。ソース番号は末尾になる。</summary>
	virtual Status appendSource(const char* name, uint32_t nameLength, const char* text, uint32_t textLength) noexcept = 0;

	/// <summary>指定したソースの内容を置き換える。次の reanalyze で反映する。</summary>
	virtual Status updateSource(uint32_t sourceIndex, const char* text, uint32_t textLength) noexcept = 0;

	/// <summary>指定したソースを削除する。後続のソース番号は 1 つ減る。</summary>
	virtual Status removeSource(uint32_t sourceIndex) noexcept = 0;

	/// <summary>現在のソースを再解析する。以前の IResult とその参照は無効になる。</summary>
	virtual Status reanalyze(const IResult** result) noexcept = 0;
};

/// <summary>ABI ID が合わない DLL の組。</summary>
/// <remarks>文字列は NUL で終わる UTF-8。次に addReference を呼ぶか、IAnalyzer を解放するまで有効。</remarks>
struct AbiConflict {
	const char* library;    // ABI ID が合わない DLL のファイル名
	const char* firstUser;  // 先に追加した側の DLL のファイル名。library 自身の場合もある
	const char* firstId;    // 先に追加した側の ABI ID。library 自身に無い場合は空文字列
	const char* secondUser; // 追加できなかった側の DLL のファイル名。library 自身の場合もある
	const char* secondId;   // 追加できなかった側の ABI ID。library 自身に無い場合は空文字列
};

} // namespace yca

/// <summary>IAnalyzer を作る。</summary>
/// <param name="apiVersion">YCA_API_VERSION を渡す。</param>
/// <param name="options">解析の指定。</param>
/// <param name="analyzer">作成した IAnalyzer。使い終わったら release() を呼ぶ。</param>
extern "C" YCA_API yca::Status ycaCreateAnalyzer(uint32_t apiVersion, const yca::Options* options, yca::IAnalyzer** analyzer) noexcept;

/// <summary>編集後の再解析に対応する IEditableAnalyzer を作る。</summary>
extern "C" YCA_API yca::Status ycaCreateEditableAnalyzer(uint32_t apiVersion, const yca::Options* options, yca::IEditableAnalyzer** analyzer) noexcept;

/// <summary>直前の addReference が AbiMismatch を返した場合に、その内容を取得する。それ以外の場合は InvalidState。</summary>
/// <remarks>IAnalyzer に仮想関数を追加すると、派生する IEditableAnalyzer の関数の位置が変わるので、関数にしている。</remarks>
/// <param name="analyzer">ycaCreateAnalyzer か ycaCreateEditableAnalyzer で作ったもの。</param>
/// <param name="conflict">ABI ID が合わない DLL の組。</param>
extern "C" YCA_API yca::Status ycaGetAbiConflict(const yca::IAnalyzer* analyzer, yca::AbiConflict* conflict) noexcept;
