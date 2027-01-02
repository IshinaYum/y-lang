param(
    [ValidateSet('Debug', 'Release')]
    [string]$Configuration = 'Release'
)

$ErrorActionPreference = 'Stop'
$extensionRoot = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
$repositoryRoot = (Resolve-Path -LiteralPath (Join-Path $extensionRoot '..\..')).Path
$destination = Join-Path $extensionRoot 'bin'

# Output of a y-lang.slnx build. yc.exe and yls.exe share the same yca.dll.
$buildDirectory = Join-Path $repositoryRoot "x64\$Configuration"
$files = @(
    @{ Name = 'yc.exe'; Source = Join-Path $buildDirectory 'yc.exe' },
    @{ Name = 'yls.exe'; Source = Join-Path $buildDirectory 'yls.exe' },
    @{ Name = 'yca.dll'; Source = Join-Path $buildDirectory 'yca.dll' },
    @{ Name = 'y-std.dll'; Source = Join-Path $buildDirectory 'y-std.dll' },
    @{ Name = 'THIRD-PARTY-NOTICES.txt'; Source = Join-Path $repositoryRoot 'THIRD-PARTY-NOTICES.txt' }
)

foreach ($file in $files) {
    if (-not (Test-Path -LiteralPath $file.Source -PathType Leaf)) {
        throw "Missing file to stage: $($file.Source)"
    }
}

New-Item -ItemType Directory -Path $destination -Force | Out-Null
foreach ($file in $files) {
    Copy-Item -LiteralPath $file.Source -Destination (Join-Path $destination $file.Name) -Force
}

Write-Host "Staged $Configuration $($files.Name -join ', ') in $destination"
