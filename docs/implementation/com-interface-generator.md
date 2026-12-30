# COM インターフェース宣言の生成

`tools\com_interface_gen.py` は Windows SDK などの C++ ヘッダーを Clang で解析し、
指定した COM インターフェースの [COM 仕様](../specs/com.md) に沿う宣言を生成します。
`com interface` には継承が無いので、継承元のメソッドも 1 つの宣言に展開します。
DLL は解析せず、SDK の宣言を入力にします。

## 実行

Python 3 と Visual Studio の Clang、および対象の Windows SDK が必要です。
Developer PowerShell for VS 2026 を x64 環境で起動して実行します。
例の SDK バージョンと Clang のパスは環境に合わせて変更してください。

```powershell
python tools\com_interface_gen.py `
  "C:\Program Files (x86)\Windows Kits\10\Include\10.0.26100.0\um\d3d11.h" `
  ID3D11Device `
  --clang "C:\Program Files\Microsoft Visual Studio\18\Professional\VC\Tools\Llvm\x64\bin\clang.exe" `
  --output ID3D11Device.y
```

`--clang` を省略すると PATH 上の `clang.exe` を使います。`--output` を省略すると
標準出力に宣言を出力します。ファイル出力は UTF-8、CRLF です。生成結果はパッケージ宣言を
含まないため、必要なパッケージのソースに追加してください。

## 対応範囲と注意

- グローバル名前空間にある、`IUnknown` から public な単一非仮想継承で派生した
  インターフェースを指定します。指定した型の IID を Clang の `__uuidof` から取得します。
- `IUnknown` の IID と先頭 3 メソッドの ABI を確認し、それらを除いた継承メソッドを
  基底から順に展開します。オーバーライド、オーバーロード、フィールド、デストラクター、
  可変長引数、非対応の呼び出し規約など、正しく展開できない宣言は拒否します。
- ポインターと参照は `handle`、整数と列挙は Clang が判定した符号とビット幅の固定幅整数、
  `float`・`double` は対応する型に変換します。値渡し構造体、C++ の `bool` などは拒否します。
  値渡し構造体は、仕様では使えますが、このツールは生成できません。構造体と一緒に手で宣言してください。
  引数名には衝突を避ける接頭辞が付きます。
- `handle` は元の型、入出力、NULL、配列長、所有権を表しません。使用時には必ず元の
  ヘッダーと API の契約を確認してください。必要な構造体、列挙値、DLL の import 宣言、
  その他の依存型は生成しません。

## エラー

ヘッダーや型が見つからない場合、Clang が解析できない場合、IID や `IUnknown` の ABI が
不正な場合、または未対応の宣言・型がある場合は、標準エラー出力に理由を表示して
終了コード 1 を返します。解析や型変換に失敗した場合は宣言を出力せず、既存の出力ファイルも
変更しません。出力先への書き込みが失敗した場合もエラーを報告します。
コマンドライン引数の不正は終了コード 2 です。
これらはスクリプトのエラーであり、コンパイルエラー一覧には追加しません。
