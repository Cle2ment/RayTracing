param([string]$CacheDirectory)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue' # Avoid slow per-chunk updates in Windows PowerShell.
$bin = Join-Path $PSScriptRoot '..\vendor\ispc\bin'
$compiler = Join-Path $bin 'ispc.exe'
if (Test-Path -LiteralPath $compiler -PathType Leaf) {
    Write-Information -MessageData '[ISPC] Keeping existing vendor/ispc/bin/ispc.exe.' -InformationAction Continue
    return
}

$version = '1.30.0'
$package = "ispc-v$version-windows"
$url = "https://github.com/ispc/ispc/releases/download/v$version/$package.zip"
# GitHub release asset digest: https://api.github.com/repos/ispc/ispc/releases/assets/350716408
$sha256 = 'e126a78fd15f12475bac6204f2536b3986e07973127e4f8e7336c3d304c4a69f'

$id = [guid]::NewGuid().ToString('N')
$download = $null
$stagedCompiler = $null
$cache = $null
if ($CacheDirectory) {
    $cache = Join-Path $CacheDirectory "$package.zip"
}

try {
    if ($cache -and (Test-Path -LiteralPath $cache)) {
        Write-Information -MessageData "[ISPC] Verifying cached $package.zip." -InformationAction Continue
        $archive = $cache
    } else {
        $downloadDirectory = [IO.Path]::GetTempPath()
        if ($CacheDirectory) {
            [IO.Directory]::CreateDirectory($CacheDirectory) | Out-Null
            $downloadDirectory = $CacheDirectory
        }
        $download = Join-Path $downloadDirectory "$package-$id.tmp"
        Write-Information -MessageData "[ISPC] Downloading $package.zip." -InformationAction Continue
        Invoke-WebRequest -Uri $url -UseBasicParsing -OutFile $download -TimeoutSec 120
        $archive = $download
    }

    Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
    $stream = [IO.File]::OpenRead($archive)
    try {
        $hasher = [Security.Cryptography.SHA256]::Create()
        try {
            $actual = [BitConverter]::ToString($hasher.ComputeHash($stream)).Replace('-', '')
        } finally {
            $hasher.Dispose()
        }
        if ($actual -ne $sha256) {
            throw "ISPC SHA256 mismatch for '$archive': expected $sha256, got $actual. Archive not used."
        }
        $stream.Position = 0
        $zip = [IO.Compression.ZipArchive]::new($stream, [IO.Compression.ZipArchiveMode]::Read, $true)
        try {
            $entry = $zip.GetEntry("$package/bin/ispc.exe")
            if ($null -eq $entry) { throw "ISPC compiler not found in '$archive'." }

            [IO.Directory]::CreateDirectory($bin) | Out-Null
            $stagedCompiler = Join-Path $bin "ispc-$id.tmp"
            [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $stagedCompiler)
        } finally {
            $zip.Dispose()
        }
    } finally {
        $stream.Dispose()
    }

    if ($download -and $cache) {
        [IO.File]::Move($download, $cache)
    }
    # Publish the complete executable without replacing a file created by another install.
    [IO.File]::Move($stagedCompiler, $compiler)
    Write-Information -MessageData "[ISPC] Installed $version to vendor/ispc/bin/ispc.exe." -InformationAction Continue
} finally {
    foreach ($temporaryFile in @($download, $stagedCompiler)) {
        if ($temporaryFile -and (Test-Path -LiteralPath $temporaryFile -PathType Leaf)) {
            Remove-Item -LiteralPath $temporaryFile
        }
    }
}
