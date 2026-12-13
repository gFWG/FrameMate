param(
    [Parameter(Mandatory)][string]$Executable,
    [Parameter(Mandatory)][string]$Original,
    [Parameter(Mandatory)][string]$Compact,
    [Parameter(Mandatory)][string]$Resources,
    [string]$Csv = (Join-Path $Resources 'dialogue_2000.csv')
)
$ErrorActionPreference = 'Stop'
$vocabulary = Join-Path $Resources 'merged-vocabulary.csv'
$dialogue = [IO.Path]::GetTempFileName()
try {
    $rows = @(Import-Csv -Encoding UTF8 -LiteralPath $Csv)
    $json = ConvertTo-Json -InputObject $rows -Depth 3 -Compress
    [IO.File]::WriteAllText($dialogue, $json, [Text.UTF8Encoding]::new($false))
    $env:QT_FORCE_STDERR_LOGGING = '1'
    & $Executable $Original $Compact $vocabulary $dialogue
    if ($LASTEXITCODE) { throw "Corpus comparison failed with exit code $LASTEXITCODE" }
} finally {
    Remove-Item -LiteralPath $dialogue
}
