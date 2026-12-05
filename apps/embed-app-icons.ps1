param(
    [Parameter(Mandatory = $true)]
    [string]$CatalogPath,
    [Parameter(Mandatory = $true)]
    [string]$OutputPath
)

$ErrorActionPreference = 'Stop'
$catalog = Get-Content -LiteralPath $CatalogPath -Raw | ConvertFrom-Json
$root = (Resolve-Path (Join-Path (Split-Path -Parent $CatalogPath) '..')).Path
$lines = [System.Collections.Generic.List[string]]::new()
$lines.Add('#pragma once')
$lines.Add('#include <string_view>')
$lines.Add('namespace launcher_app_icons {')
foreach ($app in $catalog.apps) {
    $symbol = $app.id.Replace('-', '_')
    $iconPath = Join-Path $root $app.icon
    if (-not (Test-Path -LiteralPath $iconPath -PathType Leaf)) {
        throw "Missing launcher icon for '$($app.id)': $iconPath"
    }
    $encoded = [Convert]::ToBase64String([System.IO.File]::ReadAllBytes($iconPath))
    $lines.Add("inline constexpr char $symbol`[] = `"$encoded`";")
}
$lines.Add('inline std::string_view get(std::string_view id) {')
foreach ($app in $catalog.apps) {
    $symbol = $app.id.Replace('-', '_')
    $lines.Add("if (id == `"$($app.id)`") return $symbol;")
}
$lines.Add('return {};')
$lines.Add('}')
$lines.Add('}')
Set-Content -LiteralPath $OutputPath -Value $lines -Encoding ascii
