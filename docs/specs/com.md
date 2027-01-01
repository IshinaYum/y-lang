# y-lang 言語仕様 - COM インタフェース

この文書は Windows x64 の COM ABI を y-lang から利用するための仕様です。既存の `interface` の意味と ABI は変更せず、以下の `com interface` を新たに設けます。実装方法は [docs/implementation/com.md](../implementation/com.md) を参照してください。

## 1. 宣言と型

```ebnf
com_interface_declaration = access_modifier "com" "interface" identifier "iid" string_literal
                            "{" { com_method_declaration } "}" ;
com_method_declaration = access_modifier "method" identifier "(" [ com_parameter_list ] ")"
                         [ ":" com_abi_type ] ";" ;
com_parameter_list     = com_parameter { "," com_parameter } ;
com_parameter          = identifier ":" [ "const" ] com_abi_type ;
```

```y
public com interface IExample iid "12345678-1234-1234-1234-123456789abc" {
    public method Read(index: uint32, value: handle): int32;
}
```

- `com` と `iid` は、この宣言の中と、「4. ポインタの受け渡し」の操作だけでキーワードになります。ほかの場所では、今までどおり名前として使えます。
- アクセス修飾子は、宣言とメソッドのどちらも必須で、`public` か `internal` を指定します。別のコンパイル単位から参照できるのは、`public` なものだけです。`internal` なメソッドも vtable のスロットを 1 つ使います。
- メソッドのない宣言も書けます。IID だけを使う場合や、`IUnknown` として扱う場合に使います。
- `com interface` は参照型です。`IExample` は非 NULL、`IExample?` は NULL を許します。`null` の判定と所有権を表す `$` は、通常のインタフェース型と同じ構文を使います。
- `iid` には波括弧なしの標準的な GUID 表記（8-4-4-4-12 桁）を指定します。GUID は型の識別子であり、コンパイラが 16 バイトの Windows GUID 配置に変換します。英字の大文字と小文字は区別しません。波括弧や接尾辞（`u8` など）を付けたもの、桁数の違うものなど、不正な表記はコンパイルエラーです。
- 同じ IID を持つ `com interface` を 2 つ以上宣言することはできません。同じコンパイル単位の宣言と、参照する DLL の `public` な宣言のどちらと重なっても、コンパイルエラーです。参照する DLL どうしの重複は、利用者が直せないのでエラーにしません。
- `com interface` は通常の `interface` や `class` を継承・実装できません。通常のインタフェース型への暗黙変換、`cast`、`new` もできません。
- `com interface` の間の継承もありません。`: IBase` のように継承元を書くと、コンパイルエラーです。`IBase` から派生した COM インタフェースを宣言するときは、`IBase` のメソッドも含めて、vtable の順にすべて書きます。`IBase` として使うときは、`com.query<IBase>` で取得します。
- 値と値の `==` と `!=` による比較、`sizeof` はできません。同じポインタかどうかは、`com.pointer` の結果を比べて調べます。COM オブジェクトが同じかどうかは、`IUnknown` に対する `com.query` の結果で比べる必要があります。
- COM メソッドは宣言した順に vtable に配置します。プロパティ、静的メソッド、オーバーロード、所有権付きの引数・戻り値は宣言できません。宣言順の変更は ABI 変更です。
- `com interface` の型を使えるのは、変数、`import` 宣言と COM メソッド以外の引数・戻り値、クラスと通常のインタフェースのプロパティです。構造体のフィールドと、配列の要素（`array<$IExample>` など）には使えません。
- `com interface` の参照型を DLL の `import` 宣言の引数・戻り値に直接書くことはできません。DLL 境界では `handle` を使用し、「4. ポインタの受け渡し」の明示的な操作で変換します。

## 2. ABI と呼び出し

- 対象は Windows x64 の COM ABI です。インタフェース値は COM インタフェースポインタそのもの（vtable ポインタを指すポインタ）です。y-lang のオブジェクトヘッダーや通常のインタフェース表は付けません。
- vtable のスロット 0、1、2 は順に `IUnknown::QueryInterface`、`AddRef`、`Release` です。利用者の宣言にこれらを重複して書きません。最初に宣言したメソッドはスロット 3 です。
- 呼び出しでは COM インタフェースポインタを第 1 引数 `this` として渡します。メソッドの引数はその後に宣言順で渡します。Windows x64 の呼び出し規約に従い、vtable の各エントリを間接呼び出しします。
- メソッドの引数・戻り値は、`bool` を除く固定幅整数、`handle`、固定幅の浮動小数点型、および値型構造体に限ります。構造体は、継承元のものと入れ子の構造体を含むすべてのフィールドが、これらの型だけでできている必要があります。`bool`、文字型、列挙型は、構造体のフィールドにも直接にも使えません。C++ 側の `BOOL` は `int32`、`WCHAR` は `uint16`、列挙は `int32` か `uint32` として宣言します。構造体のサイズ、アラインメント、値渡しの規則は Windows x64 ABI に従います。文字列型、配列型、クラス型、通常のインタフェース型、COM インタフェース型、関数ポインタ型は直接指定できません。ポインタ、関数ポインタ、バッファ、出力引数には `handle` を使います。
- 構造体の戻り値は、サイズに関係なく、必ず呼び出し元が用意した領域に書き込みます。引数は、`this`、その領域へのポインタ、宣言した引数の順に渡します。C++ のメンバー関数の規則に合わせたもので、1・2・4・8 バイトの構造体をレジスターで返す `import` の関数とは違います。
- `HRESULT` は `int32` として宣言します。コンパイラは戻り値を自動的に例外へ変換しません。呼び出し元は `hr < 0` を失敗として判定し、`S_FALSE` など 0 以上の結果も必要に応じて扱います。COM メソッドからの例外送出は、この仕様の対象外です。
- `QueryInterface`、`AddRef`、`Release` は組み込み操作から呼びます。任意の COM メソッドを呼ぶ前に、ポインタが NULL でないことを保証します。`IExample?` のままメソッドを呼ぶことはコンパイルエラーです。

## 3. 所有権と寿命

- `$` の付いた COM インタフェース値は COM 参照を 1 個所有します。有効範囲を出るとき、または別の値に置き換えるとき、その参照に対して `Release` を 1 回呼びます。通常の y-lang オブジェクト破棄処理は呼びません。
- 所有権の移動には既存の `$` 規則を使います。移動では `AddRef` を呼びません。所有権のない参照を所有者に代入することはできません。
- 所有権のない COM インタフェース値は借用です。`Release` しません。参照元の COM 参照が存続する間だけ使用できます。コンパイラは外部コードが行う `Release` を追跡しません。
- `AddRef` で独立した所有参照を取得するときは `com.addRef<T>(value: T): T` を使います。戻り値は所有権付きです。`T` は非 NULL の `com interface` 型です。
- `QueryInterface` が成功して返したポインタや、COM の `out` 引数が新規参照を返すと規定するポインタは、必ず所有者として受け取ります。NULL または失敗時の出力値は所有者に変換しません。API が借用ポインタを返す場合は、その API の寿命規則に従います。
- COM の初期化・終了（`CoInitializeEx` / `CoUninitialize`）、アパートメント間のマーシャリング、スレッド間の移動は自動化しません。呼び出し元が COM API の規則を守ります。

## 4. ポインタの受け渡し

以下の `com` 組み込み操作は、COM 型と `handle` の間の境界でのみ使用します。`T` は `com interface` 型です。いずれも ABI のポインタ値を変更しません。

| 操作 | 意味 |
| --- | --- |
| `com.adopt<T>(pointer: handle): T?` | 非 NULL ポインタが表す既存の 1 参照を、所有権付きの値として引き受ける。`AddRef` はしない。0 は `null`。 |
| `com.borrow<T>(pointer: handle): T?` | ポインタを所有権のない値として借用する。`AddRef` はしない。0 は `null`。 |
| `com.pointer(value: T): handle` | 借用ポインタを得る。結果の `handle` は参照を保持しない。 |
| `com.iid<T>(): handle` | `T` の GUID を保持する読み取り専用 16 バイト領域のアドレスを得る。プログラムの終了まで有効。 |
| `com.addRef<T>(value: T): T` | `AddRef` を呼び、独立した所有参照を得る。`T` と値の型は同じでなければならない。 |
| `com.query<T>(value: S, outPointer: handle): int32` | `QueryInterface` を呼ぶ。下記を参照。 |

- `T` には、`?` の付かない `com interface` 型を指定します。`com.pointer`、`com.addRef`、`com.query` に渡す値は、非 NULL でなければなりません。NULL を許す変数は、`is not null` で確認してから渡します。
- 型引数の付いた `com.操作名<型>(` は、常に組み込み操作です。型引数のない `com.pointer(` などは、`com` という名前の変数・引数・自分のクラスのメンバー・クラスなどがある場合と、`com` パッケージに同じ名前の定義がある場合は、そちらを使います。既存のソースの意味を変えないためです。
- `com.adopt` の結果が非 NULL のときは、所有権付きの変数・引数・戻り値で受け取ります。`null` のときは参照を所有しません。所有権付きの受け取り先がない使用はコンパイルエラーです。
- `com.adopt` に渡す非 NULL ポインタは、有効な `T` の COM インタフェースポインタで、呼び出し元へ所有権が渡された参照でなければなりません。`com.borrow` では、有効な借用可能ポインタでなければなりません。違反時の動作は未定義です。単なる `cast<T>(handle)` は許しません。
- `com.pointer` の結果は元の参照より長く保持してはいけません。所有参照を外部 API に渡す場合、その API が参照を保持するなら API 側が `AddRef` します。
- `QueryInterface` は、ソースのポインタを `com.pointer` で取得し、vtable のスロット 0 に `com.iid<T>()` と `addressof(outPointer)` を渡す組み込み操作 `com.query<T>(value: S, outPointer: handle): int32` で呼びます。`S` と `T` は COM インタフェース型です。`outPointer` は書き込み可能な `handle` 変数のアドレスで、`addressof(変数名)` の形で書きます。`const` の変数は使えません。`com.query` は、`QueryInterface` を呼び出す前に、その変数を 0 にします。成功時の非 NULL 出力は `com.adopt<T>` で受け取ります。失敗時の出力は使用しません。`com.query` 自体は所有権を受け取りません。

## 5. 利用例

登録不要の COM 形式 DLL が、成功時に `IExample` の所有参照を返す例です。`CreateExample` の戻り値と `out` 引数の契約は DLL 側で定義します。

```y
import "example.dll" {
    internal func CreateExample(result: handle): int32;
}

public com interface IExample iid "12345678-1234-1234-1234-123456789abc" {
    public method Read(index: uint32, value: handle): int32;
}

public func useExample(): int32 {
    var raw: handle = cast<handle>(0);
    const hr: int32 = CreateExample(addressof(raw));
    if (hr < 0) {
        return hr;
    }
    var $example: IExample? = com.adopt<IExample>(raw);
    if (example is null) {
        return -2147467261; // E_POINTER（0x80004003）
    }
    var value: uint32 = 0u32;
    example.Read(0u32, addressof(value))
}
```

`CreateExample` が成功時に NULL を返すことを許さない場合でも、DLL 境界の契約違反を検出するために NULL を確認します。`example` の有効範囲を抜けると `Release` を 1 回呼びます。

## 6. 実装と互換性の境界

- `docs/specs/syntax.md` の外部関数に対するクラス・インタフェース型の禁止は維持します。
- COM 用の値を通常の y-lang インタフェース値と同じレイアウトとして扱いません。既存の y-lang DLL ABI とメタデータは変更しません。`com interface` を宣言した DLL だけが、メタデータに新しい種類のレコードを持ちます。
- `IDispatch` による名前解決、型ライブラリの自動取り込み、COM 登録、WinRT の投影は対象外です。必要なメソッドを宣言し、IID と ABI を外部のヘッダーまたは契約と照合します。
