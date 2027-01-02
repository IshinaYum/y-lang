// option_value.h : コマンドラインとプロジェクトファイルで共通の、設定値の検査
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "command_line.h"
#include "errors.h"
#include "text.h"

namespace yc {

/// <summary>コマンドラインまたはプロジェクトの誤りとして例外を投げる。</summary>
[[noreturn]] inline void fail(const std::string& message)
{
	throw FatalError(ExitCode::CommandLineError, message);
}

/// <summary>オプションの値と、それが表す列挙値の組。</summary>
template <typename Value>
struct Choice {
	/// <summary>コマンドラインに書く値。</summary>
	std::wstring_view text;
	/// <summary>対応する列挙値。</summary>
	Value value;
};

constexpr Choice<yca::IntType> intTypes[] = {
	{ L"int32", yca::IntType::Int32 },
	{ L"int64", yca::IntType::Int64 },
};

constexpr Choice<yca::CharType> charTypes[] = {
	{ L"char8", yca::CharType::Char8 },
	{ L"char16", yca::CharType::Char16 },
	{ L"char32", yca::CharType::Char32 },
};

constexpr Choice<yca::StringType> stringTypes[] = {
	{ L"string8", yca::StringType::String8 },
	{ L"string16", yca::StringType::String16 },
	{ L"string32", yca::StringType::String32 },
};

constexpr Choice<yca::StringNewline> stringNewlines[] = {
	{ L"lf", yca::StringNewline::Lf },
	{ L"crlf", yca::StringNewline::CrLf },
};

constexpr Choice<Target> targets[] = {
	{ L"exe", Target::Exe },
	{ L"dll", Target::Dll },
};

constexpr Choice<Subsystem> subsystems[] = {
	{ L"console", Subsystem::Console },
	{ L"windows", Subsystem::Windows },
};

constexpr Choice<WarningLevel> warningLevels[] = {
	{ L"none", WarningLevel::None },
	{ L"default", WarningLevel::Default },
	{ L"all", WarningLevel::All },
};

/// <summary>コマンドラインの引数 1 つを、オプション名と値に分けたもの。</summary>
struct Option {
	/// <summary>オプション名（'=' より前）。</summary>
	std::wstring name;
	/// <summary>'=' より後の値。'=' が無い場合は空。</summary>
	std::optional<std::wstring> value;
};

/// <summary>オプションの値を返す。値が無い場合は誤りとする。</summary>
inline const std::wstring& requireValue(const Option& option)
{
	if (!option.value || option.value->empty()) {
		fail("オプション '" + toUtf8(option.name) + "' には値が必要です（例：" + toUtf8(option.name) + "=<値>）");
	}
	return *option.value;
}

/// <summary>オプションの値を、選択肢の中から探して返す。</summary>
template <typename Value, size_t N>
Value choose(const Option& option, const Choice<Value> (&choices)[N])
{
	const std::wstring& text = requireValue(option);
	std::string names;
	for (const auto& choice : choices) {
		if (choice.text == text) return choice.value;
		if (!names.empty()) names += "、";
		names += toUtf8(choice.text);
	}
	fail("オプション '" + toUtf8(option.name) + "' の値 '" + toUtf8(text) + "' は正しくありません（指定できる値：" + names + "）");
}

/// <summary>オプションの値を、警告のコードとして返す。</summary>
/// <remarks>違うバージョンの yc でも同じ指定を使えるように、この yc に無い警告のコードも認める。</remarks>
inline uint32_t warningCode(const Option& option)
{
	const std::wstring& text = requireValue(option);
	const std::wstring digits = text.starts_with(L'Y') ? text.substr(1) : text;
	const bool isCode = digits.size() == 8 && digits.find_first_not_of(L"0123456789abcdefABCDEF") == std::wstring::npos;
	const uint32_t code = isCode ? static_cast<uint32_t>(std::stoul(digits, nullptr, 16)) : 0;
	if (code < 0x00040001 || code > 0x0004ffff) {
		fail("オプション '" + toUtf8(option.name) + "' の値 '" + toUtf8(text) + "' は、警告のコードではありません（例：" + toUtf8(option.name) + "=Y00040001）");
	}
	return code;
}

/// <summary>オプションの値を、ABI ID として返す。英字は小文字に揃える。</summary>
inline std::string abiIdOf(const Option& option)
{
	constexpr std::wstring_view format = L"00000000-0000-0000-0000-000000000000";
	const std::wstring& text = requireValue(option);
	bool isValid = text.size() == format.size();
	std::string result;
	for (size_t i = 0; isValid && i < format.size(); ++i) {
		const wchar_t c = text[i];
		const bool isDigit = (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F');
		isValid = format[i] == L'-' ? c == L'-' : isDigit;
		if (isValid) result += static_cast<char>(c >= L'A' && c <= L'F' ? c - L'A' + L'a' : c);
	}
	if (!isValid) {
		fail("オプション '" + toUtf8(option.name) + "' の値 '" + toUtf8(text) + "' は、UUID ではありません（16 進数を 8-4-4-4-12 桁で指定してください）");
	}
	if (text == format) fail("オプション '" + toUtf8(option.name) + "' に、すべての桁が 0 の UUID は指定できません。新しく作った UUID を指定してください");
	return result;
}

} // namespace yc
