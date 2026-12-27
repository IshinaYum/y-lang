# yls の LSP 実装

`yls.exe` は標準入力から `Content-Length` 付き JSON-RPC を読み、標準出力へ同じ形式で応答します。ログは標準エラー出力へ書きます。`--version` だけは通常のテキストを出力します。

## 対応する機能

- `initialize`、`initialized`、`shutdown`、`exit`
- `textDocument/didOpen`、`didChange`、`didClose`。変更は全文同期（`textDocumentSync: 1`）
- `textDocument/publishDiagnostics`
- `textDocument/semanticTokens/full`

開いている文書を 1 つのコンパイル単位として yca に渡します。内容が変わるたびに全体を再解析し、すべての開いている文書の診断を更新します。位置は yca のコードポイント列と UTF-8 バイト位置から LSP の UTF-16 列へ変換します。複数行のトークンは行ごとに分割します。

現時点では、開かれていないワークスペース内のファイルと参照 DLL は解析対象に含めません。補完、定義への移動、ホバーも提供しません。VSCode 拡張機能からの起動処理は別途必要です。

## 検証

Developer PowerShell for VS 2026 から Debug/x64 の `src/yls/yls.vcxproj` を MSBuild でビルドし、`python tests/src/yls_lsp_test.py` を実行します。テストは LSP の実フレームで初期化、文書同期、複数文書の診断、BOM と補助平面文字の位置、セマンティックトークン、終了を確認します。
