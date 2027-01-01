# Compute the next Studio release tag from the local repository without reserving it.
#Requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [ValidateScript({ $_ -cmatch '\A[0-9a-f]{40}\z' }, ErrorMessage = 'Commit must be a lowercase 40-character SHA.')]
    [string] $Commit,
    [datetime] $Date = [datetime]::UtcNow
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
$culture = [System.Globalization.CultureInfo]::InvariantCulture
$releasePattern = '\Av(?<date>[0-9]{2}\.[0-9]{2}\.[0-9]{2})\.(?<sequence>[0-9]+)\z'

# A retry must not issue a second version or conceal a partial upload.
$reserved = git tag --list --no-column --points-at $Commit 'v??.??.??.*'
if ($LASTEXITCODE -ne 0) { throw "Cannot check release tags for the verified revision (git exit $LASTEXITCODE)" }
foreach ($tag in $reserved) {
    if ($tag -cmatch $releasePattern) {
        throw "This revision already has a release tag: $tag. Inspect the release or draft before retrying."
    }
}

$datePart = $Date.ToString('yy.MM.dd', $culture)
$existingTags = git tag --list --no-column "v$datePart.*"
if ($LASTEXITCODE -ne 0) { throw "Cannot list existing release tags (git exit $LASTEXITCODE)" }

$maxSeq = 0
foreach ($tag in $existingTags) {
    if ($tag -cnotmatch $releasePattern -or $Matches.date -cne $datePart) { continue }
    $seq = 0
    if (![int]::TryParse($Matches.sequence, [System.Globalization.NumberStyles]::None, $culture, [ref] $seq)) {
        throw "Release tag sequence overflows Int32: $tag"
    }
    if ($seq -gt $maxSeq) { $maxSeq = $seq }
}
if ($maxSeq -eq [int]::MaxValue) { throw "Next release tag sequence overflows Int32 for $datePart" }

"v$datePart.$(($maxSeq + 1).ToString($culture))"
