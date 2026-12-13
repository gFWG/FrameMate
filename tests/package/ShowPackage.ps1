param([Parameter(Mandatory)][string]$Executable,
      [Parameter(Mandatory)][ValidateSet('d3d11','software')][string]$Renderer)
$ErrorActionPreference = 'Stop'
$start = [Diagnostics.ProcessStartInfo]::new()
$start.FileName = (Resolve-Path -LiteralPath $Executable).Path
$start.Arguments = "--verify-package $Renderer"
$start.WorkingDirectory = $env:SystemRoot
$start.UseShellExecute = $true
$start.WindowStyle = [Diagnostics.ProcessWindowStyle]::Normal
$process = [Diagnostics.Process]::Start($start)
try {
    if (!$process.WaitForExit(35000)) {
        $process.Kill()
        $process.WaitForExit()
        throw 'FrameMate package check exceeded 35 seconds.'
    }
    exit $process.ExitCode
} finally {
    $process.Dispose()
}
