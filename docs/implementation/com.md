# COM インタフェースの実装

## 1. 目的と範囲

- `com interface` と `com` の組み込み操作の実装方法を説明します。仕様は [docs/specs/com.md](../specs/com.md) を参照してください。
- メタデータの形式は [meta-data.md](meta-data.md) の「4.6」、宣言を生成するツールは [com-interface-generator.md](com-interface-generator.md) に書きます。

## 2. 解析（`yca`）

### 2.1 構文木

| ノード | 名前 | 子ノード | 備考 |
|--------|------|----------|------|
| `ComInterface` | 型の名前 | `[nullptr, InterfaceMethod...]` | `INode::getDetail` は、小文字にした IID |
| `ReferenceComInterface` | 型の名前 | `[nullptr, ReferenceMethod...]` | 参照する DLL のもの。`getDetail` は同じ |
| `ComOperation` | `adopt` などの操作名 | `[型引数?, 引数...]` | `com.pointer` では、型引数が `nullptr` |

- 型は `ValueType::ComInterface` で、`INode::getTypeDeclaration` が宣言を返します。通常の `Interface` とは別の値にしたのは、値の配置と破棄の方法が違い、混ぜると誤ったコードになるためです。
- 最初の子ノードを `nullptr` にするのは、メンバーが 1 番から始まるクラス・インタフェースと揃えるためです。

### 2.2 文脈によるキーワード

- `com` と `iid` は、字句解析では識別子です。構文解析が `com interface` の並びを見て、キーワードに分類し直します。
- `com.操作名<型>(` の形は、括弧の対応まで先読みして組み込み操作と判断します。この並びを比較の連続として読んでも、`bool` の大小比較になって型が合わないので、正しいソースの意味は変わりません。
- 型引数のない `com.pointer(` は、構文解析では普通の呼び出しです。意味解析で、`com` という名前の変数やクラスなどが無い場合だけ `ComOperation` に変えます。

### 2.3 検査

- 所有権と `null` の検査は、クラスや通常のインタフェースと同じ処理を使います。`com.adopt` と `com.addRef` の結果は、`new` と同じく、`$` を付けずに所有者で受け取ります。
- 引数と戻り値の型は、構造体のフィールドをたどって調べます。メタデータの読み取りでも同じ処理を使います。

## 3. コード生成（`yc`）

### 3.1 メソッドの呼び出し

```
%vtable = load ptr, ptr %this
%method = load ptr, ptr (%vtable + 8 * (3 + 宣言した順の番号))
call %method(%this, [構造体の戻り値の領域], 引数...)
```

- 構造体の戻り値は、サイズに関係なく `sret` にします。`Signature::isCom` で区別します。C++ のメンバー関数の規則に合わせるためで、`import` の関数や y-lang の関数の規則（[struct-enum.md](struct-enum.md) の「6」）とは違います。
- COM メソッドからは、y-lang の例外が伝わらないものとして呼び出します。`import` の関数と同じ扱いです。

### 3.2 組み込み操作

| 操作 | 生成するもの |
|------|--------------|
| `adopt`・`borrow`・`pointer` | 整数とポインタの変換だけ |
| `iid` | 16 バイトの読み取り専用データのアドレス |
| `addRef` | スロット 1 を呼び、元のポインタを値にする |
| `query` | 出力先に 0 を書いてから、スロット 0 を呼ぶ |

- `query` が先に 0 を書くのは、失敗したときに出力先を書き換えない COM オブジェクトでも、前の値を所有者にしてしまう誤りを防ぐためです。

### 3.3 COM 参照の解放

- 所有者の破棄は、クラスと同じ場所で行います。型が `ComInterface` の場合に、`$yc.destroy` ではなく `$yc.releaseCom` を呼びます。
- `$yc.releaseCom` は、ポインタが 0 でなければスロット 2 を呼びます。メモリは解放しません。
- 例外で有効範囲を抜ける場合にも解放するので、`com interface` を宣言したプログラムは、例外処理用の関数を含みます。

## 4. テスト方針

- `yc_tests` に、C++ の `IUnknown` から派生した本物の COM オブジェクトを置き、y-lang の DLL から呼び出します。C++ コンパイラが作る vtable と呼び出し規約を、そのまま検証の基準にするためです。
- オブジェクトは、残っている COM 参照の数を記録します。有効範囲の終わり、置き換え、移動、式の途中の値、例外、`finally`、プロパティのそれぞれで、解放の漏れと重複がないことを確かめます。
