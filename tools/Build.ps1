<#
.SYNOPSIS
  Builds Go to Item (client and server) in one of two modes and runs the unit tests.

.DESCRIPTION
  Dev      Incremental build of "Client Release" and "Server Release", then the unit tests.
  Release  Clean rebuild of the two configurations release.yml builds, then the unit tests.
           The build fails on a failing test, on a -dev version label or on a PLUGINCL004
           warning. It also fails on a tools\format-check.ps1 finding, and runs
           tools\check-source.ps1, which fails it on a missing doc comment, and
           `doxygen Doxyfile`, which only reports for now.
           A tool that is not installed is skipped with a message.

  Both modes stamp the version with /p:ModLoaderBuildTag=<Version>, run the Rule3
  member-read check that is part of the MSBuild build, and verify the version string
  is inside each DLL.

.PARAMETER Mode
  Dev (default) or Release.

.PARAMETER Version
  The label stamped into the DLLs. Defaults to the contents of the root `version` file.
  Release refuses a label containing "-dev".

.PARAMETER GameSdkRoot
  Game SDK checkout (/p:GameSDKRoot). Default: the sibling checkout (see Shared.props).

.PARAMETER PluginSdkRoot
  Plugin SDK checkout root; its include folder is passed as /p:PluginSDKInclude.
  Default: the sibling checkout (see Shared.props).

.PARAMETER Strict
  Level4 warnings, as errors, on this plugin's own files (SDK code stays quiet).
  Opt-in in either mode; off by default. Rebuilds, so every file is checked.

.PARAMETER Test
  Build and run the unit tests only, without building the plugin DLLs.

.PARAMETER ClangFormat
  Path to clang-format.exe for the format check (Release). Default: the one on PATH.

.PARAMETER Doxygen
  Path to doxygen.exe for the docs build (Release). Default: the one on PATH.

.EXAMPLE
  tools\Build.ps1
.EXAMPLE
  tools\Build.ps1 -Test
.EXAMPLE
  tools\Build.ps1 -Mode Release -Version 0.2.0 -Strict
#>
param(
    [ValidateSet('Dev', 'Release')][string]$Mode = 'Dev',
    [string]$Version,
    [string]$GameSdkRoot,
    [string]$PluginSdkRoot,
    [switch]$Strict,
    [switch]$Test,
    [string]$ClangFormat,
    [string]$Doxygen
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
Set-Location $repo
$clock = [System.Diagnostics.Stopwatch]::StartNew()

if (-not $Version) { $Version = (Get-Content -LiteralPath (Join-Path $repo 'version') -Raw).Trim() }
if ($Mode -eq 'Release' -and -not $Test -and $Version -match '-dev') {
    Write-Host "refused: Release mode will not stamp the dev label '$Version'. Pass -Version <release label>."
    exit 1
}

if ($Mode -eq 'Release' -and -not $Test) {
    Write-Host '--- Hygiene'
    & (Join-Path $PSScriptRoot 'check-source.ps1')
    if ($LASTEXITCODE -ne 0) { Write-Host 'FAIL: hygiene check found problems'; exit 1 }

    Write-Host '--- Format'
    & (Join-Path $PSScriptRoot 'format-check.ps1') -ClangFormat $ClangFormat
    if ($LASTEXITCODE -ne 0) { Write-Host 'FAIL: format check found problems'; exit 1 }

    Write-Host '--- Docs'
    $doxygenExe = if ($Doxygen) { $Doxygen } else { (Get-Command doxygen -ErrorAction SilentlyContinue).Source }
    if (-not $doxygenExe -or -not (Test-Path -LiteralPath $doxygenExe -PathType Leaf)) {
        Write-Host 'skipped: doxygen not found'
    } else {
        New-Item -ItemType Directory -Force -Path (Join-Path $repo 'build') | Out-Null
        # Doxygen writes its warnings to stderr, which must not stop this script.
        $ErrorActionPreference = 'Continue'
        & $doxygenExe Doxyfile 2>&1 | ForEach-Object { "$_" }
        $ErrorActionPreference = 'Stop'
        if ($LASTEXITCODE -ne 0) { Write-Host 'FAIL: doxygen reported problems'; exit 1 }
        Write-Host 'doxygen: ok'
    }
}

$msbuild = (Get-Command msbuild -ErrorAction SilentlyContinue).Source
if (-not $msbuild) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    $msbuild = & $vswhere -latest -products * -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\MSBuild.exe' | Select-Object -First 1
}
if (-not $msbuild) { Write-Host 'refused: msbuild not found'; exit 1 }

$common = @('/p:Platform=x64', '/p:CL_MP=true', '/m', '/nodeReuse:false', '/v:minimal')
$sdkProps = @()
if ($GameSdkRoot) { $sdkProps += "/p:GameSDKRoot=$($GameSdkRoot.TrimEnd('\', '/'))" }
if ($PluginSdkRoot) {
    $root = $PluginSdkRoot.TrimEnd('\', '/')
    $sdkProps += "/p:PluginSDKInclude=$root\include"
    $sdkProps += "/p:StarRupturePluginSDKRoot=$root\"
}
$logDir = Join-Path $repo 'build\logs'
New-Item -ItemType Directory -Force -Path $logDir | Out-Null

if (-not $Test) {
    $target = if ($Mode -eq 'Release' -or $Strict) { 'Rebuild' } else { 'Build' }
    Write-Host "MODE=$Mode VERSION=$Version TARGET=$target STRICT=$([bool]$Strict)"
    $props = $common + $sdkProps + @("/p:ModLoaderBuildTag=$Version", '/p:PostBuildEventUseInBuild=false')
    if ($Strict) { $props += '/p:GoToItemStrict=1' }

    foreach ($variant in 'Client', 'Server') {
        Write-Host "--- Build $variant Release"
        $buildLog = Join-Path $logDir "build-$Mode-$variant.log"
        & $msbuild StarRupture-Plugin-GoToItem.sln "/t:$target" "/p:Configuration=$variant Release" @props 2>&1 | Tee-Object -FilePath $buildLog
        if ($LASTEXITCODE -ne 0) { Write-Host 'BUILDFAIL'; exit 1 }

        $rule3 = Select-String -Path $buildLog -Pattern 'finding\(s\)' | Select-Object -Last 1
        if (-not $rule3) { Write-Host 'Rule3: no summary line found in the build output'; if ($Mode -eq 'Release') { exit 1 } }
        if ($Mode -eq 'Release' -and (Select-String -Path $buildLog -Pattern 'PLUGINCL004' -Quiet)) {
            Write-Host 'FAIL: PLUGINCL004 in the build output'; exit 1
        }
        $dll = Join-Path $repo "build\$variant Release\Plugins\GoToItem.dll"
        $text = [System.Text.Encoding]::GetEncoding('iso-8859-1').GetString([System.IO.File]::ReadAllBytes($dll))
        if ($text.IndexOf($Version, [System.StringComparison]::Ordinal) -lt 0) { Write-Host "FAIL: '$Version' is not in $dll"; exit 1 }
        Write-Host "DLL: $dll"
        Write-Host "DLL md5: $((Get-FileHash -LiteralPath $dll -Algorithm MD5).Hash)"
    }
}

Write-Host '--- Tests'
$failed = @()
$tests = @(Get-ChildItem -Path (Join-Path $repo 'tests\*_test.cpp') | Sort-Object Name)
foreach ($t in $tests) {
    $name = $t.BaseName
    $testLog = Join-Path $logDir "tests-$name.log"
    $props = $common + @($sdkProps | Where-Object { $_ -like '/p:PluginSDKInclude=*' })
    & $msbuild tests\GoToItemTests.vcxproj /p:Configuration=Release "/p:TestName=$name" @props 2>&1 | Tee-Object -FilePath $testLog
    if ($LASTEXITCODE -ne 0) { Write-Host "TESTBUILDFAIL $name"; $failed += $name; continue }
    & (Join-Path $repo "build\tests\$name.exe")
    Write-Host "TEST $name EXIT=$LASTEXITCODE"
    if ($LASTEXITCODE -ne 0) { $failed += $name }
}
Write-Host "TESTS: $($tests.Count) run, $($failed.Count) failed $($failed -join ' ')"
if ($failed.Count -gt 0 -or $tests.Count -eq 0) { exit 1 }

$clock.Stop()
Write-Host ("EXIT=0 MODE={0} elapsed {1:N1}s" -f $Mode, $clock.Elapsed.TotalSeconds)
exit 0
