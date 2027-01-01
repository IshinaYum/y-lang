// diagnostics.h : 診断コードと、解析中の診断の記録
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace yca {

/// <summary>診断コード。値は docs/specs/errors.md で決めている。</summary>
enum class ErrorCode : uint32_t {
	InvalidCharacter = 0x00010001,
	UnterminatedComment = 0x00010002,
	InvalidNumberSuffix = 0x00010003,
	MissingExponentDigits = 0x00010004,
	InvalidStringSuffix = 0x00010005,
	UnknownEscape = 0x00010006,
	ShortUnicodeEscape = 0x00010007,
	InvalidUnicodeEscapeLength = 0x00010008,
	SurrogateEscape = 0x00010009,
	UnicodeEscapeOutOfRange = 0x0001000a,
	UnterminatedString = 0x0001000b,
	InvalidUtf8 = 0x0001000c,
	InvalidCharacterCount = 0x0001000d,
	UnterminatedCharacter = 0x0001000e,

	MissingToken = 0x00020001,
	UnexpectedToken = 0x00020002,
	MissingIdentifier = 0x00020003,
	MissingType = 0x00020004,
	MissingExpression = 0x00020005,
	KeywordAsName = 0x00020006,
	KeywordInPackageName = 0x00020007,
	MissingPackage = 0x00020008,
	DuplicatePackage = 0x00020009,
	PackageNotFirst = 0x0002000a,
	UsingAfterDefinition = 0x0002000b,
	MissingAccessModifier = 0x0002000c,
	InvalidAccessModifier = 0x0002000d,
	MissingInitializer = 0x0002000e,
	NumberStartsWithDot = 0x0002000f,
	StringSuffixMismatch = 0x00020010,
	LoopBodyNotBlock = 0x00020011,
	FieldModifier = 0x00020012,
	MultipleStructBases = 0x00020013,
	StructVariableSyntax = 0x00020014,
	EnumBase = 0x00020015,
	MissingMemberAccess = 0x00020016,
	SetterWithoutGetter = 0x00020017,
	AccessorOwner = 0x00020018,
	MethodModifier = 0x00020019,
	InterfaceMemberAccess = 0x0002001a,
	ExternOwnerParameter = 0x0002001b,
	TryWithoutHandler = 0x0002001c,
	ThrowTypeWithoutNew = 0x0002001d,

	DuplicateEntrypoint = 0x00030001,
	MissingEntrypoint = 0x00030002,
	EntrypointParameter = 0x00030003,
	EntrypointReturnType = 0x00030004,
	DuplicateDefinition = 0x00030005,
	TypeNotFound = 0x00030006,
	NameNotFound = 0x00030007,
	AmbiguousName = 0x00030008,
	InaccessibleName = 0x00030009,
	IntegerOutOfRange = 0x0003000a,
	FloatOutOfRange = 0x0003000b,
	AssignmentTypeMismatch = 0x0003000c,
	ArgumentTypeMismatch = 0x0003000d,
	ReturnTypeMismatch = 0x0003000e,
	ArgumentCountMismatch = 0x0003000f,
	NotFunction = 0x00030010,
	MissingReturnValue = 0x00030011,
	NoValue = 0x00030012,
	ConstVariableModified = 0x00030013,
	ConstParameterModified = 0x00030014,
	NotAssignable = 0x00030015,
	ConditionNotBool = 0x00030016,
	JumpOutsideLoop = 0x00030017,
	ArithmeticTypeMismatch = 0x00030018,
	ComparisonTypeMismatch = 0x00030019,
	EqualityTypeMismatch = 0x0003001a,
	LogicalOperand = 0x0003001b,
	BitOperand = 0x0003001c,
	BitTypeMismatch = 0x0003001d,
	ShiftAmountType = 0x0003001e,
	ShiftAmountTooLarge = 0x0003001f,
	CompoundAssignmentTypeMismatch = 0x00030020,
	IfWithoutElse = 0x00030021,
	IfValueMissing = 0x00030022,
	IfTypeMismatch = 0x00030023,
	IfExpressionWithoutValue = 0x00030024,
	UnexpectedReturnValue = 0x00030025,
	UsedBeforeDeclaration = 0x00030026,
	DuplicateVariable = 0x00030027,
	InvalidCast = 0x00030028,
	ArithmeticOperand = 0x00030029,
	IncrementOperand = 0x0003002a,
	ComparisonOperand = 0x0003002b,
	UniformIfExit = 0x0003002c,
	ExternReturnsString = 0x0003002d,
	InheritedFieldName = 0x0003002e,
	NegativeEnumValue = 0x0003002f,
	EnumValueOutOfRange = 0x00030030,
	DuplicateClassMember = 0x00030031,
	InvalidPropertyName = 0x00030032,
	SetterAccessTooWide = 0x00030033,
	PropertyWithoutOwner = 0x00030034,
	ReadonlyInitialization = 0x00030035,
	PropertyNotInitialized = 0x00030036,
	StaticAccessorUsesInstance = 0x00030037,
	ThisModified = 0x00030038,
	StaticThroughThis = 0x00030039,
	ThisOutsideMethod = 0x0003003a,
	OwnershipNotReceived = 0x0003003b,
	MoveFromProperty = 0x0003003c,
	OwnedResultWithoutMove = 0x0003003d,
	MoveFromBorrower = 0x0003003e,
	MoveToSelf = 0x0003003f,
	UsedAfterMove = 0x00030040,
	AssignmentWithoutMove = 0x00030041,
	ArgumentWithoutMove = 0x00030042,
	MoveInLoop = 0x00030043,
	InterfaceMethodMismatch = 0x00030044,
	AddressOfParameter = 0x00030045,
	AmbiguousAddressOf = 0x00030046,
	ReturnWithoutMove = 0x00030047,
	InterfaceMethodAccess = 0x00030048,
	ReadonlyPropertyModified = 0x00030049,
	ConstructorNotFound = 0x0003004a,
	DuplicateConstructor = 0x0003004b,
	NewTypeUnknown = 0x0003004c,
	OverrideOfNonImplementation = 0x0003004d,
	InvalidBaseClass = 0x0003004e,
	InterfacePropertyMismatch = 0x0003004f,
	InterfaceSetterAccess = 0x00030050,
	InheritedMemberName = 0x00030051,
	ElementWithoutOwner = 0x00030052,
	BaseConstructorNotFound = 0x00030053,
	InvalidFieldType = 0x00030054,
	EmptyStruct = 0x00030055,
	RecursiveStruct = 0x00030056,
	DuplicateMember = 0x00030057,
	DuplicateFieldInitializer = 0x00030058,
	StructTypeUnknown = 0x00030059,
	StructComparison = 0x0003005a,
	InternalTypeExposed = 0x0003005b,
	MissingReference = 0x0003005c,
	UsedBeforeInitialization = 0x0003005d,
	InstanceInInitializer = 0x0003005e,
	OwnerLeavesScope = 0x0003005f,
	OwnerOfNonClass = 0x00030060,
	AmbiguousConstructor = 0x00030061,
	InvalidStaticInitializer = 0x00030062,
	SizeOfClass = 0x00030063,
	ExternClassType = 0x00030064,
	ConstructorName = 0x00030065,
	InvalidOverride = 0x00030066,
	ConstElementModified = 0x00030067,
	ArrayTypeUnknown = 0x00030068,
	NestedArray = 0x00030069,
	IndexOfNonArray = 0x0003006a,
	IndexTypeMismatch = 0x0003006b,
	NullTypeUnknown = 0x0003006c,
	InvalidNullableType = 0x0003006d,
	PossiblyNull = 0x0003006e,
	NullTestOfNonNullable = 0x0003006f,
	InvalidComIid = 0x00030070,
	DuplicateComIid = 0x00030071,
	InvalidComInheritance = 0x00030072,
	InvalidComMember = 0x00030073,
	InvalidComMethodType = 0x00030074,
	InvalidComOperand = 0x00030075,
	InvalidComQueryOutput = 0x00030076,
	AdoptWithoutOwner = 0x00030077,
	RethrowOutsideCatch = 0x00030078,
	NotException = 0x00030079,
	UnreachableCatch = 0x0003007a,
	JumpFromFinally = 0x0003007b,
	HandlerValue = 0x0003007c,
	CatchWithoutExit = 0x0003007d,
	TryWithoutValue = 0x0003007e,
	ReadonlyInitializationInTry = 0x0003007f,
	ComInterfaceElement = 0x00030080,
	FunctionPointerMismatch = 0x00030081,
	NonNullableFunctionPointer = 0x00030082,
	CharacterOutOfRange = 0x00030083,

	IfTypeConverted = 0x00040001,
};

/// <summary>警告のコードかどうかを返す。</summary>
constexpr bool isWarning(ErrorCode code)
{
	return static_cast<uint32_t>(code) >= 0x00040001;
}

/// <summary>入れ子が解析できる深さを超えた場合に投げる例外。yca の外には出さない。</summary>
struct NestingTooDeepError {
};

/// <summary>ソース内の位置。</summary>
struct SourcePosition {
	/// <summary>先頭からのバイト数（BOM を含む）。</summary>
	uint32_t offset = 0;
	/// <summary>行（1 から）。</summary>
	uint32_t line = 1;
	/// <summary>列（1 から。コードポイント数）。</summary>
	uint32_t column = 1;
};

/// <summary>1 つのソースで見つかったエラーまたは警告 1 件。</summary>
struct SourceError {
	/// <summary>診断コード。</summary>
	ErrorCode code;
	/// <summary>位置。</summary>
	SourcePosition position;
	/// <summary>メッセージ（UTF-8）。</summary>
	std::string message;
};

/// <summary>1 つのソースで見つかったエラーと警告の一覧。</summary>
using SourceErrors = std::vector<SourceError>;

} // namespace yca
