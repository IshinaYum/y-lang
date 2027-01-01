# y-lang for VS Code

VS Code で y-lang の `.y` ファイルを編集し、ビルドするための拡張機能です。

- 構文ハイライト、コメントの切り替え、かっこの対応表示と自動入力
- 編集中のコードのエラー・警告表示と、解析結果に基づくハイライト
- ワークスペース全体または開いているファイルのビルド

## 動作環境とインストール

- Windows x64、VS Code 1.75 以降
- [Microsoft Visual C++ Redistributable](https://learn.microsoft.com/cpp/windows/latest-supported-vc-redist)（言語サーバーの実行に必要）

VSIX ファイルを入手したら、VS Code の拡張機能ビューで `…` →「VSIX からのインストール」を選び、ファイルを指定してください。インストール後、y-lang のソースがあるフォルダを VS Code で開きます。

## `.y` ファイルを編集する

`.y` ファイルを開くと、構文ハイライトとエラー・警告表示が有効になります。エラー・警告は VS Code の「問題」ビューで確認できます。ワークスペースでは、開いていない解析対象ファイルのエラー・警告も表示します。

フォルダ直下に `.yproj` が 1 つある場合は、そのプロジェクトのソースと設定を使って解析します。`.yproj` がない場合は、フォルダ以下の `.y` ファイルをまとめて解析します。複数ある場合は、設定 `y-lang.projectPath` で使用するファイルを指定してください。相対パスは開いているフォルダを基準にします。

```json
{
  "y-lang.projectPath": "app.yproj"
}
```

この設定は VS Code の `settings.json` に記述できます。プロジェクトファイルの形式は [プロジェクト設定の仕様](https://github.com/IshinaYum/y-lang/blob/main/docs/specs/project.md)を参照してください。

## ビルドする

ビルドには別途 `yc.exe` が必要です。`yc.exe` を `PATH` に追加するか、VS Code の設定 `y-lang.compilerPath` に絶対パスを指定してください。VSIX に `yc.exe` は含まれません。

```json
{
  "y-lang.compilerPath": "C:\\path\\to\\yc.exe"
}
```

`.y` ファイルを開いた状態で、コマンドパレットから「タスク: タスクの実行」を選び、次のタスクを実行します。ビルドには保存済みのファイルが使われます。

| タスク | 動作 |
| --- | --- |
| `Build y-lang workspace` | `.yproj` があればその設定でビルドします。なければフォルダ以下の `.y` をまとめて `bin/<フォルダ名>.exe` にビルドします。 |
| `Build <ファイル名>` | 開いている `.y` ファイルだけを `bin/<ファイル名>.exe` にビルドします。`.yproj` の設定は使いません。 |

`.yproj` を使うビルドの出力先は、その `output` 設定に従います。ビルド時のエラー・警告も「問題」ビューに表示されます。

## 制限と注意事項

- 補完、定義への移動、ホバーには対応していません。
- `.yproj` がないフォルダ内に独立したプログラムが複数あると、まとめて解析するため `entrypoint` の重複などが報告されることがあります。プログラムごとにフォルダを開くか、`.yproj` で解析対象を指定してください。
- `.y` は Yacc の拡張機能でも使われます。y-lang として認識されない場合は、VS Code の `settings.json` に `"files.associations": { "*.y": "y-lang" }` を指定してください。
