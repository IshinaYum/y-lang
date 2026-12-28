# y-lang 言語仕様 - 構造体・クラス・インタフェース

構造体、関数ポインタ、列挙、クラス、インタフェースの宣言と、それらに関係する式の仕様です。

- 【推定】を付けた規則は、例（`docs/example/002.y`）に直接は書かれておらず、使い方から推定したものです。確定するまでは変わる可能性があります。
- まだ決まっていない事項は「8. 未確定事項」にまとめています。
- `parameter_list`・`type`・`block`・`expression`・`access_modifier` は `syntax.md`、`string_literal` などのリテラルは `literal.md` を参照してください。

## 1. 共通の規則

- 構造体、関数ポインタ、列挙、クラス、インタフェースは、関数と同じく、パッケージ宣言の後、クラスの外に宣言します。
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
- 構造体の変数のアドレスは、`addressof`（「7.2」参照）で取得して外部関数に渡せます。
- 【推定】フィールドは宣言した順にメモリに並べ、配置は C 言語の構造体（Windows x64 の既定のアラインメント）と同じです。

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
- 【推定】指定しなかったフィールドの値は 0（すべてのビットが 0）になります。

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

## 3. 関数ポインタ

```ebnf
function_pointer_declaration =
    access_modifier identifier ":" "func" "(" [ parameter_list ] ")" [ ":" type ] ";" ;
```

```y
internal WNDPROC: func(hwnd: handle, msg: uint32, wParam: uint64, lParam: uint64): uint64;
```

- 引数と戻り値の型を指定して、関数ポインタに名前を付けます。
- 【推定】宣言した名前は、関数ポインタの型の名前として使います。
- 【推定】戻り値の型を省略した場合は、値を返さない関数を表します。

## 4. 列挙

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
- 【推定】値を省略したメンバーの値は、直前のメンバーの値に 1 を足したものです。上の例では、`Center` は 2、`Right` は 3 です。

## 5. クラス

### 5.1 宣言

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

- クラス名の後のコロンに続けて、実装するインタフェースを指定します（「6. インタフェース」参照）。
- メンバーの先頭には、アクセス修飾子を書きます。

### 5.2 プロパティ

```ebnf
property_declaration =
    member_access_modifier "prop" identifier ":" type "=" expression ";"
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
- 【推定】`value` の型は、プロパティの型と同じです。

### 5.3 コンストラクタとデストラクタ

```ebnf
constructor_declaration = member_access_modifier identifier "(" ")" block ;
destructor_declaration  = member_access_modifier "~" identifier "(" ")" block ;
```

```y
public MyWindow() {
}

public ~MyWindow() {
}
```

- コンストラクタの名前はクラス名と同じです。デストラクタの名前は、クラス名の前に `~` を付けたものです。
- どちらも `method` や `func` は付けず、戻り値の型も書きません。
- 【推定】コンストラクタは `new` でインスタンスを生成するとき、デストラクタはインスタンスを破棄するときに実行します。

### 5.4 メソッドと関数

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

## 6. インタフェース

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
- 【推定】インタフェースのすべてのメソッドを、同じ名前、引数、戻り値の型で実装しなければなりません。不足がある場合はコンパイルエラーです。

## 7. サイズとアドレスの取得

```ebnf
sizeof_expression    = "sizeof" "(" type ")" ;
addressof_expression = "addressof" "(" identifier ")" ;
```

### 7.1 `sizeof`

`sizeof` は、型のサイズを取得します。

- 単位はバイトです。
- 結果は、`cast` なしで `uint32` のフィールドに代入できます。

### 7.2 `addressof`

`addressof` は、関数または変数のアドレスを取得します。結果の型は、対象によって決まります。

| 対象 | 結果の型 |
|------|----------|
| 関数 | 関数ポインタ型 |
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

## 8. 未確定事項

### 構造体

- 中括弧による初期化を、変数宣言以外の式（引数や戻り値など）でも書けるか。
- 構造体を代入したり引数に渡したりするときの扱い（複製か参照か）。
- 配置（パッキング、アラインメント）を指定する方法。

### 関数ポインタ

- 関数を関数ポインタに代入する方法と、関数ポインタを通した呼び出し方。
- 外部から呼び出される関数の呼び出し規約。

### 列挙

- 列挙の基になる型と、整数型との変換。
- 先頭のメンバーの値を省略した場合の値。負の値や、重複する値を指定できるか。
- メンバーの参照方法（`TextAlign.Left` など）。
- 最後のメンバーの後にコンマを書けるか。

### クラス

- 値を保持するプロパティの初期値を省略できるか。
- `get` または `set` の一方だけを書けるか。順序を入れ替えられるか。`get` と `set` に別々のアクセス修飾子を付けられるか。
- コンストラクタに引数を書けるか。複数のコンストラクタを書けるか。省略した場合の扱い。
- インスタンスの生成と破棄の規則。`$`（所有権の移動）との関係と、デストラクタを実行する時点を含む。
- 自分のメンバーの参照方法（名前だけで参照できるか、`this` が必要か）と、クラスの関数の呼び出し方（`MyWindow.myFunc()` など）。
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
