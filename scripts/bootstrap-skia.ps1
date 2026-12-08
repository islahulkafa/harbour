param(
    [ValidateSet("Debug", "Release", "All")]
    [string]$Config = "All"
)

$ErrorActionPreference = "Stop"

$RepoRoot = Resolve-Path (Join-Path $PSScriptRoot "..")
$SkiaRoot = Join-Path $RepoRoot "third_party\skia"

if (-not (Test-Path (Join-Path $SkiaRoot "BUILD.gn"))) {
    throw "Missing third_party/skia submodule. Run: git submodule update --init --recursive"
}

Push-Location $SkiaRoot
try {
    if (-not (Test-Path (Join-Path $SkiaRoot "bin\gn.exe"))) {
        Write-Host "Fetching GN binary..."
        python bin/fetch-gn
        if ($LASTEXITCODE -ne 0) { throw "bin/fetch-gn failed" }
    }

    Write-Host "Syncing required Skia external dependencies..."
    python (Join-Path $PSScriptRoot "sync-skia-deps.py") $SkiaRoot
    if ($LASTEXITCODE -ne 0) { throw "sync-skia-deps.py failed" }

    $GnExe = Join-Path $SkiaRoot "bin\gn.exe"
    $ClangWin = "C:/Program Files/LLVM"

    $ConfigsToBuild = if ($Config -eq "All") { @("Debug", "Release") } else { @($Config) }

    foreach ($BuildCfg in $ConfigsToBuild) {
        $OutDir = "out/$BuildCfg"
        $IsDebug = if ($BuildCfg -eq "Debug") { "true" } else { "false" }
        $CrtFlag = if ($BuildCfg -eq "Debug") { "/MDd" } else { "/MD" }

        $ArgsLines = @(
            "is_debug=$IsDebug",
            "is_official_build=false",
            "is_component_build=false",
            "skia_use_direct3d=true",
            "skia_use_gl=false",
            "skia_use_vulkan=false",
            "skia_use_dawn=false",
            "skia_use_angle=false",
            "skia_enable_pdf=false",
            "skia_enable_tools=false",
            "skia_enable_skottie=false",
            "skia_enable_svg=false",
            "skia_use_icu=false",
            "skia_use_harfbuzz=false",
            "skia_use_libjpeg_turbo_decode=false",
            "skia_use_libjpeg_turbo_encode=false",
            "skia_use_libwebp_decode=false",
            "skia_use_libwebp_encode=false",
            "skia_enable_fontmgr_win=true",
            "clang_win=`"$ClangWin`"",
            "extra_cflags=[`"$CrtFlag`"]"
        )

        Write-Host "Generating GN build files in $OutDir..."
        New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
        Set-Content -Path (Join-Path $OutDir "args.gn") -Value ($ArgsLines -join "`n") -Encoding ASCII
        & $GnExe gen $OutDir
        if ($LASTEXITCODE -ne 0) { throw "gn gen failed for $BuildCfg" }

        Write-Host "Building Skia ($BuildCfg)..."
        ninja -C $OutDir skia
        if ($LASTEXITCODE -ne 0) { throw "ninja skia failed for $BuildCfg" }
    }
}
finally {
    Pop-Location
}
