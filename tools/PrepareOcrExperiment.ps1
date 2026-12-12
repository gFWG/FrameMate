param(
    [switch]$Offline
)

$ErrorActionPreference = 'Stop'
$root = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../out/ocr-deps'))

$files = @(
    @{
        Path = 'model/det/inference.onnx'
        Url = 'https://huggingface.co/PaddlePaddle/PP-OCRv6_small_det_onnx/resolve/28fe5895c24fd108c19eb3e8479f4ab385fbfc62/inference.onnx'
        Size = 9880512
        Sha256 = 'd73e0058b7a8086bbd57f3d10b8bcd4ff95363f67e06e2762b5e814fe9c9410e'
    },
    @{
        Path = 'model/det/inference.yml'
        Url = 'https://huggingface.co/PaddlePaddle/PP-OCRv6_small_det_onnx/resolve/28fe5895c24fd108c19eb3e8479f4ab385fbfc62/inference.yml'
        Size = 885
        Sha256 = '193f435274bf9f0b5f71a929bbfbcf148282df7e633b34e7c373e8f44741b516'
    },
    @{
        Path = 'model/rec/inference.onnx'
        Url = 'https://huggingface.co/PaddlePaddle/PP-OCRv6_small_rec_onnx/resolve/b8f84f0b80c529de40b4fbb3544b84fa7233a513/inference.onnx'
        Size = 21159378
        Sha256 = '5435fd747c9e0efe15a96d0b378d5bd157e9492ed8fd80edf08f30d02fa24634'
    },
    @{
        Path = 'model/rec/inference.yml'
        Url = 'https://huggingface.co/PaddlePaddle/PP-OCRv6_small_rec_onnx/resolve/b8f84f0b80c529de40b4fbb3544b84fa7233a513/inference.yml'
        Size = 150579
        Sha256 = 'ab078671bb49f06228eadccd34f1bb501e157f7a047095ffb943ba81512c77d1'
    },
    @{
        Path = 'onnxruntime-win-x64-1.23.2.zip'
        Url = 'https://github.com/microsoft/onnxruntime/releases/download/v1.23.2/onnxruntime-win-x64-1.23.2.zip'
        Size = 78127794
        Sha256 = '0b38df9af21834e41e73d602d90db5cb06dbd1ca618948b8f1d66d607ac9f3cd'
    },
    @{
        Path = 'opencv-4.12.0-windows.exe'
        Url = 'https://github.com/opencv/opencv/releases/download/4.12.0/opencv-4.12.0-windows.exe'
        Size = 186838616
        Sha256 = 'b753b14d880b9bc8d89d6acd3b665c040baec0211078435432fcae117db707af'
    }
)

function Assert-OcrFile($path, $entry) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Missing file: $path"
    }
    if ((Get-Item -LiteralPath $path).Length -ne $entry.Size -or
        (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash -ne $entry.Sha256) {
        throw "Invalid size or SHA-256: $path"
    }
}

foreach ($entry in $files) {
    $path = Join-Path $root $entry.Path
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        if ($Offline) { throw "Missing file in offline mode: $path" }
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $path) | Out-Null
        $temporary = "$path.$([guid]::NewGuid().ToString('N')).part"
        try {
            Invoke-WebRequest -Uri $entry.Url -OutFile $temporary
            Assert-OcrFile $temporary $entry
            Move-Item -LiteralPath $temporary -Destination $path
        } finally {
            if (Test-Path -LiteralPath $temporary -PathType Leaf) {
                Remove-Item -LiteralPath $temporary
            }
        }
    }
    Assert-OcrFile $path $entry
    Write-Output "Verified $($entry.Path)"
}

$archives = @(
    @{
        File = 'onnxruntime-win-x64-1.23.2.zip'
        Directory = 'onnxruntime-win-x64-1.23.2'
        Members = @()
    },
    @{
        File = 'opencv-4.12.0-windows.exe'
        Directory = 'opencv'
        Members = @(
            'opencv/build/include',
            'opencv/build/x64/vc16/lib',
            'opencv/build/x64/vc16/bin/opencv_world4120.dll',
            'opencv/build/x64/vc16/bin/opencv_world4120d.dll'
        )
    }
)
foreach ($archive in $archives) {
    $directory = Join-Path $root $archive.Directory
    if (-not (Test-Path -LiteralPath $directory -PathType Container)) {
        & tar.exe -xf (Join-Path $root $archive.File) -C $root @($archive.Members)
        if ($LASTEXITCODE -ne 0) { throw "Could not extract $($archive.File)" }
    }
}

$opencvLicense = Join-Path $root 'opencv/build/LICENSE'
$opencvThirdParty = Join-Path $root 'opencv/build/etc/licenses'
if (-not (Test-Path -LiteralPath $opencvLicense -PathType Leaf) -or
    -not (Test-Path -LiteralPath $opencvThirdParty -PathType Container)) {
    & tar.exe -xf (Join-Path $root 'opencv-4.12.0-windows.exe') -C $root `
        'opencv/build/LICENSE' 'opencv/build/etc/licenses'
    if ($LASTEXITCODE -ne 0) { throw 'Could not extract OpenCV licenses' }
}

$required = @(
    'onnxruntime-win-x64-1.23.2/include/onnxruntime_cxx_api.h',
    'onnxruntime-win-x64-1.23.2/lib/onnxruntime.lib',
    'onnxruntime-win-x64-1.23.2/lib/onnxruntime.dll',
    'opencv/build/include/opencv2/core.hpp',
    'opencv/build/include/opencv2/imgproc.hpp',
    'opencv/build/include/opencv2/photo.hpp',
    'opencv/build/x64/vc16/lib/opencv_world4120.lib',
    'opencv/build/x64/vc16/lib/opencv_world4120d.lib',
    'opencv/build/x64/vc16/bin/opencv_world4120.dll',
    'opencv/build/x64/vc16/bin/opencv_world4120d.dll'
)
foreach ($relative in $required) {
    if (-not (Test-Path -LiteralPath (Join-Path $root $relative) -PathType Leaf)) {
        throw "Extracted SDK is incomplete: $relative"
    }
}
Write-Output "OCR experiment dependencies ready at $root"
