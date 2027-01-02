// library.h : コンパイラに組み込む標準ライブラリのソース
#pragma once
#include <string_view>

namespace yca {

/// <summary>標準ライブラリが内部で使うパッケージの、ソースでの名前。</summary>
constexpr std::string_view libraryPackageAlias = "library";

/// <summary>標準ライブラリが内部で使うパッケージの名前。「$」は識別子に使えないので、利用者のソースからは使えない。</summary>
constexpr std::string_view libraryPackage = "$library";

/// <summary>標準ライブラリのソース。ほかのソースと同じように解析する（docs/specs/library.md）。</summary>
/// <remarks>
/// 解析の指定によって型が変わるので、int・char・string と、接尾辞の無いリテラルの型に頼らずに書く。
/// 例外クラスの大きさは、DLL の互換性に関わるので、変えてはならない。例外クラスの順番は、yc が割り振る識別子の順番と同じ。
/// </remarks>
constexpr std::string_view librarySources[] = {
	// 内部で使うもの
	R"(package library;
import "kernel32.dll" {
	internal func GetStdHandle(id: uint32): handle;
	internal func GetConsoleMode(file: handle, mode: handle): int32;
	internal func WriteConsoleW(console: handle, text: handle, length: uint32, written: handle, reserved: handle): int32;
	internal func ReadConsoleW(console: handle, buffer: handle, length: uint32, read: handle, control: handle): int32;
	internal func WriteFile(file: handle, data: handle, size: uint32, written: handle, overlapped: handle): int32;
	internal func ReadFile(file: handle, buffer: handle, size: uint32, read: handle, overlapped: handle): int32;
	internal func GetLastError(): uint32;
	internal func RtlMoveMemory(to: handle, from: handle, size: uint64);
}
// 数値に変換した結果。status は、0 が成功、1 が形式の誤り、2 が範囲外
internal struct ParsedNumber { value: uint64; isNegative: bool; status: int32; }
// アドレスを進める
internal func advance(address: handle, size: int64): handle { cast<handle>(cast<int64>(address) + size) }
)",
	R"(package system.io;
using system;
using system.text;
using library;
public class IoException: Exception {
	public IoException() { }
	public IoException(text: string16): base(text) { }
}
public class Console {
	private static prop $pending: string8 = null; // ファイルとパイプから読み取った内容
	private static prop position: int64 = 0i64; // pending の中の、次に返す位置
	private static prop isStarted: bool = false; // 最初の行を返したかどうか
	private static prop isEnded: bool = false; // 最後の行が、改行で終わっていないかどうか

	private Console() { }

	public func write(text: string16) { writeTo(0xfffffff5u32, text); }
	public func writeLine(text: string16) { writeTo(0xfffffff5u32, text + "\r\n"u16); }
	public func writeError(text: string16) { writeTo(0xfffffff4u32, text); }
	public func writeErrorLine(text: string16) { writeTo(0xfffffff4u32, text + "\r\n"u16); }

	public func $readLine(): string16 {
		const input = GetStdHandle(0xfffffff6u32);
		if (isAbsent(input)) { return null; }
		var mode: uint32 = 0u32;
		if (GetConsoleMode(input, addressof(mode)) != 0i32) { return $readConsole(input); }
		var $line: string8 = $readBytes(input);
		if (!isStarted) {
			isStarted = true;
			if (line.length >= 3i64 && line.substring(0i64, 3i64) == "\u{feff}"u8) {
				line = line.$substring(3i64, line.length - 3i64);
				if (line.length == 0i64 && isEnded) { return null; }
			}
		}
		Utf8.$toUtf16(line)
	}

	private func isAbsent(file: handle): bool { file == cast<handle>(0i32) || file == cast<handle>(-1i32) }

	private func fail(message: string16, code: uint32) {
		throw<IoException> new(message + "（Windows のエラー "u16 + Utf16.fromInt64(code) + "）"u16);
	}

	private func writeTo(id: uint32, text: string16) {
		if (text.length == 0i64) { return; }
		const output = GetStdHandle(id);
		if (isAbsent(output)) { return; }
		var mode: uint32 = 0u32;
		if (GetConsoleMode(output, addressof(mode)) != 0i32) { writeConsole(output, text); return; }
		const $bytes: string8 = Utf16.$toUtf8(text);
		var begin = 0i64;
		while (begin < bytes.length) {
			const rest = bytes.length - begin;
			const size = if (rest > 1048576i64) 1048576i64 else rest;
			var written: uint32 = 0u32;
			if (WriteFile(output, advance(bytes.handle, begin), cast<uint32>(size), addressof(written), cast<handle>(0i32)) == 0i32) {
				const code = GetLastError();
				if (code == 6u32) { return; } // 閉じられているハンドル。出力先がないものとして扱う
				fail("出力へ書き込めません"u16, code);
			}
			if (written == 0u32) { fail("出力へ書き込めません"u16, 0u32); }
			begin += written;
		}
	}

	private func writeConsole(output: handle, text: string16) {
		var begin = 0i64;
		while (begin < text.length) {
			var count = text.length - begin;
			if (count > 16384i64) {
				count = 16384i64;
				// サロゲートペアの途中で分けない
				if (cast<uint32>(text[begin + count - 1i64]) >> 10u8 == 54u32) { --count; }
			}
			var written: uint32 = 0u32;
			if (WriteConsoleW(output, advance(text.handle, begin * 2i64), cast<uint32>(count), addressof(written), cast<handle>(0i32)) == 0i32) {
				fail("コンソールへ書き込めません"u16, GetLastError());
			}
			if (written == 0u32) { fail("コンソールへ書き込めません"u16, 0u32); }
			begin += written;
		}
	}

	private func $readConsole(input: handle): string16 {
		const $buffer: char16[] = new(4096);
		var $text: string16 = null;
		loop {
			var count: uint32 = 0u32;
			if (ReadConsoleW(input, buffer.handle, 4096u32, addressof(count), cast<handle>(0i32)) == 0i32) {
				fail("コンソールから読み取れません"u16, GetLastError());
			}
			if (count == 0u32) { break; }
			const $part: string16 = new(buffer.handle, count);
			text += part;
			if (part[part.length - 1i64] == '\n'u16) { break; }
		}
		// 行の先頭の Ctrl+Z は、入力の終わり
		if (text.length == 0i64 || text[0i64] == '\u{1a}'u16) { return null; }
		var end = text.length;
		if (text[end - 1i64] == '\n'u16) {
			--end;
			if (end > 0i64 && text[end - 1i64] == '\r'u16) { --end; }
		}
		text.$substring(0i64, end)
	}

	// ファイルまたはパイプから、改行を除いた 1 行を読む。読む内容がない場合は null
	private func $readBytes(input: handle): string8 {
		var i = position;
		while (i < pending.length) {
			if (pending[i] == '\n'u8) {
				const begin = position;
				position = i + 1i64;
				return pending.$substring(begin, (if (i > begin && pending[i - 1i64] == '\r'u8) i - 1i64 else i) - begin);
			}
			++i;
		}
		// 失敗したときに失わないように、pending は読み終わるまで変えない
		const rest = pending.length - position;
		var $buffer: char8[] = new(if (rest < 4096i64) 8192i64 else rest * 2i64);
		RtlMoveMemory(buffer.handle, advance(pending.handle, position), cast<uint64>(rest));
		var count = rest;
		loop {
			if (count == buffer.length) {
				var $larger: char8[] = new(count * 2i64);
				RtlMoveMemory(larger.handle, buffer.handle, cast<uint64>(count));
				buffer = $larger;
			}
			const free = buffer.length - count;
			var read: uint32 = 0u32;
			if (ReadFile(input, advance(buffer.handle, count), if (free > 1073741824i64) 1073741824u32 else cast<uint32>(free), addressof(read), cast<handle>(0i32)) == 0i32) {
				const code = GetLastError();
				// 閉じられているハンドル、ファイルの終わり、書き込む側が閉じたパイプ
				if (code != 6u32 && code != 38u32 && code != 109u32) { fail("入力から読み取れません"u16, code); }
				read = 0u32;
			}
			if (read == 0u32) {
				isEnded = true;
				pending = null;
				position = 0i64;
				if (count == 0i64) { return null; }
				return new(buffer.handle, count);
			}
			const end = count + read;
			while (count < end) {
				if (buffer[count] == '\n'u8) {
					pending = new(advance(buffer.handle, count + 1i64), end - count - 1i64);
					position = 0i64;
					return new(buffer.handle, if (count > 0i64 && buffer[count - 1i64] == '\r'u8) count - 1i64 else count);
				}
				++count;
			}
		}
	}
}
)",
	R"(package system.text;
using system;
using library;
public class FormatException: Exception {
	public FormatException() { }
	public FormatException(text: string16): base(text) { }
}
public class Utf16 {
	private Utf16() { }

	public func $toUtf8(s: string16): string8 {
		if (s is null) { return null; }
		var size = 0i64;
		var i = 0i64;
		while (i < s.length) {
			const c = codeAt(s, i);
			size += if (c < 0x80u32) 1i64 else if (c < 0x800u32) 2i64 else if (c < 0x10000u32) 3i64 else 4i64;
			i += if (c < 0x10000u32) 1i64 else 2i64;
		}
		const $buffer: uint8[] = new(size);
		i = 0i64;
		var at = 0i64;
		while (i < s.length) {
			const c = codeAt(s, i);
			if (c < 0x80u32) {
				buffer[at] = cast<uint8>(c);
			} else {
				if (c < 0x800u32) {
					buffer[at] = cast<uint8>(0xc0u32 | c >> 6u8);
				} else {
					if (c < 0x10000u32) {
						buffer[at] = cast<uint8>(0xe0u32 | c >> 12u8);
					} else {
						buffer[at] = cast<uint8>(0xf0u32 | c >> 18u8);
						++at;
						buffer[at] = cast<uint8>(0x80u32 | c >> 12u8 & 0x3fu32);
						++i;
					}
					++at;
					buffer[at] = cast<uint8>(0x80u32 | c >> 6u8 & 0x3fu32);
				}
				++at;
				buffer[at] = cast<uint8>(0x80u32 | c & 0x3fu32);
			}
			++at;
			++i;
		}
		new(buffer.handle, size)
	}

	public func toInt32(s: string16): int32 { cast<int32>(signed(check(s, parse(s, 2147483647u64, 2147483648u64)))) }
	public func toInt64(s: string16): int64 { signed(check(s, parse(s, 9223372036854775807u64, 9223372036854775808u64))) }
	public func toUInt64(s: string16): uint64 { check(s, parse(s, 18446744073709551615u64, 0u64)).value }

	public func toInt32Or(s: string16, fallback: int32): int32 {
		const n = parse(s, 2147483647u64, 2147483648u64);
		if (n.status == 0i32) cast<int32>(signed(n)) else fallback
	}
	public func toInt64Or(s: string16, fallback: int64): int64 {
		const n = parse(s, 9223372036854775807u64, 9223372036854775808u64);
		if (n.status == 0i32) signed(n) else fallback
	}
	public func toUInt64Or(s: string16, fallback: uint64): uint64 {
		const n = parse(s, 18446744073709551615u64, 0u64);
		if (n.status == 0i32) n.value else fallback
	}

	public func $fromInt64(value: int64): string16 {
		if (value < 0i64) { return $decimal(0u64 - cast<uint64>(value), true); }
		$decimal(cast<uint64>(value), false)
	}
	public func $fromUInt64(value: uint64): string16 { $decimal(value, false) }
	public func $fromHex(value: uint64, digits: int32): string16 {
		if (digits < 1i32 || digits > 16i32) { throw<ArgumentException> new("digits は 1〜16 でなければなりません"u16); }
		const $buffer: char16[] = new(16);
		var i = 16i32;
		var rest = value;
		while (rest != 0u64 || 16i32 - i < digits) {
			--i;
			buffer[i] = "0123456789abcdef"u16[cast<int64>(rest & 15u64)];
			rest >>= 4u8;
		}
		new(advance(buffer.handle, cast<int64>(i) * 2i64), 16i32 - i)
	}

	// i 番目から始まる文字のコード。対になっていないサロゲートは U+FFFD
	private func codeAt(s: string16, i: int64): uint32 {
		const c = cast<uint32>(s[i]);
		if (c >> 11u8 != 27u32) { return c; }
		if (c < 0xdc00u32 && i + 1i64 < s.length) {
			const next = cast<uint32>(s[i + 1i64]);
			if (next >> 10u8 == 55u32) { return 0x10000u32 + ((c & 0x3ffu32) << 10u8) + (next & 0x3ffu32); }
		}
		0xfffdu32
	}

	// 10 進の文字列を読む。limit と negativeLimit は、正と負の場合の、絶対値の最大。negativeLimit が 0 の場合は「-」を使えない
	private func parse(s: string16, limit: uint64, negativeLimit: uint64): ParsedNumber {
		const isNegative = s.length != 0i64 && s[0i64] == '-'u16;
		var i = if (isNegative || s.length != 0i64 && s[0i64] == '+'u16) 1i64 else 0i64;
		var value = 0u64;
		var isOver = false;
		const hasDigits = i < s.length && !(isNegative && negativeLimit == 0u64);
		while (i < s.length) {
			const digit = cast<uint32>(s[i]) - 48u32;
			if (digit > 9u32) { return { value = 0u64, isNegative = false, status = 1i32 }; }
			if (value > (18446744073709551615u64 - digit) / 10u64) { isOver = true; }
			if (!isOver) { value = value * 10u64 + digit; }
			++i;
		}
		if (!hasDigits) { return { value = 0u64, isNegative = false, status = 1i32 }; }
		const isOutside = isOver || value > (if (isNegative) negativeLimit else limit);
		{ value = value, isNegative = isNegative, status = if (isOutside) 2i32 else 0i32 }
	}

	// 変換できなかった場合に、例外を送出する
	private func check(s: string16, number: ParsedNumber): ParsedNumber {
		if (number.status == 1i32) { throw<FormatException> new("文字列 '"u16 + s + "' は、数値として正しくありません"u16); }
		if (number.status == 2i32) { throw<OverflowException> new("文字列 '"u16 + s + "' の値は、型の範囲に収まりません"u16); }
		number
	}

	private func signed(number: ParsedNumber): int64 { cast<int64>(if (number.isNegative) 0u64 - number.value else number.value) }

	private func $decimal(value: uint64, isNegative: bool): string16 {
		const $buffer: char16[] = new(20);
		var i = 20i32;
		var rest = value;
		loop {
			--i;
			buffer[i] = cast<char16>(48u64 + rest % 10u64);
			rest /= 10u64;
			if (rest == 0u64) { break; }
		}
		if (isNegative) {
			--i;
			buffer[i] = '-'u16;
		}
		new(advance(buffer.handle, cast<int64>(i) * 2i64), 20i32 - i)
	}
}
public class Utf8 {
	private Utf8() { }

	public func $toUtf16(s: string8): string16 {
		if (s is null) { return null; }
		var length = 0i64;
		var i = 0i64;
		while (i < s.length) {
			const c = decodeAt(s, i);
			length += if (cast<uint32>(c) < 0x10000u32) 1i64 else 2i64;
			i += cast<int64>(c >> 32u8);
		}
		const $buffer: char16[] = new(length);
		i = 0i64;
		var at = 0i64;
		while (i < s.length) {
			const decoded = decodeAt(s, i);
			const c = cast<uint32>(decoded);
			if (c < 0x10000u32) {
				buffer[at] = cast<char16>(c);
			} else {
				buffer[at] = cast<char16>(0xd7c0u32 + (c >> 10u8));
				++at;
				buffer[at] = cast<char16>(0xdc00u32 | c & 0x3ffu32);
			}
			++at;
			i += cast<int64>(decoded >> 32u8);
		}
		new(buffer.handle, length)
	}

	public func toInt32(s: string8): int32 { Utf16.toInt32(toUtf16(s)) }
	public func toInt64(s: string8): int64 { Utf16.toInt64(toUtf16(s)) }
	public func toUInt64(s: string8): uint64 { Utf16.toUInt64(toUtf16(s)) }
	public func toInt32Or(s: string8, fallback: int32): int32 { Utf16.toInt32Or(toUtf16(s), fallback) }
	public func toInt64Or(s: string8, fallback: int64): int64 { Utf16.toInt64Or(toUtf16(s), fallback) }
	public func toUInt64Or(s: string8, fallback: uint64): uint64 { Utf16.toUInt64Or(toUtf16(s), fallback) }

	public func $fromInt64(value: int64): string8 { Utf16.$toUtf8(Utf16.fromInt64(value)) }
	public func $fromUInt64(value: uint64): string8 { Utf16.$toUtf8(Utf16.fromUInt64(value)) }
	public func $fromHex(value: uint64, digits: int32): string8 { Utf16.$toUtf8(Utf16.fromHex(value, digits)) }

	// i 番目から始まる文字を読む。上位 32 ビットは読んだバイト数、下位 32 ビットは文字のコード。正しくない並びは U+FFFD
	private func decodeAt(s: string8, i: int64): uint64 {
		const first = cast<uint32>(s[i]);
		if (first < 0x80u32) { return 0x100000000u64 + first; }
		if (first < 0xc2u32 || first > 0xf4u32) { return 0x10000fffdu64; }
		const count = if (first < 0xe0u32) 1i64 else if (first < 0xf0u32) 2i64 else 3i64;
		// 2 バイト目だけは、長すぎる表現、サロゲート、範囲外を除くために範囲が狭い
		var low = if (first == 0xe0u32) 0xa0u32 else if (first == 0xf0u32) 0x90u32 else 0x80u32;
		var high = if (first == 0xedu32) 0x9fu32 else if (first == 0xf4u32) 0x8fu32 else 0xbfu32;
		var c = first & (if (count == 1i64) 0x1fu32 else if (count == 2i64) 0x0fu32 else 0x07u32);
		var k = 1i64;
		while (k <= count) {
			const next = if (i + k < s.length) cast<uint32>(s[i + k]) else 0u32;
			if (next < low || next > high) { return cast<uint64>(k) << 32u8 | 0xfffdu64; }
			c = c << 6u8 | next & 0x3fu32;
			low = 0x80u32;
			high = 0xbfu32;
			++k;
		}
		(cast<uint64>(count + 1i64) << 32u8) + c
	}
}
)",
};

} // namespace yca
