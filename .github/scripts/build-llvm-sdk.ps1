<#
.SYNOPSIS
yc のビルドに必要な LLVM と LLD のヘッダーとライブラリだけをビルドする。
.DESCRIPTION
Developer PowerShell for VS 2026 から実行する。
作成したフォルダは、yc.vcxproj の YcLLVMSdkDir に指定できる。
#>
param(
    # llvm-project のコミット
    [Parameter(Mandatory)][string]$Revision,
    # 必要なライブラリ。yc.vcxproj の YcLLDLibs と YcLLVMLibs をつないだもの
    [Parameter(Mandatory)][string]$Libraries,
    # SDK を作成するフォルダ
    [Parameter(Mandatory)][string]$Destination,
    # ソースと中間ファイルを置くフォルダ
    [Parameter(Mandatory)][string]$WorkDirectory,
    # 同時に実行するコンパイルの数。0 の場合は Ninja に任せる
    [int]$Jobs = 0,
    # 構成だけを行い、ビルドしない
    [switch]$ConfigureOnly
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true

$source = Join-Path $WorkDirectory 'source'
$build = Join-Path $WorkDirectory 'build'
$targets = @($Libraries -split '[;\s]+' | Where-Object { $_ } | ForEach-Object { $_ -replace '\.lib$' })

# テストなどの大きなフォルダは取得しない
if (-not (Test-Path (Join-Path $source '.git'))) {
    New-Item -ItemType Directory -Path $source -Force | Out-Null
    git -C $source init --quiet
}
git -C $source sparse-checkout set --cone cmake third-party libc libunwind/include `
    lld/cmake lld/include lld/Common lld/COFF lld/ELF lld/MachO lld/MinGW lld/wasm lld/tools lld/docs `
    llvm/cmake llvm/include llvm/lib llvm/tools llvm/utils llvm/projects llvm/runtimes llvm/resources
git -C $source fetch --quiet --depth 1 --filter=blob:none https://github.com/llvm/llvm-project.git $Revision
git -C $source checkout --quiet --detach $Revision

$clang = Join-Path $env:VCINSTALLDIR 'Tools\Llvm\x64\bin'
cmake -S (Join-Path $source 'llvm') -B $build -G Ninja `
    "-DCMAKE_C_COMPILER=$(Join-Path $clang 'clang-cl.exe')" `
    "-DCMAKE_CXX_COMPILER=$(Join-Path $clang 'clang-cl.exe')" `
    "-DCMAKE_LINKER=$(Join-Path $clang 'lld-link.exe')" `
    -DCMAKE_BUILD_TYPE=Release `
    -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDLL `
    -DLLVM_ENABLE_PROJECTS=lld `
    -DLLVM_TARGETS_TO_BUILD=X86 `
    -DLLVM_INCLUDE_TESTS=OFF `
    -DLLVM_INCLUDE_BENCHMARKS=OFF `
    -DLLVM_INCLUDE_EXAMPLES=OFF `
    -DLLVM_INCLUDE_DOCS=OFF `
    -DLLVM_ENABLE_DIA_SDK=OFF `
    -DLLVM_ENABLE_LIBXML2=OFF `
    -DLLVM_ENABLE_ZLIB=OFF `
    -DLLVM_ENABLE_ZSTD=OFF
if ($ConfigureOnly) { return }

$ninjaArguments = @('-C', $build)
if ($Jobs -gt 0) { $ninjaArguments += @('-j', $Jobs) }
ninja @ninjaArguments @targets

$lib = New-Item -ItemType Directory -Path (Join-Path $Destination 'lib') -Force
$include = New-Item -ItemType Directory -Path (Join-Path $Destination 'include') -Force
foreach ($target in $targets) { Copy-Item (Join-Path $build "lib\$target.lib") $lib }
# ビルド中に生成されたヘッダーも必要。robocopy は成功しても 0 以外を返すので、終了コードは自分で調べる
$PSNativeCommandUseErrorActionPreference = $false
foreach ($directory in "$source\llvm\include", "$source\lld\include", "$build\include") {
    robocopy $directory $include *.h *.def *.inc *.gen /S /NFL /NDL /NJH /NJS /NP | Out-Null
    if ($LASTEXITCODE -ge 8) { throw "$directory をコピーできません（robocopy: $LASTEXITCODE）" }
}
$global:LASTEXITCODE = 0
