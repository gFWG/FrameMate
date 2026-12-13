param(
    [switch]$Offline,
    [int]$Parallel = 4
)

$ErrorActionPreference = 'Stop'
if ($Parallel -lt 1) { throw 'Parallel must be positive.' }
$root = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../out/ocr-compact'))
$archive = Join-Path $root 'opencv-4.12.0-source.tar.gz'
$source = Join-Path $root 'opencv-4.12.0'
$build = Join-Path $root 'ninja-build'
$install = Join-Path $root 'opencv/build'
$digest = '44c106d5bb47efec04e531fd93008b3fcd1d27138985c5baf4eafac0e1ec9e9d'
$url = 'https://codeload.github.com/opencv/opencv/tar.gz/refs/tags/4.12.0'
New-Item -ItemType Directory -Force -Path $root | Out-Null
if (-not (Test-Path -LiteralPath $archive -PathType Leaf)) {
    if ($Offline) { throw "Missing offline OpenCV source archive: $archive" }
    $temporary = "$archive.$([guid]::NewGuid().ToString('N')).part"
    try {
        Invoke-WebRequest -Uri $url -OutFile $temporary
        if ((Get-FileHash -LiteralPath $temporary -Algorithm SHA256).Hash -ne $digest) {
            throw 'Incorrect OpenCV source archive SHA-256.'
        }
        Move-Item -LiteralPath $temporary -Destination $archive
    } finally {
        if (Test-Path -LiteralPath $temporary -PathType Leaf) { Remove-Item -LiteralPath $temporary }
    }
}
if ((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash -ne $digest) {
    throw "Incorrect OpenCV source archive SHA-256: $archive"
}
if (-not (Test-Path -LiteralPath (Join-Path $source 'CMakeLists.txt') -PathType Leaf)) {
    & tar.exe -xf $archive -C $root
    if ($LASTEXITCODE -ne 0) { throw 'Could not extract OpenCV source.' }
}

# A developer shell supplies cmake and the selected Visual Studio 2022 kit.
& cmake -S $source -B $build -G 'Ninja Multi-Config' `
    "-DCMAKE_INSTALL_PREFIX=$install" '-DBUILD_LIST=core,imgproc,photo,world' `
    '-DOPENCV_VCSVERSION=4.12.0' `
    -DBUILD_opencv_world=ON -DBUILD_SHARED_LIBS=ON `
    -DBUILD_TESTS=OFF -DBUILD_PERF_TESTS=OFF -DBUILD_EXAMPLES=OFF -DBUILD_opencv_apps=OFF `
    -DBUILD_JAVA=OFF -DBUILD_opencv_python2=OFF -DBUILD_opencv_python3=OFF `
    -DWITH_IPP=OFF -DWITH_OPENCL=OFF -DWITH_CUDA=OFF -DWITH_FFMPEG=OFF `
    -DWITH_MSMF=OFF -DWITH_DSHOW=OFF -DWITH_OPENEXR=OFF -DWITH_PROTOBUF=OFF `
    -DBUILD_opencv_imgcodecs=OFF -DBUILD_opencv_highgui=OFF -DBUILD_opencv_gapi=OFF `
    -DOPENCV_MSVC_PARALLEL=1
if ($LASTEXITCODE -ne 0) { throw 'OpenCV configuration failed.' }
foreach ($configuration in @('Release', 'Debug')) {
    & cmake --build $build --config $configuration --target install --parallel $Parallel
    if ($LASTEXITCODE -ne 0) { throw "OpenCV $configuration build or installation failed." }
}
$releaseDll = Join-Path $install 'x64/vc17/bin/opencv_world4120.dll'
$debugDll = Join-Path $install 'x64/vc17/bin/opencv_world4120d.dll'
foreach ($path in @($releaseDll, $debugDll)) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Missing OpenCV DLL: $path" }
}
$hashes = @(
    (Get-FileHash -LiteralPath $releaseDll -Algorithm SHA256).Hash.ToLowerInvariant()
    (Get-FileHash -LiteralPath $debugDll -Algorithm SHA256).Hash.ToLowerInvariant()
)
[System.IO.File]::WriteAllLines((Join-Path $install 'myasr-opencv-sha256.txt'), $hashes)
Write-Output "Compact OpenCV installed to $install"
