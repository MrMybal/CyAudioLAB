param(
    [Parameter(Mandatory)][string] $BuildDir,
    [Parameter(Mandatory)][string] $CyInstall,
    [Parameter(Mandatory)][string] $Output,
    [string] $CMake = 'cmake',
    [string] $Key = (Join-Path $env:LOCALAPPDATA 'CyLabs/Signing/CyAudioLab/publisher.key'),
    [string] $Previous,
    [switch] $WebSetup
)

$ErrorActionPreference = 'Stop'
$project = Split-Path -Parent $PSScriptRoot
$build = (Resolve-Path -LiteralPath $BuildDir).Path
$engine = (Resolve-Path -LiteralPath $CyInstall).Path
$keyPath = (Resolve-Path -LiteralPath $Key).Path
$outputPath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Output)
$manifest = Join-Path $project '.cyinstaller/cyinstaller.json'
$changelog = Join-Path $project 'CHANGELOG.md'
$cache = Get-Content -LiteralPath (Join-Path $build 'CMakeCache.txt')
$versionLine = $cache | Where-Object { $_ -match '^CMAKE_PROJECT_VERSION:STATIC=' } | Select-Object -First 1
if ($versionLine -notmatch '^CMAKE_PROJECT_VERSION:STATIC=(\d+\.\d+\.\d+)$') {
    throw 'La version du projet est introuvable dans le cache CMake.'
}
$version = $Matches[1]
$payload = Join-Path $build ('cyinstaller/payload-' + [guid]::NewGuid().ToString('N'))

& $engine manifest validate $manifest
if ($LASTEXITCODE -ne 0) { throw 'Manifeste CyInstaller invalide.' }
& $CMake --build $build --config Release --target CyAudioLab
if ($LASTEXITCODE -ne 0) { throw 'La compilation de CyAudioLab a échoué.' }
& $CMake --install $build --config Release --component Desktop --prefix $payload
if ($LASTEXITCODE -ne 0) { throw 'La préparation du dossier Desktop a échoué.' }

$arguments = @('release', '--manifest', $manifest, '--changelog', $changelog, '--app-dir', $payload,
    '--version', $version, '--out', $outputPath, '--key', $keyPath, '--platform', 'win-x64')
if (!$WebSetup) { $arguments += '--no-websetup' }
if ($Previous) { $arguments += @('--previous', (Resolve-Path -LiteralPath $Previous).Path) }
& $engine @arguments
if ($LASTEXITCODE -ne 0) { throw 'La génération de la release CyInstaller a échoué.' }
