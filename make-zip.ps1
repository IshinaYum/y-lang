param(
    [ValidateSet('Debug', 'Release')]
    [string]$Configuration = 'Release',
    [string]$OutputPath
)

$ErrorActionPreference = 'Stop'
$repositoryRoot = $PSScriptRoot
$packageJsonPath = Join-Path $repositoryRoot 'ext\vscode\package.json'
$version = (Get-Content -LiteralPath $packageJsonPath -Raw -Encoding UTF8 | ConvertFrom-Json).version
if ([string]::IsNullOrWhiteSpace($version)) {
    throw "Missing version in $packageJsonPath"
}
$buildDirectory = Join-Path $repositoryRoot "x64\$Configuration"
$licensePath = Join-Path $repositoryRoot 'ext\vscode\LICENSE.txt'

if ([string]::IsNullOrWhiteSpace($OutputPath)) {
    $OutputPath = Join-Path $repositoryRoot "dist\yc-win32-x64-$version.zip"
}
elseif (-not [System.IO.Path]::IsPathRooted($OutputPath)) {
    $OutputPath = Join-Path $repositoryRoot $OutputPath
}

$files = @(
    @{ Name = 'yc.exe'; Source = Join-Path $buildDirectory 'yc.exe' },
    @{ Name = 'yca.dll'; Source = Join-Path $buildDirectory 'yca.dll' },
    @{ Name = 'y-std.dll'; Source = Join-Path $buildDirectory 'y-std.dll' },
    @{ Name = 'LICENSE.txt'; Source = $licensePath },
    @{ Name = 'THIRD-PARTY-NOTICES.txt'; Source = Join-Path $repositoryRoot 'THIRD-PARTY-NOTICES.txt' }
)

foreach ($file in $files) {
    if (-not (Test-Path -LiteralPath $file.Source -PathType Leaf)) {
        throw "Missing package file: $($file.Source)"
    }
    if ((Get-Item -LiteralPath $file.Source).Length -eq 0) {
        throw "Package file is empty: $($file.Source)"
    }
}

$outputDirectory = Split-Path -Parent $OutputPath
if ([string]::IsNullOrWhiteSpace($outputDirectory)) {
    $outputDirectory = $repositoryRoot
    $OutputPath = Join-Path $outputDirectory (Split-Path -Leaf $OutputPath)
}
New-Item -ItemType Directory -Path $outputDirectory -Force | Out-Null

$temporaryRoot = Join-Path ([System.IO.Path]::GetTempPath()) "y-lang-yc-$([guid]::NewGuid().ToString('N'))"
$packageDirectory = Join-Path $temporaryRoot "yc-win32-x64-$version"
$temporaryArchive = Join-Path $outputDirectory ".$([guid]::NewGuid().ToString('N')).zip"

try {
    New-Item -ItemType Directory -Path $packageDirectory -Force | Out-Null
    foreach ($file in $files) {
        Copy-Item -LiteralPath $file.Source -Destination (Join-Path $packageDirectory $file.Name)
    }

    $readme = @'
y-lang yc (Windows x64)

yc.exe と yca.dll、y-std.dll は同じフォルダーに置いてください。
y-std.dll を使うプログラムをビルドすると、出力先に y-std.dll をコピーします。プログラムと一緒に配布してください。
yc.exe --help でコマンドラインの使い方を確認できます。

実行には x64 用 Microsoft Visual C++ 再頒布可能パッケージが必要です。
未インストールの場合は、対応するパッケージをインストールしてください。
'@
    [System.IO.File]::WriteAllText(
        (Join-Path $packageDirectory 'README.txt'),
        $readme,
        [System.Text.UTF8Encoding]::new($false))

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [System.IO.Compression.ZipFile]::CreateFromDirectory(
        $temporaryRoot,
        $temporaryArchive,
        [System.IO.Compression.CompressionLevel]::Optimal,
        $false)
    Move-Item -LiteralPath $temporaryArchive -Destination $OutputPath -Force

    Write-Host "Created $OutputPath"
}
finally {
    if (Test-Path -LiteralPath $temporaryArchive) {
        Remove-Item -LiteralPath $temporaryArchive -Force
    }
    if (Test-Path -LiteralPath $temporaryRoot) {
        Remove-Item -LiteralPath $temporaryRoot -Recurse -Force
    }
}
