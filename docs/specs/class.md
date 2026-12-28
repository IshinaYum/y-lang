# y-lang 言語仕様 - 構造体・クラス・インタフェース

構造体、列挙、クラス、インタフェースの宣言と、それらに関係する式の仕様です。関数ポインタは、`syntax.md` の「6.3 関数ポインタ型」を参照してください。

- まだ決まっていない事項は「7. 未確定事項」にまとめています。
- `parameter_list`・`type`・`block`・`expression`・`access_modifier` は `syntax.md`、`string_literal` などのリテラルは `literal.md` を参照してください。

## 1. 共通の規則

- 構造体、列挙、クラス、インタフェースは、関数と同じく、パッケージ宣言の後、クラスの外に宣言します。
- 宣言の先頭のアクセス修飾子は、関数と同じく `public` または `internal` で、宣言の参照範囲を表します。
- クラスメンバのアクセス修飾子は、`syntax.md` の「7. クラスメンバのアクセス修飾子」を参照してください。

## 2. 構造体

### 2.1 宣言

```ebnf
struct_declaration = access_modifier "struct" identifier "{" { struct_field } "}" ;
struct_field       = identifier ":" type ";" ;
```

```y
internal struct WNDCLASSEXW {
    cbSize: uint32;
    style: uint32;
    lpfnWndProc: handle;
    cbClsExtra: int32;
    cbWndExtra: int32;
    hInstance: handle;
    hIcon: handle;
    hCursor: handle;
    hbrBackground: handle;
    lpszMenuName: string16;
    lpszClassName: string16;
    hIconSm: handle;
}
```

- フィールドは、名前、コロン、型の順に宣言し、セミコロンで終えます。
- フィールドの宣言に、`var`・`const`・`readonly` やアクセス修飾子は付けられません（コンパイルエラー）。フィールドを個別に不可視にしたり、書き込みを禁止したりすることはできません。
- 構造体の変数のアドレスは、`addressof`（「6.2」参照）で取得して外部関数に渡せます。
- フィールドは宣言した順にメモリに並べ、配置は C 言語の構造体（Windows x64 の既定のアラインメント）と同じです。

### 2.2 初期化

```ebnf
struct_variable_declaration =
    ( "const" | "var" ) identifier ":" type "=" "{" field_initializer { "," field_initializer } [ "," ] "}" ";" ;
field_initializer = identifier "=" expression ;
```

```y
const wce: WNDCLASSEXW = {
    cbSize = sizeof(WNDCLASSEXW),
    lpfnWndProc = addressof(WndProc),
    hInstance = hInstance,      // 左側はフィールド、右側は引数の hInstance
};
```

- 構造体の変数は、`=` に続けて中括弧を書き、その中でフィールドの値を指定します。通常の変数宣言と同じく、中括弧の前の `=` と、末尾のセミコロンは省略できません（コンパイルエラー）。
- 各フィールドは `フィールド名 = 値` の形で書き、コンマで区切ります。最後のフィールドの後にもコンマを書けます。
- すべてのフィールドを指定する必要はありません。
- 指定しなかったフィールドの値は 0（すべてのビットが 0）になります。

### 2.3 フィールドの読み書き

```ebnf
field_access = expression "." identifier ;
```

```y
var wce: WNDCLASSEXW = {
    lpfnWndProc = addressof(WndProc),
};
wce.cbSize = sizeof(WNDCLASSEXW);   // OK：var なので書き込める
const size = wce.cbSize;            // OK：読み取り

const wce2: WNDCLASSEXW = {
    cbSize = sizeof(WNDCLASSEXW),
};
const size2 = wce2.cbSize;          // OK：const でも読み取れる
wce2.style = 0u32;                  // エラー：const なので書き込めない
```

- 構造体の変数に続けて `.` とフィールド名を書くと、フィールドを参照できます。
- `var` で宣言した変数のフィールドは、読み書きできます。
- `const` で宣言した変数のフィールドは、読み取りだけができます。書き込んだ場合はコンパイルエラーです。
- `const` を付けた引数のフィールドにも書き込めません。
- 構造体を参照できる場所からは、すべてのフィールドを参照できます。

## 3. 列挙

```ebnf
enum_declaration = access_modifier "enum" identifier "{" enum_member { "," enum_member } "}" ;
enum_member      = identifier [ "=" integer_literal ] ;
```

```y
public enum TextAlign {
    Left = 1,
    Center,
    Right
}
```

- 列挙のメンバーはコンマで区切ります。
- メンバーの名前に続けて `= 値` を書くと、そのメンバーの値を指定できます。値は省略できます。
- 値を省略したメンバーの値は、直前のメンバーの値に 1 を足したものです。上の例では、`Center` は 2、`Right` は 3 です。

## 4. クラス

### 4.1 宣言

```ebnf
class_declaration = access_modifier "class" identifier [ ":" identifier ] "{" { class_member } "}" ;
class_member =
    property_declaration
  | constructor_declaration
  | destructor_declaration
  | method_declaration
  | class_function_declaration ;
member_access_modifier =
    "public" | "publicted" | "internal" | "protected" | "intected"
  | "instance" | "inside" | "private" | "owner" ;
```

```y
public class MyWindow {
    owner prop hwnd: handle = cast<handle>(0);

    public MyWindow() {
    }

    public ~MyWindow() {
    }

    private method registerClass(hInstance: handle) {
    }

    private func myFunc(): int32 {
        100
    }
}
```

- クラス名の後のコロンに続けて、実装するインタフェースを指定します（「5. インタフェース」参照）。
- メンバーの先頭には、アクセス修飾子を書きます。
- 1 つのクラスの中で、プロパティ、メソッド、関数（`func`）に同じ名前のものが複数ある場合は、コンパイルエラーです。種類、アクセス修飾子、引数、戻り値の型が違っていてもエラーです。

```y
public class SameNameSample {
    public prop count: int32 = 0;

    public method count(): int32 {              // エラー：同じ名前のプロパティがある
        0
    }

    public method add(a: int32) {
    }

    private method add(a: int32, b: int32) {    // エラー：引数が違っていても、同じ名前のメソッドは書けない
    }
}
```

### 4.2 プロパティ

```ebnf
property_declaration =
    member_access_modifier "prop" [ "$" ] identifier ":" type "=" expression ";"
  | member_access_modifier "prop" identifier ":" type "{" get_accessor set_accessor "}" ;
get_accessor = "get" block ;
set_accessor = "set" block ;
```

プロパティには、値を保持するものと、アクセサを持つものがあります。

```y
// 値を保持するプロパティ
owner prop hwnd: handle = cast<handle>(0);

// アクセサを持つプロパティ
public prop caption: string {
    get {
        "caption"
    }
    set {
        SetWindowText(hwnd, value);
    }
}
```

- 値を保持するプロパティは、`=` に続けて初期値を指定し、セミコロンで終えます。
- `get` は、プロパティの値を読むときに実行します。関数と同じく、ブロックの末尾にセミコロンを付けずに書いた式の値が、プロパティの値になります。
- `set` は、プロパティに代入するときに実行します。代入する値は `value` という名前で参照できます。`set` は値を返しません。
- `value` の型は、プロパティの型と同じです。

### 4.3 コンストラクタとデストラクタ

```ebnf
constructor_declaration = member_access_modifier identifier "(" [ parameter_list ] ")" block ;
destructor_declaration  = member_access_modifier "~" identifier "(" ")" block ;
```

```y
public MyWindow() {
}

public ~MyWindow() {
}
```

- コンストラクタの名前はクラス名と同じです。デストラクタの名前は、クラス名の前に `~` を付けたものです。
- コンストラクタの引数には、`new` に渡した値が入ります（「4.5 オブジェクトの生成」参照）。デストラクタに引数は書けません。
- どちらも `method` や `func` は付けず、戻り値の型も書きません。
- コンストラクタは `new` でインスタンスを生成するとき、デストラクタはインスタンスを破棄するときに実行します。

### 4.4 メソッドと関数

```ebnf
method_declaration =
    member_access_modifier "method" identifier "(" [ parameter_list ] ")" [ ":" type ] block ;
class_function_declaration =
    member_access_modifier "func" identifier "(" [ parameter_list ] ")" [ ":" type ] block ;
```

| 種類 | キーワード | 意味 |
|------|------------|------|
| メソッド | `method` | インスタンスに対して呼び出す。 |
| 関数 | `func` | インスタンスに属さない。C# の static メソッドに当たる。 |

- 引数、戻り値、ブロックの規則は、クラスの外に書く関数と同じです（`syntax.md` の「2. 関数宣言」参照）。戻り値の型を省略したメソッドや関数で値を返した場合は、コンパイルエラーです。

### 4.5 オブジェクトの生成

```ebnf
new_expression = "new" "(" [ argument_list ] ")" ;
```

```y
const $o: exampleClass = new();
```

- `new()` でオブジェクトを生成します。生成するクラスは、代入先の型から決まります。
- `new()` に渡す引数は、コンストラクタが受け付けるものでなければなりません（コンパイルエラー）。

### 4.6 オブジェクトの所有権

- 1 つのオブジェクトの所有者は、常に 1 つだけです。
- 名前の前に `$` を付けて宣言した変数・プロパティ・引数が、所有者になります。
- 宣言した後は、`$` を付けずに名前だけで参照します（例：`$o` と宣言して `o.methodExp01(3, 4);`）。
- 所有権を移すときは、移す元の名前に `$` を付けて書きます。
- 所有権を持つオブジェクト変数は、有効範囲（`syntax.md` の「3.1 変数の有効範囲」参照）から抜けるときにオブジェクトを破棄します。
- 所有権を持たないオブジェクト変数は、有効範囲から抜けても何もしません。

```y
xx = $ex;       // 所有権を ex から xx に移す
```

- 所有権を移した後で、移した元の変数を使うとコンパイルエラーです。

```y
xx = $ex;
ex.getGreater(29);      // エラー：所有権を失ったオブジェクトを参照している
```

- 所有者から、別の所有者に `$` を付けずに代入するとコンパイルエラーです。

```y
const $o: exampleClass = new();
var $duplObj: exampleClass = o;     // エラー：所有者は 1 つだけ
```

- 所有権を要求する引数（`$` 付きの引数）に、`$` を付けずに渡すとコンパイルエラーです。

```y
public method setObject($ex: exampleClass) { ... }

o2.setObject(o);        // エラー：所有権を渡していない
o2.setObject($o);       // 正しい
```

#### 所有者への再代入

- すでにオブジェクトを所有している変数に、別のオブジェクトの所有権を移すか、`new()` で生成したオブジェクトを代入した場合は、元のオブジェクトをその場で破棄します。
- 右側の式を評価した後で、元のオブジェクトを破棄し、新しいオブジェクトの所有者になります。

```y
var $xx: exampleClass = new();
const $ex: exampleClass = new();

xx = $ex;       // xx が所有していたオブジェクトを破棄し、ex のオブジェクトの所有者になる
xx = new();     // ex から移したオブジェクトを破棄し、新しいオブジェクトの所有者になる
```

#### 分岐の中での所有権の移動

- `if` の分岐のうち 1 つでも所有権を移している場合は、その `if` の後で、移した元の変数を使うとコンパイルエラーです。`else` がない場合と、`else if` を続けた場合も同じです。
- ただし、`return`・`break`・`continue` で終わる分岐は、この判定から除きます。その分岐を通った場合は、`if` の後に進まないためです。
- 所有権を移していない分岐の中では、変数を使えます。
- 所有権を移さない分岐を通った場合は、変数が所有権を持ったままなので、有効範囲から抜けるときにオブジェクトを破棄します。

```y
public func branchSample(a: int32, $ex: exampleClass) {
    var $xx: exampleClass = new();

    if (a > 0) {
        xx = $ex;               // この分岐だけで所有権を移す
    } else {
        ex.getGreater(29);      // OK：この分岐では所有権を移していない
    }
    ex.getGreater(29);          // エラー：所有権を失っている可能性がある
}

public func branchReturnSample(a: int32, $ex: exampleClass) {
    var $xx: exampleClass = new();

    if (a > 0) {
        xx = $ex;
        return;                 // return で終わるので、判定から除く
    }
    ex.getGreater(29);          // OK：ここに進むのは、所有権を移していない場合だけ
}
```

#### 繰り返しの中での所有権の移動

繰り返し（`loop`・`while`・`for`）のブロックの外で宣言した変数の所有権を、繰り返しの中で移す場合は、次の規則に従います。繰り返しを入れ子にした場合は、それぞれの繰り返しに適用します。

- 所有権を移したまま次の繰り返しに進む経路がある場合は、所有権を移す箇所がコンパイルエラーです。`continue` で進む場合も同じです。つまり、所有権を移した後は、必ず `break` か `return` で繰り返しを抜けなければなりません。
- 所有権を移した後に `break` で抜ける経路が 1 つでもある場合は、その繰り返しの後で、移した元の変数を使うとコンパイルエラーです。
- 繰り返しのブロックの中で宣言した変数には、この制限はありません。

```y
public func loopMoveSample1(a: int32, $ex: exampleClass) {
    var $xx: exampleClass = new();
    var i = 0;

    loop {
        if (i >= a) {
            xx = $ex;           // OK：移した後に break で抜ける
            break;
        }
        ex.getGreater(29);      // OK：ここでは所有権を持っている
        ++i;
    }
    ex.getGreater(29);          // エラー：break で抜けたときに所有権を失っている
}

public func loopMoveSample2(a: int32, $ex: exampleClass) {
    var $xx: exampleClass = new();

    for (var i: int32 = 0; i < a; ++i) {
        xx = $ex;               // エラー：次の繰り返しでは、すでに所有権を失っている
    }
}

public func loopMoveSample3(a: int32) {
    var $xx: exampleClass = new();

    for (var i: int32 = 0; i < a; ++i) {
        var $tmp: exampleClass = new();
        xx = $tmp;              // OK：tmp は繰り返しごとに宣言する
    }
}
```

## 5. インタフェース

```ebnf
interface_declaration = access_modifier "interface" identifier "{" { interface_method } "}" ;
interface_method      = "method" identifier "(" [ parameter_list ] ")" [ ":" type ] ";" ;
```

```y
public interface IDummy {
    method hoge(): int32;
    method foo(): bool;
}

public class DummyClass: IDummy {
    public method hoge(): int32 {
        1000
    }

    public method foo(): bool {
        true
    }
}
```

- インタフェースには、メソッドの名前、引数、戻り値の型だけを宣言します。ブロックは書かず、セミコロンで終えます。
- インタフェースのメソッドにアクセス修飾子は付けません。
- クラスは、宣言のコロンに続けてインタフェースを指定し、そのメソッドを `public` で実装します。`override` は付けません。
- インタフェースのすべてのメソッドを、同じ名前、引数、戻り値の型で実装しなければなりません。不足がある場合はコンパイルエラーです。

## 6. サイズとアドレスの取得

```ebnf
sizeof_expression    = "sizeof" "(" type ")" ;
addressof_expression = "addressof" "(" identifier ")" ;
```

### 6.1 `sizeof`

`sizeof` は、型のサイズを取得します。

- 単位はバイトです。
- 結果は、`cast` なしで `uint32` のフィールドに代入できます。

### 6.2 `addressof`

`addressof` は、関数または変数のアドレスを取得します。結果の型は、対象によって決まります。

| 対象 | 結果の型 |
|------|----------|
| 関数 | 関数ポインタ型（`syntax.md` の「6.3 関数ポインタ型」参照） |
| 変数 | 変数ポインタ型（変数のアドレスを表す型） |

- 引数に対しては使用できません（コンパイルエラー）。
- 結果は `handle` へ暗黙的に変換できるので、`handle` 型のフィールドや引数に `cast` なしで渡せます（`syntax.md` の「6.1 型の暗黙変換」参照）。
- 関数ポインタの変数を対象にした場合は、変数が指す関数のアドレスではなく、変数自身のアドレスになります。

```y
const wce: WNDCLASSEXW = {
    cbSize = sizeof(WNDCLASSEXW),
    lpfnWndProc = addressof(WndProc),   // 関数のアドレス
};
RegisterClassEx(addressof(wce));        // 変数のアドレス
```

## 7. 未確定事項

### 構造体

- 中括弧による初期化を、変数宣言以外の式（引数や戻り値など）でも書けるか。
- 構造体を代入したり引数に渡したりするときの扱い（複製か参照か）。
- 配置（パッキング、アラインメント）を指定する方法。

### 列挙

- 列挙の基になる型と、整数型との変換。
- 先頭のメンバーの値を省略した場合の値。負の値や、重複する値を指定できるか。
- メンバーの参照方法（`TextAlign.Left` など）。
- 最後のメンバーの後にコンマを書けるか。

### クラス

- 値を保持するプロパティの初期値を省略できるか。
- `get` または `set` の一方だけを書けるか。順序を入れ替えられるか。`get` と `set` に別々のアクセス修飾子を付けられるか。
- 複数のコンストラクタを書けるか。コンストラクタを省略した場合の扱い。
- `new()` を、代入先の型が決まらない場所（型を省略した変数宣言など）や、所有者ではない変数への代入に書けるか。
- `$ex` を、所有者ではない変数に代入したり、所有権を要求しない引数に渡したりできるか。
- `xx = $xx;` のように、自分自身に所有権を移す代入を書けるか。
- 所有権を移した後の変数に、別のオブジェクトを代入して、再び使えるか。
- 所有者がオブジェクトを破棄した後に、所有権を持たない変数がそのオブジェクトを参照することを、どう防ぐか。
- 関数やメソッドの戻り値で所有権を渡す書き方。
- プロパティが所有するオブジェクトを破棄する時点と、プロパティから所有権を移せるか。アクセサを持つプロパティに `$` を付けられるか。
- 自分のメンバーの参照方法（名前だけで参照できるか、`this` が必要か）と、クラスの関数の呼び出し方（`MyWindow.myFunc()` など）。
- 基底クラスのメンバーと同じ名前のメンバーを、派生クラスに書けるか。
- クラスの継承の書き方と、`abstract`・`override`・`static`・`readonly` の使い方。
- メンバーのアクセス修飾子を省略できるか。

### インタフェース

- 複数のインタフェースを実装する書き方。
- インタフェースにプロパティを宣言できるか。インタフェースが別のインタフェースを継承できるか。

### サイズとアドレスの取得

- `sizeof` の結果の型。
- 変数ポインタ型の書き方（型名）と、変数ポインタを通した値の読み書き。
- `addressof` で取得した変数のアドレスの有効期間。
- 関数と変数の名前が同じ場合に、`addressof` がどちらを対象にするか。

### 字句

- `get`・`set`・`value` は、`abstract.md` の「2.4 キーワード」にありません。キーワードに追加するか、特定の場所でだけ特別な意味を持つ識別子にするか。
- デストラクタの `~` は、`operators.md` の bit 演算子（ビット反転）と同じ記号です。
