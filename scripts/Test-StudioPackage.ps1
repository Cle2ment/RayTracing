# Check the entire payload, including every runtime DLL and dependency notice.
# The manifest detects damage or omissions in transit, not publisher identity.
#Requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [string] $Directory,
    [string] $ExpectedCommit
)

$ErrorActionPreference = 'Stop'
$root = (Get-Item -LiteralPath $Directory).FullName
$info = Get-Content -LiteralPath "$root\build-info.txt" -Raw | ConvertFrom-StringData
if ($info.entry -cne 'peanut-editor.exe' -or $info.pn_cuda -cne 'True' -or $info.pn_optix -cne 'True' -or
    $info.pn_sphere_zig -cnotin 'True', 'False' -or $info.source_dirty -cnotin 'True', 'False' -or
    $info.commit_sha -cnotmatch '^[0-9a-f]{40}$') {
    throw 'Invalid Studio package metadata'
}
if ($ExpectedCommit -and ($info.commit_sha -cne $ExpectedCommit -or $info.source_dirty -cne 'False')) {
    throw 'Expected a clean Studio build at the requested revision'
}

foreach ($name in 'peanut-editor.exe', 'peanut.exe', 'peanut-assets.exe', 'Probe.ptx', 'peanut-spheres.exe',
         'vcruntime140.dll', 'LICENSE', 'licenses/third-party-notices.txt',
         'licenses/Peanut.txt') {
    $file = Get-Item -LiteralPath "$root\$name"
    if ($file.PSIsContainer -or !$file.Length) { throw "Empty or invalid release file: $name" }
}
foreach ($crate in 'cpui', 'cpui-render', 'cpui-icons') {
    $dirs = @(Get-ChildItem -LiteralPath "$root\licenses" -Directory | Where-Object Name -Match "^$crate-[0-9]")
    if (!$dirs) { throw "Missing $crate notices" }
    foreach ($dir in $dirs) {
        foreach ($name in 'LICENSE', 'NOTICE') {
            $file = Get-Item -LiteralPath (Join-Path $dir.FullName $name)
            if ($file.PSIsContainer -or !$file.Length) { throw "Invalid $crate $name" }
        }
    }
}
$manifest = Join-Path $root 'SHA256SUMS'
$expected = @(Get-Content -LiteralPath $manifest)
$actual = @(Get-ChildItem -LiteralPath $root -File -Recurse -Force | ForEach-Object {
    if ($_.FullName -ne $manifest) {
        $relative = [IO.Path]::GetRelativePath($root, $_.FullName).Replace('\', '/')
        "$((Get-FileHash -LiteralPath $_.FullName).Hash)  $relative"
    }
})
$diff = Compare-Object -ReferenceObject $expected -DifferenceObject $actual -CaseSensitive
if ($diff) { throw "Missing, changed or unexpected package file: $($diff[0].InputObject)" }
Write-Information -MessageData "Verified $($actual.Count) files at $($info.commit_sha) (source_dirty=$($info.source_dirty))" -InformationAction Continue
