# Run on an unlocked Windows desktop with a staged Release. Restrict only the
# newly created copy, never the caller's stage or a pre-existing directory.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Stage, [Parameter(Mandatory)][string]$CMake)
$ErrorActionPreference = 'Stop'
$stageDir = (Resolve-Path -LiteralPath $Stage).Path
$cmakeExe = (Resolve-Path -LiteralPath $CMake).Path
$launcher = Join-Path $PSScriptRoot 'LaunchStage.cmake'
$verify = Join-Path $PSScriptRoot 'VerifyStage.cmake'
& $cmakeExe "-Dstage=$stageDir" -P $verify
if ($LASTEXITCODE) { throw 'The input stage failed verification.' }

$parent = [IO.Path]::GetDirectoryName($stageDir)
$copy = Join-Path $parent ('MyASR ' + [char]0x6D4B + [char]0x8BD5 + ' ' + [guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Path $copy -ErrorAction Stop
try {
    Get-ChildItem -LiteralPath $stageDir -Force | Copy-Item -Destination $copy -Recurse
    $deleteProbe = Join-Path $copy 'resources/delete-probe'
    [IO.File]::WriteAllText($deleteProbe, 'deny')
    $original = Get-Acl -LiteralPath $copy
    $restricted = Get-Acl -LiteralPath $copy
    $user = [Security.Principal.WindowsIdentity]::GetCurrent().User
    $rights = [Security.AccessControl.FileSystemRights]'Write,Delete,DeleteSubdirectoriesAndFiles'
    $rule = [Security.AccessControl.FileSystemAccessRule]::new($user,$rights,
        [Security.AccessControl.InheritanceFlags]'ContainerInherit,ObjectInherit',
        [Security.AccessControl.PropagationFlags]::None,[Security.AccessControl.AccessControlType]::Deny)
    $restricted.AddAccessRule($rule)
    try {
        Set-Acl -LiteralPath $copy -AclObject $restricted
        foreach ($where in @($copy,(Join-Path $copy 'resources'))) {
            try {
                [IO.File]::WriteAllText((Join-Path $where 'write-probe'), 'deny')
                throw "The copy is still writable: $where"
            } catch [UnauthorizedAccessException] {
                Write-Output "NTFS denied writing in $where"
            }
        }
        try {
            [IO.File]::Delete($deleteProbe)
            throw 'The disposable resource file could be deleted.'
        } catch [UnauthorizedAccessException] {
            Write-Output 'NTFS denied deleting the disposable resource file.'
        }
        foreach ($renderer in 'd3d11','software') {
            & $cmakeExe "-Dstage=$copy" "-Drenderer=$renderer" -P $launcher
            if ($LASTEXITCODE) { throw "Read-only $renderer check failed." }
        }
    } finally {
        Set-Acl -LiteralPath $copy -AclObject $original
    }
    # Simulate a CPU on which the preferred plugin cannot be selected.
    Rename-Item -LiteralPath (Join-Path $copy 'ggml-cpu-haswell.dll') -NewName 'haswell.disabled'
    & $cmakeExe "-Dstage=$copy" -Drenderer=software -P $launcher
    if ($LASTEXITCODE) { throw 'The SSE4.2 fallback check failed.' }
    Write-Output 'Package fallback VAD inference passed with only the SSE4.2 plugin available.'
} finally {
    $absolute = (Resolve-Path -LiteralPath $copy).Path
    if ($absolute -ne $copy -or [IO.Path]::GetDirectoryName($absolute) -ne $parent -or $absolute -eq $stageDir) {
        throw 'Unexpected disposable directory; cleanup stopped.'
    }
    Remove-Item -LiteralPath $absolute -Recurse -Force
}
