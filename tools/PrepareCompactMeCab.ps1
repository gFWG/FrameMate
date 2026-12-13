param(
    [string]$Archive = "$PSScriptRoot/../out/mecab-v0.996.15.tar.gz",
    [string]$Output = "$PSScriptRoot/../out/compact-mecab",
    [switch]$Offline
)
$ErrorActionPreference = 'Stop'
$archiveHash = '241157080ff5c30d0c098229b5d26d59d5e8eb3557b57382f9813b2172194aba'
if (!(Test-Path -LiteralPath $Archive)) {
    if ($Offline) { throw "MeCab source archive is missing: $Archive" }
    $archiveParent = Split-Path -Parent ([IO.Path]::GetFullPath($Archive))
    New-Item -ItemType Directory -Path $archiveParent -Force | Out-Null
    $download = "$Archive.download"
    Invoke-WebRequest -Uri 'https://codeload.github.com/shogo82148/mecab/tar.gz/refs/tags/v0.996.15' -OutFile $download
    if ((Get-FileHash -LiteralPath $download -Algorithm SHA256).Hash.ToLowerInvariant() -ne $archiveHash) {
        throw "Downloaded MeCab source archive failed SHA-256 verification: $download"
    }
    Move-Item -LiteralPath $download -Destination $Archive
}
if ((Get-FileHash -LiteralPath $Archive -Algorithm SHA256).Hash.ToLowerInvariant() -ne $archiveHash) {
    throw "Incorrect MeCab source archive SHA-256: $Archive"
}
New-Item -ItemType Directory -Force -Path $Output | Out-Null
$outputPath = (Resolve-Path -LiteralPath $Output).Path
tar -xzf $Archive -C $outputPath 'mecab-0.996.15/mecab'
if ($LASTEXITCODE -ne 0) { throw 'Cannot extract MeCab source archive.' }
$source = Join-Path $outputPath 'mecab-0.996.15/mecab/src'
Copy-Item -LiteralPath "$PSScriptRoot/mecab/MyASRCompressed.cpp" -Destination $source -Force
Get-ChildItem -LiteralPath "$PSScriptRoot/mecab" -Filter '*.h' -File | Copy-Item -Destination $source -Force

function Replace-Once([string]$file, [string]$old, [string]$replacement) {
    $path = Join-Path $source $file
    $text = [IO.File]::ReadAllText($path).Replace("`r`n", "`n")
    $old = $old.Replace("`r`n", "`n")
    $replacement = $replacement.Replace("`r`n", "`n")
    $position = $text.IndexOf($old, [StringComparison]::Ordinal)
    if ($position -lt 0 -or $text.IndexOf($old, $position + $old.Length, [StringComparison]::Ordinal) -ge 0) {
        throw "Expected exactly one patch location in $file"
    }
    $text = $text.Substring(0, $position) + $replacement + $text.Substring($position + $old.Length)
    [IO.File]::WriteAllText($path, $text, [Text.UTF8Encoding]::new($false))
}

Replace-Once 'mmap.h' '#include "common.h"' @'
#include "common.h"
#include "MyASRCompressed.h"
'@
Replace-Once 'mmap.h' '  HANDLE hMap;' @'
  HANDLE hMap;
  bool heapOwned;
'@
Replace-Once 'mmap.h' '    hFile = CreateFile(WPATH(filename), mode1, FILE_SHARE_READ, 0,' @'
    if (std::strcmp(mode, "r") == 0) {
      unsigned char *data = 0;
      size_t bytes = 0;
      const int status = myasrLoadCompressed(filename, &data, &bytes);
      CHECK_FALSE(status >= 0) << "invalid compressed dictionary: " << filename;
      if (status == 1) {
        text = reinterpret_cast<T *>(data);
        length = bytes;
        heapOwned = true;
        return true;
      }
    }

    hFile = CreateFile(WPATH(filename), mode1, FILE_SHARE_READ, 0,
'@
Replace-Once 'mmap.h' '    if (text) { ::UnmapViewOfFile(text); }' @'
    if (text) {
      if (heapOwned) delete[] reinterpret_cast<unsigned char *>(text);
      else ::UnmapViewOfFile(text);
    }
    heapOwned = false;
'@
Replace-Once 'mmap.h' '  Mmap(): text(0), hFile(INVALID_HANDLE_VALUE), hMap(0) {}' '  Mmap(): text(0), hFile(INVALID_HANDLE_VALUE), hMap(0), heapOwned(false) {}'
Replace-Once 'mmap.h' '  size_t file_size()          { return length; }' @'
  size_t file_size()          { return length; }
  bool verified_compact() const { return heapOwned; }
'@

Replace-Once 'viterbi.cpp' '#include "viterbi.h"' @'
#include "viterbi.h"
#include "MyASRCompressed.h"
'@
Replace-Once 'viterbi.cpp' 'bool Viterbi::open(const Param &param) {' @'
bool Viterbi::open(const Param &param) {
  MyASRLoadScope dictionaryLoad;
'@

. "$PSScriptRoot/mecab/PatchMatrix.ps1"
. "$PSScriptRoot/mecab/PatchSystem.ps1"

$makefile = [IO.File]::ReadAllText((Join-Path $source 'Makefile.msvc.in'))
# This DLL uses thread-local state spanning tokenizer and connector open.
$makefile = $makefile.Replace(' /GA ', ' ')
$makefile = $makefile.Replace('@DIC_VERSION@', '102').Replace('@VERSION@', '0.996.15')
$makefile = $makefile.Replace(' ADVAPI32.LIB', ' ADVAPI32.LIB CABINET.LIB BCRYPT.LIB')
$makefile = $makefile.Replace('OBJ =   feature_index.obj', 'OBJ =   MyASRCompressed.obj feature_index.obj')
[IO.File]::WriteAllText((Join-Path $source 'Makefile.msvc'), $makefile, [Text.Encoding]::ASCII)
$vsDevCmd = $null
if ($env:VSCMD_ARG_TGT_ARCH -ne 'x64' -or !(Get-Command nmake.exe -ErrorAction SilentlyContinue)) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
    if (!(Test-Path -LiteralPath $vswhere)) { throw 'Visual Studio Installer vswhere.exe not found.' }
    $installation = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if ($LASTEXITCODE -ne 0 -or !$installation) { throw 'Visual Studio C++ tools not found.' }
    $vsDevCmd = Join-Path $installation 'Common7/Tools/VsDevCmd.bat'
    if (!(Test-Path -LiteralPath $vsDevCmd)) { throw "VsDevCmd.bat not found: $vsDevCmd" }
}
Push-Location $source
try {
    if ($vsDevCmd) {
        $command = 'call "{0}" -arch=x64 -host_arch=x64 && nmake.exe /a /nologo /f Makefile.msvc libmecab' -f $vsDevCmd
        & cmd.exe /d /c $command
    } else {
        & nmake.exe /a /nologo /f Makefile.msvc libmecab
    }
    if ($LASTEXITCODE -ne 0) { throw 'MeCab build failed.' }
} finally { Pop-Location }
Copy-Item -LiteralPath (Join-Path $source 'libmecab.dll'), (Join-Path $source 'libmecab.lib'), (Join-Path $source 'mecab.h'), (Join-Path $source '../BSD') -Destination $outputPath -Force
$dllHash = (Get-FileHash -LiteralPath (Join-Path $outputPath 'libmecab.dll') -Algorithm SHA256).Hash.ToLowerInvariant()
[IO.File]::WriteAllText((Join-Path $outputPath 'myasr-mecab-sha256.txt'), "$dllHash`n", [Text.Encoding]::ASCII)
Write-Host "Built MeCab $dllHash in $outputPath"
