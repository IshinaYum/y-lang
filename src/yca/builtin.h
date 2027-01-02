// builtin.h : 組み込みの例外クラスの宣言
#pragma once
#include <algorithm>
#include <cstdint>
#include <string_view>

namespace yca {

/// <summary>組み込みの例外クラスのソース。ほかのソースと同じように解析する（docs/specs/exception.md の「2. 例外クラス」）。</summary>
/// <remarks>クラスの大きさとプロパティの位置は、DLL の互換性に関わるので、変えてはならない。クラスの順番は、yc が割り振る識別子の順番と同じ。</remarks>
constexpr std::string_view builtinSource = R"(package system;
public class Exception {
	public readonly prop message: string16;
	public Exception() { message = null; }
	public Exception(text: string16) { message = text; }
}
public class ArgumentException: Exception {
	public ArgumentException() { }
	public ArgumentException(text: string16): base(text) { }
}
public class IndexOutOfRangeException: Exception {
	public IndexOutOfRangeException() { }
	public IndexOutOfRangeException(text: string16): base(text) { }
}
public class DivideByZeroException: Exception {
	public DivideByZeroException() { }
	public DivideByZeroException(text: string16): base(text) { }
}
public class OverflowException: Exception {
	public OverflowException() { }
	public OverflowException(text: string16): base(text) { }
}
public class OutOfMemoryException: Exception {
	public OutOfMemoryException() { }
	public OutOfMemoryException(text: string16): base(text) { }
}
)";

/// <summary>組み込みの例外クラスのパッケージ名。</summary>
constexpr std::string_view builtinPackage = "system";

/// <summary>すべての例外クラスの基底クラスの名前。</summary>
constexpr std::string_view exceptionClassName = "Exception";

/// <summary>組み込みの例外クラスの、オブジェクトのサイズ。どのクラスも同じ。</summary>
constexpr uint64_t builtinObjectSize = 16;

/// <summary>組み込みの例外クラスの、パッケージ名を付けた名前。</summary>
constexpr std::string_view builtinClassNames[] = {
	"system.Exception", "system.ArgumentException", "system.IndexOutOfRangeException",
	"system.DivideByZeroException", "system.OverflowException", "system.OutOfMemoryException",
	"system.io.IoException", "system.text.FormatException", // 標準ライブラリ（library.h）
};

/// <summary>標準ライブラリのものを含む、組み込みの例外クラスの名前かどうかを返す。</summary>
/// <param name="name">「パッケージ名.型名」。</param>
constexpr bool isBuiltinClass(std::string_view name)
{
	return std::find(std::begin(builtinClassNames), std::end(builtinClassNames), name) != std::end(builtinClassNames);
}

/// <summary>DLL が同じ名前のクラスを宣言できない、組み込みの例外クラスの名前かどうかを返す。</summary>
/// <remarks>標準ライブラリに対応する前の DLL には、標準ライブラリと同じ名前のクラスがあり得る。</remarks>
/// <param name="name">「パッケージ名.型名」。</param>
constexpr bool isReservedClass(std::string_view name)
{
	return isBuiltinClass(name) && name.rfind('.') == builtinPackage.size();
}

} // namespace yca
