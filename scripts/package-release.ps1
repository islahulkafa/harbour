param(
    [string]$BuildDir = "build-release",
    [string]$DistDir = "dist",
    [switch]$SkipBuild,
    [switch]$SkipTests,
    [switch]$RequireInstaller
)

$ErrorActionPreference = "Stop"

$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$BuildPath = if ([System.IO.Path]::IsPathRooted($BuildDir)) { $BuildDir } else { Join-Path $RepoRoot $BuildDir }
$DistPath = if ([System.IO.Path]::IsPathRooted($DistDir)) { $DistDir } else { Join-Path $RepoRoot $DistDir }

$CMakeLists = Get-Content -Path (Join-Path $RepoRoot "CMakeLists.txt") -Raw
if ($CMakeLists -notmatch 'project\(harbour\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)') {
    throw "Could not parse project version from CMakeLists.txt"
}
$Version = $Matches[1]

function Find-Iscc {
    $candidates = @(
        (Join-Path $env:LOCALAPPDATA "Programs\Inno Setup 7\ISCC.exe"),
        "C:\Program Files (x86)\Inno Setup 7\ISCC.exe",
        "C:\Program Files\Inno Setup 7\ISCC.exe",
        (Join-Path $env:LOCALAPPDATA "Programs\Inno Setup 6\ISCC.exe"),
        "C:\Program Files (x86)\Inno Setup 6\ISCC.exe"
    )
    foreach ($candidate in $candidates) {
        if ($candidate -and (Test-Path $candidate)) {
            return $candidate
        }
    }
    $cmd = Get-Command iscc -ErrorAction SilentlyContinue
    if ($cmd) {
        return $cmd.Source
    }
    return $null
}

function Extract-ChangelogSection {
    param(
        [string]$ChangelogPath,
        [string]$TargetVersion
    )
    $lines = Get-Content -Path $ChangelogPath
    $escaped = [regex]::Escape($TargetVersion)
    $inSection = $false
    $collected = New-Object System.Collections.Generic.List[string]
    foreach ($line in $lines) {
        if (-not $inSection) {
            if ($line -match "^##\s+\[$escaped\]") {
                $inSection = $true
                $collected.Add($line)
            }
        } else {
            if ($line -match "^##\s+\[") {
                break
            }
            $collected.Add($line)
        }
    }
    if ($collected.Count -eq 0) {
        throw "CHANGELOG.md does not contain a '## [$TargetVersion]' section."
    }
    return ($collected -join "`n").Trim() + "`n"
}

if (-not $SkipBuild) {
    Write-Host "Configuring Release build in $BuildPath..."
    & cmake -S $RepoRoot -B $BuildPath -G Ninja -DCMAKE_BUILD_TYPE=Release
    if ($LASTEXITCODE -ne 0) { throw "CMake configure failed." }

    Write-Host "Building Release targets..."
    & cmake --build $BuildPath
    if ($LASTEXITCODE -ne 0) { throw "Release build failed." }
}

if (-not $SkipTests) {
    $ctestFile = Join-Path $BuildPath "CTestTestfile.cmake"
    if (Test-Path $ctestFile) {
        Write-Host "Running CTest in $BuildPath..."
        & ctest --test-dir $BuildPath --output-on-failure
        if ($LASTEXITCODE -ne 0) { throw "CTest failed." }
    }
}

$BinDir = Join-Path $BuildPath "src"
$HarbourExe = Join-Path $BinDir "harbour.exe"
$CliExe = Join-Path $BinDir "harbour_cli.exe"
$HarbourPdb = Join-Path $BinDir "harbour.pdb"
$CliPdb = Join-Path $BinDir "harbour_cli.pdb"

foreach ($required in @($HarbourExe, $CliExe, $HarbourPdb, $CliPdb)) {
    if (-not (Test-Path $required)) {
        throw "Expected release artifact missing: $required"
    }
}

if (Test-Path $DistPath) {
    Remove-Item -Path $DistPath -Recurse -Force
}
New-Item -ItemType Directory -Path $DistPath -Force | Out-Null

# Smoke test harbour_cli create
$SmokeDir = Join-Path $DistPath "_smoke"
New-Item -ItemType Directory -Path $SmokeDir -Force | Out-Null
try {
    $SampleFile = Join-Path $SmokeDir "sample.bin"
    $OutTorrent = Join-Path $SmokeDir "sample.torrent"
    [System.IO.File]::WriteAllBytes($SampleFile, [byte[]](0..255))
    & $CliExe create $SampleFile --out $OutTorrent --format hybrid
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path $OutTorrent)) {
        throw "harbour_cli smoke test failed."
    }
} finally {
    Remove-Item -Path $SmokeDir -Recurse -Force -ErrorAction SilentlyContinue
}

# Extract release notes from CHANGELOG.md
$NotesPath = Join-Path $DistPath "release-notes-$Version.md"
$NotesContent = Extract-ChangelogSection -ChangelogPath (Join-Path $RepoRoot "CHANGELOG.md") -TargetVersion $Version
[System.IO.File]::WriteAllText($NotesPath, $NotesContent, [System.Text.UTF8Encoding]::new($false))

# Standard ZIP
$StageStd = Join-Path $DistPath "_stage_std"
New-Item -ItemType Directory -Path $StageStd -Force | Out-Null
Copy-Item $HarbourExe, $CliExe, (Join-Path $RepoRoot "LICENSE") -Destination $StageStd
$StdZip = Join-Path $DistPath "harbour-$Version-win64.zip"
Compress-Archive -Path (Join-Path $StageStd "*") -DestinationPath $StdZip -CompressionLevel Optimal
Remove-Item -Path $StageStd -Recurse -Force

# Portable ZIP (includes portable.flag)
$StagePortable = Join-Path $DistPath "_stage_portable"
New-Item -ItemType Directory -Path $StagePortable -Force | Out-Null
Copy-Item $HarbourExe, $CliExe, (Join-Path $RepoRoot "LICENSE") -Destination $StagePortable
New-Item -ItemType File -Path (Join-Path $StagePortable "portable.flag") -Force | Out-Null
$PortableZip = Join-Path $DistPath "harbour-$Version-win64-portable.zip"
Compress-Archive -Path (Join-Path $StagePortable "*") -DestinationPath $PortableZip -CompressionLevel Optimal
Remove-Item -Path $StagePortable -Recurse -Force

# Symbols ZIP
$SymbolsZip = Join-Path $DistPath "harbour-$Version-win64-symbols.zip"
Compress-Archive -Path $HarbourPdb, $CliPdb -DestinationPath $SymbolsZip -CompressionLevel Optimal

# Inno Setup 7 Installer
$Iscc = Find-Iscc
if ($Iscc) {
    Write-Host "Building installer with $Iscc..."
    & $Iscc "/DMyAppVersion=$Version" "/DBuildDir=$BinDir" "/DRepoRoot=$RepoRoot" "/DOutputDir=$DistPath" (Join-Path $RepoRoot "scripts\harbour.iss")
    if ($LASTEXITCODE -ne 0) { throw "ISCC failed." }
} elseif ($RequireInstaller) {
    throw "Inno Setup (ISCC.exe) not found."
} else {
    Write-Warning "Inno Setup (ISCC.exe) not found; skipping installer generation."
}

# SHA256SUMS.txt
$ChecksumsPath = Join-Path $DistPath "SHA256SUMS.txt"
$ReleaseFiles = Get-ChildItem -Path $DistPath -File | Where-Object { $_.Extension -in @(".exe", ".zip") } | Sort-Object Name
$HashLines = foreach ($f in $ReleaseFiles) {
    $h = (Get-FileHash -Path $f.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
    "$h  $($f.Name)"
}
[System.IO.File]::WriteAllText($ChecksumsPath, ($HashLines -join "`n") + "`n", [System.Text.UTF8Encoding]::new($false))

Write-Host "Packaged Harbour $Version into ${DistPath}:"
Get-ChildItem -Path $DistPath -File | Select-Object Name, Length | Format-Table -AutoSize
