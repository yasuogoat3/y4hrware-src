param(
    [Parameter(Mandatory = $true)][string]$InputFile,
    [Parameter(Mandatory = $true)][string]$OutputFile
)

$lines = [IO.File]::ReadAllLines($InputFile, [Text.Encoding]::UTF8)
$publicLines = [Collections.Generic.List[string]]::new()
foreach ($line in $lines) {
    if ($line -match '(?i)^\s*(Download|Buy for|New launcher|\-#\s*Dm)') { continue }
    if ($line -match '<#\d+>|discord\.com/channels/') { continue }
    if ($line -match '^\s*[â•═]{5,}\s*$') { continue }
    $clean = $line -replace '^:RedArrowGS:\s*', '- '
    [void]$publicLines.Add($clean)
}

$content = ($publicLines -join "`n").Trim() + "`n"
[IO.File]::WriteAllText($OutputFile, $content, [Text.UTF8Encoding]::new($false))
