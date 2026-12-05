param(
    [Parameter(Mandatory = $true)][string]$InputFile,
    [string]$ScriptFile,
    [string]$FontFile,
    [Parameter(Mandatory = $true)][string]$OutputFile,
    [Parameter(Mandatory = $true)][string]$VarName,
    [switch]$Binary
)

if ($Binary) {
    $bytes = [IO.File]::ReadAllBytes($InputFile)
} else {
    $html = [IO.File]::ReadAllText($InputFile, [Text.Encoding]::UTF8)
    $logoSource = 'src="icon.png"'
    if ($html.Contains($logoSource)) {
        $logoPath = Join-Path $PSScriptRoot 'icon.png'
        if (-not (Test-Path -LiteralPath $logoPath -PathType Leaf)) {
            throw "Y4hrware logo not found: $logoPath"
        }
        $logoBase64 = [Convert]::ToBase64String([IO.File]::ReadAllBytes($logoPath))
        $html = $html.Replace($logoSource, "src=`"data:image/png;base64,$logoBase64`"")
    }
    if ($ScriptFile -and (Test-Path -LiteralPath $ScriptFile)) {
        $script = [IO.File]::ReadAllText($ScriptFile, [Text.Encoding]::UTF8)
        $scriptTag = [regex]::new('<script src="(?:ui_clips|clip-manager)\.js"></script>')
        $html = $scriptTag.Replace($html, "<script>`n$script`n</script>", 1)
    }
    if ($FontFile) {
        if (-not (Test-Path -LiteralPath $FontFile -PathType Leaf)) {
            throw "Font file not found: $FontFile"
        }
        $fontToken = '__KG_PERFECT_PENMANSHIP_FONT_BASE64__'
        if (-not $html.Contains($fontToken)) {
            throw "The input HTML does not contain the expected font token."
        }
        $fontBase64 = [Convert]::ToBase64String([IO.File]::ReadAllBytes($FontFile))
        $html = $html.Replace($fontToken, $fontBase64)
    }
    $bytes = [Text.Encoding]::UTF8.GetBytes($html)
}
$builder = [Text.StringBuilder]::new($bytes.Length * 5)
[void]$builder.Append("const unsigned char $VarName[] = {`n")
for ($index = 0; $index -lt $bytes.Length; $index++) {
    $encoded = $bytes[$index] -bxor (($index * 131 + 90) -band 255)
    [void]$builder.Append($encoded).Append(', ')
    if ((($index + 1) % 16) -eq 0) { [void]$builder.Append("`n") }
}
[void]$builder.Append("`n};`nconst unsigned int ${VarName}_SIZE = $($bytes.Length);`n")
[IO.File]::WriteAllText($OutputFile, $builder.ToString(), [Text.UTF8Encoding]::new($false))
