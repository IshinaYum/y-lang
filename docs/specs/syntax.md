# y-lang 言語仕様 - 構文

## 1. 外部関数宣言

```ebnf
import_declaration = "import" string_literal "{" { extern_function_declaration } "}" ;
extern_function_declaration =
    access_modifier "func" identifier "(" [ extern_parameter_list ] ")" [ ":" type ] ";"
  | access_modifier "func" identifier "(" [ extern_parameter_list ] ")" [ ":" type ] "as" string_literal ";" ;
extern_parameter_list = extern_parameter { "," extern_parameter } ;
extern_parameter      = identifier ":" [ "const" ] type ;
parameter_list = parameter { "," parameter } ;
parameter      = [ "$" ] identifier ":" [ "const" ] type ;
type           = ( identifier [ "<" type ">" ] | "array" "<" [ "const" ] [ "$" ] type ">" ) [ "[" "]" ] ;
access_modifier = "public" | "internal" ;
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
- 引数と戻り値の型に、クラスとインタフェースは使えません（コンパイルエラー）。
- 外部関数の引数名に `$` を付けるとコンパイルエラーです。通常の関数やメソッドの引数に付ける `$` とは区別します。
- 戻り値の型に `string8`・`string16`・`string32`（エイリアスの `string` を含む）は使えません（コンパイルエラー）。DLL が返す文字列は `handle` で受け取ります。引数の型には使えます。

```y
import "example.dll" {
    internal func take($obj: handle); // エラー：外部関数の引数に $ は付けられない
}
```

## 2. 関数宣言

```ebnf
function_declaration =
    access_modifier "func" [ "$" ] identifier "(" [ parameter_list ] ")" [ ":" type ] block ;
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

- クラスの外に書く関数のアクセス修飾子は `public` または `internal` だけで、関数の参照範囲を表します。クラスメンバのアクセス修飾子は「7. クラスメンバのアクセス修飾子」を参照してください。
- 引数は、名前、コロン、型の順に宣言します。型の前に `const` を置いた引数は、関数内で代入できません。
- 名前の前に `$` を付けた引数は、渡されたオブジェクトの所有者になります（`class.md` の「4.6 オブジェクトの所有権」参照）。
- 戻り値の型を省略した関数は、値を返しません。
- 関数名の直前に `$` を付けると、戻り値のオブジェクトの所有権を呼び出し元へ渡します（`class.md` の「4.6 オブジェクトの所有権」参照）。
- ブロックの末尾にセミコロンを付けずに式を書いた場合、その式の値が関数の戻り値になります。関数の途中で値を返す場合は `return` を使います（「5.6 `return`」参照）。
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
variable_declaration = ("const" | "var") [ "$" ] identifier [ ":" type ] "=" expression ";" ;
```

```y
const x: int32 = 10;
const y: int32 = addInt(x, 11);
var i = 0;
```

- `const` は変更できない変数を宣言します。
- `var` は変更できる変数を宣言します。
- `: 型` を省略した場合は、初期値の型から型を推論します。
- 名前の前に `$` を付けた変数は、オブジェクトの所有者になります（`class.md` の「4.6 オブジェクトの所有権」参照）。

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

配列リテラルと添え字による要素アクセスは「6.4 配列」を参照してください。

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
  - 例外として、一方が値を返し、もう一方が `break`・`continue`・`return` で終わる場合はエラーになりません。`if` の値と型は、値を返す側の値と型になります。
  - `else if` を続けた場合、後ろの `if` のすべての分岐が `break`・`continue`・`return` で終わっていても、この例外には当てはまりません（コンパイルエラー）。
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

public func sample5(a: int32): int32 {
    if (a < 0) {
        return 0;               // OK：return で関数を抜けるので、値がなくてもよい
    } else {
        a
    }
}

public func sample6(a: int32): int32 {
    var sum = 0;
    for (var i: int32 = 0; i < a; ++i) {
        sum += if (i == 3) { continue; } else { i };    // OK：i が 3 のときは加算しない
    }
    sum
}

public func sample7(a: int32): int32 {
    if (a > 0) {
        1
    } else if (a == 0) {        // エラー：後ろの if が値を返していない
        return 0;
    } else {
        return -1;
    }
}
```

#### すべての分岐が同じ文で抜ける `if`

`else` がある `if` で、すべての分岐が `break` で終わる場合はコンパイルエラーです。すべての分岐が `continue` で終わる場合と、すべての分岐が `return` で終わる場合（値の有無は問わない）も同じです。

- `{ }` の有無による違いはありません。
- `else if` を続けた場合は、先頭の `if` から最後の `else` までの全体で判定します。
- `break` と `continue` のように、異なる種類の文が混ざっている場合は、このエラーになりません。

```y
loop {
    if (a > b) {                // エラー：すべての分岐が break で終わっている
        foo();
        break;
    } else if (a == b) {
        bar();
        break;
    } else {
        baz();
        break;
    }
}

// break を if の後に 1 つだけ書く
loop {
    if (a > b) {
        foo();
    } else if (a == b) {
        bar();
    } else {
        baz();
    }
    break;
}

// 種類が異なる場合は書ける
loop {
    if (a > b) break;
    else continue;
}
```

```y
public func sample8(a: int32, b: int32): int32 {
    if (a > b) return a;        // エラー：すべての分岐が return で終わっている
    else return b;
}

public func sample9(a: int32, b: int32): int32 {
    if (a > b) a else b         // OK：if の値を戻り値にする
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

### 5.6 `return`

```ebnf
return_statement = "return" [ expression ] ";" ;
```

```y
public func returnSample1(a: int32) {
    if (a < 0) return;          // 値を返さずに関数を抜ける
    loopExample(a, 1);
}

public func returnSample2(a: int32): int32 {
    if (a < 0) {
        return 0;               // 0 を戻り値として関数を抜ける
    }
    a + 1
}
```

- `return` は関数の実行を終了し、呼び出し元に戻ります。`if` / `else` の中にも書けます。ただし、すべての分岐を `return` で終えることはできません（「5.1 `if` 文」参照）。
- `return` の後に式を書いた場合、その式の値が関数の戻り値になります。
- 所有権付きオブジェクトを返す関数やメソッドでは、`return $obj;` のように所有者の名前に `$` を付けて返します。ブロック末尾の式で返す場合も同じです。
- 戻り値の型の規則は、ブロックの末尾に書いた戻り値と同じです。
  - 値の型が関数の戻り値の型と異なる場合は、「6.1 型の暗黙変換」の表に従って変換します。変換できない場合はコンパイルエラーです。
  - 戻り値の型を省略した関数で、値を返す `return` を書いた場合はコンパイルエラーです。
  - 戻り値の型がある関数で、値を指定しない `return;` を書いた場合はコンパイルエラーです。

```y
public func returnSample3(a: int32): int64 {
    if (a < 0) return 0;        // OK：int32 から int64 へ暗黙的に変換する
    if (a == 0) return 1.5;     // エラー：戻り値の型が合わない
    if (a == 1) return;         // エラー：戻り値の型があるのに値を返していない
    1
}

public func returnSample4(a: int32) {
    if (a < 0) return 0;        // エラー：戻り値の型がないのに値を返している
}
```

#### 末尾の値を省略できる場合

戻り値の型がある関数は、ブロックの末尾に値が必要です。値がない場合はコンパイルエラーです。ただし、ブロックの最後の文が次のどちらかの場合は、末尾の値は不要です。

- 値を指定した `return`。
- 後置条件を持たない `loop` で、その `loop` を終了する `break` がないもの。内側の繰り返しを終了する `break` は、あってもかまいません。

`while`・`for`・後置条件を持つ `loop` は、条件式が常に真でも、末尾の値を省略できません。

```y
public func returnSample5(): int32 {
    loopExample(1, 2);
    return 0;                   // OK：最後の文が return
}

public func returnSample6(a: int32): int32 {
    var i = 0;
    loop {                      // OK：return でしか抜けない
        ++i;
        if (i >= a) return i;
    }
}

public func returnSample7(a: int32): int32 {
    var i = 0;
    loop {                      // エラー：break で抜けた後に返す値がない
        ++i;
        if (i >= a) break;
    }
}

public func returnSample8(): int32 {
    while (true) {              // エラー：while の後に返す値がない
        return 0;
    }
}
```

## 6. 型

配列型は「6.4 配列」を参照してください。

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
| `handle` | 変数ポインタ型, 関数ポインタ型 |
| 基底クラス | その派生クラス |
| インタフェース | そのインタフェースを実装したクラス、そのインタフェースを継承したインタフェース |

表にない組み合わせは暗黙的に変換しません。型が合わない場合はコンパイルエラーです。`handle` から変数ポインタ型・関数ポインタ型へは暗黙的に変換しないので、`cast`（「6.2」参照）を使います。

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

`cast` は、丸括弧内の式を山括弧内の型へ明示的に変換します。変換できるのは、次の表の組み合わせと、同じ型どうし（値は変わらない）だけです。

| 変換元 | 変換先 |
|--------|--------|
| 整数型 | 整数型、浮動小数点型、文字型、`handle` |
| 浮動小数点型 | 整数型、浮動小数点型 |
| 文字型 | 整数型、文字型 |
| `handle` | 整数型、変数ポインタ型、関数ポインタ型 |
| 変数ポインタ型 | `handle` |
| 関数ポインタ型 | `handle` |
| 列挙型 | 整数型 |

- 表にない組み合わせ（例：`string` から `int32`、`bool` から `int32`、`string8` から `string16`）は、コンパイルエラーです。
- クラスとインタフェースは、暗黙的に変換できる組み合わせだけを `cast` で変換できます。基底クラスから派生クラス、インタフェースからクラスへの `cast` は、当面コンパイルエラーです。
- 列挙型から整数型へは `cast` で変換できます。整数型から列挙型への `cast` はコンパイルエラーです（`class.md` の「3. 列挙」参照）。
- 文字型は、同じビット幅の符号なし整数型の文字コードとして変換します。文字型どうしの変換でも、文字コードの値をそのまま使い、UTF-8・UTF-16・UTF-32 の間の変換はしません。
- 整数型・文字型から、ビット幅の小さい整数型・文字型への変換では、変換先のビット幅を超える上位ビットを切り捨てます。
- 整数型・文字型から、ビット幅の大きい整数型・文字型への変換では、変換元が符号付き整数型の場合は符号拡張、符号なし整数型・文字型の場合はゼロ拡張をします。
- ビット幅が同じ整数型・文字型の間の変換では、ビットの並びを変えません。
- 浮動小数点型から整数型への変換では、小数部分をゼロ方向に切り捨てます。次の場合は、実行時に例外が発生します。
  - NaN・無限大を変換した場合。
  - 切り捨て後の値が、変換先の型の範囲に収まらない場合。整数型どうしの変換と異なり、上位ビットの切り捨てはしません。
- `double` から `float` への変換では、`float` で表せる最も近い値に丸めます。絶対値が大きすぎて丸めた結果が `float` の有限範囲を超える場合は、符号に応じた無限大になります。
- `handle` のビット幅は 64 ビットです。整数型から `handle` への変換では、符号付き整数型は符号拡張、符号なし整数型はゼロ拡張をします。
- `handle` から整数型への変換では、変換先のビット幅を超える上位ビットを切り捨てます。
- `handle` と、変数ポインタ型・関数ポインタ型の間の変換では、アドレスの値を変えません。関数ポインタ型は「6.3 関数ポインタ型」、変数ポインタ型は `class.md` の「6. サイズとアドレスの取得」を参照してください。

```y
cast<handle>(0)
cast<handle>(-1)            // 0xFFFFFFFFFFFFFFFF：int32 なので符号拡張する
cast<handle>(4294967295u32) // 0x00000000FFFFFFFF：uint32 なのでゼロ拡張する
cast<handle>(addressof(WndProc)) // 関数ポインタ型から handle へ変換する
cast<uint8>(258)   // 2：上位ビットを切り捨てる
cast<uint64>(-1)   // 18446744073709551615：int32 なので符号拡張する
cast<uint32>(-1)   // 4294967295：ビットの並びを変えない
cast<int32>(2.9)   // 2：小数部分をゼロ方向に切り捨てる
cast<int32>(-2.9)  // -2：小数部分をゼロ方向に切り捨てる
cast<uint8>(-0.5)  // 0：切り捨て後の値が範囲に収まる
cast<uint8>(258.0) // 実行時に例外：uint8 の範囲に収まらない
cast<int32>(1.0e10) // 実行時に例外：int32 の範囲に収まらない
cast<float>(1.1)   // float で表せる最も近い値に丸める
cast<int32>("123") // エラー：string から int32 へは変換できない
cast<int32>(true)  // エラー：bool から int32 へは変換できない（if (b) 1 else 0 と書く）
cast<bool>(1)      // エラー：int32 から bool へは変換できない（a != 0 と書く）
```

浮動小数点型から整数型への変換で発生する例外の種類と、捕捉の方法は未確定です（例外処理の仕様とあわせて決めます）。例外処理が使えるようになるまでの暫定の動作として、例外が発生する場合は、その場でプログラムを異常終了します。

### 6.3 関数ポインタ型

```ebnf
function_pointer_declaration =
    access_modifier identifier ":" "func" "(" [ parameter_list ] ")" [ ":" type ] ";" ;
```

```y
internal WNDPROC: func(hwnd: handle, msg: uint32, wParam: uint64, lParam: uint64): uint64;
```

- 関数と同じく、パッケージ宣言の後、クラスの外に宣言します。先頭のアクセス修飾子は、宣言の参照範囲を表します。
- 引数と戻り値の型を指定して、関数ポインタに名前を付けます。
- 宣言した名前は、関数ポインタの型の名前として使います。
- 戻り値の型を省略した場合は、値を返さない関数を表します。

次の事項は未確定です。

- 関数を関数ポインタに代入する方法と、関数ポインタを通した呼び出し方。
- 外部から呼び出される関数の呼び出し規約。

### 6.4 配列

```ebnf
array_literal = "[" expression { "," expression } "]" ;
index_access  = expression "[" expression "]" ;
```

```y
var $ary: int32[] = [10, 22, 5];  // 初期化
var a: int32 = ary[1];            // a は 22
var $ary2: int32[] = new(10);     // 要素を 10 個持つ配列
```

- 配列はオブジェクトです。配列を持つ変数・プロパティ・引数は、ほかのオブジェクトと同じく名前の前に `$` を付けて所有者にできます（`class.md` の「4.6 オブジェクトの所有権」参照）。
- 配列リテラルは、`[ ]` の中に要素を `,` で区切って書き、その要素を持つ配列を作ります。
- `new(要素数)` は、指定した数の要素を持つ配列を作ります。引数の型は `int64` です。引数には「6.1 型の暗黙変換」も適用します。
- `new` で作った配列の各要素は、要素の型のデフォルト値で初期化されます。
  - 整数型（`int32` など）と浮動小数型（`float`、`double`）のデフォルト値は `0` です。
  - 論理型（`bool`）のデフォルト値は `false` です。
  - 構造体のデフォルト値は、すべてのフィールドが 0（すべてのビットが 0）の値です。
  - すべてのコンストラクタが引数を持つクラスは初期化できないため、配列の要素型にできません。
- 要素には `配列[添え字]` の形でアクセスします。添え字は 0 から始まります。
- 添え字が要素数以上の場合は例外が発生します。例外処理が使えるようになるまでは、プログラムを異常終了します。

#### 配列の型

- `型[]` と `array<型>` は同じ意味です。例えば、`int32[]` と `array<int32>` は同じ型です。
- `型[]` の形では、要素の型に `const` や `$` を付けられません。付ける場合は `array<const int32>` や `array<$exampleClass>` のように書きます。
- 配列型の変数を `const` で宣言した場合、変数に別の配列を代入することはできませんが、要素は変更できます。
- 要素の型の前に `const` を付けると（`array<const int32>`）、要素を変更できない配列になります。
- 多次元配列・配列の配列（`int32[][]`、`array<int32[]>` など）は、初期バージョンでは対応しません。

```y
const $ary3: array<int32> = [33, 5, 1, 51];
ary3[3] = 3;    // OK：要素は変更できる
ary3 = new(2);  // エラー：const の変数には代入できない

var $ary4: array<const int32> = [-1, 499, 31, 46];
ary4[1] = 2;    // エラー：要素が const
ary4 = new(3);  // OK：変数は var
```

#### 要素の所有権

- 要素の型の左に `$` を付けると（`array<$exampleClass>`）、各要素がオブジェクトの所有者になります。
- 要素の型がクラスの場合は、要素を必ず所有者にします。`$` を付けない `array<exampleClass>` や `exampleClass[]` はコンパイルエラーです。
- 要素が所有者である配列の要素に、`$` を付けずに所有者から代入するとコンパイルエラーです。所有権を移す必要があります。

```y
const $o: exampleClass = new();

var $ary5: array<exampleClass> = new(4);  // エラー：クラスの要素に $ がない

var $ary6: array<$exampleClass> = new(4);
ary6[2] = o;   // エラー：所有権の移動が必要
ary6[2] = $o;  // OK：所有権を o から ary6[2] に移す
```

負の要素数や負の添え字を指定した場合の扱いは未確定です。

## 7. クラスメンバのアクセス修飾子

クラスメンバには、次のアクセス修飾子があります。コンパイル単位は、1 回のコンパイルで処理するすべてのソースファイルのまとまりです。

| 修飾子 | 意味 |
|--------|------|
| `public` | どこからでも参照できる。 |
| `publicted` | 同じコンパイル単位からはどこからでも参照できる。別のコンパイル単位からは派生クラスだけが参照できる。 |
| `internal` | 同じコンパイル単位からだけ参照できる。 |
| `protected` | 自クラスと派生クラスから参照できる。コンパイル単位は問わない。 |
| `intected` | 同じコンパイル単位にある自クラスと派生クラスから参照できる。 |
| `instance` | 自クラスと派生クラスから、自己アクセスでだけ参照できる。コンパイル単位は問わない。 |
| `inside` | 同じコンパイル単位にある自クラスと派生クラスから、自己アクセスでだけ参照できる。 |
| `private` | 自クラスからだけ参照できる。 |
| `owner` | 自クラスから、自己アクセスでだけ参照できる。 |

### 7.1 参照できる範囲

次の表の「自クラス」はメンバを宣言したクラス、「派生」はその派生クラスを表します。「同一単位」・「別単位」はメンバを宣言したクラスと参照する側のコンパイル単位の関係を表します。「直接」は自己アクセス、「`x.`」は `x` を介したアクセスです。○は参照できること、×はコンパイルエラーになることを表します。

| 修飾子 | 自クラス<br>直接 | 自クラス<br>`x.` | 派生・同一単位<br>直接 | 派生・同一単位<br>`x.` | 無関係・同一単位<br>`x.` | 派生・別単位<br>直接 | 派生・別単位<br>`x.` | 無関係・別単位<br>`x.` |
|--------|:--:|:--:|:--:|:--:|:--:|:--:|:--:|:--:|
| `public` | ○ | ○ | ○ | ○ | ○ | ○ | ○ | ○ |
| `publicted` | ○ | ○ | ○ | ○ | ○ | ○ | ○ | × |
| `internal` | ○ | ○ | ○ | ○ | ○ | × | × | × |
| `protected` | ○ | ○ | ○ | ○ | × | ○ | ○ | × |
| `intected` | ○ | ○ | ○ | ○ | × | × | × | × |
| `instance` | ○ | × | ○ | × | × | ○ | × | × |
| `inside` | ○ | × | ○ | × | × | × | × | × |
| `private` | ○ | ○ | × | × | × | × | × | × |
| `owner` | ○ | × | × | × | × | × | × | × |

- `x.` の自クラス・派生の列は、`x` の型が参照する側のクラス自身、またはその派生クラスである場合です。派生クラスは参照する側のクラスにキャストできるため、同じクラスの別インスタンスとして扱います。
- `x` の型が参照する側のクラスの基底クラスである場合は、無関係のクラスとして扱います。基底クラスは参照する側のクラスにキャストできない可能性があるため、コンパイル時点で別クラスとみなします。

