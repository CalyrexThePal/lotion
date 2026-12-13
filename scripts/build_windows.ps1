param(
    [ValidateSet("Release", "Debug")]
    [string]$Config = "Release",
    [switch]$RunTests,
    [switch]$DirectGpp,
    [switch]$Clean,
    [switch]$TuiOnly
)

$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot
if (-not (Test-Path (Join-Path $RepoRoot "CMakeLists.txt"))) {
    $RepoRoot = $PSScriptRoot
}
$BuildDir = Join-Path $RepoRoot "build"

# Ensure WinLibs MinGW-w64 is on PATH if installed via WinGet
if (-not (Get-Command g++ -ErrorAction SilentlyContinue)) {
    $winlibs = Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages" -Directory -Filter "*WinLibs*" -ErrorAction SilentlyContinue |
        Select-Object -First 1 -ExpandProperty FullName
    if ($winlibs) {
        $mingwBin = Join-Path $winlibs "mingw64\bin"
        if (Test-Path $mingwBin) {
            $env:PATH = "$mingwBin;$env:PATH"
        }
    }
}

if ($Clean -and (Test-Path $BuildDir)) {
    Remove-Item -Recurse -Force $BuildDir
}

$cmake = Get-Command cmake -ErrorAction SilentlyContinue
$ninja = Get-Command ninja -ErrorAction SilentlyContinue
$gpp   = Get-Command g++   -ErrorAction SilentlyContinue

if (-not $DirectGpp -and $cmake) {
    $genArgs = @()
    if ($ninja -and $gpp) {
        $genArgs = @("-G", "Ninja", "-DCMAKE_CXX_COMPILER=g++")
    } elseif ($gpp) {
        $genArgs = @("-G", "MinGW Makefiles", "-DCMAKE_CXX_COMPILER=g++")
    }

    Write-Host "[lotion] Configuring CMake ($Config)..." -ForegroundColor Cyan
    & $cmake.Source -S $RepoRoot -B $BuildDir @genArgs "-DCMAKE_BUILD_TYPE=$Config" "-DLOTION_TUI_ONLY=$(if ($TuiOnly) { 'ON' } else { 'OFF' })"
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    $what = if ($TuiOnly) { "lotion-tui and the tests" } else { "lotion, lotion-tui and the tests" }
    Write-Host "[lotion] Building $what..." -ForegroundColor Cyan
    & $cmake.Source --build $BuildDir --config $Config --parallel
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    $exe = Join-Path $BuildDir "lotion.exe"
    if (-not (Test-Path $exe)) {
        $exe = Join-Path $BuildDir "$Config\lotion.exe"
    }
    $testsExe = Join-Path $BuildDir "lotion_core_tests.exe"
    if (-not (Test-Path $testsExe)) {
        $testsExe = Join-Path $BuildDir "$Config\lotion_core_tests.exe"
    }
    $tuiExe = Join-Path $BuildDir "lotion-tui.exe"
    if (-not (Test-Path $tuiExe)) {
        $tuiExe = Join-Path $BuildDir "$Config\lotion-tui.exe"
    }
    $tuiTestsExe = Join-Path $BuildDir "lotion_tui_tests.exe"
    if (-not (Test-Path $tuiTestsExe)) {
        $tuiTestsExe = Join-Path $BuildDir "$Config\lotion_tui_tests.exe"
    }
} elseif ($gpp) {
    Write-Host "[lotion] Building directly with g++ ($Config)..." -ForegroundColor Cyan
    New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null
    $optFlags = if ($Config -eq "Release") { @("-O2", "-DNDEBUG") } else { @("-Og", "-g") }
    $stripFlags = if ($Config -eq "Release") { @("-s") } else { @() }

    $coreSources = @(
        "$RepoRoot\src\core\piece_table.cpp",
        "$RepoRoot\src\core\document.cpp",
        "$RepoRoot\src\core\syntax.cpp",
        "$RepoRoot\src\core\search.cpp",
        "$RepoRoot\src\core\encoding.cpp"
    )

    $exe = Join-Path $BuildDir "lotion.exe"
    if (-not $TuiOnly) {
        $uiSources = @(
            "$RepoRoot\src\ui\theme.cpp",
            "$RepoRoot\src\ui\components.cpp",
            "$RepoRoot\src\ui\editor_app.cpp"
        )
        $winSources = @(
            "$RepoRoot\src\platform\windows\win32_renderer.cpp",
            "$RepoRoot\src\platform\windows\win32_platform.cpp"
        )

        $resObj = Join-Path $BuildDir "lotion_res.o"
        & windres -I "$RepoRoot\src\platform\windows" "$RepoRoot\src\platform\windows\lotion.rc" -O coff -o $resObj
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

        & $gpp.Source -std=c++20 @optFlags -Wall -Wextra -ffunction-sections -fdata-sections `
            "-I$RepoRoot\include" "-I$RepoRoot\src\platform\windows" `
            "$RepoRoot\src\main.cpp" @coreSources @uiSources @winSources $resObj `
            -mwindows -static -static-libgcc -static-libstdc++ "-Wl,--gc-sections" $stripFlags `
            -ld2d1 -ldwrite -ldwmapi -lcomdlg32 -lole32 -luuid -lshell32 -lgdi32 -luser32 `
            -o $exe
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    }

    $testsExe = Join-Path $BuildDir "lotion_core_tests.exe"
    & $gpp.Source -std=c++20 @optFlags -Wall -Wextra -Wpedantic `
        "-I$RepoRoot\include" "$RepoRoot\tests\core_tests.cpp" @coreSources `
        -static -static-libgcc -static-libstdc++ -o $testsExe
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    # Terminal mode: a console program that needs only the core and the theme tables.
    $tuiSources = @(
        "$RepoRoot\src\tui\input_parser.cpp",
        "$RepoRoot\src\tui\screen.cpp",
        "$RepoRoot\src\tui\tui_app.cpp",
        "$RepoRoot\src\tui\terminal_win32.cpp",
        "$RepoRoot\src\ui\theme.cpp"
    )
    $tuiExe = Join-Path $BuildDir "lotion-tui.exe"
    & $gpp.Source -std=c++20 @optFlags -Wall -Wextra -Wpedantic `
        "-I$RepoRoot\include" "-I$RepoRoot\src\tui" `
        "$RepoRoot\src\tui\main.cpp" @tuiSources @coreSources `
        -static -static-libgcc -static-libstdc++ $stripFlags -lshell32 -luser32 -o $tuiExe
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    $tuiTestsExe = Join-Path $BuildDir "lotion_tui_tests.exe"
    & $gpp.Source -std=c++20 @optFlags -Wall -Wextra -Wpedantic `
        "-I$RepoRoot\include" "-I$RepoRoot\src\tui" `
        "$RepoRoot\tests\tui_tests.cpp" @tuiSources @coreSources `
        -static -static-libgcc -static-libstdc++ -lshell32 -luser32 -o $tuiTestsExe
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
} else {
    Write-Error "No C++20 compiler found. Install WinLibs MinGW-w64 (winget install BrechtSanders.WinLibs.POSIX.UCRT) or Visual Studio Build Tools."
    exit 1
}

if (-not $TuiOnly -and (Test-Path $exe)) {
    $sizeKb = [math]::Round((Get-Item $exe).Length / 1KB, 1)
    Write-Host "[lotion] Built $exe ($sizeKb KB)" -ForegroundColor Green
}

if (Test-Path $tuiExe) {
    $sizeKb = [math]::Round((Get-Item $tuiExe).Length / 1KB, 1)
    Write-Host "[lotion] Built $tuiExe ($sizeKb KB)" -ForegroundColor Green
}

if ($RunTests -and (Test-Path $testsExe)) {
    Write-Host "[lotion] Running core unit tests..." -ForegroundColor Cyan
    & $testsExe
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

if ($RunTests -and (Test-Path $tuiTestsExe)) {
    Write-Host "[lotion] Running terminal-mode tests..." -ForegroundColor Cyan
    & $tuiTestsExe
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}
