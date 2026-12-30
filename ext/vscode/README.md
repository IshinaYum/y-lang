# y-lang VSCode 拡張機能

`.y` ファイルに、次の機能を提供します。

- シンタックスハイライト（TextMate 文法）
- コメントの切り替え、かっこの対応表示と自動入力
- `yls` による診断とセマンティックハイライト
- `yc` を使う「Build y-lang workspace」と「Build <ファイル名>」タスク

## 試し方

Developer PowerShell for VS 2026 で `src/yls/yls.vcxproj` を Debug/x64 でビルドし、リポジトリのルートで次を実行すると、拡張機能を読み込んだ VSCode が開きます。

```powershell
code --extensionDevelopmentPath="$PWD\ext\vscode" "$PWD\docs\example\001.y"
```

文法を変更したときは、開いた VSCode で「開発者: ウィンドウの再読み込み」を実行します。
分類の結果は「開発者: エディター トークンとスコープの検査」で確認できます。
`.y` ファイルを開くと、拡張機能は `yls.exe` を起動します。開発時は `src/yls/x64/Debug/yls.exe` と同じフォルダの `yca.dll` を使います。配布用 VSIX には Release/x64 の両ファイルを `bin/` に同梱します。

## ビルドタスク

`yc.exe` を PATH に置くか、VSCode の設定 `y-lang.compilerPath` に絶対パスを指定してください。コマンドパレットの「タスク: タスクの実行」で、次のタスクを選べます。

- `Build y-lang workspace`: 開いているフォルダ以下の `.y` ファイルを 1 つの EXE にまとめ、`bin/<フォルダ名>.exe` を作ります。
- `Build <ファイル名>`: 現在の `.y` ファイルだけをビルドし、ワークスペースの `bin/<ファイル名>.exe` を作ります。

どちらも保存済みファイルをコンパイルします。コンパイラの診断は「問題」欄に表示します。対象ファイル、参照 DLL、出力名などを細かく指定する場合は、プロジェクトの `.vscode/tasks.json` に `yc` の引数を指定してください。タスクは Windows x64 で提供します。

## VSIX の作成

GitHub Actions の「Package VS Code extension」を実行すると、Release/x64 の `yls.exe` と `yca.dll` をビルドし、`y-lang-win32-x64-vsix` という成果物として VSIX を保存します。「Publish VS Code extension」は同じパッケージを作った後、Marketplace に公開します。

ローカルで作る場合は、Developer PowerShell for VS 2026 で `src/yls/yls.vcxproj` を Release/x64 でビルドし、次を実行します。

```powershell
./ext/vscode/scripts/stage-binaries.ps1 -Configuration Release
cd ext/vscode
npx --yes @vscode/vsce@4 package --target win32-x64 --no-dependencies --out out/y-lang-win32-x64.vsix
./scripts/verify-vsix.ps1 -PackagePath out/y-lang-win32-x64.vsix
```

配布先の Windows x64 には、ビルドに使った Visual C++ ツール以上のバージョンの [Microsoft Visual C++ Redistributable](https://learn.microsoft.com/cpp/windows/latest-supported-vc-redist) が必要です。`yc.exe` は VSIX に含めていません。

## テスト

```powershell
cd ext/vscode
npm test
```

- インストール済みの VSCode に入っている TextMate エンジンを使います。パッケージのインストールは不要です。
- VSCode が見つからない場合は、環境変数 `VSCODE_EXE` に `Code.exe` のパスを指定します。
- `docs/specs/abstract.md` のキーワードがすべて文法に含まれることも確認します。仕様にキーワードを追加したら、`syntaxes/y-lang.tmLanguage.json` にも追加してください。

## 制限

- `yls` の解析が終わるまでは TextMate 文法で表示します。`yls` が返すトークンは、その上に重ねて表示されます。
- 現在の `yls` は開いているソースのみ解析します。開いていないソース、参照 DLL、補完、定義への移動、ホバーには未対応です。
- 型の名前は、`:` の後、`cast<...>`・`array<...>`・`sizeof(...)`・`com.adopt<...>` などの中、`class`・`com interface` などの宣言でだけ判別します。
- 文法による表示では、`com.pointer(...)` の `com` を必ずキーワードとして色分けします。`com` という名前の変数などの場合は、`yls` の解析が終わると正しい表示になります。
- `.y` は Yacc でも使われる拡張子です。Yacc の拡張機能と併用する場合は、設定の `files.associations` で `"*.y": "y-lang"` を指定してください。
