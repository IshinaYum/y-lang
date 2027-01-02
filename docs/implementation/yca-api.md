# yca の公開 API

> API は実装途中。「（案）」と付いた節は未決定です。名前や引数は実装時に変わることがあります。

## 1. 目的と範囲

- `yca.dll` が公開する API の形と、呼び出し側との約束（所有権、文字コード、互換性）を決めます。
- 全体の中での `yca` の役割は [overview.md](overview.md) を参照してください。
- 個々の関数の細かい説明は、公開ヘッダーのドキュメントコメントに書きます。

利用者は次のとおりです。

- `yc`
- `yca_tests`
- 言語サーバー `yls`（予定。VSCode 拡張機能から使う。「2.4」参照）

## 2. API の形

- 公開する関数は `extern "C"` の生成関数だけにします。
- それ以外の機能は、純粋仮想関数だけを持つクラス（インターフェース）を通して使います。
- 公開ヘッダーは `src/yca/yca.h` の 1 つにします。

```cpp
#ifdef YCA_EXPORTS
#define YCA_API __declspec(dllexport)
#else
#define YCA_API __declspec(dllimport)
#endif
```

`YCA_EXPORTS` は `yca.vcxproj` で定義済みです。

### 2.1 使い方の例

```cpp
yca::IAnalyzer* analyzer = nullptr;
if (ycaCreateAnalyzer(YCA_API_VERSION, &options, &analyzer) != yca::Status::Ok) {
    // 内部エラーとして扱う
}

// ソースファイルを追加する（name は診断の表示に使う）
analyzer->addSource(name, nameLength, text, textLength);

// 解析する。解析結果は analyzer が所有する
const yca::IResult* result = nullptr;
yca::Status status = analyzer->analyze(&result);

// result から診断と構文木を取り出す

analyzer->release();   // result もここで無効になる
```

### 2.2 主な要素

| 要素 | 役割 |
|------|------|
| `ycaCreateAnalyzer` | `IAnalyzer` を作る |
| `IAnalyzer` | 1 つのコンパイル単位の解析。ソースと参照する DLL の追加、解析の実行 |
| `IResult` | 解析結果。診断の一覧、構文木、トークンの一覧 |
| `Token` | トークン 1 件。種類、修飾、位置（「2.4」参照） |
| `Options` | `--int-type`、`--char-type`、`--string-type`、`--string-newline` に当たる指定と、エディター向けの指定（「2.5」参照） |
| `Diagnostic` | 診断 1 件。コード、種類（エラー／警告）、位置、メッセージ |
| `Status` | 呼び出しが成功したかどうか |

### 2.3 構文木の受け渡し

- `yc` はコード生成で、型の付いた構文木を読みます。
- 構文木は、読み取り専用のインターフェースとして公開します。`yca` 内部のクラスは公開しません。

すべての種類のノードを 1 つのインターフェース `INode` で読みます。

```cpp
class INode {
public:
    virtual NodeKind getKind() const noexcept = 0;
    virtual ValueType getType() const noexcept = 0;            // 式の型
    virtual ValueType getConvertedType() const noexcept = 0;   // 暗黙変換した後の型
    virtual Location getLocation() const noexcept = 0;         // 行と列
    virtual Access getAccess() const noexcept = 0;
    virtual bool isConstant() const noexcept = 0;
    virtual const char* getText(uint32_t* length) const noexcept = 0;
    virtual const char* getDetail(uint32_t* length) const noexcept = 0;
    virtual uint64_t getIntegerValue() const noexcept = 0;     // 整数リテラルの値
    virtual double getFloatValue() const noexcept = 0;         // 浮動小数リテラルの値
    virtual const INode* getDeclaration() const noexcept = 0;  // 名前が指す宣言
    virtual uint32_t getChildCount() const noexcept = 0;
    virtual const INode* getChild(uint32_t index) const noexcept = 0;  // 省略された場合は nullptr
    virtual Location getEndLocation() const noexcept = 0;      // Block の閉じかっこの位置
    virtual const INode* getTypeDeclaration() const noexcept = 0;  // 型が構造体・列挙・クラスの場合の、その宣言
    virtual uint32_t getFlags() const noexcept = 0;            // $・static・readonly など（NodeFlag の組み合わせ）
    virtual const INode* getConvertedTypeDeclaration() const noexcept = 0;  // 暗黙変換した後の型の宣言
protected:
    ~INode() = default;
};

// IResult のメンバー
virtual Status getRoot(uint32_t sourceIndex, const INode** root) const noexcept = 0;
virtual Status getReferenceRoot(uint32_t referenceIndex, const INode** root) const noexcept = 0;  // 参照する DLL の宣言
virtual uint32_t getLibraryCount() const noexcept = 0;  // 標準ライブラリのソースの数
virtual Status getLibraryRoot(uint32_t libraryIndex, const INode** root) const noexcept = 0;  // 標準ライブラリの構文木
```

- `NodeKind`・`ValueType`・`Access` の値は変えません。`NodeKind` ごとの子ノードの意味は、列挙型のコメントに書きます。
- 意味解析まで終わっていない場合、`getRoot` は `InvalidState` を返します。
- 理由：内部の `Node` と同じ形なので、変換が要らない。構文を追加しても仮想関数が増えず、ABI を保ちやすい。
- 不採用：ノードの種類ごとにインターフェースを作る方法。誤った子ノードの参照をコンパイル時に防げるが、約 35 個のインターフェースの互換性を保つことになる。

### 2.4 トークンの取得（エディター向け）

VSCode のシンタックスハイライトなどで使うため、ソースごとのトークンの一覧を取得できるようにします。

```
VSCode 拡張機能  <-- LSP -->  yls.exe（言語サーバー）  --->  yca.dll
```

- 拡張機能から `yca.dll` を直接呼ばず、言語サーバーを間に置きます。言語サーバーは、トークンを LSP のセマンティックトークンに変換します。
- 保存前の内容も、`addSource` に文字列で渡して解析できます。

```cpp
struct Token {
    uint32_t  offset;      // ソースの先頭からの位置（UTF-8 のバイト数）
    uint32_t  length;      // 長さ（UTF-8 のバイト数）
    TokenKind kind;        // 種類（uint32_t の列挙型）
    uint32_t  modifiers;   // 修飾（TokenModifier のビットの組み合わせ）
};

// IResult のメンバー。sourceIndex は addSource を呼んだ順（0 から）
virtual Status getTokens(uint32_t sourceIndex, const Token** tokens, uint32_t* count) const = 0;
```

#### 種類

| `TokenKind` | 対象 | LSP の種類 | 決まる段階 |
|-------------|------|------------|------------|
| `Unknown` | 字句エラーの部分 | （送らない） | 字句解析 |
| `Comment` | コメント | `comment` | 字句解析 |
| `Keyword` | キーワード（`true`・`false`・`null` を含む） | `keyword` | 字句解析 |
| `PrimitiveType` | `int32`・`string` など、キーワードのうち型を表すもの | `type` | 字句解析 |
| `Number` | 整数・浮動小数リテラル | `number` | 字句解析 |
| `String` | 文字列リテラル、文字リテラル | `string` | 字句解析 |
| `Operator` | 演算子 | `operator` | 字句解析 |
| `Punctuation` | かっこ・`;`・`:` などの記号 | （送らない） | 字句解析 |
| `Identifier` | 分類が決まらなかった識別子 | （送らない） | 字句解析 |
| `Package` | パッケージ名 | `namespace` | 構文解析・意味解析 |
| `Class`、`Struct`、`Interface`、`Enum` | 型の名前 | `class`、`struct`、`interface`、`enum` | 構文解析・意味解析 |
| `Function`、`Method` | 関数、メソッドの名前 | `function`、`method` | 構文解析・意味解析 |
| `Property` | プロパティ、構造体のフィールドの名前 | `property` | 構文解析・意味解析 |
| `EnumMember` | 列挙のメンバーの名前 | `enumMember` | 構文解析・意味解析 |
| `Variable`、`Parameter` | 変数、引数の名前 | `variable`、`parameter` | 構文解析・意味解析 |

| `TokenModifier` | 対象 | LSP の修飾 |
|-----------------|------|------------|
| `Declaration` | 名前を宣言している場所 | `declaration` |
| `Readonly` | `const` の変数と引数、`readonly` のメンバー | `readonly` |
| `Static` | `static` のメンバー | `static` |

#### 約束

- トークンは位置の順に並び、互いに重なりません。空白と改行は含みません。
- ソースに誤りがあっても、`analyze` が `Ok` を返した場合は、すべてのソースのトークンを取得できます。ただし、UTF-8 として正しくないソースのトークンは 0 件です。
- 宣言の名前の種類は構文解析で、使用箇所の種類は意味解析で決まります。字句エラーや構文エラーがあっても使用箇所を分類するには、「2.5」の指定が必要です。指定しない場合、使用箇所は `Identifier` になります。
- ブロックコメントなど、複数行にまたがるトークンも 1 件として返します。
- `yca` は LSP に依存しません。次の変換は言語サーバーが行います。
  - 位置を、行と UTF-16 単位の列に変換する。
  - 複数行のトークンを、必要に応じて行ごとに分ける。

#### 拡張機能側の前提

- `yca.dll` を使うため、動作環境は Windows x64 だけです。
- 解析が終わるまでの表示と `Identifier` の色分けのために、TextMate 文法も用意します。LSP のトークンは、その上に重ねて表示されます。

### 2.5 エラーがあっても意味解析を続ける指定（エディター向け）

`Options` の `continueOnSyntaxError` で指定します。既定は無効です。`yls` だけが有効にし、`yc` は使いません。

| 字句エラー・構文エラーがある場合 | 無効（既定） | 有効 |
|----------------------------------|--------------|------|
| 意味解析 | 行わない | 正しく解析できた部分について行う |
| 使用箇所のトークンの種類 | `Identifier` | 分類できたものは `Function`・`Variable` など |
| 診断 | 字句エラーと構文エラー | 字句エラーと構文エラー（無効の場合と同じ） |

- 字句エラーも構文エラーも無い場合は、どちらの指定でも結果は同じです。
- 有効にして解析を続けた場合、意味エラーは診断に含めません。誤った構文木から、原因ではないエラーが出るためです。
- 構文解析は、解析できなかった部分を「エラーノード」として構文木に残し、その後ろの解析を続けます。
- 意味解析は、エラーノードの型を「不明」として扱います。不明な型を含む式でも処理を続けます。
- 分類できなかった使用箇所は `Identifier` のままにし、推測で分類しません。
- UTF-8 として正しくないソースが 1 つでもある場合は、有効にしていても意味解析を行いません。

### 2.6 参照する DLL の追加

```cpp
// IAnalyzer のメンバー
virtual Status addReference(const char* name, uint32_t nameLength, const void* metadata, uint32_t metadataLength) noexcept = 0;
```

- DLL のリソースから取り出したメタデータを、`analyze` の前に渡します。`addSource` との順序は問いません。
- メタデータの検証は `yca` が行います。読めない場合は `InvalidMetadata` か `UnsupportedMetadata` を返し、その DLL は追加しません。
- 名前解決の規則と設計の理由は [references.md](references.md) を参照してください。

## 3. 所有権と寿命

| 対象 | 所有者 | 有効な期間 |
|------|--------|------------|
| `IAnalyzer` | 呼び出し側 | `release()` を呼ぶまで |
| `IResult`、構文木、診断、トークン | `IAnalyzer` | `IAnalyzer` の `release()` まで |
| `addSource`・`addReference` に渡した文字列とメタデータ | 呼び出し側 | 呼び出しの間だけでよい（`yca` がコピーする） |
| `yca` が返す文字列 | `IAnalyzer` | `IAnalyzer` の `release()` まで |

- メモリは、確保したモジュールが解放します。呼び出し側は `delete` を使わず、必ず `release()` を呼びます。そのため、インターフェースのデストラクタは公開しません。
- `yc` では、`release()` を呼ぶ削除子を付けた `std::unique_ptr` で管理します。

## 4. 文字列

- 文字列はすべて UTF-8 です。
- ソースの文字列が UTF-8 として正しいかは、`yca` が字句解析の前に検査します。正しくない場合は診断（`0x0001000c`）で報告し、`Status` は `Ok` です。
  - 正しくないものには、途中で切れたバイト列、冗長な表現、サロゲート（`U+D800`〜`U+DFFF`）、`U+10FFFF` を超える値を含みます。
- ソースの先頭にある BOM は、`yca` が読み飛ばします。`yc` は取り除かずに渡します。
  - 診断の列には BOM を数えません。BOM の直後の文字が 1 行目の 1 列目です。
  - トークンの `offset` には BOM の 3 バイトを含めます。渡された文字列の位置と一致させるためです。
- 診断の列は 1 から数え、Unicode コードポイント数で表します。UTF-8 のバイト数や UTF-16 のコード単位数では数えません。
- ポインタと長さ（バイト数）の組で渡します。終端の `\0` には頼りません。
- Windows のパスは UTF-16 なので、`yc` が UTF-8 に変換してから渡します。

## 5. エラーの扱い

性質の違う 2 種類を区別します。

| 種類 | 例 | 伝え方 | `yc` の終了コード |
|------|----|--------|-------------------|
| ソースコードの誤り | 構文エラー、型の不一致 | `Diagnostic` | `1` |
| 呼び出しの失敗 | メモリ不足、API の誤用、読めないメタデータ、内部エラー | `Status` | `3` |

- ソースコードに誤りがあっても、解析を最後まで行えた場合の `Status` は `Ok` です。
- 例外は DLL の外に出しません。公開関数の中ですべて捕捉し、`Status` に変換します。
- `yca` が診断コードとメッセージを作成します。診断コードは [errors.md](../specs/errors.md) の値です。`yc` は診断を [commandline.md](../specs/commandline.md) の形式で表示します。
- 行と列は 1 から数えます。列は Unicode コードポイント数です。

## 6. ABI の互換性（案）

次の規則を守ります。

- 公開 API の引数・戻り値・構造体に、`std::string` や `std::vector` などの標準ライブラリの型を使わない。
- LLVM の型を使わない。
- 列挙型は、基になる型を明示する（例：`enum class Status : int32_t`）。
- インターフェースの既存の仮想関数は、順序・引数・戻り値を変えない。追加は末尾だけにし、オーバーロードは使わない。
- 他のインターフェースから継承されるインターフェースには、仮想関数を追加しない。必要な場合は新しいインターフェースを作る。
- 呼び出し側が用意する構造体（`Options`）は、先頭にサイズを持たせ、追加は末尾だけにする。
- `yca` が配列で返す構造体（`Token`）は、メンバーを追加しない。配列の要素の間隔が変わるため。情報を増やす場合は、別の構造体と関数を追加する。
- 列挙型の既存の値を変えない。`TokenKind` に値を追加することはあるので、利用者は未知の値を `Identifier` と同じように扱う。

`ycaCreateAnalyzer` には API のバージョンを渡します。`yca` は、対応していないバージョンの場合に失敗を返します。

## 7. スレッド

- 1 つの `IAnalyzer` を、複数のスレッドから同時に使うことはできません。
- 別々の `IAnalyzer` は、別々のスレッドで同時に使えます。そのため、`yca` は書き換え可能なグローバル変数を持ちません。

## 8. 設計判断

### 8.1 純粋仮想関数のインターフェースを使う

- 理由：標準ライブラリの型や内部のクラスを公開せずに、木構造を自然に読める。
- 不採用：C++ のクラスをそのまま公開する方法。メンバーの変更だけで ABI が変わる。
- 不採用：ハンドルと C の関数だけにする方法。互換性は最も高いが、構文木のノードを読む関数が非常に多くなる。

### 8.2 コンパイル単位をまとめて解析する

- 理由：`internal` の参照範囲や `entrypoint` の数は、コンパイル単位全体で判定するため。
- 不採用：ファイルごとに解析結果を返す方法。ファイルをまたぐ検査を `yc` で行うことになる。

### 8.3 エディター向けのトークンを `yca` が返す

- 理由：コンパイラと同じ解析結果を使うので、色分けとコンパイラの解釈が食い違わない。型・関数・引数など、正規表現では区別できない名前も分類できる。
- 理由：言語サーバーを別のプロセスにすると、解析中に異常終了しても VSCode の拡張機能ホストを巻き込まない。
- 不採用：Node.js から `yca.dll` を直接呼ぶ方法。インターフェースの仮想関数を呼ぶために、結局 C++ のアドオンが必要になる。
- 不採用：構文木からトークンを組み立てる方法。コメントや、構文エラーの部分の個々のトークンが構文木に残らない。

### 8.4 意味解析を続けるかどうかを `Options` で指定する

- 理由：入力中のソースには、ほとんどの場合に構文エラーがある。意味解析を行わないと、入力のたびに名前の色が変わってしまう。
- 理由：既定を無効にすれば、`yc` が報告するエラーと処理時間に影響しない。
- 不採用：常に意味解析を続ける方法。コンパイルでは結果を使わないので、処理が無駄になる。
- 不採用：`yls` が前回のトークンを使い続ける方法。入力した部分で位置や種類がずれる。

### 8.5 変更のないソースの解析結果を再利用する

- 言語サーバーで再解析するときは、変更されたソースだけを再解析し、変更のないソースの解析結果を再利用します。
- 字句解析・構文解析の結果はソースごとに再利用できます。
- 意味解析はコンパイル単位全体を対象とするため、あるソースの変更が他のソースの意味解析結果に影響する場合があります。影響を受ける結果の無効化方法は実装時に決めます。

## 9. テスト方針

- `yca_tests` は、公開 API だけを使ってテストします。
- 次の観点を必ず確認します。
  - ソースが 0 件の場合と、空のソースの場合。
  - 複数のソースにまたがる定義の参照と重複。
  - 診断のコードと位置。
  - 対応していない API バージョンの指定。
  - UTF-8 として正しくないソース（診断が 1 件だけ出ること、他のソースの診断も出ること）。
  - 先頭に BOM があるソース（診断の列と、トークンの `offset`）。
  - トークンの種類と位置（日本語・補助平面の文字、複数行のコメントを含む場合）。診断列はコードポイント数、トークン位置は UTF-8 のバイト数であること。
  - 字句エラー・構文エラーがあるソースでも、トークンを取得できること。
  - `continueOnSyntaxError` の有効・無効による、使用箇所の種類の違い。
  - `continueOnSyntaxError` を有効にしても、診断が無効の場合と同じであること。
  - ソースの追加・変更・削除後に再解析し、診断と解析結果が正しく更新されること。

## 10. 未確定事項

### 編集後の再解析 API

`ycaCreateEditableAnalyzer` で `IEditableAnalyzer` を作る。既存の `IAnalyzer` の仮想関数は変更しない。`appendSource` は解析済みのコンパイル単位にもソースを追加する。`updateSource` は指定番号の本文を置き換え、`removeSource` はそのソースを削除して後続の番号を詰める。`reanalyze` は現在の全ソースを解析し、診断とトークンを更新する。最初の解析にも使用できる。追加・編集・削除の後は、以前の `IResult` とそこから取得したポインタを使用せず、`reanalyze` の結果を取得し直す。

現時点では、再解析時に全ソースの字句・構文・意味解析をやり直す。変更のないソースの解析結果を再利用する最適化は未実装。

- 字句解析など、公開 API から直接呼べない内部処理を単体テストする方法。
- 増分解析で変更のないソースの解析結果を再利用する方法と、意味解析結果を無効化する範囲。
