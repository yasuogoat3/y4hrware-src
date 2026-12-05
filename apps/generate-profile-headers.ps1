param(
    [Parameter(Mandatory = $true)]
    [string]$CatalogPath,
    [Parameter(Mandatory = $true)]
    [string]$OutputDirectory
)

$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$catalog = Get-Content -LiteralPath $CatalogPath -Raw | ConvertFrom-Json
$versionVariables = [System.Collections.Generic.List[string]]::new()

foreach ($profile in $catalog.apps) {
    if ($profile.version -notmatch '^(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)$') {
        throw "Profile '$($profile.id)' has an invalid semantic version."
    }
    $symbol = $profile.id.Replace('-', '_')
    $namespace = "y4h_app_profile_$symbol"
    $versionParts = $profile.version.Split('.')
    $resourceVersion = ($versionParts + @('0')) -join ','
    $versionVariable = "Y4H_APP_VERSION_$($profile.id.Replace('-', '_').ToUpperInvariant())"
    $versionVariables.Add("set($versionVariable `"$($profile.version)`")")
    $json = ($profile | ConvertTo-Json -Depth 10 -Compress).Replace('\', '\\').Replace('"', '\"')
    $modules = $profile.enabledModules -join ','
    $header = @"
#pragma once
namespace $namespace {
inline constexpr char json[] = "$json";
inline constexpr char id[] = "$($profile.id)";
inline constexpr char displayName[] = "$($profile.displayName)";
inline constexpr char windowTitle[] = "$($profile.windowTitle)";
inline constexpr char executableName[] = "$($profile.executableName)";
inline constexpr char icon[] = "$($profile.icon)";
inline constexpr char appUserModelId[] = "$($profile.appUserModelId)";
inline constexpr char dataFolderName[] = "$($profile.dataFolderName)";
inline constexpr char enabledModules[] = "$modules";
inline constexpr char defaultTab[] = "$($profile.defaultTab)";
inline constexpr char accentColor[] = "$($profile.accentColor)";
inline constexpr char version[] = "$($profile.version)";
inline constexpr char embeddedVersionMarker[] = "Y4H_EMBEDDED_APP_VERSION=$($profile.version)";
inline constexpr char updateAssetName[] = "$($profile.updateAssetName)";
}
"@
    $outputPath = Join-Path $OutputDirectory "app_profile_$symbol.hpp"
    Set-Content -LiteralPath $outputPath -Value $header -Encoding ascii

    $resource = @"
#include <windows.h>

VS_VERSION_INFO VERSIONINFO
 FILEVERSION $resourceVersion
 PRODUCTVERSION $resourceVersion
 FILEFLAGSMASK 0x3fL
#ifdef _DEBUG
 FILEFLAGS VS_FF_DEBUG
#else
 FILEFLAGS 0x0L
#endif
 FILEOS VOS_NT_WINDOWS32
 FILETYPE VFT_APP
 FILESUBTYPE 0x0L
BEGIN
    BLOCK `"StringFileInfo`"
    BEGIN
        BLOCK `"040904b0`"
        BEGIN
            VALUE `"CompanyName`", `"Y4hrware\0`"
            VALUE `"FileDescription`", `"$($profile.displayName)\0`"
            VALUE `"FileVersion`", `"$($profile.version).0\0`"
            VALUE `"InternalName`", `"$([System.IO.Path]::GetFileNameWithoutExtension($profile.executableName))\0`"
            VALUE `"LegalCopyright`", `"Copyright (C) 2026 Y4hrware\0`"
            VALUE `"OriginalFilename`", `"$($profile.executableName)\0`"
            VALUE `"ProductName`", `"Y4hrware\0`"
            VALUE `"ProductVersion`", `"$($profile.version).0\0`"
        END
    END
    BLOCK `"VarFileInfo`"
    BEGIN
        VALUE `"Translation`", 0x0409, 1200
    END
END
"@
    Set-Content -LiteralPath (Join-Path $OutputDirectory "app_profile_${symbol}_version.rc") `
        -Value $resource -Encoding ascii
}

if ($catalog.launcher.version -notmatch '^(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)$') {
    throw 'Launcher has an invalid semantic version.'
}
$launcherVersion = $catalog.launcher.version
$launcherHeader = @"
#pragma once
namespace y4h_launcher_version {
inline constexpr char version[] = "$launcherVersion";
}
"@
Set-Content -LiteralPath (Join-Path $OutputDirectory 'launcher_version.hpp') `
    -Value $launcherHeader -Encoding ascii
$launcherParts = $launcherVersion.Split('.')
$launcherResourceVersion = ($launcherParts + @('0')) -join ','
$launcherResource = @"
#include <windows.h>

VS_VERSION_INFO VERSIONINFO
 FILEVERSION $launcherResourceVersion
 PRODUCTVERSION $launcherResourceVersion
 FILEFLAGSMASK 0x3fL
#ifdef _DEBUG
 FILEFLAGS VS_FF_DEBUG
#else
 FILEFLAGS 0x0L
#endif
 FILEOS VOS_NT_WINDOWS32
 FILETYPE VFT_APP
 FILESUBTYPE 0x0L
BEGIN
    BLOCK `"StringFileInfo`"
    BEGIN
        BLOCK `"040904b0`"
        BEGIN
            VALUE `"CompanyName`", `"Y4hrware\0`"
            VALUE `"FileDescription`", `"Y4hrware Launcher\0`"
            VALUE `"FileVersion`", `"$launcherVersion.0\0`"
            VALUE `"InternalName`", `"Y4hrwareLauncher\0`"
            VALUE `"LegalCopyright`", `"Copyright (C) 2026 Y4hrware\0`"
            VALUE `"OriginalFilename`", `"y4hrware-launcher.exe\0`"
            VALUE `"ProductName`", `"Y4hrware\0`"
            VALUE `"ProductVersion`", `"$launcherVersion.0\0`"
        END
    END
    BLOCK `"VarFileInfo`"
    BEGIN
        VALUE `"Translation`", 0x0409, 1200
    END
END
"@
Set-Content -LiteralPath (Join-Path $OutputDirectory 'launcher_version.rc') `
    -Value $launcherResource -Encoding ascii
$versionVariables.Add("set(Y4H_LAUNCHER_VERSION `"$launcherVersion`")")
Set-Content -LiteralPath (Join-Path $OutputDirectory 'app_versions.cmake') `
    -Value $versionVariables -Encoding ascii
