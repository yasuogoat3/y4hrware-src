# Y4hrware

Y4hrware is a set of Windows desktop applications for Roblox configuration,
server tools, macros, replay capture, and clip management. The applications use
native C++ with embedded HTML interfaces.

## Included applications

- **Y4hrware** — the main application.
- **Y4hrware Clips** — replay capture and clip management.
- **Y4hrware Launcher** — installs and updates application releases.
- **Y4hrware Macro** — a standalone macro application.
- **Y4hrware Build Center** — builds the supported application profiles.

The shared profile catalog is `apps/apps.json`. The user guide is in
[`description.md`](./description.md), and the privacy notice is in
[`PRIVACY.md`](./PRIVACY.md).

## Requirements

- Windows 10 or 11
- Visual Studio 2022 with the Desktop development with C++ workload
- CMake 3.16 or newer
- PowerShell
- Microsoft Edge WebView2 Runtime
- vcpkg

The build downloads the pinned WebView dependency through CMake FetchContent.
vcpkg provides the native JSON and OpenSSL dependencies.

## Build

In a Developer PowerShell for Visual Studio, bootstrap vcpkg if needed and set
`VCPKG_ROOT` to its location:

```powershell
git clone https://github.com/microsoft/vcpkg.git "$env:USERPROFILE\vcpkg"
& "$env:USERPROFILE\vcpkg\bootstrap-vcpkg.bat" -disableMetrics
$env:VCPKG_ROOT = "$env:USERPROFILE\vcpkg"
```

Build the main targets:

```powershell
cmake -S . -B build `
  -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT\scripts\buildsystems\vcpkg.cmake" `
  -DVCPKG_TARGET_TRIPLET=x64-windows-static
cmake --build build --config Release
```

Build the standalone application profiles and launcher:

```powershell
.\apps\build.ps1 all
```

The profile build can also copy optional offset snapshots from `offsets/`.
When they are not present, the build warns; current data can be refreshed from
the application.

Generated files belong in the local build directories and are not part of this
source tree. Release signing credentials and deployment settings are maintained
separately and must not be added here.

## Third-party assets

The application embeds the AmcacheParser archive and a font from `tools` and
`assets`. Keep any applicable upstream notices and license terms with those
assets when preparing a public release.

## License

Original Y4hrware project content is dedicated to the public domain under
[The Unlicense](./LICENSE). Third-party assets and dependencies are excluded
and retain their own terms; see [`THIRD_PARTY_NOTICES.md`](./THIRD_PARTY_NOTICES.md).
