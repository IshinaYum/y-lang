# DLL の参照（`-r`）

> 状態：実装済み。利用者から見た動作の仕様は、[commandline.md](../specs/commandline.md) の「3.4」と [abstract.md](../specs/abstract.md) の「4.4」です。

## 1. 目的と範囲

- `-r` で指定した y-lang の DLL から、`public` な関数を呼び出せるようにします。
- DLL に埋め込む情報の形式は [meta-data.md](meta-data.md)、`yca` との約束の全般は [yca-api.md](yca-api.md)、リンクは [code-generation.md](code-generation.md) を参照してください。
- 対象は、クラスの外に書く関数と、構造体・列挙・クラスです。構造体と列挙に固有のことは、[struct-enum.md](struct-enum.md) の「7」に書きます。クラスに固有のことは、[class.md](class.md) の「7」に書きます。

## 2. 利用者から見た動作

```y
// math.y：yc --target=dll -o math.dll math.y
package example.math;
public func add(a: int32, b: int32): int32 { a + b }
```

```y
// main.y：yc -r math.dll -o app.exe main.y
package app;
using example.math;
public func entrypoint(): int32 { add(1, 2) }
```

### 2.1 名前の規則

参照した DLL の `public` な関数は、同じパッケージ名のソースに書かれた関数と同じように使えます。同じパッケージなら修飾せずに、違うパッケージなら `using` か完全修飾名で使います。

| 場合 | 扱い |
|------|------|
| 自分のソースと DLL の `public` に、同じパッケージの同じ名前の関数がある | エラー `0x00030005`。位置は自分のソースの定義 |
| 2 つの DLL の `public` に、同じパッケージの同じ名前の関数がある | 使った場所でエラー `0x00030008`。使わなければエラーにしない |
| DLL の `internal` な関数を使った | エラー `0x00030009` |
| 自分のソースと DLL の `internal` に、同じパッケージの同じ名前の関数がある | 自分の関数を使う。エラーにしない |
| DLL に `entrypoint` がある | 無いものとして扱う。EXE の `entrypoint` にはならず、呼び出せない |

- 1 行目をエラーにする理由：[abstract.md](../specs/abstract.md) の「4.1」の、同じパッケージの重複の規則に合わせる。完全修飾名でも区別できない。
- 2 行目を使ったときだけエラーにする理由：どちらも他人の DLL の場合、利用者には直せない。
- `-r` の順序で意味は変わりません。
- `import` で宣言した外部関数はメタデータに記録しないので、参照する側からは使えません。必要な場合は、参照する側でも `import` を書きます。

### 2.2 DLL の指定

- 相対パスは、カレントディレクトリから探します。`PATH` などは検索しません。
- 同じファイルを 2 回以上指定した場合は、1 回だけ処理します。同じかどうかは、ソースファイルと同じ方法で判定します。
- `--check` を指定した場合も読み込みます。名前と型の検査に必要なためです。
- 参照した DLL が、さらに別の DLL を参照していても、自動では読み込みません。その DLL の関数を直接使う場合だけ、`-r` で指定します。

次の誤りは `yc: error: ` の形式で表示します。

| 誤り | 終了コード |
|------|:--:|
| x64 の DLL ではない（EXE、32 ビットの DLL、DLL 以外のファイル） | `2` |
| y-lang のメタデータが無い | `2` |
| フォルダだけが違う、同じファイル名の DLL を指定した | `2` |
| ファイル名に ASCII 以外の文字がある、または拡張子が無い | `2` |
| 出力ファイルや PDB が、参照する DLL と同じファイルである | `2` |
| 出力ファイルの名前が、参照する DLL のファイル名と同じである（フォルダが違う場合を含む） | `2` |
| 参照する DLL の間で、ABI ID が合わない（「2.3」参照） | `2` |
| ファイルが無い、または読めない | `3` |
| メタデータが壊れている、または `yc` が対応していないバージョンである | `3` |

- 3 行目と 6 行目：EXE にはファイル名だけを記録するので、Windows が別の DLL を読み込む。
- 4 行目：EXE に記録した名前では、Windows が DLL を見つけられない（「6」参照）。
- 大文字と小文字は区別しません。
- 出力に関する検査は、`--check` の場合は行いません。

### 2.3 ABI ID の照合

`-r` で指定した DLL のメタデータ（[meta-data.md](meta-data.md) の「4.8」）を比べ、一緒に使えない組み合わせをエラーにします。次の例では、`mid.dll` と `other.dll` が `y-std.dll` を使っています。

| 場合 | 結果 |
|------|------|
| `mid.dll` を作ったときと、`-r` で指定した `y-std.dll` の ABI ID が違う | エラー |
| `mid.dll` には `y-std.dll` の ABI ID の記録があるが、`-r` で指定した `y-std.dll` には ABI ID がない | エラー |
| `mid.dll` と `other.dll` を作ったときの、`y-std.dll` の ABI ID が違う。`y-std.dll` を `-r` で指定しない場合も同じ | エラー |
| `mid.dll` に、`y-std.dll` の ABI ID の記録がない | 照合しない |
| `mid.dll` だけを指定し、`y-std.dll` を指定しない | 照合しない。実行時には照合する |

```
yc: error: 参照する DLL の ABI ID が合いません。'y-std.dll' の ABI ID は bbbbbbbb-… ですが、'mid.dll' は ABI ID が aaaaaaaa-… の 'y-std.dll' を使って作られています
```

- DLL の指定の順序によらず、エラーになるかどうかは同じです。ファイル名の大文字と小文字は区別しません。
- `--check` の場合と、DLL の定義を使わない場合も検査します。メタデータが壊れている場合と同じ扱いです。
- 終了コードを `2` にする理由：どの DLL も正しく読めていて、`-r` の組み合わせに誤りがある。壊れている場合の `3` とは、直し方も違う。
- 不採用：`0x0003…` のコンパイルエラーにする方法。誤りのあるソースの位置がなく、ソースを直しても解決しない。
- 不採用：警告にする方法。両方の DLL を使うと起動できない組み合わせを、作れてしまう。

### 2.3 実行時

- 参照した DLL は、EXE と同じフォルダに置いて配布します。`yc` はコピーしません（`y-std.dll` を除く。[library.md](library.md) の「7.5」参照）。
- EXE に記録するのは、`-r` で指定した DLL のファイル名です。作成した後に DLL の名前を変えた場合は、変えた後の名前で参照します。
- 1 つも関数を使わなかった DLL は、EXE に記録しません。実行時にも不要です。
- DLL の関数の本体だけを変えた場合、EXE の作り直しは不要です。
- 引数や戻り値の型を変えた場合は、EXE も作り直します。作り直さずに実行すると、Windows は違いを検出できず、誤動作します。

## 3. 処理の流れ

```
-r の DLL
  | 1. yc  : DLL かどうかを調べ、YLANG_METADATA を取り出す
  v
メタデータのバイト列
  | 2. yca : 検証し、宣言のノードを作る（addReference）
  v
参照の宣言 + ソース
  | 3. yca : 名前解決と型検査（analyze）
  | 4. yc  : 呼び出しの生成、インポートライブラリの作成、リンク
  v
EXE / DLL
```

### 3.1 メタデータの取り出し（`yc`）

- 新しいファイル `reference_files` で行います。
- 絶対パスを `LoadLibraryExW` に渡し、`LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE` で開きます。DLL の初期化コードは実行されません。
- PE ヘッダーの `Machine` と `IMAGE_FILE_DLL` で、x64 の DLL かどうかを調べます。
- リソースの内容をコピーしたら、すぐに DLL を閉じます。
- ファイルが途中で切れている場合は、Windows の関数が失敗するか、取り出した内容の検証で見つかります。

### 3.2 メタデータの検証（`yca`）

検証は `yca` で行います。

- 理由：外から受け取ったバイト列は、使う側が検証する必要がある。`yc` でも検証すると、同じ処理が 2 か所に必要になる。
- 理由：言語サーバー `yls` も、同じ処理を使える。
- 不採用：`yc` で読み取り、関数の一覧を構造体で `yca` に渡す方法。宣言の形式が、メタデータと公開 API の 2 種類になり、クラスを追加するときに両方の変更が必要になる。

[meta-data.md](meta-data.md) の「4.3」に加えて、次のように扱います。

- 名前が識別子の規則に合わない場合と、型名が、既知のプリミティブ型でも、記録された構造体・列挙・クラスでもない場合は、壊れているとみなします。`int` などのエイリアスも認めません。
- 名前がキーワードかどうかは調べません。後からキーワードが増えても、古い DLL の他の関数を使えるようにするためです。
- 知っている種類のレコードの `flags` と、ヘッダーの `reserved` が 0 でない場合は、壊れているとみなします。
- マイナーバージョンが 0 の場合は、未知の種類のレコードと、レコードの末尾の余分なデータも、壊れているとみなします。
- 関数のレコードは、それより前にあるパッケージのレコードだけを指せます。
- プリミティブ型を追加するときは、メジャーバージョンを上げます。古い `yc` は、知らない型の関数を呼び出せないためです。

### 3.3 ABI ID の照合（`yca`）

- 照合は、`addReference` の中で、追加済みの DLL と比べて行います。`yls` でも同じ検査を使えます。
- エラーの文は、`yc` と `yls` が共有する `describeAbiConflict`（`reference_files.cpp`）で作ります。
- `yc` は、`getReferenceRoot` が返すノードの `getDetail` から ABI ID を読み、照合用のインポート（[library.md](library.md) の「7.1」）を作ります。

公開 API には、次のものを末尾に追加します。`YCA_API_VERSION` は変えません。

```cpp
// Status に追加
AbiMismatch = 9,          // 参照する DLL の間で、ABI ID が合わない

/// ABI ID が合わない DLL の組。文字列は NUL で終わり、次に addReference を呼ぶか IAnalyzer を解放するまで有効。
struct AbiConflict {
	const char* library;     // ABI ID が合わない DLL のファイル名（例：y-std.dll）
	const char* firstUser;   // 先に追加した側の DLL のファイル名。library 自身の場合もある
	const char* firstId;     // 先に追加した側の ABI ID。無い場合は空文字列
	const char* secondUser;  // 追加できなかった側の DLL のファイル名。library 自身の場合もある
	const char* secondId;    // 追加できなかった側の ABI ID。無い場合は空文字列
};

// エクスポートする関数を追加
/// 直前の addReference が AbiMismatch を返した場合に、その内容を取得する。それ以外の場合は InvalidState。
extern "C" YCA_API yca::Status ycaGetAbiConflict(const yca::IAnalyzer* analyzer, yca::AbiConflict* conflict) noexcept;
```

- 不採用：`IAnalyzer` の末尾に仮想関数を追加する方法。`IEditableAnalyzer` が `IAnalyzer` を継承しているので、`IEditableAnalyzer` の仮想関数の位置が変わり、互換性が失われる。
- `NodeKind::Reference` の `getDetail` は、DLL の ABI ID を小文字の UUID で返します。無い場合は空です。
- `AbiMismatch` を返した DLL は追加しません。ほかの失敗と同じく、`IAnalyzer` は使い続けられます。
- `yls` は、`AbiMismatch` の場合に、`yc` と同じ内容を設定エラーとして表示します。

## 4. `yca` の公開 API

すべて末尾への追加なので、ABI の互換性を保てます。`YCA_API_VERSION` は変えません。

```cpp
// Status に追加
InvalidMetadata = 7,      // メタデータが壊れている
UnsupportedMetadata = 8,  // 対応していないバージョンのメタデータ

// IAnalyzer の末尾に追加
/// 参照する DLL を追加する。name は DLL のファイル名。文字列とバイト列は yca がコピーする。
virtual Status addReference(const char* name, uint32_t nameLength, const void* metadata, uint32_t metadataLength) noexcept = 0;

// IResult の末尾に追加
/// 参照する DLL の宣言の根を取得する。referenceIndex は addReference が成功した順（0 から）。
virtual Status getReferenceRoot(uint32_t referenceIndex, const INode** root) const noexcept = 0;

// NodeKind に追加
Reference = 35,           // DLL のファイル名 [ReferencePackage...]
ReferencePackage = 36,    // パッケージ名 [ReferenceFunction・ReferenceStruct・ReferenceEnum・ReferenceClass...]
ReferenceFunction = 37,   // 関数名 [ParameterList, 戻り値の型?]
```

- `addReference` は `analyze` の前に呼びます。`addSource` との順序は問いません。
- 検証は `addReference` の中で行います。どの DLL に問題があるかが、呼び出し側にすぐ分かるためです。
- 失敗した DLL は追加されません。`IAnalyzer` は、そのまま使い続けられます。
- `getReferenceRoot` は、`getRoot` と同じく、意味解析まで終わっていない場合に `InvalidState` を返します。
- ノードに含めるのは、`public` な定義だけです（`entrypoint` を除く）。`internal` な定義は、`0x00030009` を出すために `yca` の中だけで使います。
- DLL を参照する関数の呼び出しでは、`INode::getDeclaration` が `ReferenceFunction` を返します。
- 参照のノードには対応するソースが無いので、`getLocation` は行・列とも 0 です。
- 不採用：`Function` の種類を使い、本体を `nullptr` にする方法。「既存の種類の子ノードの意味は変えない」という約束に反する。

### 4.1 名前解決

- 関数の表は、`(パッケージ名, 関数名)` ごとに、自分のソースの定義と、DLL ごとの `public` な定義を持ちます。
- 自分のソースの宣言を集めた後で、DLL の定義との重複を調べます。
- 修飾の無い名前は、見えるパッケージすべての定義を候補にします。候補が 2 つ以上あれば `0x00030008` です。完全修飾名でも、2 つの DLL に定義があれば `0x00030008` です。
- 候補が無い場合だけ `internal` な定義を探し、あれば `0x00030009`、無ければ今までどおり `0x00030007` などを報告します。
- 参照した関数の戻り値には、`string8`・`string16`・`string32` も使えます。y-lang の文字列は長さを持つので、外部関数の制限（`0x0003002d`）は当てはまりません。

## 5. コード生成とリンク

外部関数の仕組みをそのまま使います。

| 項目 | 内容 |
|------|------|
| シンボル名 | `$import.` + DLL 名 + `!` + パッケージ名 + `.` + 関数名（例：`$import.math.dll!example.math.add`） |
| 呼び出し | `__imp_` の変数からアドレスを読み、間接的に呼び出す |
| 呼び出し規約、引数と戻り値の型 | y-lang の関数と同じ（[code-generation.md](code-generation.md) の「5」参照） |
| インポートライブラリ | DLL ごとに `yc` が作る。`-r` に `.lib` は不要 |

- `Program` が `getReferenceRoot` の木から、関数のシンボル名とインポートの一覧を作ります。
- 自分のソースのシンボルとは名前が違うので、衝突しません。
- インポートライブラリには DLL のすべての `public` な関数と、`public` なクラスの外から見えるメンバーを入れます。値を保持する静的プロパティは、変数として入れます。EXE に記録されるのは、使ったものだけです。
- 同じ DLL を `-r` と `import` の両方で指定した場合は、1 つにまとめます。
- 差分コンパイルに、追加の処理は不要です。DLL の関数の型が変わると、呼び出すソースの IR が変わり、そのソースだけが作り直されます。
- 出力する DLL のメタデータには、宣言の中で参照した DLL の構造体・列挙・クラスを使っている場合だけ、その型と DLL のファイル名を記録します。参照する側は、型を持つ DLL も `-r` で指定します。
- `-g` では、参照した関数の情報を PDB に入れません。DLL の中の行は、DLL の PDB から分かります。

## 6. 試作で確かめたこと

2026-12-28 に、今の `yc`（Release 版）で確認しました。DLL の関数は、`import` と `as "a.b.sum"` の形で呼び出しました。

| 確認したこと | 結果 |
|--------------|------|
| `int8`・`double`・`string16`・`bool`・`int32`・`uint16` の 6 個の引数を持つ関数の呼び出し | `-O0`・`-O2` とも正しい値 |
| 空白と複数の `.` を含み、拡張子が `.dll` でない名前（`my lib.v1.ylib`） | 動いた |
| 日本語の名前（`計算.dll`） | コンパイルはできるが、起動できない |
| 拡張子の無い名前（`noext`） | コンパイルはできるが、起動できない |
| 使わない関数の DLL が無い状態での実行 | 動いた |
| 同じファイル名の DLL を参照する DLL（`out\lib.dll` から `lib.dll`） | コンパイルはできるが、読み込めない |
| 「3.1」の方法による判定 | x64 と 32 ビット、DLL と EXE、メタデータの有無を区別できた |

試作では確かめられなかった、`string16` などを返す関数の呼び出しは、実装後のテストで確認しています。

## 7. テスト方針

- `yca_tests`：メタデータのバイト列をテストの中で組み立てます。DLL は不要です。
  - 「2.1」の表のすべての場合。
  - 引数の数と型の検査、暗黙変換、使用箇所のトークンの種類。
  - `getReferenceRoot` の内容と、`getDeclaration` が返すノード。
  - 壊れたメタデータ：正しい内容を途中のすべての位置で切ったもの、「3.2」と [meta-data.md](meta-data.md) の「4.3」の条件ごとの不正な値。
  - マイナーバージョンが新しい場合に、未知のレコードを読み飛ばすこと。
  - 「2.3」の表のすべての場合。DLL を追加する順序を逆にした場合も含む。
- `yc_tests`：DLL と EXE を作って実行します。`-O0` と `-O2` の両方で行います。
  - すべてのプリミティブ型の引数と戻り値。文字列の戻り値の比較を含む。
  - DLL を参照する DLL を、EXE から使う場合。
  - `--int-type`・`--char-type`・`--string-type` が DLL と EXE で違う場合。
  - 「2.2」の表のすべての誤りと、前回の出力が残ること。
  - DLL の関数の型を変えた場合に、呼び出すソースだけが作り直されること。
  - 使わなかった DLL が EXE に記録されないこと。

## 8. 実装の順序

次の順に実装しました。

1. `yca`：メタデータの検証と `addReference`。
2. `yca`：名前解決、`0x00030009`、`getReferenceRoot`。
3. `yc`：`-r`、メタデータの取り出し、コード生成とリンク。
4. 仕様と、他の設計書の更新。

## 9. この設計で決めないこと

- DLL の型の変更を、実行時に検出する方法。エクスポート名に型を含めれば検出できるが、オーバーロードの名前の付け方とあわせて決める。
- `import` で宣言した外部関数を、DLL の外に公開する方法。
