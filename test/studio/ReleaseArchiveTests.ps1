# Exercise the real staged payload without changing the builder's copy.
#Requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [string] $Directory,
    [Parameter(Mandatory)]
    [string] $ExpectedCommit
)

$ErrorActionPreference = 'Stop'
$archive = Join-Path $PSScriptRoot '../../scripts/New-StudioArchive.ps1'
$work = Join-Path ([IO.Path]::GetTempPath()) ([IO.Path]::GetRandomFileName())
New-Item -ItemType Directory -Path $work | Out-Null
try {
    $target = Join-Path $work 'studio test.zip'
    $copy = Join-Path $work 'unpacked'
    $result = & $archive -Directory $Directory -ExpectedCommit $ExpectedCommit -Destination $target
    if (@($result).Count -ne 1 -or $result.Archive -cne $target -or
        $result.SHA256 -cne (Get-FileHash -LiteralPath $target).Hash) {
        throw 'Invalid archive result'
    }
    Expand-Archive -LiteralPath $target -DestinationPath $copy
    if (!(Test-Path -LiteralPath "$copy/peanut-editor.exe" -PathType Leaf)) { throw 'Wrong archive root' }

    function Expect-Rejection($path, $commit, $reason) {
        try {
            & $archive -Directory $copy -ExpectedCommit $commit -Destination $path
        } catch {
            if ($_.Exception.Message -notlike "*$reason*") { throw }
            return
        }
        throw "Archive accepted invalid input: $reason"
    }

    Expect-Rejection $target $ExpectedCommit 'Choose a new ZIP'
    if ((Get-FileHash -LiteralPath $target).Hash -cne $result.SHA256) { throw 'Overwrote existing ZIP' }
    Expect-Rejection "$copy/nested.zip" $ExpectedCommit 'outside the package'
    $bad = Join-Path $work 'rejected.zip'
    $other = if ($ExpectedCommit -ceq ('0' * 40)) { '1' * 40 } else { '0' * 40 }
    Expect-Rejection $bad $other 'clean Studio build'
    Set-Content -LiteralPath "$copy/extra.txt" -Value 'not in manifest'
    Expect-Rejection $bad $ExpectedCommit 'unexpected package file'
    Remove-Item -LiteralPath "$copy/extra.txt"
    Add-Content -LiteralPath "$copy/Probe.ptx" -Value 'modified'
    Expect-Rejection $bad $ExpectedCommit 'changed or unexpected package file'
    if (Test-Path -LiteralPath $bad) { throw 'Failed validation left a ZIP' }
    Write-Output 'Studio archive round trip and rejection checks passed'
} finally {
    Remove-Item -LiteralPath $work -Recurse -Force
}
