param(
    [ValidateSet('Debug', 'Release')]
    [string]$Configuration = 'Release'
)

$ErrorActionPreference = 'Stop'
$extensionRoot = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
$repositoryRoot = (Resolve-Path -LiteralPath (Join-Path $extensionRoot '..\..')).Path
$destination = Join-Path $extensionRoot 'bin'

$files = @(
    @{ Name = 'yls.exe'; Source = Join-Path $repositoryRoot "src\yls\x64\$Configuration\yls.exe" },
    @{ Name = 'yca.dll'; Source = Join-Path $repositoryRoot "src\yca\x64\$Configuration\yca.dll" }
)

foreach ($file in $files) {
    if (-not (Test-Path -LiteralPath $file.Source -PathType Leaf)) {
        throw "Missing build output: $($file.Source)"
    }
}

New-Item -ItemType Directory -Path $destination -Force | Out-Null
foreach ($file in $files) {
    Copy-Item -LiteralPath $file.Source -Destination (Join-Path $destination $file.Name) -Force
}

Write-Host "Staged $Configuration yls.exe and yca.dll in $destination"
