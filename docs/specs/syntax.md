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
- 戻り値の型を省略した関数で、ブロックの末尾にセミコロンを付けずに値を返す式を書いた場合はコンパイルエラーです。値を返さない関数の呼び出しは、セミコロンを付けずに書けます。
- ブロックの末尾以外は、文をセミコロンで終えることができます。

```y
public func sample1(a: int32) {
    a + 1                   // エラー：戻り値の型がないのに値を返している
}

public func sample2(a: int32) {
    loopExample(a, 1)       // OK：loopExample は値を返さない
}
```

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

### 3.1 変数の有効範囲

- 変数は、宣言する前に使用できません（コンパイルエラー）。
- 変数が有効なのは、宣言以降、その宣言を書いたブロックの末尾までです。内側のブロックでも使えます。
- 宣言の初期値の中では、その変数自身はまだ使えません。
- `for` 文の初期化で宣言した変数は、その `for` 文の条件式・更新式・ブロックの中で有効です。

```y
public func scopeSample(n: int32) {
    x = 1;                  // エラー：宣言より前で使っている
    var x: int32 = 0;
    var y: int32 = y + 1;   // エラー：初期値の中で y 自身を使っている

    if (n > 0) {
        var z: int32 = x;   // OK：外側のブロックの変数は使える
    }
    x = z;                  // エラー：z は if のブロックの末尾までしか有効でない

    for (var i: int32 = 0; i < n; ++i) {
        x += i;
    }
    x = i;                  // エラー：i は for 文の中だけで有効
}
```

### 3.2 同じ名前の変数

- 有効範囲が重なる場所で、同じ名前の変数や引数を複数宣言することはできません（コンパイルエラー）。次の場合が当てはまります。
  - 同じブロックで、同じ名前の変数を 2 回宣言した。
  - 引数と同じ名前の変数を、その関数の中で宣言した。
  - 外側のブロックで宣言済みの変数と同じ名前の変数を、内側のブロックで宣言した。
  - 1 つの関数に、同じ名前の引数が複数ある。
- 有効範囲が重ならない場合は、同じ名前の変数を宣言できます。

```y
public func sameNameSample(n: int32) {
    var a = 0;
    var a = 1;              // エラー：同じブロックに a がある
    var n = 2;              // エラー：引数に n がある

    if (n > 0) {
        var a = 3;          // エラー：外側のブロックに a がある
        var b = 4;
    } else {
        var b = 5;          // OK：if のブロックの b とは有効範囲が重ならない
    }
}
```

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

### 4.2 `if` 式

```ebnf
if_expression = "if" "(" expression ")" if_value "else" if_value ;
if_value      = block | expression ;
```

`if` は、変数の初期値・引数・演算子の対象など、式を書ける場所に書けます。

```y
var m = if (a > b) a else b;
addInt(if (a > b) a else b, 1);

var sign = if (a > 0) {
    1
} else if (a == 0) {
    0
} else {
    -1
};
```

- 値の規則は「5.1 `if` 文」の「`if` の値」と同じです。値を返さない `if` を式の中に書いた場合はコンパイルエラーです。
- 式の中の `if` では、`{ }` を省略した部分に書けるのは式だけです。最後のセミコロンは、`if` ではなく全体の文の終わりを表します。
- `{ }` を省略した `else` の式は、できるだけ長く続くものとして扱います。`if` の値に続けて演算する場合は、`if` 全体をかっこで囲みます。
- 文の先頭にある `if` は、`if` 式ではなく `if` 文（「5.1 `if` 文」）として扱います。

```y
var x = if (a > b) a else b + 1;    // if (a > b) a else (b + 1)
var y = (if (a > b) a else b) + 1;  // if の値に 1 を足す
var z = if (a > b) { foo(); } else { bar(); };  // エラー：if が値を返さない
```

## 5. 制御文

### 5.1 `if` 文

```ebnf
if_statement = "if" "(" expression ")" if_body [ "else" if_body ] ;
if_body      = block | statement | expression ;
statement    = ? 1 つの文（「; で終わる文」または「制御文」） ? ;
```

```y
if (a > b) {
    a
} else {
    b
}

// ブロックの代わりに、文を 1 つだけ書いた形
if (i >= a) break;

if (a > b) k = a;
else if (a == b) k = 0;
else k = b;
```

```y
// ブロックの代わりに、値になる式を書いた形
public func max(a: int32, b: int32): int32 {
    if (a > b) a else b
}
```

- 条件式の実行結果が真の場合は `if` のブロック・文・式を、偽の場合は省略可能な `else` のブロック・文・式を実行します。
- 文または式が 1 つだけの場合は、`if` と `else` の `{ }` を省略できます。
- `{ }` を省略した場合も、`if` は値を返します。ブロックの末尾と同じく、セミコロンを付けずに書いた式の値が `if` の値になります。セミコロンを付けた場合は文になり、値を返しません。
- `else` は、対応する `else` がまだない、最も近い `if` に対応します。

#### `if` の値

`if` が値を返す場合は、次の規則に従います。`{ }` の有無による違いはありません。

- `else` が必要です。`else` がない場合はコンパイルエラーです。
- `if` と `else` の両方が値を返さなければなりません。一方だけが値を返す場合はコンパイルエラーです。
- `if` と `else` の値の型が異なる場合は、算術演算子と同じ規則で型を揃え、警告を出します（`operators.md` の「算術演算子」参照）。揃えられない場合はコンパイルエラーです。
- `else if` を続けた場合は、後ろの `if` から順にこの規則を適用します。

```y
public func sample1(a: int32, b: int64): int64 {
    if (a > b) a else b         // 警告：a を int64 に変換して揃える
}

public func sample2(a: int32, b: bool): int32 {
    if (b) a else b             // エラー：int32 と bool は揃えられない
}

public func sample3(a: int32, b: int32): int32 {
    if (a > b) a else b;        // エラー：if だけが値を返している（b; は文）
}

public func sample4(a: int32, b: int32): int32 {
    if (a > b) a                // エラー：else がない
}
```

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

ループの本体の `{ }` は、文が 1 つだけの場合も省略できません（コンパイルエラー）。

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

ループの本体の `{ }` は、文が 1 つだけの場合も省略できません（コンパイルエラー）。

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

ループの本体の `{ }` は、文が 1 つだけの場合も省略できません（コンパイルエラー）。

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

