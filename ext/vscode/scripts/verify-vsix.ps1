param(
    [Parameter(Mandatory = $true)]
    [string]$PackagePath
)

$ErrorActionPreference = 'Stop'
$resolved = (Resolve-Path -LiteralPath $PackagePath).Path
$archive = [System.IO.Compression.ZipFile]::OpenRead($resolved)
try {
    $required = @(
        'extension/package.json',
        'extension/extension.js',
        'extension/tasks.js',
        'extension/bin/yls.exe',
        'extension/bin/yca.dll'
    )
    foreach ($name in $required) {
        $entry = $archive.GetEntry($name)
        if ($null -eq $entry -or $entry.Length -eq 0) {
            throw "Missing or empty VSIX entry: $name"
        }
    }
    $expectedBinaries = @('extension/bin/yls.exe', 'extension/bin/yca.dll')
    foreach ($entry in $archive.Entries) {
        if ($entry.FullName.StartsWith('extension/bin/') -and $entry.FullName -notin $expectedBinaries -and $entry.Name) {
            throw "Unexpected binary entry: $($entry.FullName)"
        }
    }
    Write-Host "Verified $resolved"
}
finally {
    $archive.Dispose()
}
