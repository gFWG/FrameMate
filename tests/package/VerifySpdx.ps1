param([Parameter(Mandatory)][string]$Archive)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem
$expected = @{
    'qtbase-6.8.3.spdx' = '8540f9cd2a5f11fb8bf0e4091b7d72798c2ca4e2d4bad9eb0910464a8b867a5c'
    'qtdeclarative-6.8.3.spdx' = '96f573c2677f650c322ee71bd23c029a6e6f203bb2dc92e8e95a67e710a45e59'
    'qtsvg-6.8.3.spdx' = '6929e13dfd2cfba0a8e244334f9eddf8c36eff9e937ca33900bfc2325dcb365c'
}
$zip = [IO.Compression.ZipFile]::OpenRead($Archive)
$sha = [Security.Cryptography.SHA256]::Create()
try {
    foreach ($entry in $zip.Entries) {
        $name = $entry.FullName
        if (!$expected.ContainsKey($name)) { throw "Unexpected SPDX entry: $name" }
        $stream = $entry.Open()
        try {
            $digest = [BitConverter]::ToString($sha.ComputeHash($stream)).Replace('-', '')
            if ($digest -ne $expected[$name]) {
                throw "Incorrect SPDX digest: $name"
            }
        } finally { $stream.Dispose() }
        $expected.Remove($name)
    }
    if ($expected.Count -ne 0) { throw 'Missing Qt SPDX records.' }
} finally {
    $sha.Dispose()
    $zip.Dispose()
}
