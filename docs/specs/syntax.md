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
type           = ( identifier [ "<" type ">" ] | "array" "<" [ "const" ] [ "$" ] type ">" ) [ "[" "]" ] [ "?" ] ;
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
- 引数と戻り値の型に、クラス、インタフェース、配列は使えません（コンパイルエラー）。関数ポインタ型は使えます。戻り値の型にする場合は `?` が必要です（「6.3 関数ポインタ型」参照）。
- 外部関数の引数名に `$` を付けるとコンパイルエラーです。通常の関数やメソッドの引数に付ける `$` とは区別します。
- 戻り値の型に `string8`・`string16`・`string32`（エイリアスの `string` を含む）は使えません（コンパイルエラー）。DLL が返す文字列は `handle` で受け取り、必要なら `new` で複製して文字列にします（`string.md` の「3.2 `new`」参照）。引数の型には使えます。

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
- 名前の前に `$` を付けた引数は、渡されたオブジェクトまたは文字列の所有者になります（`class.md` の「4.6 オブジェクトの所有権」参照）。
- 戻り値の型を省略した関数は、値を返しません。
- 関数名の直前に `$` を付けると、戻り値のオブジェクトまたは文字列の所有権を呼び出し元へ渡します（`class.md` の「4.6 オブジェクトの所有権」参照）。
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

配列リテラルと添え字による要素アクセスは「6.4 配列」、文字列の連結と文字の取得は `string.md` を参照してください。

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

関数ポインタも同じ書き方で呼び出します（「6.3 関数ポインタ型」参照）。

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

### 4.3 `try` 式

`try` も、`if` と同じく、式を書ける場所に書けます。規則は `exception.md` の「4.4 `try` の値」を参照してください。

```y
const n: int32 = try {
    parse(text)
} catch (e: ParseException) {
    return -1;
};
```

## 5. 制御文

`throw` 文と `try` 文は、`exception.md` を参照してください。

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
  - ただし、一方が値を返し、もう一方が `break`・`continue`・`return`・`throw` で終わる場合はエラーになりません。`if` の値と型は、値を返す側の値と型になります。
  - `else if` を続けた場合、後ろの `if` のすべての分岐が `break`・`continue`・`return`・`throw` で終わっていても、この規則には当てはまりません（コンパイルエラー）。
- `if` と `else` の値の型が異なる場合は、算術演算子と同じ規則で型を揃え、警告を出します（`operators.md` の「算術演算子」参照）。揃えられない場合はコンパイルエラーです。値が `null` の場合と、`null` を許す型の場合は、`class.md` の「4.7 `null`」を参照してください。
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
- すべての分岐が `throw` で終わる場合も、このエラーになりません。分岐ごとに異なる例外を送出することがあるためです。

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

戻り値の型がある関数は、ブロックの末尾に値が必要です。値がない場合はコンパイルエラーです。ただし、ブロックの最後の文が次のどれかの場合は、末尾の値は不要です。

- 値を指定した `return`、または `throw`。
- `try` ブロックと、すべての `catch` ブロックの最後の文が、この一覧のどれかである `try` 文（`exception.md` の「4. `try` 文」参照）。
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

配列型は「6.4 配列」、`null` を許す型（`型?`）は `class.md` の「4.7 `null`」を参照してください。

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
| `handle` | 変数ポインタ型, 関数ポインタ型（`null` を許す型を含む） |
| 関数ポインタ型 | 引数と戻り値の型が同じ関数を指定した `addressof`（「6.3 関数ポインタ型」参照） |
| 基底クラス | その派生クラス |
| インタフェース | そのインタフェースを実装したクラス、そのインタフェースを継承したインタフェース |
| `array<const T>` | 要素の型が同じ `array<T>`（「6.4 配列」参照） |
| `T?` | `T`、`T` へ暗黙的に変換できる型、それらに `?` を付けた型（`class.md` の「4.7 `null`」参照） |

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
| `handle` | 整数型、変数ポインタ型、`null` を許す関数ポインタ型（`WNDPROC?` など） |
| 変数ポインタ型 | `handle` |
| 関数ポインタ型（`null` を許す型を含む） | `handle` |
| 列挙型 | 整数型 |

- 表にない組み合わせ（例：`string` から `int32`、`bool` から `int32`、`string8` から `string16`）は、コンパイルエラーです。
- クラス、インタフェース、配列は、暗黙的に変換できる組み合わせだけを `cast` で変換できます。基底クラスから派生クラス、インタフェースからクラスへの `cast` は、当面コンパイルエラーです。
- 列挙型から整数型へは `cast` で変換できます。整数型から列挙型への `cast` はコンパイルエラーです（`class.md` の「3. 列挙」参照）。
- 文字型は、同じビット幅の符号なし整数型の文字コードとして変換します。文字型どうしの変換でも、文字コードの値をそのまま使い、UTF-8・UTF-16・UTF-32 の間の変換はしません。
- 整数型・文字型から、ビット幅の小さい整数型・文字型への変換では、変換先のビット幅を超える上位ビットを切り捨てます。
- 整数型・文字型から、ビット幅の大きい整数型・文字型への変換では、変換元が符号付き整数型の場合は符号拡張、符号なし整数型・文字型の場合はゼロ拡張をします。
- ビット幅が同じ整数型・文字型の間の変換では、ビットの並びを変えません。
- 浮動小数点型から整数型への変換では、小数部分をゼロ方向に切り捨てます。次の場合は、実行時に `system.OverflowException` が発生します（`exception.md` 参照）。
  - NaN・無限大を変換した場合。
  - 切り捨て後の値が、変換先の型の範囲に収まらない場合。整数型どうしの変換と異なり、上位ビットの切り捨てはしません。
- `double` から `float` への変換では、`float` で表せる最も近い値に丸めます。絶対値が大きすぎて丸めた結果が `float` の有限範囲を超える場合は、符号に応じた無限大になります。
- `handle` のビット幅は 64 ビットです。整数型から `handle` への変換では、符号付き整数型は符号拡張、符号なし整数型はゼロ拡張をします。
- `handle` から整数型への変換では、変換先のビット幅を超える上位ビットを切り捨てます。
- `handle` と、変数ポインタ型・関数ポインタ型の間の変換では、アドレスの値を変えません。関数ポインタ型の `null` は、`handle` の 0 と対応します。`handle` から、`?` を付けない関数ポインタ型への `cast` はコンパイルエラーです。関数ポインタ型は「6.3 関数ポインタ型」、変数ポインタ型は `class.md` の「6. サイズとアドレスの取得」を参照してください。

```y
cast<handle>(0)
cast<handle>(-1)            // 0xFFFFFFFFFFFFFFFF：int32 なので符号拡張する
cast<handle>(4294967295u32) // 0x00000000FFFFFFFF：uint32 なのでゼロ拡張する
cast<handle>(addressof(WndProc)) // 関数のアドレスを handle へ変換する
cast<WNDPROC?>(address) // handle から関数ポインタ型へ変換する：0 は null になる
cast<WNDPROC>(address)  // エラー：? が必要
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


### 6.3 関数ポインタ型

関数のアドレスを表す型です。C 言語の関数ポインタと同じ形で、外部のコードとの間でそのまま受け渡せます。

```ebnf
function_pointer_declaration =
    access_modifier identifier ":" "func" "(" [ extern_parameter_list ] ")" [ ":" type ] ";" ;
```

```y
internal WNDPROC: func(hwnd: handle, msg: uint32, wParam: uint64, lParam: uint64): uint64;

import "user32.dll" {
    internal func CallWindowProcW(prev: WNDPROC?, hwnd: handle, msg: uint32, wParam: uint64, lParam: uint64): uint64;
}

internal func WndProc(hwnd: handle, msg: uint32, wParam: uint64, lParam: uint64): uint64 {
    0u64
}

internal func sample(hwnd: handle, address: handle) {
    const p: WNDPROC = addressof(WndProc);          // 引数と戻り値の型を検査する
    p(hwnd, 0u32, 0u64, 0u64);                      // 関数と同じ書き方で呼び出す
    CallWindowProcW(p, hwnd, 0u32, 0u64, 0u64);     // 外部関数に渡す

    const q: WNDPROC? = cast<WNDPROC?>(address);    // GetProcAddress などで取得したアドレス
    if (q is not null) {
        q(hwnd, 0u32, 0u64, 0u64);                  // OK：null でないことを確認した
    }
}
```

#### 宣言

- 関数と同じく、パッケージ宣言の後、クラスの外に宣言します。先頭のアクセス修飾子は、宣言の参照範囲を表します。
- 引数と戻り値の型を指定して、関数ポインタに名前を付けます。宣言した名前は、型の名前として使います。
- 名前は、同じパッケージの関数・構造体・クラスなどと共有します（`class.md` の「1. 共通の規則」参照）。
- 戻り値の型を省略した場合は、値を返さない関数を表します。
- 引数と戻り値に使える型は、外部関数と同じです（「1. 外部関数宣言」参照）。クラス、インタフェース、配列、引数名の `$` と、戻り値の文字列型は使えません（コンパイルエラー）。構造体と関数ポインタ型は使えます。
- 呼び出し規約は、Windows x64 の標準の規約です。指定する構文はありません。可変長引数の関数と、`__vectorcall` の関数には対応しません。
- 名前を付けずに、変数などの型として `func(...)` を直接書くことはできません（コンパイルエラー）。
- `public` な関数ポインタ型は、`-r` で DLL を参照する側からも使えます。

#### 型の区別

- 関数ポインタ型は、宣言ごとに別の型です。引数と戻り値の型が同じでも、名前が違う関数ポインタ型の間では暗黙的に変換しません。必要な場合は、`handle` を経由して `cast` します。
- `handle` へは暗黙的に変換します。`null` は 0 になります。
- `sizeof` の結果は 8 です。

#### 関数の代入

- 関数を代入するには、`addressof(関数)` と書きます（`class.md` の「6.2 `addressof`」参照）。`p = WndProc` のように、関数名だけを書くとコンパイルエラーです。引数に渡す場合と、戻り値にする場合も同じです。
- 代入できるのは、引数の数、各引数の型、戻り値の型が、関数ポインタ型の宣言とすべて同じ関数だけです。違う場合はコンパイルエラーです。
  - 「6.1 型の暗黙変換」は適用しません。`?` の有無の違いも、型の違いとします。エイリアス（`int` と `int32` など）は同じ型です。
  - 引数の名前と、引数の `const` の違いは問いません。
- 代入できるのは、クラスの外の関数、クラスの関数（`func`）、`import` で宣言した外部関数、`-r` で参照した DLL の関数です。メソッドは代入できません。
- `var p = addressof(WndProc);` のように型を省略した変数は、関数ポインタ型の変数になりません。`handle` へ変換できるだけで、呼び出しと、関数ポインタ型への代入はできません（コンパイルエラー）。

```y
internal COMPARER: func(a: int32, b: int32): int32;
internal func compare(a: int32, b: int32): int32 { a - b }
internal func compare64(a: int64, b: int64): int32 { 0 }

internal func assignSample() {
    const a: COMPARER = addressof(compare);     // OK
    const b: COMPARER = addressof(compare64);   // エラー：引数の型が違う
    const c: COMPARER = compare;                // エラー：addressof がない
    const d = addressof(compare);               // OK：handle に変換できるだけの値
    a(1, 2);                                    // OK
    d(1, 2);                                    // エラー：関数ポインタ型ではない
}
```

#### `null`

- 型の後ろに `?` を付けると（`WNDPROC?`）、`null` を許す型になります。`?` を付けない型は、必ず関数を指します。判定と確認の規則は、クラスと同じです（`class.md` の「4.7 `null`」参照）。
- 次の場所では値が 0 になる場合があるので、`?` を付けない関数ポインタ型は使えません（コンパイルエラー）。
  - 構造体のフィールド。
  - 配列の要素。`array<WNDPROC?>` と書きます。
  - 外部関数の戻り値と、関数ポインタ型の宣言の戻り値。
  - `handle` からの `cast` の変換先。
- 外部のコードから呼び出される関数の引数に、`?` を付けない関数ポインタ型を使った場合、外部のコードが 0 を渡したときの動作は未定義です。0 が渡る可能性がある場合は `?` を付けます。

#### 呼び出し

- `p(引数)` のように、関数と同じ書き方で呼び出します。引数の数の検査と型の変換、戻り値の扱いも関数と同じです。
- 呼び出せるのは、`null` を許さない関数ポインタ型の式です。`null` を許す型の値は、`null` でないことを確認するまで呼び出せません（コンパイルエラー）。
- 確認の対象になるのは、変数と引数だけです。構造体のフィールド、プロパティ、配列の要素の値は、変数で受け取ってから確認します。
- 関数と同じ名前の変数や引数がある場合、その名前は変数や引数を指します。
- 関数ポインタの式を評価してから、引数を左から右の順に評価します。
- 関数ポインタを通した呼び出しから、例外は伝わりません。呼び出した y-lang の関数から例外が出る場合は、異常終了します（`exception.md` の「7.2 外部関数」参照）。
- 次の呼び出しの動作は未定義です。コンパイル時にも実行時にも検出しません。
  - `cast` で、実際の関数とは引数や戻り値の型が異なる関数ポインタ型に変換した値の呼び出し。
  - 関数を持つ DLL を解放した後の呼び出し。

```y
internal struct HANDLER {
    callback: WNDPROC?;
}

internal func callHandler(handler: HANDLER, hwnd: handle) {
    handler.callback(hwnd, 0u32, 0u64, 0u64);   // エラー：null でないことを確認していない

    const callback = handler.callback;          // 型は WNDPROC?
    if (callback is not null) {
        callback(hwnd, 0u32, 0u64, 0u64);       // OK
    }
}
```

#### 比較

- 同じ名前の関数ポインタ型どうしは、`==`・`!=` でアドレスを比較できます。`?` の有無は違ってもかまいません。両側とも `null` の場合は等しく、片方だけが `null` の場合は等しくありません。
- 同じ関数でも、EXE と DLL のように別のコンパイル単位で取得したアドレスは、一致しない場合があります。

#### 対応しないもの

- 変数を取り込む無名関数と、メソッドを指すポインタ。呼び出される関数にデータを渡すには、構造体のアドレスなどを `handle` の引数で渡します。
- COM メソッドの引数と戻り値での使用。`handle` を使います（`com.md` の「2. ABI と呼び出し」参照）。

### 6.4 配列

```ebnf
array_literal = "[" [ expression { "," expression } ] "]" ;
index_access  = expression "[" expression "]" ;
```

```y
var $ary: int32[] = [10, 22, 5];  // 初期化
var a: int32 = ary[1];            // a は 22
var $ary2: int32[] = new(10);     // 要素を 10 個持つ配列
var $empty: int32[] = [];         // 要素のない配列
var $empty2: int32[] = new();     // 要素のない配列
```

- 配列はオブジェクトです。配列を持つ変数・プロパティ・引数は、ほかのオブジェクトと同じく名前の前に `$` を付けて所有者にできます（`class.md` の「4.6 オブジェクトの所有権」参照）。
- 配列リテラルは、`[ ]` の中に要素を `,` で区切って書き、その要素を持つ配列を作ります。空の `[]` は、要素のない配列を作ります。
  - 配列の型は、受け取り先の型から決まります。`var $a = [1, 2];` や `var $a = [];` のように、受け取り先の型が配列に決まらない場合はコンパイルエラーです。
  - 各要素の値は、代入と同じ規則で要素の型へ変換します。
- 配列リテラル、`new(要素数)`、`new()` で作った配列は、`new()` で生成したクラスのオブジェクトと同じく、必ず所有者で受け取ります（`class.md` の「4.5 オブジェクトの生成」参照）。
- `new(要素数)` は、指定した数の要素を持つ配列を作ります。引数の型は `int64` です。引数には「6.1 型の暗黙変換」も適用します。
  - `new(0)` と、引数を省略した `new()` は、要素のない配列を作ります。
  - 要素数が負の場合は `system.ArgumentException`、メモリを確保できない場合は `system.OutOfMemoryException` が発生します（`exception.md` 参照）。
- `new` で作った配列の各要素は、要素の型のデフォルト値で初期化されます。
  - 整数型（`int32` など）と浮動小数型（`float`、`double`）のデフォルト値は `0` です。
  - 論理型（`bool`）のデフォルト値は `false` です。
  - 構造体のデフォルト値は、すべてのフィールドが 0（すべてのビットが 0）の値です。
  - 文字型、文字列型、`handle`、列挙型、関数ポインタ型（`WNDPROC?` など）のデフォルト値は、すべてのビットが 0 の値です。関数ポインタ型では `null` を表します。文字列型は、構造体の初期化で指定しなかったフィールドと同じ `null` になります。列挙型は、対応するメンバーがない場合があります。
  - `?` を付けないクラスの場合は、先頭の要素から順に、引数の無いコンストラクタで生成します。引数の無いコンストラクタを使えないクラスの配列は、`new(要素数)` では作れません（`new(0)` もコンパイルエラー）。配列リテラルと、引数を省略した `new()` では作れます。
  - `null` を許す型（`array<$exampleClass?>` など）の場合は `null` です。オブジェクトは生成しないので、引数の無いコンストラクタがないクラスと、インタフェースでも使えます。
  - `?` を付けないインタフェースの場合は、生成するクラスが決まらないので、`new(要素数)` では作れません（`new(0)` もコンパイルエラー）。配列リテラルと、引数を省略した `new()` では作れます。
- 要素には `配列[添え字]` の形でアクセスします。添え字は 0 から始まります。
- 添え字の型は `int64` です。「6.1 型の暗黙変換」も適用します。`uint64` の値には `cast` が必要です。
- 添え字が負の場合と、要素数以上の場合は `system.IndexOutOfRangeException` が発生します（`exception.md` 参照）。
- 要素数は `配列.length` で取得します。型は `int64` で、読み取り専用です（代入するとコンパイルエラー）。
- 要素への代入では、配列、添え字、範囲の検査、右側の式の順に評価します。複合代入でも、配列と添え字は 1 回だけ評価します。右側の式の中で、その配列自体を破棄した場合の動作は未定義です。
- 配列どうしを `==`・`!=` で比較するとコンパイルエラーです。
- 値を保持する静的プロパティの初期値には、配列リテラルも、`new(要素数)`・`new()` も使えません（コンパイルエラー）。

```y
public func sum(values: array<const int32>): int32 {
    var total: int32 = 0;
    for (var i: int64 = 0; i < values.length; ++i) {
        total += values[i];
    }
    total
}
```

#### 配列の型

- `型[]` と `array<型>` は同じ意味です。例えば、`int32[]` と `array<int32>` は同じ型です。
- `型[]` の形では、要素の型に `const` や `$` を付けられません。付ける場合は `array<const int32>` や `array<$exampleClass>` のように書きます。
- 配列型の変数を `const` で宣言した場合、変数に別の配列を代入することはできませんが、要素は変更できます。
- 要素の型の前に `const` を付けると（`array<const int32>`）、要素を変更できない配列になります。要素が構造体の場合は、`ary[0].x = 1` のようなフィールドへの代入もできません。要素がオブジェクトの場合は、そのプロパティへの代入はできます。
- 要素の型（`?` の有無を含む）、要素の `const`、要素の `$` がすべて同じ配列だけを、同じ型とします。
- `array<T>` は、`array<const T>` へ暗黙的に変換できます。所有権を移す場合も同じです。逆の変換はコンパイルエラーです。
- 要素の型が異なる配列どうしは変換できません（コンパイルエラー）。派生クラスの配列を、基底クラスの配列に変換することもできません。
- `int32[]?` は、配列自体がない場合を許す型です。`array<$exampleClass?>` は、オブジェクトのない要素を許す配列です。両方を組み合わせて `array<$exampleClass?>?` とも書けます。
- 多次元配列・配列の配列（`int32[][]`、`array<int32[]>` など）は、初期バージョンでは対応しません（コンパイルエラー）。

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
- 要素の型がクラスまたはインタフェースの場合は、要素を必ず所有者にします。`$` を付けない `array<exampleClass>` や `exampleClass[]` はコンパイルエラーです。文字列型の場合は、`$` を付けると所有者、付けないと所有しない参照になります（`string.md` の「2. 文字列の所有権」参照）。それ以外の型に `$` を付けてもコンパイルエラーです。
- 要素が所有者である配列の要素に、`$` を付けずに所有者から代入するとコンパイルエラーです。所有権を移す必要があります。要素が所有していた元のオブジェクトは、所有者への再代入と同じく、新しいオブジェクトの所有者になった後で破棄します（`class.md` の「4.6 オブジェクトの所有権」参照）。
- 要素のオブジェクトは、`$` を付けずに、所有権のない変数・引数で受け取れます。
- 要素から所有権を移すことはできません（コンパイルエラー）。デストラクタの中でも同じです。
- 要素のオブジェクトは、`$$` でほかの所有者のオブジェクトと入れ替えられます（`class.md` の「4.6 オブジェクトの所有権」参照）。
- 配列を破棄するときは、後ろの要素から順に、所有しているオブジェクトまたは文字列を破棄します。

```y
const $o: exampleClass = new();

var $ary5: array<exampleClass> = new(4);  // エラー：クラスの要素に $ がない

var $ary6: array<$exampleClass> = new(4);
ary6[2] = o;   // エラー：所有権の移動が必要
ary6[2] = $o;  // OK：所有権を o から ary6[2] に移す

const p: exampleClass = ary6[2];    // OK：所有権は ary6[2] に残る
const $q: exampleClass = $ary6[2];  // エラー：要素から所有権は移せない

var $r: exampleClass = new();
ary6[2] $$ r;   // OK：ary6[2] と r のオブジェクトを入れ替える

var $ary7: array<$exampleClass?> = new(4);  // 要素はすべて null
ary7[0] = new();
var $s: exampleClass? = null;
ary7[0] $$ s;   // s が所有者になり、ary7[0] は null になる
```

#### 外部関数への受け渡し

`配列.handle` で、先頭の要素のアドレスを取得します。型は `handle` で、読み取り専用です（代入するとコンパイルエラー）。

```y
import "example.dll" {
    internal func externalFunc(buffer: handle, size: int64);
}

internal func handleSample() {
    var $buff: int8[] = new(128);
    externalFunc(buff.handle, buff.length);
}
```

- 要素は、先頭から順に、`sizeof(要素の型)` の間隔で並んでいます。
- 要素の型がクラスまたはインタフェースの配列では使えません（コンパイルエラー）。
- アドレスは、配列が破棄されるまで有効です。`handle` は配列を所有しません。破棄した後に使った場合の動作は未定義です。
  - 受け取り先のない配列（`f(make().handle)` の `make()` の戻り値など）は、その文の終わりに破棄します。
- 外部関数による読み書きでは、範囲を検査しません。配列の範囲を超えて読み書きした場合の動作は未定義です。
- 要素のない配列の `handle` は、読み書きできないアドレスです。0 とは限りません。
- 要素の型が `const` の配列でも使えます。ただし、外部関数が要素を書き換えた場合の動作は未定義です。
- 文字列型の要素に、外部関数が書き込んだ文字列は使えません。`handle` の配列で受け取り、必要なら `new` で複製して文字列にします（`string.md` の「3.2 `new`」参照）。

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

