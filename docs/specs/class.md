# y-lang 言語仕様 - 構造体・クラス・インタフェース

構造体、列挙、クラス、インタフェースの宣言と、それらに関係する式の仕様です。関数ポインタは、`syntax.md` の「6.3 関数ポインタ型」を参照してください。

- まだ決まっていない事項は「7. 未確定事項」にまとめています。
- `parameter_list`・`type`・`block`・`expression`・`access_modifier` は `syntax.md`、`string_literal` などのリテラルは `literal.md` を参照してください。

## 1. 共通の規則

- 構造体、列挙、クラス、インタフェースは、関数と同じく、パッケージ宣言の後、クラスの外に宣言します。
- 宣言の先頭のアクセス修飾子は、関数と同じく `public` または `internal` で、宣言の参照範囲を表します。
- クラスメンバのアクセス修飾子は、`syntax.md` の「7. クラスメンバのアクセス修飾子」を参照してください。
- 構造体・列挙・クラス・インタフェース・関数ポインタ型と関数は、同じパッケージの中で名前を共有します。同じ名前の定義が複数ある場合はコンパイルエラーです。
- `public` な関数の引数と戻り値、`public` な構造体のフィールドと継承元に、`internal` な構造体・列挙・関数ポインタ型は使えません（コンパイルエラー）。`public` な関数ポインタ型の引数と戻り値も同じです。
- `public` なクラス・インタフェースの継承元と、別のコンパイル単位から参照できるメンバー（`public`・`publicted`・`protected`・`instance`）の型・引数・戻り値にも、`internal` な型は使えません（コンパイルエラー）。上の規則の型にも、クラスとインタフェースを含めます。
- 参照する DLL の定義が、さらに別の DLL の構造体・列挙・クラス・インタフェース・関数ポインタ型を使っている場合は、その DLL も `-r` で指定します。指定せずにその定義を使うとコンパイルエラーです。

## 2. 構造体

### 2.1 宣言

```ebnf
struct_declaration = access_modifier "struct" identifier [ ":" identifier ] "{" { struct_field } "}" ;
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
- 構造体は、名前の後に `: 継承元の構造体名` を書いて、1 つの構造体から継承できます。継承元を複数指定するとコンパイルエラーです。
- 継承元のフィールドと同じ名前のフィールドを定義するとコンパイルエラーです。同じ構造体の中に、同じ名前のフィールドが複数ある場合もコンパイルエラーです。
- フィールドが 1 つもない構造体はコンパイルエラーです。継承元にフィールドがある場合は、自身のフィールドを省略できます。
- 継承やフィールドによって、自分自身を含む構造体はコンパイルエラーです。他の構造体を経由して含む場合も同じです。
- 構造体の変数のアドレスは、`addressof`（「6.2」参照）で取得して外部関数に渡せます。
- フィールドは宣言した順にメモリに並べ、配置は C 言語の構造体（Windows x64 の既定のアラインメント）と同じです。継承した場合は、継承元のフィールドの後ろ（高位アドレス側）に継承先で宣言したフィールドを配置します。配置は、継承元の構造体を先頭のフィールドとして埋め込んだ場合と同じです。継承元の末尾に余白がある場合、その余白に継承先のフィールドは配置しません。
- パッキングやアラインメントを指定する構文は導入しません。
- フィールドの型に、クラス、インタフェース、配列は使えません（コンパイルエラー）。
- 文字列型のフィールドは、文字列を所有しません（`string.md` の「2. 文字列の所有権」参照）。
- フィールドの型に関数ポインタ型を使う場合は、`WNDPROC?` のように `?` を付けます。付けない場合はコンパイルエラーです（`syntax.md` の「6.3 関数ポインタ型」参照）。

```y
public struct BaseData {
    id: int32;
}

public struct ExtendedData: BaseData {
    name: string16;
    id: int64;                 // エラー：継承元のフィールド名と重複する
}

public struct ValidExtendedData: BaseData {
    name: string16;
}
```

### 2.2 初期化

```ebnf
struct_variable_declaration =
    ( "const" | "var" ) identifier ":" type "=" struct_initializer ";" ;
struct_initializer = "{" field_initializer { "," field_initializer } [ "," ] "}" ;
field_initializer = identifier "=" expression ;
```

```y
const wce: WNDCLASSEXW = {
    cbSize = cast<uint32>(sizeof(WNDCLASSEXW)),
    lpfnWndProc = addressof(WndProc),
    hInstance = hInstance,      // 左側はフィールド、右側は引数の hInstance
};
```

- 構造体の変数は、`=` に続けて中括弧を書き、その中でフィールドの値を指定します。変数宣言では、中括弧の前の `=` と、末尾のセミコロンは省略できません（コンパイルエラー）。
- 中括弧による初期化は、構造体型が期待される式の場所でも書けます。引数や戻り値にも使用できます。
- 各フィールドは `フィールド名 = 値` の形で書き、コンマで区切ります。最後のフィールドの後にもコンマを書けます。
- すべてのフィールドを指定する必要はありません。
- 指定しなかったフィールドの値は 0（すべてのビットが 0）になります。
- 指定しなかった文字列型のフィールドは `null`（文字列がない値）になります。外部関数には NULL として渡ります。関数ポインタ型のフィールドも `null` になります。「4.7 `null`」を参照してください。
- 同じフィールドを 2 回指定するとコンパイルエラーです。
- 受け取り先の型が構造体に決まらない場所に中括弧の初期化を書くとコンパイルエラーです（例：`var a = { x = 1 };`）。
- 継承した構造体も、継承元のフィールドと継承先のフィールドを同じ `{ }` に並べて初期化します。

```y
const data: ValidExtendedData = {
    id = 1,
    name = "sample",
};

public func takeData(data: ValidExtendedData) { }

public func makeData(): ValidExtendedData {
    return { id = 2, name = "created" };
}

public func passData() {
    takeData({ id = 3, name = "argument" });
}
```

### 2.3 値の受け渡し

構造体は値型です。構造体を別の変数へ代入すると値を複製します。関数やメソッドの引数へ渡すときも値を複製します。複製先のフィールドを書き換えても、元の値は変わりません。

```y
public func changeData(data: ValidExtendedData) {
    data.id = 9;              // 呼び出し元のフィールドは変わらない
}

public func copyData() {
    var original: ValidExtendedData = { id = 1, name = "original" };
    var copied: ValidExtendedData = original;
    copied.id = 2;            // original.id は 1 のまま
    changeData(original);     // original.id は 1 のまま
}
```

### 2.4 フィールドの読み書き

```ebnf
field_access = expression "." identifier ;
```

```y
var wce: WNDCLASSEXW = {
    lpfnWndProc = addressof(WndProc),
};
wce.cbSize = cast<uint32>(sizeof(WNDCLASSEXW));   // OK：var なので書き込める
const size = wce.cbSize;            // OK：読み取り

const wce2: WNDCLASSEXW = {
    cbSize = cast<uint32>(sizeof(WNDCLASSEXW)),
};
const size2 = wce2.cbSize;          // OK：const でも読み取れる
wce2.style = 0u32;                  // エラー：const なので書き込めない
```

- 構造体の変数に続けて `.` とフィールド名を書くと、フィールドを参照できます。
- `var` で宣言した変数のフィールドは、読み書きできます。
- `const` で宣言した変数のフィールドは、読み取りだけができます。書き込んだ場合はコンパイルエラーです。
- `const` を付けた引数のフィールドにも書き込めません。
- 構造体を参照できる場所からは、すべてのフィールドを参照できます。
- 構造体どうしを `==`・`!=` で比較するとコンパイルエラーです。

## 3. 列挙

```ebnf
enum_declaration = access_modifier "enum" identifier "{" enum_member { "," enum_member } [ "," ] "}" ;
enum_member      = identifier [ "=" integer_literal ] ;
```

```y
public enum TextAlign {
    Left = 1,
    Center,
    Right
}

public enum Status {
    Ready,          // 0
    Running,        // 1
    Paused = 10,    // 10
    Stopped,        // 11
    Again = 1       // 1：Running と同じ値でもエラーにならない
}

public enum Direction {
    Left,
    Right,          // 最後のコンマも書ける
}

public enum InvalidNegative {
    Value = -1      // エラー：負の値は指定できない
}

public enum InvalidOverflow {
    Last = 4294967295u32,
    Next            // エラー：自動採番で uint32 の範囲を超える
}
```

- 列挙のメンバーはコンマで区切ります。
- 最後のメンバーの後のコンマは省略できます。
- 列挙は継承できません。列挙名の後に `: 継承元` を書くとコンパイルエラーです。
- メンバーの名前に続けて `= 値` を書くと、そのメンバーの値を指定できます。値は省略できます。
- 列挙の値は `uint32` です。最初のメンバーで値を省略した場合は 0 になり、以降は直前の値に 1 を足した値になります。途中で値を指定した場合、その次の省略したメンバーから指定値を起点に 1 ずつ増やします。上の `TextAlign` では、`Center` は 2、`Right` は 3 です。
- 負の値、または `uint32` の範囲を超える値を明示的に指定するとコンパイルエラーです。自動採番の結果が `uint32` の範囲を超える場合もコンパイルエラーです。
- 同じ列挙内の複数のメンバーに同じ値を指定しても、コンパイルエラーにはなりません。同じ名前のメンバーが複数ある場合はコンパイルエラーです。
- 同じ列挙型の値どうしは、`==`・`!=` で比較できます。
- メンバーは `列挙型名.項目名` で参照します（例：`TextAlign.Left`）。
- 列挙型の値は `cast<整数型>` で整数型へ変換できます。整数型から列挙型への `cast` はコンパイルエラーです。

```y
const align = TextAlign.Left;
const value: uint32 = cast<uint32>(align); // OK：列挙型から整数型
const invalid = cast<TextAlign>(1u32);     // エラー：整数型から列挙型
```

## 4. クラス

### 4.1 宣言

```ebnf
class_declaration = access_modifier "class" identifier [ ":" class_base_list ] "{" { class_member } "}" ;
class_base_list    = identifier { "," identifier } ;
interface_list    = identifier { "," identifier } ;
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

- クラスを継承する場合は、クラス名の後のコロンに続けて継承元のクラス名を指定します。継承元のクラスは 1 つだけ指定できます。
- 継承によって自分自身を継承元に含むクラスはコンパイルエラーです。他のクラスを経由して含む場合も同じです。
- 派生クラスのオブジェクトは、基底クラスの変数・引数で受け取れます（`syntax.md` の「6.1 型の暗黙変換」参照）。所有権を移す場合も同じです。破棄するときは、変数の型ではなく、実際のクラスのデストラクタを実行します。
- インタフェースを実装する場合も、クラス名の後のコロンに続けて指定します。複数指定する場合はコンマで区切ります（「5. インタフェース」参照）。継承元のクラスとインタフェースを両方指定する場合は、継承元のクラスを先頭に書きます。インタフェースより後に継承元のクラスを書くとコンパイルエラーです。

```y
public class BaseClass {
}

public interface IExampleInterface {
}

public class InheritClass: BaseClass, IExampleInterface {
}

public class InheritClass2: IExampleInterface, BaseClass { // エラー：継承元のクラスは先頭に書く
}
```
- クラスメンバーの先頭には、アクセス修飾子を必ず書きます。省略するとコンパイルエラーです。
- 1 つのクラスの中で、プロパティ、メソッド、関数（`func`）に同じ名前のものが複数ある場合は、コンパイルエラーです。種類、アクセス修飾子、引数、戻り値の型が違っていてもエラーです。
- 派生クラスから参照できる基底クラスのメンバーと同じ名前のメンバーは、派生クラスに宣言できません。メンバーの種類や引数が異なってもコンパイルエラーです。ただし、基底クラスがインタフェースを実装したメソッド・プロパティは、派生クラスでオーバーライドできます（「5. インタフェース」参照）。基底クラスのメンバーが派生クラスから参照できない場合は、同じ名前を使えます。参照できるかどうかはアクセス修飾子とコンパイル単位に従います（`syntax.md` の「7. クラスメンバのアクセス修飾子」参照）。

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

- クラスの中に修飾なしで書いた名前は、変数・引数、自クラスと基底クラスのメンバー、パッケージの定義の順に探し、最初に見つかったものを指します。
- クラスどうし、インタフェースどうしを `==`・`!=` で比較するとコンパイルエラーです。`null` かどうかは `is null` で調べます（「4.7 `null`」参照）。

### 4.2 プロパティ

```ebnf
property_declaration =
    member_access_modifier [ "override" ] "prop" [ "$" ] property_name ":" type [ "=" expression ] ";"
  | member_access_modifier "static" "prop" [ "$" ] property_name ":" type "=" expression ";"
  | member_access_modifier "readonly" "prop" property_name ":" type ";"
  | member_access_modifier static_readonly "prop" property_name ":" type "=" expression ";"
  | member_access_modifier [ "override" | "readonly" | "static" ] "prop" property_name ":" type "{" accessor_list "}" ;
static_readonly = "static" "readonly" | "readonly" "static" ;
property_name = identifier ;
accessor_list = get_accessor [ set_accessor ] | set_accessor get_accessor ;
get_accessor = "get" block ;
set_accessor = [ member_access_modifier ] "set" block ;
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

- 値を保持するインスタンスプロパティは、`= 式` による直接初期化、またはコンストラクタ内での代入で初期化します。直接初期化はコンストラクタを呼び出す直前に行います。静的プロパティは宣言時に初期値を指定し、プログラム実行開始時に初期化します。
- 値を保持するプロパティには必ず初期値が必要です。直接初期化しない場合は、コンストラクタで初期化します。初期化されないプロパティがある場合はコンパイルエラーです。アクセサ付きプロパティは値を保持しないため、この規則の対象外です。
- 直接初期化の式の中では、`this`、インスタンスのプロパティ、メソッドを使えません（コンパイルエラー）。クラスの関数と静的プロパティは使えます。
- コンストラクタの中で、まだ初期化していないプロパティを読むとコンパイルエラーです。自クラスの値を保持するプロパティをすべて初期化するまでは、メソッドとアクセサ付きプロパティの使用、`this` を値として使うことも、コンパイルエラーです。
- コンストラクタが複数ある場合、直接初期化していないプロパティは、どのコンストラクタから生成しても初期化される必要があります。
- コンストラクタの `try` 文の中でプロパティを初期化する場合の規則は、`exception.md` の「5.1 コンストラクタ」を参照してください。
- 直接初期化する場合は `= 式` の後、コンストラクタで初期化する場合は型の後をセミコロンで終えます。
- `get` は、プロパティの値を読むときに実行します。関数と同じく、ブロックの末尾にセミコロンを付けずに書いた式の値が、プロパティの値になります。
- `set` は、プロパティに代入するときに実行します。代入する値は `value` という名前で参照できます。`set` は値を返しません。
- `value` の型は、プロパティの型と同じです。
- `get` と `set` の両方を書く場合、記述順序は問いません。`get` だけのプロパティは読み取り専用です。`readonly` を付けてもエラーにはなりません。`set` だけのプロパティはコンパイルエラーです。
- `get` のアクセス修飾子はプロパティと同じです。`get` に別のアクセス修飾子は付けません。`set` には別のアクセス修飾子を付けられます。指定しなければプロパティと同じです。
- `set` のアクセス修飾子がプロパティより広い参照範囲を与える場合はコンパイルエラーです。
- アクセサ付きプロパティの名前に `$` を付けることはできません。付けた場合はコンパイルエラーです。
- `readonly` を `prop` の前に付けた、`get`・`set` のないプロパティは読み取り専用です。初期化できるのはコンストラクタの本体から直接代入するときだけです。コンストラクタからのみ呼び出されるメソッドの中でも初期化できません。
- `static` を `prop` の前に付けると、インスタンスに属さない静的プロパティになります。静的プロパティの `get`・`set` から、メソッドや通常のプロパティにはアクセスできません。
- 静的プロパティは、クラスの外からは `クラス名.プロパティ名` で参照します。クラスの中では、名前だけでも参照できます。
- 値を保持する静的プロパティの初期値に書けるのは、当面、リテラル（符号を付けたものを含む）、列挙のメンバー、`sizeof` と、それらの `cast` だけです。`null` を使える型は「4.7 `null`」を参照してください。それ以外の式を書くとコンパイルエラーです。
- `readonly` と `static` を両方付けたプロパティは、インスタンスに属さない読み取り専用プロパティです。2 つの修飾子の順序は問いません。`get`・`set` を書かず、宣言時に `=` で初期値を指定します。
- `get`・`set`・`value` は通常のキーワードではなく、プロパティ定義の中で特別な意味を持つ識別子です。`get` と `set` はアクセサ名、`value` は `set` 本体内で代入値を表します。
- `get`・`set`・`value` はプロパティ名には使えません（コンパイルエラー）。クラス名、メソッド名、メソッド内の変数名には使えます。
- 値を保持するオブジェクト型プロパティは所有権を持つ必要があります。名前の前に `$` を付けずに宣言するとコンパイルエラーです。
- 値を保持する文字列型プロパティは、`$` を付けると文字列を所有し、付けないと所有しない参照になります（`string.md` の「2. 文字列の所有権」参照）。

```y
public class get {
    public method set() {
        var value = 1;         // OK：メソッド内の変数名
    }

    public prop value: int32 = 0; // エラー：プロパティ名には使えない
}
```

```y
public class ObjectProperties {
    public prop $owned: MyObject = new(); // OK：オブジェクトを所有する
    public prop borrowed: MyObject = new(); // エラー：所有権のないオブジェクト型プロパティ
    public prop $computed: int32 {
        get { 1 }                   // エラー：アクセサ付きプロパティに $ は付けられない
    }

    private prop count: int32 = 0;
    private prop restrictedCount: int32 {
        get { count }
        public set { count = value; } // エラー：set の参照範囲がプロパティより広い
    }
}
```

```y
public class PropertySample {
    private readonly prop id: int32;
    private prop mutable: int32 = 0;

    public PropertySample(v: int32) {
        assignId(v);            // エラー：id を初期化するまで、メソッドは呼べない
        id = v;                 // OK：コンストラクタから直接初期化する
    }

    private method assignId(v: int32) {
        id = v;                 // エラー：メソッドからは初期化できない
    }

    public prop readOnly: int32 {
        get { id }
    }

    public prop reversed: int32 {
        set { mutable = value; }
        get { mutable }
    }

    public static prop shared: int32 = 0;
    public static readonly prop hoge: int32 = 1111;

    public prop restricted: int32 {
        get { mutable }
        private set { mutable = value; }
    }

    public static prop current: int32 {
        get { mutable }         // エラー：通常のプロパティにはアクセスできない
    }

    private readonly method invalid() { } // エラー：method に readonly は付けられない
}
```

```y
public class InitializationSample {
    public prop direct: int32 = 0; // コンストラクタ呼び出しの直前に初期化
    public prop assigned: int32;

    public InitializationSample(v: int32) {
        assigned = v;           // コンストラクタで初期化
    }
}

public class MissingInitialization {
    public prop missing: int32;
    public MissingInitialization() { } // エラー：missing が初期化されない
}
```

### 4.3 コンストラクタとデストラクタ

```ebnf
constructor_declaration = member_access_modifier identifier "(" [ parameter_list ] ")" [ base_initializer ] block ;
base_initializer        = ":" "base" "(" [ argument_list ] ")" ;
destructor_declaration  = member_access_modifier "~" identifier "(" ")" block ;
```

```y
public MyWindow() {
}

public ~MyWindow() {
}
```

- コンストラクタの名前はクラス名と同じです。デストラクタの名前は、クラス名の前に `~` を付けたものです。それ以外の名前を付けるとコンパイルエラーです。
- デストラクタは、1 つのクラスに 1 つだけ定義できます。
- デストラクタのアクセス修飾子は、省略できませんが、効果はありません。破棄は、所有者のある場所で自動的に行うためです。
- コンストラクタの引数には、`new` に渡した値が入ります（「4.5 オブジェクトの生成」参照）。デストラクタに引数は書けません。
- どちらも `method` や `func` は付けず、戻り値の型も書きません。
- コンストラクタは `new` でインスタンスを生成するとき、デストラクタはインスタンスを破棄するときに実行します。
- プロパティが所有するオブジェクトは、所有者のデストラクタの実行直後に破棄します。デストラクタを省略した場合も、所有者の破棄時にプロパティが所有するオブジェクトを破棄します。所有するプロパティが複数ある場合は、宣言と逆の順に破棄します。
- プロパティがないクラス、または値を保持するプロパティがすべて直接初期化されているクラスでは、コンストラクタを省略できます。省略した場合は、引数のない `public` のコンストラクタがあるものとして扱います。
- デストラクタは、必要がなければ省略できます。
- コンストラクタの途中で例外が発生した場合の破棄と、例外がデストラクタの外に出る場合の動作は、`exception.md` の「5. 例外とオブジェクトの破棄」を参照してください。
- 引数が異なるコンストラクタは、同じクラスに複数定義できます。
- 同じ引数のコンストラクタを同じクラスに複数定義すると、コンパイルエラーです。同じ引数とは、引数の型の並びが同じことです。引数の名前、`const`、`$` の違いと、引数の型の後ろの `?` の有無は区別しません。配列の要素の型の `?` は区別します（`array<$Node>` と `array<$Node?>` は違う型です）。

```y
public class Overloaded {
    public Overloaded() { }
    public Overloaded(v: int32) { }
    public Overloaded() { } // エラー：同じ引数のコンストラクタがある
}

public class WithoutConstructor {
    public prop count: int32 = 0;
}

public class WithoutProperties {
}
```

#### 基底クラスのコンストラクタの呼び出し

- 継承したクラスのコンストラクタでは、引数リストの後に `: base(引数)` を書くと、基底クラスのコンストラクタを呼び出せます。
- `: base(...)` を省略した場合は、基底クラスの引数なしのコンストラクタを呼び出します。派生クラスのコンストラクタ自体を省略した場合も同じです。基底クラスを引数なしで生成できない場合はコンパイルエラーです。
- 生成するときは、基底クラスのプロパティの直接初期化、基底クラスのコンストラクタ、派生クラスのプロパティの直接初期化、派生クラスのコンストラクタの順に実行します。
- 破棄するときは、派生クラスのデストラクタの実行、派生クラスのプロパティが所有するオブジェクトの破棄、基底クラスのデストラクタの実行、基底クラスのプロパティが所有するオブジェクトの破棄の順に行います。
- `base` はキーワードではありません。この場所でだけ特別な意味を持つ識別子です。
- `base` に渡す引数は、基底クラスのコンストラクタが受け付けるものでなければなりません（コンパイルエラー）。コンストラクタの選び方は、`new()` と同じです（「4.5 オブジェクトの生成」参照）。
- `base` に渡す引数の式では、`this`、インスタンスのプロパティ、メソッドを使えません（コンパイルエラー）。
- `base(...)` からのコンストラクタの参照は、自己アクセスとして扱います（`syntax.md` の「7. クラスメンバのアクセス修飾子」参照）。
- 基底クラスのコンストラクタとデストラクタの実行中は、派生クラスでオーバーライドしたメソッド・プロパティではなく、基底クラスのものを使います。

```y
public class BaseClass {
    public BaseClass(x: int32) { }
}

public class InheritClass: BaseClass {
    public InheritClass(): base(-1) { }     // BaseClass(-1) を実行した後で、本体を実行する
}
```

### 4.4 メソッドと関数

```ebnf
method_declaration =
    member_access_modifier [ "override" ] "method" [ "$" ] identifier "(" [ parameter_list ] ")" [ ":" type ] block ;
class_function_declaration =
    member_access_modifier "func" [ "$" ] identifier "(" [ parameter_list ] ")" [ ":" type ] block ;
```

| 種類 | キーワード | 意味 |
|------|------------|------|
| メソッド | `method` | インスタンスに対して呼び出す。 |
| 関数 | `func` | インスタンスに属さない。C# の static メソッドに当たる。 |

- 引数、戻り値、ブロックの規則は、クラスの外に書く関数と同じです（`syntax.md` の「2. 関数宣言」参照）。戻り値の型を省略したメソッドや関数で値を返した場合は、コンパイルエラーです。
- `method` と `func` に `readonly` および `static` は付けられません（コンパイルエラー）。
- メソッド名または関数名の直前に `$` を付けると、戻り値のオブジェクトの所有権を呼び出し元へ渡します（「4.6 オブジェクトの所有権」参照）。
- クラス内の関数（`func`）は、同じクラス内の関数・メソッドから関数名だけで呼び出せます。クラス外からは `クラス名.関数名` で呼び出します。
- クラス内の関数（`func`）は、そのクラスの中で `addressof` の対象にできます。メソッドとプロパティは、`addressof` の対象にできません（コンパイルエラー）。

```y
public class Example01 {
    public func expFunc01() {
    }

    public method expFunc02() {
        expFunc01();
    }
}

public class Example02 {
    public func expFunc01() {
        Example01.expFunc01();
    }
}
```

#### `this` による自己アクセス

`this` は、メソッドを実行しているインスタンス自身を表します。自分自身以外のインスタンスを指すことはないため、`this` を介したメンバー参照は自己アクセスです（`syntax.md` の「7. クラスメンバのアクセス修飾子」参照）。自分のインスタンスメンバーは、`this.` を省いて名前だけでも参照できます。

```y
public method init(v: int32) {
    this.property01 = v;        // property01 = v; と同じ
    this.m_owner = 1;           // 自己アクセスなので owner のメンバーも参照できる

    this = o;                   // エラー：this 自体は書き換えられない
    this.func01(1);            // エラー：this から関数は呼べない
}
```

- `this` 自体への代入など、`this` を書き換える操作はコンパイルエラーです。
- `this` を介して参照できるのはインスタンスメンバーだけです。クラスの関数（`func`）や静的プロパティを `this` から参照するとコンパイルエラーです。
- クラスの関数（`func`）の中で `this` を使用するとコンパイルエラーです。

```y
public func func01(arg01: int32): int32 {
    this.property01 = arg01;    // エラー：func の中では this を使えない
}
```

### 4.5 オブジェクトの生成

```ebnf
new_expression = "new" "(" [ argument_list ] ")" ;
```

```y
public func consume($obj: exampleClass) { }

const $o: exampleClass = new();
consume(new());              // OK：所有権のある引数で受け取る

var $inferred = new();        // エラー：変数の型を省略できない
var o: exampleClass = new();  // エラー：所有権のない変数では受け取れない
new();                        // エラー：所有権を受け取る先がない
```

- `new()` でオブジェクトを生成します。生成するクラスは、代入先の型から決まります。配列の生成は `syntax.md` の「6.4 配列」、文字列の生成は `string.md` の「3.2 `new`」を参照してください。
- `new()` で初期化する変数の宣言では、変数の型を省略できません（コンパイルエラー）。
- クラスのオブジェクトを生成する `new()` に渡す引数は、コンストラクタが受け付けるものでなければなりません（コンパイルエラー）。
- コンストラクタが複数ある場合は、引数の型がすべて一致するものを使います。一致するものがない場合は、暗黙の変換で引数を渡せるものが 1 つだけのときに、それを使います。2 つ以上あり、1 つに決められない場合はコンパイルエラーです。
- `new()` からのコンストラクタの参照は、`x.` によるアクセスとして扱います（`syntax.md` の「7. クラスメンバのアクセス修飾子」参照）。
- オブジェクトのメモリを確保できない場合は、`system.OutOfMemoryException` が発生します（`exception.md` 参照）。
- 例外を送出する `throw<型名> new(...)` では、`<型名>` のクラスを生成します（`exception.md` の「3. `throw` 文」参照）。
- `new()` の戻り値は、所有権のある変数・プロパティ・引数・戻り値のいずれかで必ず受け取ります。所有権のない受け取り先への代入や、戻り値を受け取らない呼び出しはコンパイルエラーです。

### 4.6 オブジェクトの所有権

- 1 つのオブジェクトの所有者は、常に 1 つだけです。
- クラス型の変数・プロパティ・引数は、必ずオブジェクトを指します。オブジェクトがないことを許す場合は、型に `?` を付けます（「4.7 `null`」参照）。
- 名前の前に `$` を付けて宣言した変数・プロパティ・引数が、所有者になります。オブジェクト型でも文字列型でもないもの（`int32` など）に `$` を付けるとコンパイルエラーです。
- 文字列の所有者にも、この節の規則を適用します。文字列だけの規則は、`string.md` の「2. 文字列の所有権」を参照してください。
- `const` を付けた変数・引数には、別のオブジェクトを代入できません。オブジェクトのプロパティへの代入と、`$` による所有権の移動はできます。
- 宣言した後は、`$` を付けずに名前だけで参照します（例：`$o` と宣言して `o.methodExp01(3, 4);`）。
- 所有権を移すときは、移す元の名前に `$` を付けて書きます。
- 所有権を持つプロパティから所有権を移せるのは、そのプロパティを持つクラスのデストラクタ内だけです。それ以外の場所でプロパティから所有権を移そうとするとコンパイルエラーです。
- 所有権付きオブジェクトを返す関数やメソッドは、宣言の名前の直前に `$` を付けます。本体では、ブロック末尾の式または `return` で、返す所有者の名前に `$` を付けて所有権を移します。
- その戻り値の所有権を受け取る呼び出しでは、関数名またはメソッド名の直前に `$` を付けます。パッケージ名や変数で修飾する場合も、最後の名前の直前に付けます（例：`example.$createObj()`。`$example.createObj()` はコンパイルエラー）。所有権を受け取る変数への初期化や再代入で `$` を省略するとコンパイルエラーです。
- 戻り値を変数で受け取らず、`$` を付けずに呼び出した場合は、その呼び出しを含む式全体の評価が終わった後に、返されたオブジェクトを破棄します。そのため、`borrow(createObj());` のように、所有権を渡さない引数にも渡せます。
- `$` を付けた呼び出しの戻り値を、所有者で受け取らない場合はコンパイルエラーです。
- 名前の前に `$` を付けていない関数やメソッドも、クラス型を返せます。この場合は、所有権を渡しません。呼び出すときに `$` を付けるとコンパイルエラーです。
- 有効範囲から抜ける所有者を、`$` を付けずに関数やブロックの値にするとコンパイルエラーです。受け取った側が、破棄済みのオブジェクトを指すためです。
- `if` やブロックの値にも、`$` を付けた所有者、`new()`、`$` を付けた呼び出しを書いて、所有権を渡せます。`if` の場合は、値を返すすべての分岐が所有権を渡さなければなりません（コンパイルエラー）。
- 所有権を持つオブジェクト変数は、有効範囲（`syntax.md` の「3.1 変数の有効範囲」参照）から抜けるときにオブジェクトを破棄します。複数ある場合は、変数を宣言と逆の順に破棄し、その後で引数を書いた順と逆に破棄します。
- 例外によって有効範囲から抜ける場合も、同じ順に破棄します。`try` 文の中での所有権の移動とあわせて、`exception.md` の「5. 例外とオブジェクトの破棄」と「6.1 所有権の移動」を参照してください。
- 所有権を持たないオブジェクト変数は、有効範囲から抜けても何もしません。
- 所有者がオブジェクトを破棄した後に、所有権を持たない変数でそのオブジェクトを参照した場合の動作は、当面は未定義です。コンパイル時にも実行時にも検出しません。
- 所有権を持つ変数から、所有権を持たないローカル変数・引数へは、`$` を付けずにオブジェクトを渡せます。この場合、所有権は元の変数に残ります。
- 所有権を持たない変数・引数から、所有権を持つ変数・引数へオブジェクトを渡すとコンパイルエラーです。

```y
xx = $ex;       // 所有権を ex から xx に移す
xx = $xx;       // エラー：自分自身への所有権移動
```

- `xx = $xx;` のように、所有者から同じ所有者自身へ所有権を移す代入はコンパイルエラーです。`x.next = $x;` のように、所有権を移す変数を代入先で使う場合も同じです。

```y
public func consume($obj: MyObject) { }

public class PropertyTransfer {
    private prop $item: MyObject = new();

    public ~PropertyTransfer() {
        consume($item);         // OK：デストラクタ内で所有権を移す
    }

    public method invalidTransfer() {
        consume($item);         // エラー：デストラクタ外では移せない
    }
}
```

```y
public func $createObj(): MyObject {
    var $obj: MyObject = new();
    $obj                           // 所有権を戻す
}

public func $createOther(): MyObject {
    var $obj: MyObject = new();
    return $obj;                   // return でも $ を付ける
}

public func example() {
    var $x: MyObject = $createObj();
    x = $createObj();              // 新しいオブジェクトを受け取る
    x = createObj();               // エラー：所有権を受け取るのに $ がない
    var y: MyObject = createObj(); // エラー：所有権を移さずに変数で受け取る
    createObj();                   // 戻り値は、この式の評価が終わった後に破棄される
}
```

クラス内のメソッドでも同じ規則です。例えば `public method $make(): MyObject` で宣言したメソッドの所有権を受け取る呼び出しは、`factory.$make()` と書きます。

```y
public func borrow(obj: MyObject) { }
public func take($obj: MyObject) { }

public func borrowExample() {
    var $owner: MyObject = new();
    var local: MyObject = owner; // OK：所有権は owner に残る
    borrow(owner);               // OK：所有権を渡さない引数
    take(local);                 // エラー：local は所有権を持たない
    var $invalid: MyObject = local; // エラー：所有権のない変数から所有者を作れない
}
```

- 所有権を移した後で、移した元の変数を使うとコンパイルエラーです。
- 所有権を失った変数に、別のオブジェクトの所有権を移すことはできません。`new()` で生成したオブジェクトを代入する場合もコンパイルエラーです。

```y
var $ex: exampleClass = new();
var $xx: exampleClass = new();
var $other: exampleClass = new();

xx = $ex;
ex.getGreater(29);      // エラー：所有権を失ったオブジェクトを参照している
ex = new();             // エラー：所有権を失った変数には再び所有権を移せない
ex = $other;            // エラー：別の変数からも所有権を移せない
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
- 右側の式を評価し、新しいオブジェクトの所有者になった後で、元のオブジェクトを破棄します。元のオブジェクトのデストラクタが同じ変数やプロパティを参照しても、破棄中のオブジェクトを指さないようにするためです。
- 所有権を失っている変数や、失っている可能性がある変数には再代入できません。

```y
var $xx: exampleClass = new();
const $ex: exampleClass = new();

xx = $ex;       // ex のオブジェクトの所有者になり、xx が所有していたオブジェクトを破棄する
xx = new();     // 新しいオブジェクトの所有者になり、ex から移したオブジェクトを破棄する
```

#### 所有権の交換

```ebnf
swap_expression = expression "$$" expression ;
```

`a $$ b` は、2 つの所有者が所有しているオブジェクトを入れ替えます。オブジェクトの生成と破棄はしません。

```y
var $a: array<$MyObject> = new(3);
var $b: MyObject = new();

a[2] $$ b;      // a[2] と b のオブジェクトを入れ替える
a[0] $$ a[1];   // 配列の要素どうしも入れ替えられる
```

- 両側には、変更できる所有者を書きます。所有権を持つ変数・引数、値を保持するプロパティ、オブジェクトを要素とする配列の要素です。`$` は付けません。
- 両側の型は同じでなければなりません（コンパイルエラー）。基底クラスと派生クラスのような、暗黙的に変換できる型どうしも交換できません。
- 次のものは交換できません（コンパイルエラー）。
  - 所有権を持たない変数・引数、`const` の変数・引数、要素が `const` の配列の要素。
  - 所有権を失っている変数と、失っている可能性がある変数。
  - アクセサ付きプロパティ。インタフェースを実装するプロパティも、派生クラスでアクセサに置き換えられることがあるので交換できません。ただし、自クラスのコンストラクタとデストラクタの中では、`this` の値を保持するプロパティを交換できます。
- プロパティと配列の要素から所有権を移すことはできませんが、交換はできます。交換した後も、両側が所有者のままだからです。
- 交換は値を返しません。値として使うとコンパイルエラーです。
- 左側、右側の順に評価してから、オブジェクトを入れ替えます。
- 同じ所有者どうしと、所有者とその中にある所有者（`x` と `x.next` など）を交換するとコンパイルエラーです。後者は、オブジェクトが自分自身を所有し、破棄されなくなるためです。
  - 検出するのは、`a[i] $$ a[i].next` のように、同じものを指すことが式の形から分かる場合だけです。検出できない場合、実行時に同じ所有者を指していたときは何も変わりません。一方がもう一方の中にあったときは、オブジェクトが破棄されなくなります。
- 所有権を持たない変数が指すオブジェクトは、交換しても変わりません。

#### 分岐の中での所有権の移動

- `if` の分岐のうち 1 つでも所有権を移している場合は、その `if` の後で、移した元の変数を使うとコンパイルエラーです。`else` がない場合と、`else if` を続けた場合も同じです。
- ただし、`return`・`break`・`continue`・`throw` で終わる分岐は、この判定から除きます。その分岐を通った場合は、`if` の後に進まないためです。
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

- 所有権を移したまま次の繰り返しに進む経路がある場合は、所有権を移す箇所がコンパイルエラーです。`continue` で進む場合も同じです。つまり、所有権を移した後は、必ず `break`・`return`・`throw` のどれかで繰り返しを抜けなければなりません。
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

### 4.7 `null`

`null` は、値がないことを表すリテラルです。

```ebnf
null_literal    = "null" ;
null_expression = expression "is" [ "not" ] "null" ;
```

```y
public class Node {
    public prop id: int32;
    public prop $next: Node? = null;    // 次のノードがない場合は null

    public Node(v: int32) {
        id = v;
    }
}

public func sum(first: Node?): int32 {
    var total: int32 = 0;
    var n: Node? = first;
    while (n is not null) {
        total += n.id;               // ここでは、n を Node として使える
        n = n.next;
    }
    total
}
```

#### `null` を使える型

- 型の後ろに `?` を付けると、`null` を許す型になります。`?` を付けない型は、必ずオブジェクト（関数ポインタ型の場合は関数）を指します。
- `?` を付けられるのは、クラス、インタフェース、配列、関数ポインタ型だけです。`int32?`、`string?`、`handle?` などはコンパイルエラーです。クラス・インタフェースの継承元にも `?` は付けられません（コンパイルエラー）。
- 文字列型（`string8`・`string16`・`string32`）では、`?` を付けずに `null` を使えます。文字列の `null` は、文字列がないことを表します。長さ 0 の文字列 `""` とは異なります。外部関数には NULL として渡ります。`null` の文字列を連結した場合などの扱いは、`string.md` の「6. `null` の扱い」を参照してください。
- `null` の型は、受け取り先の型から決まります。`var s = null;` のように、受け取り先の型が決まらない場合と、受け取り先が `null` を使えない型の場合はコンパイルエラーです。
- `Node` から `Node?` へは、暗黙的に変換します。所有権を移す場合も同じです。`Node?` から `Node` へは変換できません（コンパイルエラー）。ただし、`null` でないことを確認した変数・引数は `Node` として使えます。
- `Node?` 型のプロパティにも、ほかの型と同じく初期化が必要です。`null` にする場合は `= null` と書きます。
- 値を保持する静的プロパティの初期値に `null` を使えるのは、文字列型と、`null` を許す関数ポインタ型だけです。それ以外はコンパイルエラーです。
- `if` の値にも `null` を書けます。受け取り先が `Node?` の場合は、`if (c) $x else null` のように書けます。
  - 片方の値が `null` の場合、`if` の型は、もう片方の型に `?` を付けた型です（文字列型はそのまま）。両方が `null` の場合は、受け取り先の型です。
  - 片方の型だけに `?` がある場合は、`?` を除いて型を揃え、`?` を付けた型にします。例えば、`DummyClass?` と `IDummy` は `IDummy?` に揃えます。
  - 片方が `null` の場合と、`?` の有無だけが違う場合は、型を揃えたことの警告を出しません。
- `cast<Node?>(node)` のように、`?` を付けた型へ変換できます。`Node?` 型の値を `cast<Node>` で変換することはできません（コンパイルエラー）。`cast` の対象に `null` は書けません（受け取り先の型が決まらないため、コンパイルエラー）。
- インタフェースの実装とオーバーライドでは、引数・戻り値・プロパティの型の `?` の有無も一致させます。

#### `null` の判定

- `x is null` は、`x` が `null` の場合に `true` になります。`x is not null` はその逆です。結果の型は `bool` です。
- 左側に書けるのは、`null` を許す型と文字列型の値です。`Node` や `int32` など、`null` にならない型の値を書くとコンパイルエラーです。
- `==`・`!=` の左側にも右側にも、リテラルの `null` は書けません（コンパイルエラー）。
- `!` を先に計算するので、`!a is null` は `(!a) is null` の意味になります。`!(a is null)` または `a is not null` と書きます。
- 確認済みの変数も、宣言した型が `null` を許す型なら、もう一度調べられます。確認済みの状態は変わりません。
- 文字列の値どうしの `==` は、両側とも `null` の場合に `true`、片方だけが `null` の場合に `false` になります。`!=` はその逆です。
- `Node?` 型の値どうしは、`Node` 型と同じく `==`・`!=` で比較できません。関数ポインタ型の比較は、`syntax.md` の「6.3 関数ポインタ型」を参照してください。

```y
if (foo is null) { }
if (bar is not null) { }
if (foo == null) { }    // エラー：is null を使う
```

#### 確認した後の使い方

- `Node?` 型の値のメンバーや要素は、`null` でないことを確認するまで使えません（コンパイルエラー）。`int32[]?` 型の値の添え字、`length`、`handle` と、`null` を許す関数ポインタ型の値の呼び出しも同じです。
- 次の場所では、`null` でないことを確認した変数・引数を `Node` 型の値として使えます。
  - `is not null` の判定が成り立った場合だけに進む場所。`if`・`while`・`for` の条件が成り立った場合の本体、`&&` の右側など。
  - `is null` の判定が成り立たなかった場合だけに進む場所。`else` の本体、`||` の右側、`if (n is null) { return; }` の後など。
  - `null` を許さない型の値を代入または初期化した後。
- 条件に `!`・`&&`・`||` とかっこを使った場合も、どの場合に進むかによって同じように判断します。
- 確認とみなすのは、変数・引数に対する `is null`・`is not null` を条件に直接書いた場合と、それらを `!`・`&&`・`||`・かっこで組み合わせた場合だけです。判定の結果を `bool` の変数に入れて条件に使った場合や、`(n is null) == false` のように比較した場合は、確認とみなしません。
- 複数の経路が合流した後は、そこに進むすべての経路で確認済みの場合だけ、確認済みとします。
- 変数に `null` か、`null` の可能性がある値を代入した後と、`$$` で交換した後は、確認が無効になります。
- 繰り返しの中で代入または交換する変数は、繰り返しに入る前の確認を引き継ぎません。
- `try` 文の中で代入または交換する変数の扱いは、`exception.md` の「6.2 `null` の確認」を参照してください。
- 代入先と `$$` の対象では、確認した後も、宣言した型（`Node?`）として扱います。
- 確認した変数から型を推論すると、`?` の付かない型になります。`null` を代入する変数では、型を書きます。
- 確認の対象になるのは、変数と引数だけです。プロパティ、構造体のフィールド、配列の要素は、確認した後にほかの処理が変更することがあるので、`is null` で調べても `Node` としては使えません。変数で受け取ってから確認します。

```y
public method printNext() {
    if (next is not null) {
        next.print();           // エラー：プロパティは確認の対象にならない
    }

    const n: Node? = next;      // 所有権は next に残る
    if (n is null || n.id == 0) {
        return;
    }
    n.print();                  // OK：ここに進むのは、null でない場合だけ

    var m = n;                  // m の型は Node
    var k: Node? = n;           // k には null も代入できる
}
```

#### `null` と所有権

- `$` と `?` は独立しています。`$next: Node?` は、オブジェクトがある場合に、そのオブジェクトを所有します。
- 所有者に `null` を代入すると、所有していたオブジェクトを破棄します。`null` には所有権がないので、`$` は付けません。
- 所有者が `null` の場合は、有効範囲から抜けるときや再代入のときに何も破棄しません。
- 所有権を移した変数は、`null` を持つ変数とは異なります。`null` だった場合も含めて、移した後の使用と再代入は「4.6 オブジェクトの所有権」のとおりコンパイルエラーです。
- `$$` の両側の型は、`?` の有無も含めて同じでなければなりません。
- `Node?` 型のプロパティや配列の要素からオブジェクトを取り出すには、`null` を持つ所有者と交換します。

```y
var $taken: Node? = null;
node.next $$ taken;         // taken が次のノードの所有者になり、node.next は null になる
```

配列での使い方は、`syntax.md` の「6.4 配列」を参照してください。

## 5. インタフェース

```ebnf
interface_declaration = access_modifier "interface" identifier [ ":" interface_list ] "{" { interface_member } "}" ;
interface_member      = interface_method | interface_property ;
interface_method      = [ interface_access_modifier ] "method" identifier "(" [ parameter_list ] ")" [ ":" type ] ";" ;
interface_access_modifier = "public" | "publicted" | "internal" | "protected" ;
interface_property    = [ interface_access_modifier ] "prop" identifier ":" type ( ";" | "{" "get" ";" [ [ interface_access_modifier ] "set" ";" ] "}" ) ;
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

- インタフェースにはメソッドとプロパティを宣言できます。メソッドには名前、引数、戻り値の型だけを宣言します。ブロックは書かず、セミコロンで終えます。
- インタフェースのプロパティは `prop`、名前、`:`、型名を宣言し、セミコロンで終えます。必要に応じて `{ get; set; }` または `{ get; }` を書けます。`set` にはアクセス修飾子を付けられます。
- クラスは、インタフェースで要求するプロパティを同じ名前と型で実装します。プロパティのアクセス修飾子も一致させます。指定がない場合は `public` です。実装するプロパティは、値を保持する形式とアクセサを持つ形式のどちらでも構いません。インタフェースで `get`・`set` を書いたかどうかは、実装形式を制限しません。
- インタフェースのプロパティで `{ }` を省略した場合は、`{ get; set; }` と同じです。`{ get; }` の場合は、読み取りだけを要求します。`set` を要求するプロパティを、読み取り専用のプロパティで実装するとコンパイルエラーです。
- インタフェースを通して、クラス型のプロパティへ代入することは、当面できません（コンパイルエラー）。
- インタフェースのプロパティの `set` にアクセス修飾子を指定した場合、実装側の `set` のアクセス修飾子も一致させます。この場合、実装側にはアクセサ付きプロパティを書きます。
- インタフェースのメソッドにアクセス修飾子は付ける必要はありません。（デフォルトでpublic）ただし、`public` / `publicted` / `internal` / `protected`を指定することはできます。それ以外のアクセス修飾子をつけるとエラーになります。
- インタフェースは別のインタフェースを継承できます。継承元は宣言のコロンに続けて指定します。継承によって自分自身を含む場合はコンパイルエラーです。
- インタフェース型の変数・引数・プロパティは、そのインタフェースを実装したクラスのオブジェクトを指します。所有権の規則は、クラス型と同じです。
- クラスは、宣言のコロンに続けてインタフェースを指定し、そのメソッドをインタフェースと同じアクセス修飾子（インタフェース側に指定が無い場合は`public`）で実装します。複数のインタフェースはコンマで区切ります。インタフェースを初めて実装するメソッド・プロパティに、`override` は付けません。
- 実装する複数のインタフェースに同じ名前のメンバーがある場合、引数と型が同じなら、1 つの実装で兼ねます。違う場合は実装できないので、コンパイルエラーです。
- インタフェースのすべてのメソッドを、同じ名前、引数、戻り値の型で実装しなければなりません。不足がある場合はコンパイルエラーです。
- 派生クラスでオーバーライドできるのは、基底クラスがインタフェースを実装したメソッド・プロパティに限ります。それ以外の基底クラスのメソッド・プロパティをオーバーライドするとコンパイルエラーです。
- オーバーライドするメソッド・プロパティには、アクセス修飾子の後に `override` を書きます。`override` を書かずに基底クラスの実装と同じ名前のメンバーを宣言した場合と、オーバーライドする実装がないのに `override` を書いた場合は、コンパイルエラーです。
- オーバーライドするメソッド・プロパティの引数、型、アクセス修飾子は、基底クラスの実装と同じでなければなりません（コンパイルエラー）。

```y
public class BaseDummy: IDummy {
    public method hoge(): int32 { 1 }
    public method foo(): bool { true }
}

public class DerivedDummy: BaseDummy {
    public override method hoge(): int32 { 2 }  // OK：基底クラスの実装を置き換える
    public method foo(): bool { false }         // エラー：override がない
}

public func overrideSample() {
    const $o: BaseDummy = new();
    const $d: DerivedDummy = new();
    const i: IDummy = d;
    i.hoge();                   // 2：実際のクラスのメソッドを呼び出す
}
```

```y
public interface IExampleInterface {
    prop hoge: int32 { get; set; }
    prop foo: string32;
    prop abc: int32 { get; protected set; }
}

public class InheritClass: IExampleInterface {
    public prop hoge: int32 = 10;
    public prop foo: string16 {
        get { "FOO"u16 }
        set { }
    }
    public prop abc: int32 {
        get { 0 }
        protected set { }
    }
}
```

```y
public interface IBase {
    method baseMethod(): int32;
}

public interface IDerived: IBase {
    method derivedMethod(): bool;
}

public interface IExtra {
    method extraMethod(): int32;
}

public class Example: IDerived, IExtra {
    public method baseMethod(): int32 { 1 }
    public method derivedMethod(): bool { true }
    public method extraMethod(): int32 { 2 }
}
```

## 6. サイズとアドレスの取得

```ebnf
sizeof_expression    = "sizeof" "(" type ")" ;
addressof_expression = "addressof" "(" identifier ")" ;
```

### 6.1 `sizeof`

`sizeof` は、型のサイズを取得します。

- 単位はバイトです。
- クラス、インタフェース、配列は指定できません（コンパイルエラー）。
- 結果の型は `int64` です。`uint32` のフィールドに代入する場合は `cast<uint32>` が必要です。

### 6.2 `addressof`

`addressof` は、関数または変数のアドレスを取得します。結果の型は、対象によって決まります。

| 対象 | 結果の型 |
|------|----------|
| 関数 | 受け取り先が関数ポインタ型の場合は、その型。それ以外の場合は、`handle` へ変換できるだけの値（`syntax.md` の「6.3 関数ポインタ型」参照） |
| 変数 | 変数ポインタ型（変数のアドレスを表す型） |

- 引数に対しては使用できません（コンパイルエラー）。
- 受け取り先が関数ポインタ型の場合、関数の引数と戻り値の型は、その宣言とすべて同じでなければなりません（コンパイルエラー）。
- クラス型・インタフェース型・配列型の変数を対象にした場合は、オブジェクトや要素のアドレスではなく、変数自身のアドレスになります。
- 結果は `handle` へ暗黙的に変換できるので、`handle` 型のフィールドや引数に `cast` なしで渡せます（`syntax.md` の「6.1 型の暗黙変換」参照）。
- 関数ポインタの変数を対象にした場合は、変数が指す関数のアドレスではなく、変数自身のアドレスになります。
- 同じ名前の変数と関数がある場合は、受け取り先の型で `addressof` の対象を識別します。受け取り先が `handle` で、変数と関数のどちらも該当して識別できない場合はコンパイルエラーです。

```y
const wce: WNDCLASSEXW = {
    cbSize = cast<uint32>(sizeof(WNDCLASSEXW)),
    lpfnWndProc = addressof(WndProc),   // 関数のアドレス
};
RegisterClassEx(addressof(wce));        // 変数のアドレス
```

## 7. 未確定事項

### クラス

- `abstract` の使い方。
- 静的プロパティの初期値に使える式を広げること。DLL の静的プロパティを初期化する順序と、プログラムの終了時に静的プロパティのオブジェクトを破棄するかどうか。
- 基底クラスから派生クラスへの `cast` と、型を調べる `is`・`as`。`is null`・`is not null` は「4.7 `null`」を参照してください。

### サイズとアドレスの取得

- 変数ポインタ型の書き方（型名）と、変数ポインタを通した値の読み書き。
- `addressof` で取得した変数のアドレスの有効期間。

### 字句

- デストラクタの `~` は、`operators.md` の bit 演算子（ビット反転）と同じ記号です。
