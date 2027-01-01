# Stage only the Windows release payload, never the entire build tree.
#Requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [string] $Destination
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$bin = Join-Path $root 'build\windows\x64\release'
$target = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Destination)
if (Test-Path -LiteralPath $target) { throw "Choose a new package directory: $target" }

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if ($LASTEXITCODE -or !$vs) { throw 'MSVC build tools not found' }
$dumpbin = Get-ChildItem "$vs\VC\Tools\MSVC\*\bin\Hostx64\x64\dumpbin.exe" -File |
    Sort-Object FullName -Descending | Select-Object -First 1
$crt = Get-ChildItem "$vs\VC\Redist\MSVC\*\x64\Microsoft.VC*.CRT" -Directory |
    Sort-Object FullName -Descending | Select-Object -First 1
if (!$dumpbin -or !$crt) { throw 'Install the MSVC x64 toolchain and redistributable files' }

# Rebuild the release targets here; the compilation database alone cannot
# tie yesterday's binaries to the checkout whose SHA is recorded below.
$sha = git -C $root rev-parse HEAD
if ($LASTEXITCODE) { throw 'Cannot identify the source revision' }
$changes = git -C $root status --porcelain=v1 --untracked-files=normal --ignore-submodules=none
if ($LASTEXITCODE) { throw 'Cannot check the source tree' }
Push-Location -LiteralPath $root
try {
    xmake f -m release --rt_cuda=on --rt_rgbe=cpp --rt_light_sampling=independent --rt_sphere_simd=detect -y
    if ($LASTEXITCODE) { throw 'Release configuration failed' }
    foreach ($program in 'peanut-editor', 'peanut-cli', 'peanut-spheres') {
        xmake build -r $program
        if ($LASTEXITCODE) { throw "Release build failed: $program" }
    }
} finally {
    Pop-Location
}

$commands = Get-Content -LiteralPath "$root\compile_commands.json" -Raw | ConvertFrom-Json
$spheres = $commands | Where-Object {
    ('/' + $_.file.Replace('\', '/')) -like '*/examples/spheres/src/CUDARenderer.cu' -and
    $_.arguments -contains '-DPN_PLATFORM_WINDOWS'
} | Select-Object -First 1
$studio = $commands | Where-Object {
    ('/' + $_.file.Replace('\', '/')) -like '*/src/editor/DisplayKernel.cu'
} | Select-Object -First 1
if (!$studio -or $studio.arguments -notcontains '-DPN_OPTIX' -or
    !$spheres -or $spheres.arguments -notcontains '-DPN_RELEASE' -or
    $spheres.arguments -notcontains '-DPN_CUDA' -or $spheres.arguments -notcontains '-DPN_OPTIX') {
    throw 'Reconfigure and build the Release RTX targets before packaging'
}
$cudaBin = Split-Path -Parent $studio.arguments[0]
$packages = foreach ($manifest in 'tools\peanut-assets\Cargo.toml', 'src\ui\Cargo.toml') {
    $metadata = cargo +stable metadata --format-version 1 --locked --offline `
        --filter-platform x86_64-pc-windows-msvc --manifest-path "$root\$manifest"
    if ($LASTEXITCODE) { throw "Build the locked dependencies for $manifest first" }
    ($metadata | ConvertFrom-Json).packages | Where-Object source
}
$packages = @($packages | Sort-Object id -Unique)

$stage = Join-Path (Split-Path -Parent $target) ('.peanut-stage-' + [guid]::NewGuid())
$null = New-Item -ItemType Directory -Path $stage
try {
    # Resolve the full PE import graph, not just the executable imports.
    # System APIs, the Vulkan loader and the NVIDIA driver stay on the host.
    $external = @(
        'KERNEL32.dll', 'ntdll.dll', 'ADVAPI32.dll', 'USER32.dll', 'SHELL32.dll',
        'GDI32.dll', 'IMM32.dll', 'ole32.dll', 'bcrypt.dll', 'bcryptprimitives.dll', 'CFGMGR32.dll',
        'vulkan-1.dll', 'nvcuda.dll', 'nvoptix.dll'
    )
    $pending = [Collections.Generic.Queue[string]]::new()
    foreach ($name in 'peanut-editor.exe', 'peanut.exe', 'peanut-assets.exe', 'peanut-spheres.exe') {
        Copy-Item -LiteralPath (Join-Path $bin $name) -Destination $stage
        $pending.Enqueue($name)
    }
    while ($pending.Count) {
        $image = $pending.Dequeue()
        $deps = & $dumpbin.FullName /nologo /dependents (Join-Path $stage $image)
        if ($LASTEXITCODE) { throw "Cannot inspect $image" }
        # /DEPENDENTS indents module names below each dependency heading,
        # including delay-load imports. Do not silently drop non-DLL suffixes.
        $inList = $false
        $imports = @(foreach ($line in $deps) {
            if ($line -match '^  \S') {
                $inList = $line -match '[:\uFF1A]\s*$'
            } elseif ($inList -and $line.Trim()) {
                $line.Trim()
            }
        })
        if (!$imports) { throw "No runtime imports found in $image" }
        foreach ($name in $imports) {
            if ($name -in $external -or $name -match '^api-ms-win-(core|crt)-[a-z0-9-]+\.dll$') { continue }
            if ($name -match '^(msvcp140|vcruntime140|concrt140)(_[a-z0-9_]+)?\.dll$') {
                $dir = $crt.FullName
            } elseif ($name -match '^cudart64_[0-9]+\.dll$') {
                $dir = Join-Path $cudaBin 'x64'
            } else {
                throw "Unclassified runtime dependency: $image imports $name"
            }
            if (Test-Path -LiteralPath (Join-Path $stage $name) -PathType Leaf) { continue }
            Copy-Item -LiteralPath (Join-Path $dir $name) -Destination $stage
            $pending.Enqueue($name)
        }
    }
    $ptx = Get-Item -LiteralPath "$bin\Probe.ptx"
    if (!$ptx.Length) { throw 'Empty Probe.ptx' }
    Copy-Item -LiteralPath $ptx.FullName, "$root\LICENSE" -Destination $stage

    $licenses = New-Item -ItemType Directory -Path "$stage\licenses"
    Copy-Item -LiteralPath "$root\Peanut\LICENSE.txt" -Destination "$licenses\Peanut.txt"
    Copy-Item -LiteralPath "$root\docs\third-party-notices.txt" -Destination $licenses
    foreach ($package in $packages) {
        $dir = Split-Path -Parent $package.manifest_path
        $files = @(Get-ChildItem -LiteralPath $dir -File | Where-Object Name -Match '^(LICEN[CS]E|COPYING|NOTICE)')
        # AccessKit publishes the license at the workspace root, outside these four crate archives.
        if (!$files -and $package.name -in 'accesskit', 'accesskit_consumer', 'accesskit_windows', 'accesskit_winit' -and
            $package.license -in 'Apache-2.0', 'MIT OR Apache-2.0') {
            $files = @(Get-Item -LiteralPath "$root\docs\licenses\AccessKit-APACHE.txt")
        }
        if (!$files) { throw "Missing license for $($package.name)" }
        $crate = New-Item -ItemType Directory -Path "$licenses\$($package.name)-$($package.version)"
        $files | Copy-Item -Destination $crate
    }
    $revision = git -C $root rev-parse HEAD
    if ($LASTEXITCODE -or $revision -cne $sha) { throw 'Source revision changed while packaging' }
    $after = git -C $root status --porcelain=v1 --untracked-files=normal --ignore-submodules=none
    if ($LASTEXITCODE) { throw 'Cannot recheck the source tree' }
    @(
        "build_date=$([DateTime]::UtcNow.ToString('yyyy-MM-ddTHH:mm:ssZ'))"
        "commit_sha=$sha"
        "source_dirty=$([bool]($changes -or $after))"
        'entry=peanut-editor.exe'
        'pn_cuda=True'
        'pn_optix=True'
        "pn_sphere_zig=$($spheres.arguments -contains '-DPN_SPHERE_ZIG')"
    ) | Set-Content -LiteralPath "$stage\build-info.txt" -Encoding utf8
    $sums = Get-ChildItem -LiteralPath $stage -File -Recurse -Force | ForEach-Object {
        $relative = [IO.Path]::GetRelativePath($stage, $_.FullName).Replace('\', '/')
        "$((Get-FileHash -LiteralPath $_.FullName).Hash)  $relative"
    }
    $sums | Sort-Object | Set-Content -LiteralPath "$stage\SHA256SUMS" -Encoding utf8
    & "$PSScriptRoot\Test-StudioPackage.ps1" -Directory $stage
    [System.IO.Directory]::Move($stage, $target)
    Write-Information -MessageData "Staged Peanut Studio: $target" -InformationAction Continue
} finally {
    if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
}
