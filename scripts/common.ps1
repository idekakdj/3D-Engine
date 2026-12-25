# Shared by the Aether scripts (dot-sourced; not meant to be run on its own).

# Root of everything that lives outside the repository: build trees (<root>/build/<preset>)
# and tools (<root>/tools). $env:AETHER_BUILD_ROOT if set, else %USERPROFILE%/.aether.
# Returned with forward slashes, which CMake expects.
function Get-AetherRoot {
    if ($env:AETHER_BUILD_ROOT) {
        # A relative value is relative to the caller's location, not to the process directory.
        $root = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($env:AETHER_BUILD_ROOT)
    } elseif ($env:USERPROFILE) {
        $root = "$env:USERPROFILE/.aether"
    } else {
        throw "Neither AETHER_BUILD_ROOT nor USERPROFILE is set."
    }
    return ($root -replace '\\', '/').TrimEnd('/')
}

# Path of a tool in the CMake bundled with the newest Visual Studio (cmake.exe, ctest.exe, ...).
function Get-VsCMakeTool([string]$Name) {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) { throw "vswhere.exe not found; is Visual Studio (Build Tools) installed?" }
    $vsPath = (& $vswhere -latest -products * -property installationPath | Select-Object -First 1)
    if (-not $vsPath) { throw "Could not resolve a Visual Studio installation path." }
    $exe = Join-Path $vsPath.Trim() "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\$Name"
    if (-not (Test-Path $exe)) { throw "Required tool not found: $exe" }
    return $exe
}
