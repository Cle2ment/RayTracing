$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false

function Invoke-Xmake {
    & xmake @args
    if ($LASTEXITCODE -ne 0) {
        exit $LASTEXITCODE
    }
}

Push-Location -LiteralPath (Join-Path $PSScriptRoot '..')
try {
    foreach ($mode in 'debug', 'release') {
        Invoke-Xmake f -m $mode -y
        Invoke-Xmake build RayTracing
        # Close the window after manual verification to continue.
        Invoke-Xmake run RayTracing
    }
} finally {
    Pop-Location
}
