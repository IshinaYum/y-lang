$ErrorActionPreference = 'Stop'
$repositoryRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$tempRoot = [System.IO.Path]::GetFullPath([System.IO.Path]::GetTempPath())
$fixtureRoot = Join-Path $tempRoot "y-lang-make-zip-test-$([guid]::NewGuid().ToString('N'))"

try {
    $vscodeDirectory = Join-Path $fixtureRoot 'ext\vscode'
    $buildDirectory = Join-Path $fixtureRoot 'x64\Release'
    New-Item -ItemType Directory -Path $vscodeDirectory, $buildDirectory -Force | Out-Null
    Copy-Item -LiteralPath (Join-Path $repositoryRoot 'make-zip.ps1') -Destination $fixtureRoot

    $packageJsonPath = Join-Path $vscodeDirectory 'package.json'
    [System.IO.File]::WriteAllText($packageJsonPath, '{"version":"7.8.9"}')
    foreach ($path in @(
        (Join-Path $buildDirectory 'yc.exe'),
        (Join-Path $buildDirectory 'yca.dll'),
        (Join-Path $vscodeDirectory 'LICENSE.txt'),
        (Join-Path $fixtureRoot 'THIRD-PARTY-NOTICES.txt')
    )) {
        [System.IO.File]::WriteAllText($path, 'test')
    }

    $scriptPath = Join-Path $fixtureRoot 'make-zip.ps1'
    & $scriptPath
    $archivePath = Join-Path $fixtureRoot 'dist\yc-win32-x64-7.8.9.zip'
    if (-not (Test-Path -LiteralPath $archivePath -PathType Leaf)) {
        throw "Archive does not use package.json version: $archivePath"
    }

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $archive = [System.IO.Compression.ZipFile]::OpenRead($archivePath)
    try {
        if (($archive.Entries.FullName -replace '\\', '/') -notcontains 'yc-win32-x64-7.8.9/yc.exe') {
            throw 'Archive directory does not use package.json version.'
        }
    }
    finally {
        $archive.Dispose()
    }

    [System.IO.File]::WriteAllText($packageJsonPath, '{"version":""}')
    try {
        & $scriptPath
        throw 'Missing version was accepted.'
    }
    catch {
        if ($_.Exception.Message -notlike 'Missing version in *') {
            throw
        }
    }

    Write-Host 'make-zip version tests passed.'
}
finally {
    if ((Split-Path -Parent ([System.IO.Path]::GetFullPath($fixtureRoot))) -ne $tempRoot.TrimEnd('\')) {
        throw "Unexpected test directory: $fixtureRoot"
    }
    if (Test-Path -LiteralPath $fixtureRoot) {
        Remove-Item -LiteralPath $fixtureRoot -Recurse -Force
    }
}
