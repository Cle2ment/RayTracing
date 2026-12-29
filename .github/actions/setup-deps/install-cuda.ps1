# Assemble the Windows toolchain from NVIDIA's compiler and runtime archives only.
# Cache downloads, not executables: verify every archive again on cache hits.
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$version = '13.5.0'
$manifestHash = '401529E951B845788177F999C0756C520C4D0DB1CD4CD05C0A295E331884B596'
$base = 'https://developer.download.nvidia.com/compute/cuda/redist'
$cache = Join-Path $env:RUNNER_TEMP 'cuda-redist'
$cuda = Join-Path $env:RUNNER_TEMP 'cuda\v13.5'
New-Item -ItemType Directory -Force $cache | Out-Null
New-Item -ItemType Directory $cuda | Out-Null

function Get-VerifiedFile($path, $name, $sha256) {
    $dest = Join-Path $cache $name
    if (-not (Test-Path -LiteralPath $dest -PathType Leaf)) {
        Invoke-WebRequest "$base/$path" -OutFile $dest -MaximumRetryCount 2
    }
    if ((Get-FileHash -LiteralPath $dest -Algorithm SHA256).Hash -ne $sha256) {
        throw "CUDA checksum mismatch: $name"
    }
    return $dest
}

$manifest = Get-VerifiedFile -Path "redistrib_$version.json" -Name 'manifest.json' -Sha256 $manifestHash
$release = Get-Content -LiteralPath $manifest -Raw | ConvertFrom-Json
if ($release.release_label -ne $version) { throw "Expected CUDA $version" }

foreach ($name in 'cuda_nvcc', 'cuda_crt', 'cuda_cudart', 'libnvvm', 'cccl') {
    $component = $release.$name.'windows-x86_64'
    $archive = Get-VerifiedFile -Path $component.relative_path -Name "$name.zip" -Sha256 $component.sha256
    Write-Information -MessageData "Extracting $name $($release.$name.version)" -InformationAction Continue
    & "$env:SystemRoot\System32\tar.exe" -xf $archive -C $cuda --strip-components 1
    if ($LASTEXITCODE) { throw "Failed to extract $name" }
    Rename-Item -LiteralPath "$cuda\LICENSE" -NewName "LICENSE-$name"
}

$nvccVersion = & "$cuda\bin\nvcc.exe" --version
if ($LASTEXITCODE -ne 0 -or -not ($nvccVersion -match '\bV13\.5\.37\b')) {
    throw "Unexpected nvcc version: $nvccVersion"
}
$nvccVersion
"CUDA_PATH=$cuda" >> $env:GITHUB_ENV
"CUDA_TOOLKIT_VERSION=$version" >> $env:GITHUB_ENV
"$cuda\bin" >> $env:GITHUB_PATH
"$cuda\bin\x64" >> $env:GITHUB_PATH
