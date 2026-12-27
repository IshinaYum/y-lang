# y-lang 言語仕様 - 構文

## 1. 外部関数宣言

```ebnf
import_declaration = "import" string_literal "{" { extern_function_declaration } "}" ;
extern_function_declaration =
    access_modifier "func" identifier "(" [ parameter_list ] ")" [ ":" type ] ";"
  | access_modifier "func" identifier "(" [ parameter_list ] ")" [ ":" type ] "as" string_literal ";" ;
parameter_list = parameter { "," parameter } ;
parameter      = identifier ":" [ "const" ] type ;
type           = identifier [ "<" type ">" ] ;
```

`import` に DLL のパスを指定し、中括弧内に DLL が公開する関数を宣言します。

```y
import "user32.dll" {
    public func MessageBoxW(hWnd: handle, text: string16, caption: string16, type: uint32): int32;

    public func messageBox(hWnd: handle, text: string16, caption: string16, type: uint32): int32 as "MessageBoxW";
}
```

- 外部関数の名前は、宣言の中で使う y-lang 側の名前です。
- `as` に続けて文字列リテラルで DLL 内の実際の名前を指定できます。
- 関数の先頭に指定する `public` または `internal` は、宣言の参照範囲を表します。

## 2. 関数宣言

```ebnf
function_declaration =
    access_modifier "func" identifier "(" [ parameter_list ] ")" [ ":" type ] block ;
```

```y
internal func addInt(a: const int32, b: const int32): int32 {
    a + b
}

public func loopExample(a: int32, b: int32) {
    var i = 0;
    while (i < a) {
        ++i;
    }
}
```

- `public` または `internal` は関数の参照範囲を表します。
- 引数は、名前、コロン、型の順に宣言します。型の前に `const` を置いた引数は、関数内で代入できません。
- 戻り値の型を省略した関数は、値を返しません。
- ブロックの末尾にセミコロンを付けずに式を書いた場合、その式の値が関数の戻り値になります。
- ブロックの末尾以外は、文をセミコロンで終えることができます。

## 3. 変数宣言

```ebnf
variable_declaration = ("const" | "var") identifier [ ":" type ] "=" expression ";" ;
```

```y
const x: int32 = 10;
const y: int32 = addInt(x, 11);
var i = 0;
```

- `const` は変更できない変数を宣言します。
- `var` は変更できる変数を宣言します。
- `: 型` を省略した場合は、初期値の型から型を推論します。

## 4. 式

### 4.1 関数呼び出し

```ebnf
function_call = expression "(" [ argument_list ] ")" ;
argument_list = expression { "," expression } ;
```

```y
addInt(x, 11);
MessageBox(cast<handle>(0), "メッセージ", "AAAA", 0u32);
```

引数はコンマで区切ります。

## 5. 制御文

### 5.1 `if` 文

```ebnf
if_statement = "if" "(" expression ")" block [ "else" ( if_statement | block ) ] ;
```

```y
if (a > b) {
    a
} else {
    b
}
```

条件式の実行結果が真の場合は `if` のブロックを、偽の場合は省略可能な `else` のブロックまたは文を実行します。

### 5.2 `while` 文

```ebnf
while_statement = [ "loop" ] "while" "(" expression ")" block ;
```

```y
loop while (i < a) {
    ++i;
}

// loop を省略した形
while (i < a) {
    ++i;
}
```

`loop while` は条件式が真である間、ブロックを繰り返します。先頭の `loop` は省略でき、省略した場合も動作は同じです。

### 5.3 `loop` 文

```ebnf
loop_statement = "loop" block [ "while" "(" expression ")" ";" ] ;
```

後置条件を持たない `loop` は、条件付きでブロック内から脱出するまで繰り返します。

```y
loop {
    ++i;
    if (i >= a) break;
}

loop {
    ++i;
} while (i < a);
```

`while` をブロックの後に置いた形式では、ブロックを実行した後に条件式を評価し、真である間繰り返します。

### 5.4 `for` 文

```ebnf
for_statement =
    "for" "(" [ for_initializer ] ";" [ expression ] ";" [ expression ] ")" block ;
for_initializer = variable_declaration | expression ;
```

```y
for (var i: int32 = arg01; i < arg02; i += 3) {
    k += i;
}
```

`for` 文は、初期化、繰り返し条件、更新式の順に記述します。各部はセミコロンで区切ります。

### 5.5 `continue` と `break`

```y
continue;
break;
```

- `continue` は現在の繰り返しを終了し、次の繰り返しを開始します。
- `break` は現在の繰り返しまたは `loop` 文を終了します。

## 6. 型

### 6.1 型の暗黙変換

代入（変数の初期化を含む）・引数の受け渡し・戻り値で、値の型と受け取る側の型が異なる場合、次の表の組み合わせに限り暗黙的に変換します。

| 変換先   | 暗黙的に変換できる型（変換元） |
|----------|--------------------------------|
| `int64`  | `int8`, `int16`, `int32`, `uint8`, `uint16`, `uint32` |
| `int32`  | `int8`, `int16`, `uint8`, `uint16` |
| `int16`  | `int8`, `uint8` |
| `uint64` | `uint8`, `uint16`, `uint32` |
| `uint32` | `uint8`, `uint16` |
| `uint16` | `uint8` |
| `double` | `int8`, `int16`, `int32`, `uint8`, `uint16`, `uint32`, `float` |
| `float`  | `int8`, `int16`, `uint8`, `uint16` |

表にない組み合わせは暗黙的に変換しません。型が合わない場合はコンパイルエラーです。

```y
public func takeInt32(v: int32) { }

public func convertSample() {
    var a: int64 = 1;           // OK：int32 から int64 へ暗黙的に変換する
    var b: int32 = 1i64;        // エラー：int64 から int32 へは暗黙的に変換しない
    var c: bool = 1;            // エラー：型が合わない
    takeInt32(1i16);            // OK：int16 から int32 へ暗黙的に変換する
    takeInt32(1.5);             // エラー：引数の型が合わない
}

public func returnInt64(): int64 {
    1                           // OK：int32 から int64 へ暗黙的に変換する
}
```

### 6.2. 型の明示的変換（型キャスト）

```ebnf
cast_expression = "cast" "<" type ">" "(" expression ")" ;
```

`cast` は、丸括弧内の式を山括弧内の型へ明示的に変換します。

- 整数型からビット幅の小さい整数型への変換では、変換先のビット幅を超える上位ビットを切り捨てます。
- 浮動小数点型から整数型への変換では、小数部分をゼロ方向に切り捨てます。
- `double` から `float` への変換では、`float` で表せる最も近い値に丸めます。絶対値が大きすぎて丸めた結果が `float` の有限範囲を超える場合は、符号に応じた無限大になります。

```y
cast<handle>(0)
cast<uint8>(258)   // 2：上位ビットを切り捨てる
cast<int32>(2.9)   // 2：小数部分をゼロ方向に切り捨てる
cast<int32>(-2.9)  // -2：小数部分をゼロ方向に切り捨てる
cast<float>(1.1)   // float で表せる最も近い値に丸める
```

浮動小数点型から整数型へ変換する際、切り捨て後の値が変換先で表せない場合や、NaN・無限大を変換する場合の扱いは未確定です。

