# y-lang VSCode 拡張機能

`.y` ファイルに、次の機能を提供します。

- シンタックスハイライト（TextMate 文法）
- コメントの切り替え、かっこの対応表示と自動入力

## 試し方

リポジトリのルートで次を実行すると、拡張機能を読み込んだ VSCode が開きます。

```powershell
code --extensionDevelopmentPath="$PWD\ext\vscode" "$PWD\docs\example\001.y"
```

文法を変更したときは、開いた VSCode で「開発者: ウィンドウの再読み込み」を実行します。
分類の結果は「開発者: エディター トークンとスコープの検査」で確認できます。

## テスト

```powershell
node ext/vscode/test/grammar.test.js
```

- インストール済みの VSCode に入っている TextMate エンジンを使います。パッケージのインストールは不要です。
- VSCode が見つからない場合は、環境変数 `VSCODE_EXE` に `Code.exe` のパスを指定します。
- `docs/specs/abstract.md` のキーワードがすべて文法に含まれることも確認します。仕様にキーワードを追加したら、`syntaxes/y-lang.tmLanguage.json` にも追加してください。

## 制限

- 正規表現による分類なので、名前の意味（変数か引数かなど）は区別できません。言語サーバー `yls` の完成後に対応します。
- 型の名前は、`:` の後、`cast<...>`・`array<...>`・`sizeof(...)` の中、`class` などの宣言でだけ判別します。
- `.y` は Yacc でも使われる拡張子です。Yacc の拡張機能と併用する場合は、設定の `files.associations` で `"*.y": "y-lang"` を指定してください。
