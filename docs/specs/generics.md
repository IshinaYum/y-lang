# y-lang 言語仕様案 - ジェネリクス

この文書では、クラス、インタフェース、関数に型パラメータを指定するためのジェネリクスを定義します。

- 型パラメータに指定する型を、**型引数**と呼びます。
- 型引数を指定する前の宣言を**未束縛宣言**、すべての型引数を指定した型または関数を**束縛済み型**または**束縛済み関数**と呼びます。
- 型パラメータ名は、通常の識別子と同じ規則で指定します。大文字 1 字に限定しません。

## 1. 対象

型パラメータを宣言できる対象は、次の 3 種類です。

| 対象 | 例 |
|------|----|
| クラス | `class Box<T>` |
| インタフェース | `interface ISequence<T>` |
| 関数 | `func identity<T>` |

ここでいう関数は、パッケージ直下の `func` と、クラスに属するインスタンス非依存の `func` の両方です。

次の対象には型パラメータを直接宣言できません。

- 構造体
- 列挙
- メソッド
- プロパティ
- コンストラクタ、デストラクタ
- 外部関数（`import` 内の関数）
- 関数ポインタ型
- 型エイリアス

メソッドやプロパティ自体には型パラメータを宣言できませんが、宣言を含むジェネリッククラスまたはジェネリックインタフェースの型パラメータは参照できます。

## 2. 文法

```ebnf
type_parameter_list = "<" type_parameter { "," type_parameter } ">" ;
type_parameter      = identifier ;

type_argument_list  = "<" type { "," type } ">" ;
generic_type        = identifier [ type_argument_list ] ;

function_declaration =
    access_modifier "func" [ "$" ] identifier [ type_parameter_list ]
    "(" [ parameter_list ] ")" [ ":" type ] block ;

class_function_declaration =
    member_access_modifier "func" [ "$" ] identifier [ type_parameter_list ]
    "(" [ parameter_list ] ")" [ ":" type ] block ;

class_declaration =
    access_modifier "class" identifier [ type_parameter_list ]
    [ ":" class_base_list ] "{" { class_member } "}" ;

interface_declaration =
    access_modifier "interface" identifier [ type_parameter_list ]
    [ ":" interface_list ] "{" { interface_member } "}" ;

function_call =
    expression [ type_argument_list ] "(" [ argument_list ] ")" ;
```

型引数リスト付きの呼び出しは、呼び出し対象の宣言が `func` の場合だけ有効です。メソッドに型引数を付けることはできません。

`type` の先頭にある識別子と任意の型引数については、次の構造も適用します。

```ebnf
constructed_type = identifier [ type_argument_list ] ;
```

- 型パラメータと型引数は、山括弧 `<` と `>` の中に、カンマで区切って複数指定できます。
- 型パラメータリストと型引数リストの空指定はできません。
- 型引数には、プリミティブ型、構造体、列挙、クラス、インタフェース、配列、関数ポインタ型、ほかのジェネリック型の束縛済み型を指定できます。
- 型引数には、宣言の型パラメータを含められます。したがって、入れ子のジェネリック型や `T` 自身を使った再帰的なデータ構造を宣言できます。

```y
public class Pair<KeyType, ValueType> {
    public prop key: KeyType;
    public prop value: ValueType;

    public Pair(key: KeyType, value: ValueType) {
        this.key = key;
        this.value = value;
    }
}

public class Node<Item> {
    public prop value: Item;
    public prop $next: Node<Item>? = null;

    public Node(value: Item) {
        this.value = value;
    }
}
```

## 3. 型パラメータ

### 3.1 識別子

型パラメータ名は、`abstract.md` の「2.3 識別子」と同じ文法に従います。

```y
class Cache<Key, CacheValue> { }
class Wrapper<_Value1> { }
```

型パラメータ名に、次の名前は使えません。

- キーワード
- `identifier` の規則に合わない文字列
- 同じ型パラメータリスト内ですでに宣言した名前

型パラメータ名の大文字・小文字は区別します。

### 3.2 有効範囲

型パラメータの有効範囲は、宣言された対象の定義全体です。

- クラスの型パラメータは、継承元、実装するインタフェース、コンストラクタ、デストラクタ、プロパティ、メソッド、クラス関数の型と本体で使えます。
- インタフェースの型パラメータは、継承元と、すべてのメンバー宣言で使えます。
- 関数の型パラメータは、引数、戻り値、関数本体で使えます。
- クラスの型パラメータと、そのクラス内の関数が宣言する型パラメータを同時に使えます。

同じ有効範囲にある 2 つの型パラメータの名前が重複すると、コンパイルエラーです。クラスの `T` と、そのクラスの関数の `T` は同じ有効範囲を持つため、関数側で `T` を再宣言できません。

型パラメータを使える場所に、型引数を指定せずにジェネリック型の名前だけを書いた場合はコンパイルエラーです。

```y
public class Container<T> {
    public func map<U>(value: T): U {
        // T はクラスの型パラメータ、U は関数の型パラメータ
    }
}

public class Invalid<T> {
    public func duplicate<T>(value: T) { }  // エラー：T はクラスですでに宣言済み
}
```

### 3.3 名前の解決

型パラメータは、同じ名前の通常の型より優先して解決されます。

```y
class Item { }

public class Holder<Item> {
    public prop value: Item;  // 外側の class Item ではなく、型パラメータ Item
}
```

宣言された型パラメータがある位置では、その名前をパッケージ修飾しても、型パラメータとしては参照できません。別の型を参照するには、完全修飾名を使います。

## 4. ジェネリック型

### 4.1 使用

ジェネリッククラスとジェネリックインタフェースは、名前の直後に型引数を書いて使用します。

```ebnf
type = generic_type [ "[" "]" ] [ "?" ] ;
```

```y
const pair: Pair<int32, string>;
const $node: Node<string> = new();
const values: array<Pair<int32, string>>;
```

- 型引数の数は、型パラメータの数と一致しなければなりません。
- `Pair<int32>` のような不足、`Pair<int32, string, bool>` のような過剰指定はコンパイルエラーです。
- 型引数の各カンマの前後には、空白、タブ、改行を置けます。
- `Pair<int32, string>` と `Pair<string, int32>` は別の型です。
- 型の所有権、`null` 許容性、配列要素の規則は、型引数を展開した後の型に対して通常どおり適用します。

型引数に `?` を付ける場合、型引数自体の `?` と、外側の構築型の `?` を区別します。

```y
Box<Item?>      // Item? を要素として持つ Box
Box<Item>?      // Box そのものが null になり得る
Box<Item?>?     // 両方
```

### 4.2 型の一致

ジェネリック型は不変です。同じジェネリック宣言でも、対応する型引数がすべて同じでなければ同じ型ではありません。

```y
var a: Pair<int32, string>;
var b: Pair<int64, string>;

a = b;  // エラー
```

型引数どうしに暗黙変換がある場合も、型引数を含む型全体は自動的に変換されません。したがって、次の変換はできません。

```y
Box<Derived> -> Box<Base>           // エラー
Box<int32>   -> Box<int64>          // エラー
IBox<Derived> -> IBox<Base>         // エラー
```

通常の派生クラスから基底クラスへの変換は、型引数まで含めて同じ型を使った場合だけ適用します。

```y
class DerivedBox<T>: Box<T> { }

const $derived: DerivedBox<int32> = new();
const base: Box<int32> = derived;   // OK
```

## 5. ジェネリッククラス

```y
public class ExampleClass<T> {
    internal prop $val: T? = null;

    public method exampleMethod_1(dummy: T) {
    }
}
```

この例で、`val` は `T?` に対応する型の値を所有します。所有権の `$` はプロパティ名の直前に書きます。`prop val: $T` とは書きません。

- 型パラメータは、クラスのすべてのメンバーで型として使えます。
- コンストラクタとデストラクタに型パラメータリストは追加しません。クラスの型パラメータは通常どおり参照できます。
- クラスのメソッドも、クラスの型パラメータを通常どおり参照できます。ただし、メソッド自身の `<型パラメータ>` は宣言できません。
- クラス内の `func` は、クラスの型パラメータに加えて、自身の型パラメータを持てます。
- クラス関数をクラス外から呼ぶ場合、クラスの型引数と関数の型引数を、この順に指定します。

```y
public class Converter<T> {
    public func select<U>(first: T, second: U): U {
        second
    }
}

const result = Converter<int32>.select<string>(10, "selected");
```

クラス関数をジェネリッククラスの内部から呼ぶとき、クラスの型引数は省略できます。

```y
public class Converter<T> {
    public func copy(value: T): T {
        value
    }

    public func makeCopy(value: T): T {
        copy(value)  // クラスの T は現在の束縛済みクラスの T
    }
}
```

継承元クラスや実装インタフェースにも、型引数を指定できます。

```y
public class StringList: List<string> { }
public class TypedList<T>: List<T>, ISequence<T> { }
```

型パラメータそのものを継承元として指定することはできません。

```y
class Derived<T>: T { }  // エラー：T は構築済みクラス型ではない
```

## 6. ジェネリックインタフェース

```y
public interface IExample<T> {
    method example(value: T): T;
    prop value: T;
}
```

- インタフェースの型パラメータは、プロパティとメソッドの引数、戻り値で使えます。
- インタフェースメソッドに独自の型パラメータは宣言できません。
- インタフェースの継承元にも型引数を指定できます。
- クラスがジェネリックインタフェースを実装するときは、すべての型引数を決定しなければなりません。

```y
public interface IIdentity<T> {
    method identity(value: T): T;
}

public class StringIdentity: IIdentity<string> {
    public method identity(value: string): string {
        value
    }
}

public class Identity<T>: IIdentity<T> {
    public method identity(value: T): T {
        value
    }
}
```

`IIdentity<T>` を実装するメンバーの名前、型、アクセス修飾子は、型引数を具体化した状態のインタフェース宣言と一致しなければなりません。

## 7. ジェネリック関数

### 7.1 宣言

関数名の直後に型パラメータリストを書きます。戻り値の所有権を表す `$` と、ジェネリクスの順序は次のとおりです。

```y
public func identity<T>(value: T): T {
    value
}

public func $makeBox<T>(value: T): ExampleClass<T> {
    var $result: ExampleClass<T> = new();
    $result
}
```

型パラメータは、引数、戻り値、本体で使用できます。関数に入出力として現れない型パラメータも宣言できます。

### 7.2 呼び出し

ジェネリック関数を呼び出すときは、関数名の直後に型引数リストを書きます。

```y
identity<int32>(10);
identity<Pair<int32, string>>(pair);
```

- 型引数は引数式から推論しません。すべて明示的に指定します。
- 関数の型引数の数が不足または過剰な場合はコンパイルエラーです。
- 型引数リストの指定前後で、関数のオーバーロードは行いません。既存の仕様どおり、同じパッケージ内の同名関数は 1 つだけです。
- 型引数を具体化した後の引数型に対して、通常の暗黙変換と所有権の規則を適用します。

クラス関数を外部から呼ぶ例です。

```y
public class ExampleClass2 {
    public func exampleFunc<T>(dummy: T) {
        const $x: ExampleClass<T> = new();
        x.exampleMethod_1(dummy);
    }
}

public func run() {
    const $my: MyClass = new();
    ExampleClass2.exampleFunc<MyClass>(my);
}
```

所有権を返すジェネリック関数を呼ぶときの `$` は、関数名またはメンバー名の直前に置きます。

```y
var $box = ExampleClass2.$makeBox<MyClass>(my);
```

型引数は `$` の後ろ、丸括弧の前に書きます。

### 7.3 ジェネリック関数の参照

`addressof` の対象にするジェネリック関数は、使用前に型引数を指定して束縛済み関数にしなければなりません。

```y
internal IntIdentity: func(int32): int32;

public func register() {
    const fn: IntIdentity = addressof(identity<int32>);
    fn(10);
}
```

型引数を指定していないジェネリック関数のアドレスは取得できません。

## 8. 型パラメータに対する操作

型パラメータは制約を持たず、具体化した型引数に応じて型検査されます。

- 同じ型パラメータから同じ型パラメータへの代入、引数への受け渡し、戻り値としての返却は常に可能です。
- 型パラメータの値に対して演算子やメンバーを使う場合、その演算またはメンバーを型引数がすべて提供しなければなりません。提供しない束縛済み関数または束縛済み型を使用した箇所はコンパイルエラーです。
- 型パラメータ自体に制約を書く構文は導入しません。
- 共変・反変の指定は導入しません。すべてのジェネリック型は不変です。

```y
public func pass<T>(value: T): T {
    value  // OK
}

public func increment<T>(value: T): T {
    value + 1  // int32 と束縛した場合だけ使用可能
}

increment<int32>(1);   // OK
increment<string>("x"); // エラー：string に + 数値の演算がない
```

型引数が妥当でない宣言の使用箇所がない場合は、その束縛済み宣言を検査しません。ただし、宣言時点で文法や型パラメータの参照関係に誤りがある場合は、使用の有無にかかわらずエラーです。

## 9. 所有権

既存の所有権規則を、型パラメータを型引数で置き換えた後の型へ適用します。

- `$` は型の一部ではなく、変数・引数・プロパティ名・関数名などの直前に置きます。
- 配列要素の所有権を表す `array<$T>` は、既存の配列型構文どおり `$` を要素型の直前に置きます。
- `T` を所有者に使う `var $value: T`、`prop $value: T`、`$` 付き引数、`$` 付き戻り値は、実際の型引数がクラス、インタフェース、文字列など所有できる型の場合だけ有効です。
- 値型を型引数にした場合、所有者として使われた箇所はコンパイルエラーです。
- ジェネリッククラスのオブジェクト生成は、通常の `new()` と同じく受け取り先の束縛済み型から生成するクラスを決定します。

```y
public class Holder<T> {
    internal prop $value: T;

    public Holder($value: T) {
        this.value = $value;
    }
}

const $text: string = new("text");
const $strings: Holder<string> = new($text);  // OK
const $numbers: Holder<int32> = new(10);       // エラー：int32 は所有できない
```

所有権の移動、破棄、`null`、アクセサ付きプロパティへの制約は、`class.md` と `string.md` の既存規則を変更しません。

## 10. 具体化

同じ宣言に同じ型引数を指定した型または関数は、同じ具体化です。

```y
ExampleClass<int32> == ExampleClass<int32>  // 同じ具体化
ExampleClass<int32> != ExampleClass<uint32> // 異なる具体化
```

ジェネリック型は、参照元の DLL に型パラメータと型引数の構成を保持した状態で記録されます。異なる型引数からは、別の型として参照できなければなりません。DLL の実装形式や ABI の詳細は、別の実装仕様で決定します。

## 11. コンパイルエラー

少なくとも次の場合はコンパイルエラーです。

- 型パラメータの識別子が不正、重複、またはキーワードである。
- ジェネリクスを宣言できない対象に型パラメータリストを書いた。
- ジェネリック型またはジェネリック関数の型引数を省略した。
- 型引数の数が型パラメータの数と一致しない。
- 型引数として構文上の型を書けていない。
- 型引数の代入後に、引数、戻り値、メンバー、演算子、継承、所有権、`null` の規則を満たさない。
- 型パラメータそのものをクラスの継承元として指定した。
- 型引数を指定していないジェネリック関数を `addressof` の対象にした。
- クラスと関数の型パラメータ名が同じ有効範囲で重複した。

エラーコードと、エラーを診断する処理段階は、`errors.md` に追加します。

## 12. 総合例

```y
public class ExampleClass<T> {
    internal prop $val: T? = null;

    public method exampleMethod_1(dummy: T) {
    }
}

public class ExampleClass2 {
    public func exampleFunc<T>(dummy: T) {
        const $x: ExampleClass<T> = new();
        x.exampleMethod_1(dummy);
    }
}

public func example() {
    const $my: MyClass = new();
    ExampleClass2.exampleFunc<MyClass>(my);
}
```

## 13. この案で導入しない機能

初回のジェネリクスでは、次の機能を導入しません。

- 型引数の推論
- 型パラメータの制約
- 既定の型引数
- 型引数の共変・反変
- メソッド、構造体、列挙、外部関数のジェネリクス化
- 部分適用されたジェネリック型
- ジェネリック関数を束縛しない関数ポインタ
