<#
.SYNOPSIS
ビルド済みのテスト DLL を実行する。失敗したテストがある場合と、テストが 1 件もない場合は失敗にする。
.DESCRIPTION
Developer PowerShell for VS 2026 から実行する。
#>
param(
    # テスト DLL のパス
    [Parameter(Mandatory)][string]$TestDll
)

$ErrorActionPreference = 'Stop'
$vstest = Join-Path $env:VSINSTALLDIR 'Common7\IDE\CommonExtensions\Microsoft\TestWindow\vstest.console.exe'
# 既定では、テストが見つからなくても成功になる
& $vstest $TestDll /Platform:x64 '--' RunConfiguration.TreatNoTestsAsError=true
if ($LASTEXITCODE -ne 0) { throw "$TestDll のテストに失敗しました（終了コード: $LASTEXITCODE）" }
