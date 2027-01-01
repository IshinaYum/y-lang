# y-lang 言語仕様 - 標準ライブラリ

> 状態：仕様は決定済みで、まだ実装していません。

- 例外クラスのうち、パッケージ `system` にあるものは `exception.md` の「2. 例外クラス」を参照してください。
- 未確定事項は「7. 未確定事項」にまとめています。

## 1. 概要

標準ライブラリは、コンパイラに組み込まれています。`-r` の指定も、DLL の配布も不要です。

| パッケージ | 定義 | 内容 |
|------------|------|------|
| `system.io` | `Console` | コンソールの入出力（「3」） |
| `system.io` | `IoException` | 入出力の失敗を表す例外（「5」） |
| `system.text` | `Utf8`、`Utf16` | 文字コードの変換、数値と文字列の変換（「4」） |
| `system.text` | `FormatException` | 文字列の形式の誤りを表す例外（「5」） |

```y
package app;
using system.io;
using system.text;

public func entrypoint(): int32 {
    Console.write("数を入力してください：");
    const $line: string = Console.$readLine();
    const n: int64 = Utf16.toInt32Or(line, 0);
    Console.writeLine("2 倍は " + Utf16.fromInt64(n * 2i64) + " です");
    0
}
```

## 2. 共通の規則

- 使うときは、ほかのパッケージの定義と同じく `using` を書くか、完全修飾名で呼び出します（例：`system.text.Utf16.toInt32(s)`）。
- 標準ライブラリのパッケージにも、自分の定義を追加できます。ただし、「1」の表と同じ名前の定義を書くとコンパイルエラーです（`abstract.md` の「4.1 パッケージ宣言」の重複の規則と同じ）。
- `Console`・`Utf8`・`Utf16` は関数だけを持つクラスです。インスタンスは生成できません（コンパイルエラー）。
- 引数と戻り値の型は、`--string-type` などの指定によらず、本書に書いた型です。
- 名前に `$` の付いた関数は、所有権のある新しい文字列を返します。所有者で受け取る場合は `Utf16.$fromInt64(n)` のように `$` を付け、連結や引数にそのまま使う場合は付けません（`string.md` の「2. 文字列の所有権」参照）。
- メモリを確保できない場合は `system.OutOfMemoryException` が発生します。名前が `Or` で終わる関数でも同じです。
- 使わない機能は、出力ファイルに含めません。
- 標準ライブラリは、使う EXE と DLL のそれぞれに入ります。

## 3. `system.io.Console`

| 関数 | 内容 |
|------|------|
| `write(text: string16)` | 標準出力へ書く |
| `writeLine(text: string16)` | 標準出力へ、`text` と改行を書く |
| `writeError(text: string16)` | 標準エラー出力へ書く |
| `writeErrorLine(text: string16)` | 標準エラー出力へ、`text` と改行を書く |
| `$readLine(): string16` | 標準入力から 1 行読む |

### 3.1 出力

- 出力先がコンソールの場合は、コードページの設定によらず、文字をそのまま表示します。ファイルやパイプの場合は、BOM の無い UTF-8 で書きます。対になっていないサロゲートは `U+FFFD` に置き換えます。
- `writeLine` と `writeErrorLine` の改行は CRLF です。`text` の中の改行は変換しません。
- `text` が `null` の場合は、`""` と同じです。
- 出力は溜めずに、呼び出しごとに書きます。
- 出力先がない場合（コンソールのない GUI アプリケーションなど）は、何もしません。それ以外の理由で書けない場合は `IoException` が発生します。

### 3.2 入力

- 戻り値に改行は含みません。行の終わりは LF または CRLF です。
- 入力の終わりに達していて、読む文字がない場合は `null` を返します。空の行は `""` です。最後の行が改行で終わっていない場合も、その行を返します。
- 入力元がファイルやパイプの場合は UTF-8 として読みます。先頭の BOM は読み飛ばし、正しくないバイトの並びは `U+FFFD` に置き換えます。
- 入力元がない場合は `null` を返します。それ以外の理由で読めない場合は `IoException` が発生します。
- 読む処理は、行の終わりより先まで入力を読み取ることがあります。先に読んだ内容は、EXE と DLL の間で共有しません。1 つの入力は、どちらか一方だけで読んでください。

## 4. `system.text.Utf8`・`system.text.Utf16`

文字列型ごとの関数をまとめたクラスです。`Utf8` は `string8`、`Utf16` は `string16` を扱います。次の表の `S` は、`Utf8` では `string8`、`Utf16` では `string16` を表します。

| 関数 | 内容 |
|------|------|
| `Utf8.$toUtf16(s: string8): string16` | UTF-16 の文字列を作る |
| `Utf16.$toUtf8(s: string16): string8` | UTF-8 の文字列を作る |
| `toInt32(s: S): int32`、`toInt64(s: S): int64`、`toUInt64(s: S): uint64` | 数値に変換する |
| `toInt32Or(s: S, fallback: int32): int32`、`toInt64Or(s: S, fallback: int64): int64`、`toUInt64Or(s: S, fallback: uint64): uint64` | 数値に変換する。変換できない場合は `fallback` を返す |
| `$fromInt64(value: int64): S`、`$fromUInt64(value: uint64): S` | 10 進の文字列を作る |
| `$fromHex(value: uint64, digits: int32): S` | 16 進の文字列を作る |

### 4.1 文字コードの変換

- 正しくない並び（UTF-8 として正しくないバイト列、対になっていないサロゲート）は `U+FFFD` に置き換えます。例外は発生しません。
- 途中の `NUL` と、先頭の BOM は、ほかの文字と同じく変換します。
- `null` を渡すと `null` を返します。

```y
const $a: string16 = Utf8.$toUtf16("あ"u8);              // "あ"u16
const $b: string8 = system.text.Utf16.$toUtf8("あ"u16);  // "あ"u8
```

### 4.2 文字列から数値への変換

- 変換できるのは、ASCII の 10 進の数字が 1 つ以上並んだ文字列です。先頭に `+` か `-` を 1 つ書けます。`toUInt64` と `toUInt64Or` では `-` を使えません。
- 先頭の余分な `0` は無視します。空白、桁区切り、接尾辞、`0x`、全角の数字は使えません。
- 形式が正しくない場合と、`null` と `""` の場合は `FormatException` が発生します。形式が正しく、値が型の範囲に収まらない場合は `system.OverflowException` が発生します。
- 名前が `Or` で終わる関数は、これらの例外の代わりに `fallback` を返します。

```y
Utf16.toInt32("-12")            // -12
Utf8.toInt32("+007"u8)          // 7
Utf16.toInt32("12 ")            // FormatException
Utf16.toInt32("2147483648")     // OverflowException
Utf16.toInt32Or("abc", -1)      // -1
```

### 4.3 数値から文字列への変換

- `$fromInt64` と `$fromUInt64` は、余分な `0` と桁区切りのない 10 進の文字列を作ります。負の値の先頭には `-` を付けます。
- `int32` などの小さい整数型は、`int64` へ暗黙的に変換されるので、`$fromInt64` にそのまま渡せます（`syntax.md` の「6.1 型の暗黙変換」参照）。
- `$fromHex` は小文字の 16 進の文字列を作ります。`0x` は付けません。桁数が `digits` より少ない場合は、先頭に `0` を補います。多い場合は、すべての桁を含めます。
- `digits` は 1〜16 です。それ以外の場合は `system.ArgumentException` が発生します。

```y
const $a: string = Utf16.$fromInt64(-12);           // "-12"
const $b: string = Utf16.$fromHex(255u64, 4);       // "00ff"
const $c: string = Utf16.$fromHex(4096u64, 1);      // "1000"
```

## 5. 例外クラス

| クラス | 継承元 | 発生する場合 |
|--------|--------|--------------|
| `system.io.IoException` | `system.Exception` | 入出力に失敗した場合 |
| `system.text.FormatException` | `system.Exception` | 文字列の形式が正しくなく、数値に変換できない場合 |

- 使い方と規則は、`exception.md` の「2. 例外クラス」の表のクラスと同じです。引数のないコンストラクタと `string16` の引数を 1 つ持つコンストラクタがあり、`throw` での送出と継承もできます。
- 別々にコンパイルした DLL と EXE の間でも、同じクラスとして扱います。

## 6. 互換性

- 標準ライブラリを使うかどうかは、作った DLL の形式に影響しません。ただし、`public` な定義の型などに「5」の例外クラスを使った DLL は、標準ライブラリに対応する前の `yc` では参照できません。
- `system.io` か `system.text` に「1」の表と同じ名前の定義がある既存のソースは、コンパイルエラーになります。同じ定義を持つ DLL を参照している場合は、その名前を使った場所でコンパイルエラーです（`abstract.md` の「4.4 別の DLL の定義」参照）。

## 7. 未確定事項

- ファイルの読み書き、コマンドライン引数の取得。
- 文字列の検索・置換・分割。文字列型ごとの関数なので、`Utf8`・`Utf16` に加えることを想定しています。
- 浮動小数と文字列の変換。10 進以外の文字列から数値への変換。
- `string32` 用の `Utf32`。
- 繰り返し連結するためのクラスと、要素数を変えられるリスト。EXE と DLL の間で受け渡す場合の型の扱いを、先に決めます。
