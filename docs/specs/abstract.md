# y-lang 言語仕様

## 1. 概要

- ソースファイルの拡張子は `.y`、文字コードは UTF-8。
- ソースファイルの先頭に UTF-8 の BOM（`EF BB BF`）がある場合は読み飛ばす。BOM の有無でプログラムの意味は変わらない。
- ソースファイルに UTF-8 として正しくないバイト列がある場合はコンパイルエラー。最初に見つかった 1 か所だけを報告し、そのファイルの字句解析以降の処理は行わない。
- クラスと、クラスの外に書く関数でプログラムを組み立てる、静的型付けの言語。
- 文法は C# / Java / C++ に近く、ブロックの最後の式がその値になる点は Rust に近い。
- プログラムは `entrypoint` という名前の関数から実行を始める。
- `entrypoint` はどのパッケージに定義してもよいが、プログラム全体で 1 つだけでなければならない（複数ある場合はコンパイルエラー）。
- `entrypoint` は引数を持ちません（引数を書いた場合はコンパイルエラー）。
- `entrypoint` の戻り値の型は `int32` だけです（それ以外の型や、戻り値の型を書かない場合はコンパイルエラー）。

## 2. 字句

### 2.1 空白と改行

スペース、タブ、改行（LF / CRLF）は、トークンを区切る役割しか持ちません。

### 2.2 コメント

```y
// 行コメント：行末まで

/*
 * ブロックコメント：入れ子にはできない
 */
```

### 2.3 識別子

```ebnf
identifier = letter { letter | digit } ;
letter     = "A".."Z" | "a".."z" | "_" ;
digit      = "0".."9" ;
```

### 2.4 キーワード

`get`・`set`・`value` はキーワードではありません。プロパティ定義の中でのみ特別な意味を持つ識別子です。プロパティ名には使用できません（`class.md` の「4.2 プロパティ」参照）。

`handle` はキーワードですが、`.` の直後では、配列と文字列のメンバーの名前として使えます（`syntax.md` の「6.4 配列」と `string.md` の「4. 文字列を読む」参照）。

`base` もキーワードではありません。コンストラクタの宣言で、基底クラスのコンストラクタを呼び出す `: base(...)` の中でのみ特別な意味を持つ識別子です（`class.md` の「4.3 コンストラクタとデストラクタ」参照）。

```
using import package
class struct interface enum
override abstract 
public publicted internal  protected intected instance inside private owner
readonly static
prop method func
new this
const var
if else loop while for foreach in switch case default
continue break return
try catch finally throw
is as lock
null true false and or not
object array
bool
int int8 int16 int32 int64
uint uint8 uint16 uint32 uint64
char char8 char16 char32
float double
string string8 string16 string32
handle
cast addressof sizeof
```

### 2.5 その他記号

```
( ) [ ] { }
: ; ? $ @
```

## 3. プリミティブ型

型名 | 説明
-----|------
int8 | 8bitの符号付き整数（最上位を符号とし、-128 〜 127を表す）
int16 | 16bitの符号付き整数（最上位を符号とし、-32,768 〜 32,767を表す）
int32 | 32bitの符号付き整数（最上位を符号とし、-2,147,483,648 〜 2,147,483,647を表す）
int64 | 64bitの符号付き整数（最上位を符号とし、-9,223,372,036,854,775,808 〜 9,223,372,036,854,775,807を表す）
int | int32のエイリアス（オプションによって変更可能）
uint8 | 8bitの符号なし整数（0 〜 255を表す）
uint16 | 16bitの符号なし整数（0 〜 65,535を表す）
uint32 | 32bitの符号なし整数（0 〜 4,294,967,295を表す）
uint64 | 64bitの符号なし整数（0 〜 18,446,744,073,709,551,615を表す）
uint | uint32のエイリアス（オプションによって変更可能）
float | 32bitの浮動小数（IEEE 754）
double | 64bitの浮動小数（IEEE 754）
bool | 真偽値（論理値）
char8 | 8bitの文字型
char16 | 16bitの文字型
char32 | 32bitの文字型
char | char16のエイリアス（オプションによって変更可能）
handle | ポインタ型（ポインタ型を引数に持つ外部関数で使用する）


## 4. パッケージ

### 4.1 パッケージ宣言

```ebnf
package_declaration = "package" qualified_name ";" ;
qualified_name      = identifier { "." identifier } ;
```

- キーワード `package` に続けてドットで区切られた識別子を記述することで、そのファイルで定義されるクラスや関数の所属する名前空間（パッケージ）を指定します。
- すべてのファイルは、先頭（`using` 宣言よりも前）にパッケージ宣言を 1 つだけ書きます。パッケージ宣言のないファイルはコンパイルエラーです。
- パッケージ名の各要素にキーワードは使えません（例：`example.my.package` はエラー）。
- 同じパッケージを宣言したファイルどうしは、1 つの名前空間を共有します。
- 同じパッケージ内に、class、func、関数ポインタ型などの同じ名前の定義が複数ある場合は、別のファイルにあってもコンパイルエラーです。
- 同じパッケージ内の定義は、修飾せずにそのまま使えます。
- 他のパッケージの定義は、そのままでは見つけられません。

### 4.2 using 宣言

```ebnf
using_declaration = "using" qualified_name ";" ;
```

- キーワード `using` に続けてパッケージ名を記述すると、そのパッケージの定義を修飾せずに使えるようになります。
- `using` 宣言は、パッケージ宣言の後、クラスや関数の定義よりも前に書きます。
- 自分のパッケージと `using` したパッケージに同じ名前の定義があり、どちらを指しているのか決められない場合はコンパイルエラーです。
- パッケージ名で修飾した完全修飾名（例：`example.my.packageName.myFunction`）で書けば、曖昧さがない限り呼び分けられます。

### 4.3 例

ファイルA
```y
package example.my.packageName;

public class myClass {
}


public func myFunction(): int32 {
    0
}
```

ファイルB
```y
package example.my.packageName;

public func myFunction() { // 同じパッケージ内に同じ名前の定義が既にあるのでエラー
}

public func myFunction2(): int32 {
    var $obj: myClass = new();  // 同じパッケージなのでそのまま使える
    0
}
```

ファイルC
```y
package example.other.packageName;

public func myFunction() {
    var $obj: myClass = new();  // パッケージ内にmyClassが見つからないのでエラー
}
```

ファイルD
```y
package example.other.packageName;
using example.my.packageName;

public func myFunction100() {
    var $obj: myClass = new();  // example.my.packageNameをusingしているので見つけられる

    myFunction(); // example.other.packageName.myFunction と example.my.packageName.myFunction のどちらなのかが分からないのでエラーになる

    example.my.packageName.myFunction();     // 完全修飾名なので呼び分けられる
    example.other.packageName.myFunction();  // 完全修飾名なので呼び分けられる
}
```

### 4.4 別の DLL の定義

- コンパイルオプション `-r` で参照した DLL の `public` な関数は、同じパッケージ名のソースに書かれた関数と同じように使えます（`commandline.md` の「3.4 出力」参照）。
- 自分のソースと DLL の `public` な定義に、同じパッケージの同じ名前のものがある場合はコンパイルエラーです。
- 2 つ以上の DLL の `public` な定義に、同じパッケージの同じ名前のものがある場合は、それを使った場所でコンパイルエラーです。使わなければエラーになりません。
- DLL の `internal` な定義は使えません（コンパイルエラー）。自分のソースに同じ名前の定義があっても、重複にはなりません。
- DLL の `entrypoint` は無いものとして扱います。呼び出すことはできず、EXE の `entrypoint` にもなりません。
- `import` で宣言した外部関数は、`public` を付けても、DLL を参照する側からは使えません。

### 4.5 組み込みのパッケージ

- パッケージ `system` には、コンパイラが例外クラス（`Exception` など）を用意します。一覧は `exception.md` の「2. 例外クラス」を参照してください。
- `-r` の指定は不要です。使うときは、ほかのパッケージの定義と同じく `using system;` を書きます。`throw<型名>` と `catch` の型には、完全修飾名（例：`system.Exception`）も書けます。
- パッケージ `system.io` と `system.text` には、標準ライブラリを用意します。規則は `library.md` を参照してください。
- パッケージ `system` にも定義を追加できます。ただし、組み込みクラスと同じ名前の定義を書くとコンパイルエラーです。
