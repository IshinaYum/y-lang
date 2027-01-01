# yls の LSP 実装

`yls.exe` は標準入力から `Content-Length` 付き JSON-RPC を読み、標準出力へ同じ形式で応答します。ログは標準エラー出力へ書きます。`--version` だけは通常のテキストを出力します。

## 対応する機能

- `initialize`、`initialized`、`shutdown`、`exit`
- `textDocument/didOpen`、`didChange`、`didSave`、`didClose`。変更は全文同期（`textDocumentSync: 1`）
- `textDocument/publishDiagnostics`
- `textDocument/semanticTokens/full`
- `workspace/didChangeWorkspaceFolders`、`workspace/didChangeConfiguration`
- `window/showMessage`

位置は yca のコードポイント列と UTF-8 バイト位置から LSP の UTF-16 列へ変換します。複数行のトークンは行ごとに分割します。補完、定義への移動、ホバーは提供しません。

## ワークスペース解析

解析対象、解析条件、設定エラーの扱いは [project.md](../specs/project.md) の「3. `yls` のワークスペース解析」で決めます。ここでは実現方法を示します。ファイルの監視と解析用のスレッドは未実装です。

### コンパイル単位

- ワークスペースフォルダごとに 1 つと、どのフォルダの解析対象でもない開いている文書ごとに 1 つのコンパイル単位を作り、別々の `IAnalyzer` で解析します。
- 同じファイルかどうかは、URI を絶対パスに変換し、大文字と小文字の違いを無くして比べます。`file:` 以外の URI の文書は、常に 1 件ずつ解析します。
- 文書の変更では、その文書を含むコンパイル単位だけを解析します。
- 監視を実装するまでは、文書を開く・閉じる・保存したときに、その文書を含むフォルダの設定、入力、参照 DLL を読み直します。更新日時とサイズが変わっていないソースは読み直しません。

### `yc` との処理の共用

- `.yproj` の読み込みは、`src/yc/project_file.cpp` の `readProject` で行います（実装済み）。コマンドラインと共通の値の検査は `option_value.h` に置き、`yls` が `command_line.cpp` を使わずに済むようにします。
- `yls.vcxproj` でも、このファイルと `reference_files.cpp`・`source_files.cpp`・`text.cpp` をコンパイルします。警告を表示するかどうかは、`command_line.h` の `isWarningEnabled` で判定します。`yls` から `yc.exe` は呼び出しません。
- 不採用：共用の静的ライブラリを作る方法。共用するファイルが少なく、プロジェクトを増やす利点が小さい。

### 通知

| 内容 | 方法 |
|------|------|
| 設定エラー | `window/showMessage`。直前に通知した内容と同じ場合は送らない |
| `entrypoint` がないエラー | `.yproj` の URI に対する `textDocument/publishDiagnostics`。位置は先頭（0 行 0 列） |

`yca` は `entrypoint` がないエラーにも `sourceIndex` を付けて返すので、`yls` が診断コード（`0x00030002`）で見分けます。

### 再解析（未実装）

- 拡張機能がワークスペースフォルダ内の `.y`、`.yproj`、参照 DLL の変更を監視し、`workspace/didChangeWatchedFiles` で `yls` に送ります。`yls` は影響するコンパイル単位だけを再解析します。
- フォルダの外にあるファイルは、再解析のときに更新日時を調べ、変わっていれば読み直します。
- 保存時はディスクの内容を更新し、開いている文書の未保存内容を上書きしません。文書を閉じた後は、ディスクの内容を使います。
- 解析用のスレッドを 1 本追加し、解析中も LSP のメッセージを受信します。
- 変更を受け取ってから約 200 ミリ秒待ち、その間の変更をまとめて解析します。
- 連続した変更では古い解析結果を破棄し、最新の文書バージョンの結果だけを公開します。
- セマンティックトークンの要求には、最新の内容の解析が終わってから応答します。
- 診断は対象文書ごとに発行し、エラーがなくなった文書と削除された入力には、空の診断一覧を発行します。

### VSCode 拡張機能

- `initialize` の `workspaceFolders` でフォルダを、`initializationOptions.projectPaths` でフォルダの URI ごとの `y-lang.projectPath` を渡します。設定の変更は、`workspace/didChangeConfiguration` の `settings.projectPaths` に、同じ形ですべてのフォルダの値を入れて送ります。
- フォルダの増減は、「削除、設定、追加」の順に通知します。削除するフォルダの設定エラーを出さず、追加するフォルダを正しい設定で解析するためです。
- 開いていないファイルと `.yproj` の診断も表示します。文書を閉じても診断は消さず、不要になった診断は `yls` が空の一覧を送って消します。

### 実装順

`yc --project` と、ビルドタスクの `--project` への対応は実装済みです。残りを次の順に実装します。

1. `.yproj` の読み込みを `project_file.cpp` に分け、`yls` からも使えるようにする（実装済み）。
2. `yls` で、開いていないファイルと参照 DLL を解析する。拡張機能からワークスペースフォルダを渡す。設定エラーの通知と、入れ子のフォルダの扱いを含む（実装済み）。
3. ファイルの監視と、解析用のスレッドを追加する。

### テスト

- プロジェクトの解析、パス解決、コマンドラインによる上書き、終了コード
- プロジェクトの選択、入れ子のフォルダ、入力に含まれない文書、設定エラーがある間の解析
- `entrypoint` がないエラーの表示場所、設定エラーの通知の重複
- 未保存内容の優先、変更の競合、診断の消去

## 検証

Developer PowerShell for VS 2026 から Debug/x64 の `src/yls/yls.vcxproj` を MSBuild でビルドし、`python tests/src/yls_lsp_test.py` を実行します。テストは LSP の実フレームで初期化、文書同期、複数文書の診断、BOM と補助平面文字の位置、セマンティックトークン、終了を確認します。
