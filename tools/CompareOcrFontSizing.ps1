param(
    [string]$OutputDirectory = "out/ocr-font-comparison",
    [string]$WorkDirectory = "out/ocr-font-comparison-work"
)
$ErrorActionPreference = "Stop"
$repo = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$cache = Join-Path $repo "out/build/win-x64/CMakeCache.txt"
$qtLine = Select-String -Path $cache -Pattern '^Qt6_DIR:PATH=(.*)$'
if (-not $qtLine) { throw "Configure the win-x64 preset first." }
$qt = $qtLine.Matches.Groups[1].Value -replace '/lib/cmake/Qt6$', ''
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$vs = & $vswhere -latest -products '*' -property installationPath
if (-not $vs) { throw "Visual Studio is unavailable." }
$vsdev = Join-Path $vs 'Common7/Tools/VsDevCmd.bat'
$work = Join-Path $repo $WorkDirectory
$output = Join-Path $repo $OutputDirectory
$null = New-Item -ItemType Directory -Path $work -Force
$null = New-Item -ItemType Directory -Path $output -Force
$legacyHeader = (& git -C $repo show '6077ccd:src/desktop/OcrLayout.h') -join "`n"
if ($LASTEXITCODE -ne 0) { throw "Cannot read the old layout header." }
$legacyCpp = (& git -C $repo show '6077ccd:src/desktop/OcrLayout.cpp') -join "`n"
if ($LASTEXITCODE -ne 0) { throw "Cannot read the old layout implementation." }
$legacyHeader = $legacyHeader.Replace('OcrStyle', 'LegacyOcrStyle').Replace('OcrLayout', 'LegacyOcrLayout')
$legacyCpp = $legacyCpp.Replace('desktop/OcrLayout.h', 'OcrLayout.h').Replace('OcrStyle', 'LegacyOcrStyle').Replace('OcrLayout', 'LegacyOcrLayout')
[IO.File]::WriteAllText((Join-Path $work 'LegacyOcrLayout.h'), $legacyHeader, [Text.UTF8Encoding]::new($false))
[IO.File]::WriteAllText((Join-Path $work 'LegacyOcrLayout.cpp'), $legacyCpp, [Text.UTF8Encoding]::new($false))
$onnx = Join-Path $repo 'out/ocr-deps/onnxruntime-win-x64-1.23.2'
$opencv = Join-Path $repo 'out/ocr-compact/opencv/build'
$onnxDll = Join-Path $onnx 'lib/onnxruntime.dll'
Copy-Item -LiteralPath $onnxDll -Destination (Join-Path $work 'onnxruntime.dll') -Force
$env:MYASR_COMPARE_QT = $qt
$env:MYASR_COMPARE_REPO = $repo
$env:MYASR_COMPARE_WORK = $work
$env:MYASR_COMPARE_ONNX = $onnx
$env:MYASR_COMPARE_OPENCV = $opencv
$env:MYASR_COMPARE_OUTPUT = $output
$env:MYASR_COMPARE_VSDEV = $vsdev
$env:QT_PLUGIN_PATH = Join-Path $qt 'plugins'
# The Windows plugin loads the actual installed font database. The offscreen
# plugin on Windows can silently substitute missing-glyph boxes.
$env:QT_QPA_PLATFORM = 'windows'
$env:PATH = "$(Join-Path $qt 'bin');$(Join-Path $opencv 'x64/vc17/bin');$env:PATH"
$command = 'call "%MYASR_COMPARE_VSDEV%" -arch=x64 -host_arch=x64 >nul && cl.exe /nologo /EHsc /MD /std:c++20 /Zc:__cplusplus /permissive- /utf-8 /DNOMINMAX /I"%MYASR_COMPARE_REPO%\src" /I"%MYASR_COMPARE_WORK%" /I"%MYASR_COMPARE_QT%\include" /I"%MYASR_COMPARE_QT%\include\QtCore" /I"%MYASR_COMPARE_QT%\include\QtGui" /I"%MYASR_COMPARE_ONNX%\include" /I"%MYASR_COMPARE_OPENCV%\include" "%MYASR_COMPARE_REPO%\tests\ocr\FontComparison.cpp" "%MYASR_COMPARE_REPO%\src\ocr\SmallOcr.cpp" "%MYASR_COMPARE_REPO%\src\ocr\Restoration.cpp" "%MYASR_COMPARE_REPO%\src\desktop\OcrLayout.cpp" "%MYASR_COMPARE_WORK%\LegacyOcrLayout.cpp" /Fe:FontComparison.exe /link /LIBPATH:"%MYASR_COMPARE_QT%\lib" Qt6Core.lib Qt6Gui.lib "%MYASR_COMPARE_ONNX%\lib\onnxruntime.lib" "%MYASR_COMPARE_OPENCV%\x64\vc17\lib\opencv_world4120.lib" && FontComparison.exe "%MYASR_COMPARE_REPO%" "%MYASR_COMPARE_REPO%\out\ocr-deps\model" "%MYASR_COMPARE_OUTPUT%"'
Push-Location $work
try {
    & cmd.exe /d /c $command
    if ($LASTEXITCODE -ne 0) { throw "Comparison failed with exit code $LASTEXITCODE" }
} finally {
    Pop-Location
}
