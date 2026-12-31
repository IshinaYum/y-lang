// debug_tests.cpp : デバッグ情報のテスト
#include "pch.h"

#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <set>

#include <dbghelp.h>
#include <oleauto.h>

#include <CppUnitTest.h>

#include "test_support.h"

#pragma comment(lib, "dbghelp.lib")
#pragma comment(lib, "oleaut32.lib")

using namespace Microsoft::VisualStudio::CppUnitTestFramework;

namespace yc_tests {
namespace {

// PDB で RSP を表す番号（cvconst.h の CV_AMD64_RSP）
constexpr ULONG rspRegister = 335;

// PDB で RBP を表す番号（CV_AMD64_RBP）。例外で破棄するものがある関数の変数は、RBP からの位置になる
constexpr ULONG rbpRegister = 334;

// y-lang の例外を表す、Windows の例外コード
constexpr DWORD exceptionCode = 0xE0594C58;

// 7 行目の除算で例外が発生する。ソースの行番号をテストで使う
constexpr std::string_view throwProgram =
	"package t;\n"
	"internal func divide(a: int32, b: int32, text: string8): int32 {\n"
	"	var big: int64 = 5000000000i64;\n"
	"	if (a > 0) {\n"
	"		var inner: double = 2.5;\n"
	"		big += a;\n"
	"		return a\n"
	"			/ b;\n"
	"	} else {\n"
	"		var other = 1;\n"
	"	}\n"
	"	0\n"
	"}\n"
	"public func entrypoint(): int32 {\n"
	"	var unused: handle = cast<handle>(1);\n"
	"	const result =\n"
	"		divide(7, 0, \"hi\"u8);\n"
	"	result\n"
	"}\n";

/// <summary>コンパイルし、成功することを確認する。</summary>
void compile(const std::wstring& arguments, const TemporaryDirectory& directory)
{
	const ProcessResult result = runCompiler(arguments, directory);
	Assert::AreEqual(std::string(), result.error);
	Assert::AreEqual(0, result.exitCode);
}

/// <summary>DbgHelp で読み込んだ PDB。</summary>
class Symbols {
public:
	/// <summary>EXE または DLL と、その PDB を読み込む。</summary>
	/// <param name="process">プロセスのハンドル。実行していない場合は、他と重ならない値。</param>
	/// <param name="image">EXE または DLL のパス。</param>
	/// <param name="base">読み込まれたアドレス。</param>
	Symbols(HANDLE process, const std::filesystem::path& image, DWORD64 base) : process_(process), base_(base)
	{
		SymSetOptions(SYMOPT_LOAD_LINES);
		Assert::IsTrue(SymInitializeW(process_, image.parent_path().c_str(), FALSE));
		Assert::AreEqual(base, SymLoadModuleExW(process_, nullptr, image.c_str(), nullptr, base, 0, nullptr, 0));
	}

	/// <summary>解放する。</summary>
	~Symbols()
	{
		SymCleanup(process_);
	}

	Symbols(const Symbols&) = delete;
	Symbols& operator=(const Symbols&) = delete;

	/// <summary>PDB の情報を返す。</summary>
	IMAGEHLP_MODULEW64 module() const
	{
		IMAGEHLP_MODULEW64 result{};
		result.SizeOfStruct = sizeof(result);
		Assert::IsTrue(SymGetModuleInfoW64(process_, base_, &result));
		return result;
	}

	/// <summary>命令のある行を、「ファイル名:行」の形で返す。</summary>
	std::set<std::wstring> lines() const
	{
		std::set<std::wstring> result;
		SymEnumLinesW(process_, base_, nullptr, nullptr, [](PSRCCODEINFOW line, PVOID context) -> BOOL {
			static_cast<std::set<std::wstring>*>(context)->insert(
				std::filesystem::path(line->FileName).filename().wstring() + L":" + std::to_wstring(line->LineNumber));
			return TRUE;
		}, &result);
		return result;
	}

	/// <summary>アドレスを含む関数の名前を返す。</summary>
	std::wstring functionAt(DWORD64 address) const
	{
		SYMBOL_INFO_PACKAGEW symbol{};
		symbol.si.SizeOfStruct = sizeof(symbol.si);
		symbol.si.MaxNameLen = MAX_SYM_NAME;
		return SymFromAddrW(process_, address, nullptr, &symbol.si) ? symbol.si.Name : L"";
	}

	/// <summary>アドレスの行を返す。</summary>
	DWORD lineAt(DWORD64 address) const
	{
		IMAGEHLP_LINEW64 line{};
		line.SizeOfStruct = sizeof(line);
		DWORD displacement = 0;
		return SymGetLineFromAddrW64(process_, address, &displacement, &line) ? line.LineNumber : 0;
	}

	/// <summary>命令の位置で有効な変数と引数の、名前と情報を返す。</summary>
	std::map<std::wstring, SYMBOL_INFOW> variablesAt(DWORD64 address) const
	{
		IMAGEHLP_STACK_FRAME frame{};
		frame.InstructionOffset = address;
		SymSetContext(process_, &frame, nullptr);
		std::map<std::wstring, SYMBOL_INFOW> result;
		SymEnumSymbolsW(process_, 0, L"*", [](PSYMBOL_INFOW symbol, ULONG, PVOID context) -> BOOL {
			static_cast<std::map<std::wstring, SYMBOL_INFOW>*>(context)->emplace(symbol->Name, *symbol);
			return TRUE;
		}, &result);
		return result;
	}

	/// <summary>型の、フィールドまたは列挙のメンバーを「名前:位置または値」、継承元を「型名」の形で返す。</summary>
	std::vector<std::wstring> membersOf(ULONG type) const
	{
		DWORD count = 0;
		Assert::IsTrue(SymGetTypeInfo(process_, base_, type, TI_GET_CHILDRENCOUNT, &count));
		std::vector<ULONG> buffer(sizeof(TI_FINDCHILDREN_PARAMS) / sizeof(ULONG) + count);
		auto* const children = reinterpret_cast<TI_FINDCHILDREN_PARAMS*>(buffer.data());
		children->Count = count;
		Assert::IsTrue(SymGetTypeInfo(process_, base_, type, TI_FINDCHILDREN, children));
		std::vector<std::wstring> result;
		for (DWORD i = 0; i < count; ++i) {
			const ULONG child = children->ChildId[i];
			std::wstring text = nameOf(child);
			DWORD offset = 0;
			VARIANT value{};
			if (SymGetTypeInfo(process_, base_, child, TI_GET_VALUE, &value)) {
				VARIANT converted{};
				Assert::IsTrue(SUCCEEDED(VariantChangeType(&converted, &value, 0, VT_I8)));
				text += L":" + std::to_wstring(converted.llVal);
			} else if (SymGetTypeInfo(process_, base_, child, TI_GET_OFFSET, &offset)) {
				text += L":" + std::to_wstring(offset);
			}
			result.push_back(text);
		}
		return result;
	}

	/// <summary>ポインタが指す型を返す。</summary>
	ULONG pointeeOf(ULONG type) const
	{
		DWORD result = 0;
		Assert::IsTrue(SymGetTypeInfo(process_, base_, type, TI_GET_TYPEID, &result));
		return result;
	}

	/// <summary>型またはフィールドの名前を返す。</summary>
	std::wstring nameOf(ULONG type) const
	{
		wchar_t* name = nullptr;
		if (!SymGetTypeInfo(process_, base_, type, TI_GET_SYMNAME, &name) || !name) return L"";
		const std::wstring result = name;
		LocalFree(name);
		return result;
	}

	/// <summary>ソースのファイルのハッシュ値の、種類と長さを返す。</summary>
	std::pair<DWORD, DWORD> checksum(const std::filesystem::path& source) const
	{
		DWORD type = 0;
		DWORD length = 0;
		BYTE buffer[64];
		SymGetSourceFileChecksumW(process_, base_, source.c_str(), &type, buffer, sizeof(buffer), &length);
		return { type, length };
	}

private:
	HANDLE process_;
	DWORD64 base_;
};

/// <summary>プログラムをデバッガーとして起動し、y-lang の例外が発生したときに処理を呼ぶ。</summary>
/// <param name="count">何回目の例外で処理を呼ぶか。それまでの例外は、プログラムに処理させる。</param>
template <typename Function>
void debugUntilThrow(const std::filesystem::path& executable, Function&& function, int count = 1)
{
	STARTUPINFOW startup{};
	startup.cb = sizeof(startup);
	PROCESS_INFORMATION process{};
	Assert::IsTrue(CreateProcessW(executable.c_str(), nullptr, nullptr, nullptr, FALSE, DEBUG_ONLY_THIS_PROCESS | CREATE_NO_WINDOW,
		nullptr, executable.parent_path().c_str(), &startup, &process));
	DWORD64 base = 0;
	bool hasThrown = false;
	bool hasExited = false;
	DEBUG_EVENT event{};
	while (!hasExited && WaitForDebugEvent(&event, 30000)) {
		DWORD status = DBG_CONTINUE;
		switch (event.dwDebugEventCode) {
		case CREATE_PROCESS_DEBUG_EVENT:
			base = reinterpret_cast<DWORD64>(event.u.CreateProcessInfo.lpBaseOfImage);
			CloseHandle(event.u.CreateProcessInfo.hFile);
			break;
		case LOAD_DLL_DEBUG_EVENT:
			CloseHandle(event.u.LoadDll.hFile);
			break;
		case EXIT_PROCESS_DEBUG_EVENT:
			hasExited = true;
			break;
		case EXCEPTION_DEBUG_EVENT:
			if (event.u.Exception.ExceptionRecord.ExceptionCode == exceptionCode && event.u.Exception.dwFirstChance != 0 && --count == 0) {
				hasThrown = true;
				function(process.hProcess, process.hThread, base);
				TerminateProcess(process.hProcess, 1);
			} else if (event.u.Exception.ExceptionRecord.ExceptionCode != EXCEPTION_BREAKPOINT) {
				status = DBG_EXCEPTION_NOT_HANDLED;
			}
			break;
		default:
			break;
		}
		ContinueDebugEvent(event.dwProcessId, event.dwThreadId, status);
	}
	CloseHandle(process.hThread);
	CloseHandle(process.hProcess);
	Assert::IsTrue(hasThrown, L"例外が発生しない");
}

/// <summary>例外が発生したスレッドの、行の情報がある最も内側の関数の状態を返す。例外を送出する処理の関数には、行の情報が無い。</summary>
CONTEXT contextOf(HANDLE process, HANDLE thread, const Symbols& symbols)
{
	CONTEXT context{};
	context.ContextFlags = CONTEXT_FULL;
	Assert::IsTrue(GetThreadContext(thread, &context));
	// 例外を送出した Windows の DLL の関数も、さかのぼれるようにする
	Assert::IsTrue(SymRefreshModuleList(process));
	STACKFRAME64 frame{};
	frame.AddrPC = { context.Rip, 0, AddrModeFlat };
	frame.AddrStack = { context.Rsp, 0, AddrModeFlat };
	frame.AddrFrame = { context.Rbp, 0, AddrModeFlat };
	while (StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, thread, &frame, &context, nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr)) {
		// 戻り先のアドレスではなく、呼び出しの命令の中を指すようにする
		if (symbols.lineAt(frame.AddrPC.Offset - 1) == 0) continue;
		Assert::AreEqual(frame.AddrPC.Offset, context.Rip);
		--context.Rip;
		return context;
	}
	Assert::Fail(L"行の情報がある関数が無い");
}

/// <summary>止まった関数の、変数の値を読む。</summary>
template <typename Value>
Value readVariable(HANDLE process, const CONTEXT& context, const std::map<std::wstring, SYMBOL_INFOW>& variables, const wchar_t* name)
{
	const auto found = variables.find(name);
	Assert::IsTrue(found != variables.end(), name);
	const SYMBOL_INFOW& symbol = found->second;
	ULONG64 length = 0;
	Assert::IsTrue(SymGetTypeInfo(process, symbol.ModBase, symbol.TypeIndex, TI_GET_LENGTH, &length), name);
	Assert::AreEqual(ULONG64{ sizeof(Value) }, length, name);
	Assert::IsTrue((symbol.Flags & SYMFLAG_REGREL) != 0 && (symbol.Register == rspRegister || symbol.Register == rbpRegister), name);
	const DWORD64 base = symbol.Register == rspRegister ? context.Rsp : context.Rbp;
	Value value{};
	Assert::IsTrue(ReadProcessMemory(process, reinterpret_cast<const void*>(base + symbol.Address), &value, sizeof(value), nullptr), name);
	return value;
}

} // namespace

/// <summary>-g のテスト。</summary>
TEST_CLASS(DebugTests)
{
public:
	/// <summary>例外が発生した場所で、行・呼び出し元・変数の値が分かること。</summary>
	TEST_METHOD(StopAtThrow)
	{
		const TemporaryDirectory directory;
		directory.write(L"main.y", throwProgram);
		compile(L"-g main.y", directory);
		const std::filesystem::path executable = directory.path() / L"main.exe";

		CONTEXT context{};
		std::vector<std::pair<std::wstring, DWORD>> stack;
		std::set<std::wstring> names;
		int32_t a = 0;
		int32_t b = -1;
		int64_t big = 0;
		double inner = 0;
		char text[3]{};
		debugUntilThrow(executable, [&](HANDLE process, HANDLE thread, DWORD64 base) {
			const Symbols symbols(process, executable, base);
			context = contextOf(process, thread, symbols);
			const auto variables = symbols.variablesAt(context.Rip);
			for (const auto& [name, symbol] : variables) names.insert(name);
			a = readVariable<int32_t>(process, context, variables, L"a");
			b = readVariable<int32_t>(process, context, variables, L"b");
			big = readVariable<int64_t>(process, context, variables, L"big");
			inner = readVariable<double>(process, context, variables, L"inner");
			const DWORD64 pointer = readVariable<DWORD64>(process, context, variables, L"text");
			ReadProcessMemory(process, reinterpret_cast<const void*>(pointer), text, sizeof(text), nullptr);

			CONTEXT walked = context;
			STACKFRAME64 frame{};
			frame.AddrPC = { walked.Rip, 0, AddrModeFlat };
			frame.AddrStack = { walked.Rsp, 0, AddrModeFlat };
			frame.AddrFrame = { walked.Rbp, 0, AddrModeFlat };
			while (stack.size() < 3 && StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, thread, &frame, &walked, nullptr,
				SymFunctionTableAccess64, SymGetModuleBase64, nullptr)) {
				// 呼び出し元は戻り先のアドレスなので、1 つ前の命令の行を調べる
				const DWORD64 address = frame.AddrPC.Offset - (stack.empty() ? 0 : 1);
				stack.emplace_back(symbols.functionAt(address), symbols.lineAt(address));
			}
		});
		Assert::AreEqual(size_t{ 3 }, stack.size());
		Assert::AreEqual(std::wstring(L"t.divide"), stack[0].first);
		Assert::AreEqual(DWORD{ 7 }, stack[0].second);
		Assert::AreEqual(std::wstring(L"t.entrypoint"), stack[1].first);
		Assert::AreEqual(DWORD{ 17 }, stack[1].second);
		Assert::AreEqual(std::wstring(L"$yc.start"), stack[2].first);
		// 別のブロックの変数（other）は見えない
		Assert::IsTrue(names == std::set<std::wstring>{ L"a", L"b", L"text", L"big", L"inner" });
		Assert::IsTrue(a == 7 && b == 0 && big == 5000000007 && inner == 2.5);
		Assert::AreEqual("hi", text);
	}

	/// <summary>文のある行と、関数の末尾の行に命令があること。PDB の場所とソースのハッシュ値が記録されること。</summary>
	TEST_METHOD(LinesAndFiles)
	{
		const TemporaryDirectory directory;
		directory.write(L"src\\日本 語.y", "package p;\n"
			"internal func loops(n: int32) {\n"
			"	for (var i = 0; i < n; ++i) {\n"
			"		if (i == 2) {\n"
			"			continue;\n"
			"		}\n"
			"		g();\n"
			"	}\n"
			"	while (false) {\n"
			"		break;\n"
			"	}\n"
			"\n"
			"}\n");
		directory.write(L"src\\b.y", "package p; internal func g() {\n}\npublic func h(value: handle, c: char16, d: float, e: bool): bool {\n\te\n}");
		compile(L"-g --target=dll --src-dir=src -o \"出力\\lib.dll\"", directory);
		const std::filesystem::path image = directory.path() / L"出力" / L"lib.dll";
		Assert::IsTrue(std::filesystem::exists(directory.path() / L"出力" / L"lib.pdb"));

		const Symbols symbols(reinterpret_cast<HANDLE>(this), image, 0x180000000);
		const IMAGEHLP_MODULEW64 module = symbols.module();
		Assert::IsTrue(module.SymType == SymPdb && module.LineNumbers && !module.PdbUnmatched);
		Assert::AreEqual((directory.path() / L"出力" / L"lib.pdb").wstring(), std::wstring(module.CVData));
		const std::set<std::wstring> lines = symbols.lines();
		for (const wchar_t* expected : { L"日本 語.y:2", L"日本 語.y:3", L"日本 語.y:4", L"日本 語.y:5", L"日本 語.y:7", L"日本 語.y:9", L"日本 語.y:10",
			L"日本 語.y:13", L"b.y:2", L"b.y:3", L"b.y:4", L"b.y:5" }) {
			Assert::IsTrue(lines.contains(expected), expected);
		}
		for (const wchar_t* unexpected : { L"日本 語.y:6", L"日本 語.y:8", L"日本 語.y:12" }) {
			Assert::IsFalse(lines.contains(unexpected), unexpected);
		}
		// 3 は SHA-256
		Assert::IsTrue(std::pair<DWORD, DWORD>{ 3, 32 } == symbols.checksum(directory.path() / L"src" / L"b.y"));
	}

	/// <summary>catch の変数と、finally の中で使う外側の変数・引数・this が分かること。</summary>
	TEST_METHOD(Exceptions)
	{
		const TemporaryDirectory directory;
		directory.write(L"main.y", "package t; using system;\n"
			"internal class E: Exception { public readonly prop code: int32; public E(code: int32) { this.code = code; } }\n"
			"internal class C {\n"
			"	private prop number: int32 = 3;\n"
			"	public C() { }\n"
			"	public method run(a: int32, zero: int32) {\n"
			"		var local: int64 = 5i64;\n"
			"		try {\n"
			"			throw<E> new(7);\n"
			"		} catch (e: E) {\n"
			"			local += e.code;\n"
			"			CATCH\n"
			"		} finally {\n"
			"			const inner = a + 1;\n"
			"			this.number += inner;\n"
			"			local += this.number;\n"
			"			FINALLY\n"
			"		}\n"
			"	}\n"
			"}\n"
			"public func entrypoint(): int32 { const $c: C = new(); c.run(1, 0); 0 }\n");
		const auto readSource = [&](std::string_view inCatch, std::string_view inFinally) {
			std::ifstream file(directory.path() / L"main.y", std::ios::binary);
			std::string source{ std::istreambuf_iterator<char>(file), {} };
			source.replace(source.find("CATCH"), 5, inCatch);
			source.replace(source.find("FINALLY"), 7, inFinally);
			return source;
		};
		directory.write(L"catch.y", readSource("1 / zero;", ""));
		directory.write(L"finally.y", readSource("", "a / zero;"));
		compile(L"-g catch.y", directory);
		compile(L"-g finally.y", directory);

		// 1 回目は throw で止まるので、2 回目の除算まで進める
		const std::filesystem::path first = directory.path() / L"catch.exe";
		debugUntilThrow(first, [&](HANDLE process, HANDLE thread, DWORD64 base) {
			const Symbols symbols(process, first, base);
			const CONTEXT context = contextOf(process, thread, symbols);
			Assert::AreEqual(DWORD{ 12 }, symbols.lineAt(context.Rip));
			const auto variables = symbols.variablesAt(context.Rip);
			Assert::AreEqual(int64_t{ 12 }, readVariable<int64_t>(process, context, variables, L"local"));
			const DWORD64 object = readVariable<DWORD64>(process, context, variables, L"e");
			Assert::IsTrue(object != 0);
			Assert::AreEqual(std::wstring(L"t.E"), symbols.nameOf(symbols.pointeeOf(variables.at(L"e").TypeIndex)));
		}, 2);

		const std::filesystem::path second = directory.path() / L"finally.exe";
		debugUntilThrow(second, [&](HANDLE process, HANDLE thread, DWORD64 base) {
			const Symbols symbols(process, second, base);
			const CONTEXT context = contextOf(process, thread, symbols);
			Assert::AreEqual(DWORD{ 17 }, symbols.lineAt(context.Rip));
			const auto variables = symbols.variablesAt(context.Rip);
			Assert::AreEqual(int32_t{ 2 }, readVariable<int32_t>(process, context, variables, L"inner"));
			// 外側の変数は、領域への参照として記録する
			const auto readReference = [&]<typename Value>(const wchar_t* name, Value value) {
				const DWORD64 address = readVariable<DWORD64>(process, context, variables, name);
				Assert::IsTrue(ReadProcessMemory(process, reinterpret_cast<const void*>(address), &value, sizeof(value), nullptr), name);
				return value;
			};
			Assert::AreEqual(int64_t{ 17 }, readReference(L"local", int64_t{}));
			Assert::AreEqual(int32_t{ 1 }, readReference(L"a", int32_t{}));
			Assert::AreEqual(int32_t{ 0 }, readReference(L"zero", int32_t{}));
			Assert::IsTrue(variables.contains(L"this"));
		}, 2);
	}

	/// <summary>構造体のフィールド、継承元、列挙のメンバーが分かること。別のパッケージの同じ名前の型と区別できること。</summary>
	TEST_METHOD(Types)
	{
		const TemporaryDirectory directory;
		directory.write(L"other.y", "package other; public struct S { z: int32; w: int32; } public func make(): S { { z = 5 } }");
		directory.write(L"main.y", "package t;\n"
			"internal enum Color { Red, Green = 7 }\n"
			"internal struct Base { a: int8; b: int64; }\n"
			"internal struct Derived: Base { color: Color; ok: bool; }\n"
			"internal struct S { x: int32; y: int32; }\n"
			"internal func stop(d: Derived, s: S, zero: int32): int32 {\n"
			"	const o = other.make();\n"
			"	const c = d.color;\n"
			"	1 / zero\n"
			"}\n"
			"public func entrypoint(): int32 { stop({ a = 1i8, b = 2i64, color = Color.Green, ok = true }, { x = 3, y = 4 }, 0) }\n");
		compile(L"-g main.y other.y", directory);
		const std::filesystem::path executable = directory.path() / L"main.exe";

		struct Derived {
			int8_t a;
			int64_t b;
			int32_t color;
			bool ok;
		};
		Derived d{};
		std::pair<int32_t, int32_t> s;
		std::map<std::wstring, std::vector<std::wstring>> types;
		debugUntilThrow(executable, [&](HANDLE process, HANDLE thread, DWORD64 base) {
			const Symbols symbols(process, executable, base);
			const CONTEXT context = contextOf(process, thread, symbols);
			const auto variables = symbols.variablesAt(context.Rip);
			d = readVariable<Derived>(process, context, variables, L"d");
			s = readVariable<std::pair<int32_t, int32_t>>(process, context, variables, L"s");
			for (const auto& [name, symbol] : variables) {
				if (name != L"zero") types.emplace(name + L" " + symbols.nameOf(symbol.TypeIndex), symbols.membersOf(symbol.TypeIndex));
			}
		});
		Assert::IsTrue(d.a == 1 && d.b == 2 && d.color == 7 && d.ok);
		Assert::IsTrue(s.first == 3 && s.second == 4);
		std::wstring text;
		for (const auto& [name, members] : types) {
			text += name + L" {";
			for (const std::wstring& member : members) text += L" " + member;
			text += L" }\n";
		}
		Assert::AreEqual(std::wstring(L"c t.Color { Red:0 Green:7 }\nd t.Derived { t.Base:0 color:16 ok:20 }\no other.S { z:0 w:4 }\ns t.S { x:0 y:4 }\n"), text);
	}

	/// <summary>メソッドの this と引数、オブジェクトのプロパティ、関数の名前が分かること。</summary>
	TEST_METHOD(Classes)
	{
		const TemporaryDirectory directory;
		directory.write(L"lib.y", "package lib; public class Remote { private prop hidden: Inner = { a = 1 }; public prop seen: int32 = 55; } internal struct Inner { a: int64; }");
		directory.write(L"main.y", "package t; using lib;\n"
			"internal class Item {\n"
			"	public prop number: int32;\n"
			"	public Item(value: int32) { number = value; }\n"
			"}\n"
			"internal class Box {\n"
			"	public prop small: int8 = 3i8;\n"
			"	public prop $item: Item = new(77);\n"
			"	public static prop shared: int32 = 12;\n"
			"	public prop twice: int32 { get { item.number * 2 } }\n"
			"	public method stop($other: Item, remote: Remote, zero: int32, special: Special, far: Far): int32 {\n"
			"		const same = other;\n"
			"		1 / zero\n"
			"	}\n"
			"}\n"
			"public func entrypoint(): int32 { const $b: Box = new(); const $r: Remote = new(); const $s: Special = new(); const $f: Far = new(); b.stop(new(88), r, 0, s, f) }\n"
			"internal class Special: Item { public prop more: int64 = 9i64; public Special(): base(66) { } }\n"
			"internal class Far: Remote { public prop last: int32 = 44; }\n");
		compile(L"-g --target=dll lib.y", directory);
		compile(L"-g -r lib.dll main.y", directory);
		const std::filesystem::path executable = directory.path() / L"main.exe";
		debugUntilThrow(executable, [&](HANDLE process, HANDLE thread, DWORD64 base) {
			const Symbols symbols(process, executable, base);
			const CONTEXT context = contextOf(process, thread, symbols);
			Assert::AreEqual(std::wstring(L"t.Box.stop"), symbols.functionAt(context.Rip));
			Assert::AreEqual(DWORD{ 13 }, symbols.lineAt(context.Rip));
			const auto variables = symbols.variablesAt(context.Rip);
			const auto read = [&]<typename Value>(uint64_t address, Value value) {
				Assert::IsTrue(ReadProcessMemory(process, reinterpret_cast<const void*>(address), &value, sizeof(value), nullptr));
				return value;
			};
			const uint64_t self = readVariable<uint64_t>(process, context, variables, L"this");
			Assert::AreEqual(int8_t{ 3 }, read(self + 8, int8_t{}));
			Assert::AreEqual(77, read(read(self + 16, uint64_t{}) + 8, int32_t{}));
			const uint64_t other = readVariable<uint64_t>(process, context, variables, L"other");
			Assert::AreEqual(88, read(other + 8, int32_t{}));
			Assert::AreEqual(other, readVariable<uint64_t>(process, context, variables, L"same"));
			Assert::AreEqual(55, read(readVariable<uint64_t>(process, context, variables, L"remote") + 16, int32_t{}));
			const uint64_t special = readVariable<uint64_t>(process, context, variables, L"special");
			Assert::IsTrue(read(special + 8, int32_t{}) == 66 && read(special + 16, int64_t{}) == 9);
			const uint64_t remoteChild = readVariable<uint64_t>(process, context, variables, L"far");
			Assert::IsTrue(read(remoteChild + 16, int32_t{}) == 55 && read(remoteChild + 24, int32_t{}) == 44);

			std::wstring text;
			for (const wchar_t* name : { L"this", L"other", L"remote", L"special", L"far" }) {
				const ULONG type = symbols.pointeeOf(variables.at(name).TypeIndex);
				text += symbols.nameOf(type) + L" {";
				for (const std::wstring& member : symbols.membersOf(type)) text += L" " + member;
				text += L" }\n";
			}
			// 参照する DLL の、外から見えないプロパティは表示しない
			Assert::AreEqual(std::wstring(L"t.Box { small:8 item:16 }\nt.Item { number:8 }\nlib.Remote { seen:16 }\n"
				L"t.Special { t.Item:0 more:16 }\nt.Far { lib.Remote:0 last:24 }\n"), text);
		});
	}

	/// <summary>インタフェース型の変数と、インタフェースを実装したクラスを読めること。</summary>
	TEST_METHOD(Interfaces)
	{
		const TemporaryDirectory directory;
		directory.write(L"main.y", "package t;\n"
			"internal interface Base { }\n"
			"internal interface Item: Base { method stop(zero: int32, item: Item, base: Base): int32; prop number: int32; }\n"
			"internal class Box: Item {\n"
			"	public prop number: int32 = 77;\n"
			"	public method stop(zero: int32, item: Item, base: Base): int32 {\n"
			"		1 / zero\n"
			"	}\n"
			"}\n"
			"public func entrypoint(): int32 { const $b: Box = new(); const i: Item = b; i.stop(0, i, i) }\n");
		compile(L"-g main.y", directory);
		const std::filesystem::path executable = directory.path() / L"main.exe";
		debugUntilThrow(executable, [&](HANDLE process, HANDLE thread, DWORD64 base) {
			const Symbols symbols(process, executable, base);
			const CONTEXT context = contextOf(process, thread, symbols);
			Assert::AreEqual(std::wstring(L"t.Box.stop"), symbols.functionAt(context.Rip));
			Assert::AreEqual(DWORD{ 7 }, symbols.lineAt(context.Rip));
			const auto variables = symbols.variablesAt(context.Rip);
			const uint64_t self = readVariable<uint64_t>(process, context, variables, L"this");
			Assert::AreEqual(self + 8, readVariable<uint64_t>(process, context, variables, L"item"));
			Assert::AreEqual(self + 16, readVariable<uint64_t>(process, context, variables, L"base"));
			int32_t number = 0;
			Assert::IsTrue(ReadProcessMemory(process, reinterpret_cast<const void*>(self + 24), &number, sizeof(number), nullptr));
			Assert::AreEqual(77, number);
			std::wstring text;
			for (const wchar_t* name : { L"this", L"item", L"base" }) {
				const ULONG type = symbols.pointeeOf(variables.at(name).TypeIndex);
				text += symbols.nameOf(type) + L" {";
				for (const std::wstring& member : symbols.membersOf(type)) text += L" " + member;
				text += L" }\n";
			}
			Assert::AreEqual(std::wstring(L"t.Box { number:24 }\nt.Item { }\nt.Base { }\n"), text);
		});
	}

	/// <summary>配列の要素数と、最初の要素を調べられること。</summary>
	TEST_METHOD(Arrays)
	{
		const TemporaryDirectory directory;
		directory.write(L"main.y", "package t;\n"
			"internal struct S { x: int32; y: int8; }\n"
			"internal func stop(zero: int32, n: array<const int16>, s: S[], c: array<$C?>?, i: array<const $I>): int32 {\n"
			"	1 / zero\n"
			"}\n"
			"public func entrypoint(): int32 { stop(cast<int32>(make().length), numbers(), items(), objects(), faces()) }\n"
			"internal func $make(): int8[] { new(0) }\n"
			"internal interface I { } internal class C: I { public prop $kids: array<$C> = new(0); }\n"
			"internal func $objects(): array<$C?> { new(4) }\n"
			"internal func $faces(): array<const $I> { const $c: C = new(); [$c] }\n"
			"internal func $numbers(): array<const int16> { [7i16, 8i16, 9i16] }\n"
			"internal func $items(): S[] { [{ x = 5, y = 6i8 }, { x = 1 }] }\n");
		compile(L"-g main.y", directory);
		const std::filesystem::path executable = directory.path() / L"main.exe";
		debugUntilThrow(executable, [&](HANDLE process, HANDLE thread, DWORD64 base) {
			const Symbols symbols(process, executable, base);
			const CONTEXT context = contextOf(process, thread, symbols);
			Assert::AreEqual(DWORD{ 4 }, symbols.lineAt(context.Rip));
			const auto variables = symbols.variablesAt(context.Rip);
			std::wstring text;
			for (const wchar_t* name : { L"n", L"s", L"c", L"i" }) {
				const ULONG type = symbols.pointeeOf(variables.at(name).TypeIndex);
				text += symbols.nameOf(type) + L" {";
				for (const std::wstring& member : symbols.membersOf(type)) text += L" " + member;
				struct { uint64_t type; int64_t length; int16_t first; } header{};
				Assert::IsTrue(ReadProcessMemory(process, reinterpret_cast<const void*>(readVariable<uint64_t>(process, context, variables, name)), &header, sizeof(header), nullptr));
				text += L" } " + std::to_wstring(header.length);
				// オブジェクトの要素は、ポインタなので値が決まらない
				text += (std::wstring_view(name) < L"j" ? L"" : L" " + std::to_wstring(header.first)) + std::wstring(L"\n");
			}
			Assert::AreEqual(std::wstring(L"array<const int16> { length:8 first:16 } 3 7\narray<t.S> { length:8 first:16 } 2 5\narray<$t.C?> { length:8 first:16 } 4\narray<const $t.I> { length:8 first:16 } 1\n"), text);
		});
	}

	/// <summary>-O2 と同時に指定でき、動作が変わらないこと。</summary>
	TEST_METHOD(Optimized)
	{
		const TemporaryDirectory directory;
		directory.write(L"a.y", "package p;\nimport \"kernel32.dll\" { internal func MulDiv(a: int32, b: int32, c: int32): int32; }\n"
			"public func entrypoint(): int32 {\n	var s = 0;\n	for (var i = 0; i < 10; i++) {\n		s += f(i);\n	}\n	s\n}\n");
		directory.write(L"b.y", "package p;\ninternal func f(n: int32): int32 {\n	if (n > 5) { return MulDiv(n, 2, 1); }\n	n\n}\n"
			"import \"kernel32.dll\" { internal func MulDiv2(a: int32, b: int32, c: int32): int32 as \"MulDiv\"; }\n");
		compile(L"-g -O2 a.y b.y", directory);
		Assert::AreEqual(75, runProcess(directory.path() / L"a.exe", L"", directory).exitCode);
		const Symbols symbols(reinterpret_cast<HANDLE>(this), directory.path() / L"a.exe", 0x140000000);
		Assert::IsTrue(symbols.module().SymType == SymPdb && !symbols.lines().empty());
	}

	/// <summary>-g が無い場合は PDB を出力しないこと。-g がある場合だけ、行の変更で作り直すこと。</summary>
	TEST_METHOD(Incremental)
	{
		const TemporaryDirectory directory;
		const auto objectCount = [&] {
			size_t count = 0;
			for (const auto& item : std::filesystem::directory_iterator(directory.path() / L"obj" / L"a.exe")) {
				if (item.path().extension() == L".obj") ++count;
			}
			return count;
		};
		const auto objectName = [&] {
			for (const auto& item : std::filesystem::directory_iterator(directory.path() / L"obj" / L"a.exe")) {
				const std::wstring name = item.path().filename().wstring();
				if (name.starts_with(L"a.y.") && name.ends_with(L".obj")) return name;
			}
			return std::wstring();
		};
		directory.write(L"a.y", "package p; public func entrypoint(): int32 { 7 }");
		compile(L"a.y", directory);
		Assert::IsFalse(std::filesystem::exists(directory.path() / L"a.pdb"));
		const std::wstring plain = objectName();
		compile(L"-g a.y", directory);
		const std::wstring debug = objectName();
		compile(L"-g a.y", directory);
		Assert::IsTrue(plain != debug && debug == objectName());
		directory.write(L"a.y", "package p;\npublic func entrypoint(): int32 { 7 }");
		compile(L"-g a.y", directory);
		Assert::IsTrue(debug != objectName());
		compile(L"a.y", directory);
		Assert::IsTrue(plain == objectName());
		Assert::AreEqual(size_t{ 2 }, objectCount());
	}

	/// <summary>EXE と PDB の一方に書けない場合は、両方とも前回のものを残すこと。</summary>
	TEST_METHOD(OutputInUse)
	{
		const TemporaryDirectory directory;
		directory.write(L"a.y", "package p; public func entrypoint(): int32 { 7 }");
		compile(L"-g a.y", directory);
		directory.write(L"a.y", "package p; public func entrypoint(): int32 { 8 }");
		for (const wchar_t* name : { L"a.exe", L"a.pdb" }) {
			const HANDLE lock = CreateFileW((directory.path() / name).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
			const ProcessResult result = runCompiler(L"-g a.y", directory);
			CloseHandle(lock);
			Assert::AreEqual(3, result.exitCode, name);
			Assert::IsTrue(result.error.starts_with("yc: error: "), name);
			Assert::AreEqual(7, runProcess(directory.path() / L"a.exe", L"", directory).exitCode, name);
			const Symbols symbols(reinterpret_cast<HANDLE>(this), directory.path() / L"a.exe", 0x140000000);
			Assert::IsTrue(symbols.module().SymType == SymPdb && !symbols.module().PdbUnmatched, name);
		}
		compile(L"-g a.y", directory);
		Assert::AreEqual(8, runProcess(directory.path() / L"a.exe", L"", directory).exitCode);
		// PDB と同じ名前には出力できない
		Assert::AreEqual(2, runCompiler(L"-g a.y -o a.pdb", directory).exitCode);
	}
};

} // namespace yc_tests
