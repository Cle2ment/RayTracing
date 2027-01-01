# Build a verified local ZIP. Tag reservation and publication belong to the release workflow.
#Requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [string] $Directory,
    [Parameter(Mandatory)]
    [ValidatePattern('^[0-9a-f]{40}$')]
    [string] $ExpectedCommit,
    [Parameter(Mandatory)]
    [string] $Destination
)

$ErrorActionPreference = 'Stop'
$source = (Get-Item -LiteralPath $Directory).FullName
$target = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Destination)
if ([IO.Path]::GetExtension($target) -ine '.zip' -or (Test-Path -LiteralPath $target)) {
    throw "Choose a new ZIP file: $target"
}
$relative = [IO.Path]::GetRelativePath($source, $target)
if (![IO.Path]::IsPathRooted($relative) -and $relative -notmatch '^\.\.[\\/]') {
    throw 'The ZIP must be outside the package directory'
}
# ZipFile follows directory links. Only archive ordinary files from the checked tree.
if (Get-ChildItem -LiteralPath $source -Recurse -Force -Attributes ReparsePoint | Select-Object -First 1) {
    throw 'Package contains a linked file or directory'
}
$verify = Join-Path $PSScriptRoot 'Test-StudioPackage.ps1'
& $verify -Directory $source -ExpectedCommit $ExpectedCommit
$manifest = (Get-FileHash -LiteralPath "$source/SHA256SUMS").Hash

# Verify a fresh extraction before making the requested filename visible.
$work = Join-Path ([IO.Path]::GetDirectoryName($target)) ([IO.Path]::GetRandomFileName())
New-Item -ItemType Directory -Path $work | Out-Null
try {
    $zip = Join-Path $work 'studio.zip'
    $unpacked = Join-Path $work 'unpacked'
    [IO.Compression.ZipFile]::CreateFromDirectory($source, $zip)
    [IO.Compression.ZipFile]::ExtractToDirectory($zip, $unpacked)
    & $verify -Directory $unpacked -ExpectedCommit $ExpectedCommit
    if ((Get-FileHash -LiteralPath "$unpacked/SHA256SUMS").Hash -cne $manifest) {
        throw 'Archive manifest differs from the verified package'
    }
    $hash = (Get-FileHash -LiteralPath $zip).Hash
    [IO.File]::Move($zip, $target)
    [pscustomobject]@{ Archive = $target; SHA256 = $hash }
} finally {
    Remove-Item -LiteralPath $work -Recurse -Force
}
