# Exercise the release version script without creating tags or commits.
#Requires -Version 7.0

$ErrorActionPreference = 'Stop'
$versionScript = Join-Path $PSScriptRoot '../../scripts/Get-StudioVersion.ps1'
$commit = 'aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa'
$date = [datetime]::new(2026, 12, 30, 23, 59, 0, [DateTimeKind]::Utc)

function Assert-ReleaseVersion {
    param(
        [string] $Name,
        [string] $Expected,
        [string] $ExpectedError,
        [string[]] $ReservedTags,
        [string[]] $DateTags,
        [int] $ReservedExitCode = 0,
        [int] $DateExitCode = 0,
        [int] $ExpectedCalls = 2,
        [string] $CommitArg = $commit
    )

    $calls = [System.Collections.Generic.List[string]]::new()
    function git {
        $invocation = $args -join ' '
        $calls.Add($invocation)
        if ($invocation -ceq "tag --list --no-column --points-at $commit v??.??.??.*") {
            Set-Variable -Name LASTEXITCODE -Value $ReservedExitCode -Scope 1
            return $ReservedTags
        }
        if ($invocation -ceq 'tag --list --no-column v26.12.30.*') {
            Set-Variable -Name LASTEXITCODE -Value $DateExitCode -Scope 1
            return $DateTags
        }
        throw "Unexpected git invocation: $invocation"
    }

    $output = [System.Collections.Generic.List[object]]::new()
    $failure = $null
    try {
        & $versionScript -Commit $CommitArg -Date $date | ForEach-Object { $output.Add($_) }
    } catch {
        $failure = $_
    }

    if ($calls.Count -ne $ExpectedCalls) {
        throw "${Name}: expected $ExpectedCalls git calls, got $($calls.Count): $calls"
    }
    if ($ExpectedError) {
        if ($null -eq $failure -or $failure.Exception.Message -cnotlike "*$ExpectedError*" -or $output.Count -ne 0) {
            throw "${Name}: expected '$ExpectedError' and no stdout; got error '$failure' and stdout '$output'"
        }
    } elseif ($failure -or $output.Count -ne 1 -or $output[0] -isnot [string] -or $output[0] -cne $Expected) {
        throw "${Name}: expected only '$Expected'; got error '$failure' and stdout '$output'"
    }
}

Assert-ReleaseVersion -Name 'No tags' -Expected 'v26.12.30.1'
Assert-ReleaseVersion -Name 'Different dates' -DateTags 'v26.12.29.40', 'v26.12.31.18' -Expected 'v26.12.30.1'
Assert-ReleaseVersion -Name 'Numeric order' -DateTags 'v26.12.30.2', 'v26.12.30.10', 'v26.12.30.9' -Expected 'v26.12.30.11'
Assert-ReleaseVersion -Name 'Release already on commit' -ReservedTags 'v26.12.30.preview', 'v25.01.01.3' `
    -ExpectedError 'already has a release tag: v25.01.01.3' -ExpectedCalls 1

$nearTags = 'V26.12.30.90', 'v26.12.30.21-preview', 'v26.12.30.+32', "v26.12.30.`u{0661}", 'v26.2.30.31'
Assert-ReleaseVersion -Name 'Near matches ignored' -ReservedTags $nearTags -DateTags ($nearTags + 'v26.12.30.003') `
    -Expected 'v26.12.30.4'
Assert-ReleaseVersion -Name 'Git points-at failed' -ReservedExitCode 128 -ReservedTags 'v26.12.30.1' `
    -ExpectedError 'Cannot check release tags for the verified revision (git exit 128)' -ExpectedCalls 1
Assert-ReleaseVersion -Name 'Git list failed' -DateExitCode 129 -DateTags 'v26.12.30.1' `
    -ExpectedError 'Cannot list existing release tags (git exit 129)'
Assert-ReleaseVersion -Name 'Sequence too large' -DateTags 'v26.12.30.2147483648' -ExpectedError 'sequence overflows Int32'
Assert-ReleaseVersion -Name 'Next sequence too large' -DateTags 'v26.12.30.2147483647' -ExpectedError 'sequence overflows Int32'
Assert-ReleaseVersion -Name 'Uppercase commit' -CommitArg $commit.ToUpperInvariant() -ExpectedCalls 0 `
    -ExpectedError 'Commit must be a lowercase 40-character SHA'
Assert-ReleaseVersion -Name 'Abbreviated commit' -CommitArg $commit.Substring(0, 39) -ExpectedCalls 0 `
    -ExpectedError 'Commit must be a lowercase 40-character SHA'

$previousCulture = [System.Globalization.CultureInfo]::CurrentCulture
try {
    [System.Globalization.CultureInfo]::CurrentCulture = [System.Globalization.CultureInfo]::GetCultureInfo('th-TH')
    Assert-ReleaseVersion -Name 'Invariant date and sequence' -DateTags 'v26.12.30.9' -Expected 'v26.12.30.10'
} finally {
    [System.Globalization.CultureInfo]::CurrentCulture = $previousCulture
}

Write-Information -MessageData 'Release version tests passed' -InformationAction Continue
