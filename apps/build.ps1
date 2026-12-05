param(
    [Parameter(Mandatory = $true, Position = 0)]
    [string]$Id,
    [switch]$OfflineTest,
    [switch]$NoLicenseTest,
    [switch]$NoAutoUpdateTest
)

$ErrorActionPreference = 'Stop'
if (($OfflineTest -and $NoLicenseTest) -or
    ($NoAutoUpdateTest -and ($OfflineTest -or $NoLicenseTest))) {
    throw 'Choose one test mode: -OfflineTest, -NoLicenseTest, or -NoAutoUpdateTest.'
}
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$vcpkgToolchain = if ($env:VCPKG_ROOT) {
    Join-Path $env:VCPKG_ROOT 'scripts\buildsystems\vcpkg.cmake'
} else {
    $null
}
if (-not $vcpkgToolchain -or -not (Test-Path -LiteralPath $vcpkgToolchain -PathType Leaf)) {
    throw 'Set VCPKG_ROOT to a bootstrapped vcpkg checkout before building.'
}
$catalogPath = Join-Path $PSScriptRoot 'apps.json'
$catalog = Get-Content -LiteralPath $catalogPath -Raw | ConvertFrom-Json
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere)) {
    throw 'Visual Studio Installer vswhere.exe is required to locate dumpbin for vcpkg AppLocal.'
}
$dumpbin = & $vswhere -latest -products '*' -find 'VC\Tools\MSVC\**\bin\Hostx64\x64\dumpbin.exe' |
    Select-Object -First 1
if (-not $dumpbin -or -not (Test-Path -LiteralPath $dumpbin)) {
    throw 'Visual Studio dumpbin.exe is required to complete vcpkg AppLocal dependency deployment.'
}
$env:PATH = "$(Split-Path -Parent $dumpbin);$env:PATH"

$profiles = @($catalog.apps)
$requestedIds = if ($Id -eq 'all') {
    @($profiles | ForEach-Object { $_.id }) + @('launcher')
} else {
    @($Id)
}
$offlineSwitch = if ($OfflineTest) { 'ON' } else { 'OFF' }
$noLicenseSwitch = if ($NoLicenseTest) { 'ON' } else { 'OFF' }
$updatesDisabledSwitch = if ($OfflineTest -or $NoLicenseTest -or $NoAutoUpdateTest) { 'ON' } else { 'OFF' }
$modeArguments = @(
    "-DY4H_TEMPORARY_OFFLINE_MODE=$offlineSwitch",
    "-DY4H_LOCAL_NO_LICENSE_MODE=$noLicenseSwitch",
    "-DY4H_TEST_DISABLE_AUTO_UPDATE=$updatesDisabledSwitch"
)

function Assert-BuildMode {
    param(
        [string]$BuildDirectory,
        [string]$ExecutablePath,
        [bool]$ExpectOffline,
        [bool]$ExpectNoLicense,
        [bool]$ExpectUpdatesDisabled
    )

    $cachePath = Join-Path $BuildDirectory 'CMakeCache.txt'
    if (-not (Test-Path -LiteralPath $cachePath)) {
        throw "CMake cache was not generated for '$BuildDirectory'."
    }
    $cache = Get-Content -LiteralPath $cachePath -Raw
    $expectedOffline = if ($ExpectOffline) { 'ON' } else { 'OFF' }
    $expectedNoLicense = if ($ExpectNoLicense) { 'ON' } else { 'OFF' }
    $expectedUpdatesDisabled = if ($ExpectUpdatesDisabled) { 'ON' } else { 'OFF' }
    $expectedOptions = @{
        Y4H_TEMPORARY_OFFLINE_MODE = $expectedOffline
        Y4H_LOCAL_NO_LICENSE_MODE = $expectedNoLicense
        Y4H_TEST_DISABLE_AUTO_UPDATE = $expectedUpdatesDisabled
    }
    foreach ($option in $expectedOptions.Keys) {
        $expectedMode = $expectedOptions[$option]
        if ($cache -notmatch "(?m)^$option`:BOOL=$expectedMode\r?$") {
            throw "Build safety check failed: $option is not $expectedMode in '$BuildDirectory'."
        }
    }
    if (-not (Test-Path -LiteralPath $ExecutablePath -PathType Leaf)) {
        throw "Expected executable was not produced: '$ExecutablePath'."
    }
    $binary = [System.Text.Encoding]::ASCII.GetString(
        [System.IO.File]::ReadAllBytes($ExecutablePath))
    $hasOfflineMarker = $binary.Contains('Y4H_TEMPORARY_OFFLINE_MODE=1')
    $hasNoLicenseMarker = $binary.Contains('Y4H_LOCAL_NO_LICENSE_MODE=1')
    $hasUpdateDisabledMarker = $binary.Contains('Y4H_DISABLE_AUTO_UPDATE=1')
    if ($ExpectOffline) {
        if (-not $hasOfflineMarker -or $hasNoLicenseMarker -or -not $hasUpdateDisabledMarker) {
            throw "Offline build safety markers do not match the requested mode: '$ExecutablePath'."
        }
        if ($BuildDirectory -notmatch 'offline-test$') {
            throw 'Offline test builds must use a separate *-offline-test output directory.'
        }
    } elseif ($ExpectNoLicense) {
        if ($hasOfflineMarker -or -not $hasNoLicenseMarker -or -not $hasUpdateDisabledMarker) {
            throw "No-license test build safety markers do not match the requested mode: '$ExecutablePath'."
        }
        if ($BuildDirectory -notmatch 'no-license-test$') {
            throw 'No-license test builds must use a separate *-no-license-test output directory.'
        }
    } elseif ($ExpectUpdatesDisabled) {
        if ($hasOfflineMarker -or $hasNoLicenseMarker -or -not $hasUpdateDisabledMarker) {
            throw "No-auto-update test build safety markers do not match the requested mode: '$ExecutablePath'."
        }
        if ($BuildDirectory -notmatch 'no-auto-update-test$') {
            throw 'No-auto-update test builds must use a separate *-no-auto-update-test output directory.'
        }
    } elseif ($hasOfflineMarker -or $hasNoLicenseMarker -or $hasUpdateDisabledMarker) {
        throw "Release-suitable build contains an offline/update-disabled marker: '$ExecutablePath'."
    }
}

foreach ($requestedId in $requestedIds) {
    if ($requestedId -eq 'build-center') {
        if ($OfflineTest -or $NoLicenseTest -or $NoAutoUpdateTest) {
            throw 'The Build Center is a local development tool and does not support test build modes.'
        }
        $buildDirectory = Join-Path $root 'build-apps\build-center'
        New-Item -ItemType Directory -Path $buildDirectory -Force | Out-Null
        $configureArgs = @("-S$root", "-B$buildDirectory",
            "-DCMAKE_TOOLCHAIN_FILE=$vcpkgToolchain",
            '-DVCPKG_TARGET_TRIPLET=x64-windows-static') + $modeArguments
        & cmake @configureArgs
        if ($LASTEXITCODE -ne 0) { throw 'CMake configuration failed for the Build Center.' }
        & cmake --build $buildDirectory --config Release --target y4hrware-build-center
        if ($LASTEXITCODE -ne 0) { throw 'Build failed for the Build Center.' }
        $executablePath = Join-Path $buildDirectory 'bin\Release\y4hrware-build-center.exe'
        Assert-BuildMode $buildDirectory $executablePath $false $false $false
        Write-Host "Built Y4hrware Build Center: $executablePath"
        continue
    }

    if ($requestedId -eq 'launcher') {
        $launcherBuildFolder = if ($OfflineTest) {
            'build-apps\launcher-offline-test'
        } elseif ($NoLicenseTest) {
            'build-apps\launcher-no-license-test'
        } elseif ($NoAutoUpdateTest) {
            'build-apps\launcher-no-auto-update-test'
        } else {
            'build-apps\launcher'
        }
        $buildDirectory = Join-Path $root $launcherBuildFolder
        New-Item -ItemType Directory -Path $buildDirectory -Force | Out-Null
        $configureArgs = @("-S$root", "-B$buildDirectory",
            "-DCMAKE_TOOLCHAIN_FILE=$vcpkgToolchain",
            '-DVCPKG_TARGET_TRIPLET=x64-windows-static') + $modeArguments
        & cmake @configureArgs
        if ($LASTEXITCODE -ne 0) { throw 'CMake configuration failed for the launcher.' }
        & cmake --build $buildDirectory --config Release --target y4hrware-launcher
        if ($LASTEXITCODE -ne 0) { throw 'Build failed for the launcher.' }
        $executablePath = Join-Path $buildDirectory 'bin\Release\y4hrware-launcher.exe'
        Assert-BuildMode $buildDirectory $executablePath ([bool]$OfflineTest) ([bool]$NoLicenseTest) ([bool]($OfflineTest -or $NoLicenseTest -or $NoAutoUpdateTest))
        Write-Host "Built launcher: $executablePath"
        continue
    }

    $appProfile = $profiles | Where-Object { $_.id -eq $requestedId } | Select-Object -First 1
    if (-not $appProfile) {
        throw "Unknown app profile '$requestedId'. Available profiles: $($profiles.id -join ', '), launcher, all."
    }

    if ($appProfile.id -eq 'full' -or $appProfile.id -eq 'clip') {
        if ($OfflineTest) {
            $buildDirectory = Join-Path $root "build-apps\$($appProfile.id)-standalone-offline-test"
        } elseif ($NoLicenseTest) {
            $buildDirectory = Join-Path $root "build-apps\$($appProfile.id)-standalone-no-license-test"
        } elseif ($NoAutoUpdateTest) {
            $buildDirectory = Join-Path $root "build-apps\$($appProfile.id)-standalone-no-auto-update-test"
        } else {
            $buildDirectory = Join-Path $root 'build-apps\shared'
        }
        New-Item -ItemType Directory -Path $buildDirectory -Force | Out-Null
        $configureArgs = @("-S$root", "-B$buildDirectory",
            "-DCMAKE_TOOLCHAIN_FILE=$vcpkgToolchain",
            '-DVCPKG_TARGET_TRIPLET=x64-windows-static') + $modeArguments
        & cmake @configureArgs
        if ($LASTEXITCODE -ne 0) { throw "CMake configuration failed for '$($appProfile.id)'." }
        $target = if ($appProfile.id -eq 'full') { 'y4hrware' } else { 'y4hrware_clips' }
        & cmake --build $buildDirectory --config Release --target $target
        if ($LASTEXITCODE -ne 0) { throw "Build failed for '$($appProfile.id)'." }
        $exeName = if ($appProfile.id -eq 'full') { 'Y4hrware.exe' } else { 'y4hrware-clip.exe' }
        $executablePath = Join-Path $buildDirectory "bin\Release\$exeName"
        Assert-BuildMode $buildDirectory $executablePath ([bool]$OfflineTest) ([bool]$NoLicenseTest) ([bool]($OfflineTest -or $NoLicenseTest -or $NoAutoUpdateTest))
        Write-Host "Built $($appProfile.displayName): $executablePath"
        continue
    }

    $directorySuffix = if ($OfflineTest) { '-standalone-offline-test' } `
        elseif ($NoLicenseTest) { '-standalone-no-license-test' } `
        elseif ($NoAutoUpdateTest) { '-standalone-no-auto-update-test' } else { '-standalone' }
    $buildDirectory = Join-Path $root "build-apps\$($appProfile.id)$directorySuffix"
    New-Item -ItemType Directory -Path $buildDirectory -Force | Out-Null
    $generatedConfig = Join-Path $buildDirectory 'app_profile.cmake'
    $iconPath = (Join-Path $root $appProfile.icon).Replace('\', '/').Replace('"', '\"')
    $exeName = [System.IO.Path]::GetFileNameWithoutExtension($appProfile.executableName)
    $config = @"
set(Y4H_PROFILE_EXE_NAME "$exeName")
set(Y4H_PROFILE_ICON_PATH "$iconPath")
"@
    Set-Content -LiteralPath $generatedConfig -Value $config -Encoding ascii

    $configureArgs = @("-S$root", "-B$buildDirectory",
        "-DCMAKE_TOOLCHAIN_FILE=$vcpkgToolchain",
        '-DVCPKG_TARGET_TRIPLET=x64-windows-static',
        "-DY4H_APP_PROFILE=$($appProfile.id)",
        "-DY4H_APP_PROFILE_CONFIG_FILE=$generatedConfig") + $modeArguments
    & cmake @configureArgs
    if ($LASTEXITCODE -ne 0) { throw "CMake configuration failed for '$($appProfile.id)'." }
    & cmake --build $buildDirectory --config Release --target y4hrware_profile
    if ($LASTEXITCODE -ne 0) { throw "Build failed for '$($appProfile.id)'." }

    $executablePath = Join-Path $buildDirectory "bin\Release\$($appProfile.executableName)"
    Assert-BuildMode $buildDirectory $executablePath ([bool]$OfflineTest) ([bool]$NoLicenseTest) ([bool]($OfflineTest -or $NoLicenseTest -or $NoAutoUpdateTest))

    if ($appProfile.enabledModules -contains 'fastflags' -or
        $appProfile.enabledModules -contains 'roblox-version') {
        $offsetSource = Join-Path $root 'offsets'
        $offsetTarget = Join-Path $buildDirectory 'bin\Release\offsets'
        $requiredOffsetFiles = @('fflags.json', 'fastflag-allowlist.json')
        $availableOffsetFiles = @($requiredOffsetFiles | Where-Object {
            Test-Path -LiteralPath (Join-Path $offsetSource $_) -PathType Leaf
        })
        if ($availableOffsetFiles.Count -gt 0) {
            New-Item -ItemType Directory -Path $offsetTarget -Force | Out-Null
            foreach ($file in $availableOffsetFiles) {
                Copy-Item -LiteralPath (Join-Path $offsetSource $file) `
                    -Destination (Join-Path $offsetTarget $file) -Force
            }
        }
        if ($availableOffsetFiles.Count -ne $requiredOffsetFiles.Count) {
            Write-Warning "Bundled offset data is incomplete in '$offsetSource'; refresh the data from the app before using Fast Flags."
        }
    }
    Write-Host "Built $($appProfile.displayName): $executablePath"
}
