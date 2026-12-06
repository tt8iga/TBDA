param(
    [string] $Output = 'build',
    [switch] $Tests
)
$ErrorActionPreference = 'Stop'
Set-Location -LiteralPath $PSScriptRoot
$sources = @(Get-ChildItem -LiteralPath src -Filter '*.cpp' | Sort-Object Name)
$totalSteps = $sources.Count + 3
if ($Tests) { $totalSteps += 4 }
$step = 0
$logProgress = $env:CI -or [Console]::IsOutputRedirected

function Show-BuildStep {
    param([string] $Status)
    $percent = [int][Math]::Floor(100 * ($step - 1) / $totalSteps)
    if ($logProgress) {
        Write-Host "[$step/$totalSteps] $Status"
    } else {
        Write-Progress -Activity 'Building TBDA' -Status "[$step/$totalSteps] $Status" -PercentComplete $percent
    }
}

try {
    $step += 1
    Show-BuildStep "Checking compiler"
    $compiler = Get-Command g++.exe -ErrorAction Stop
    $target = & $compiler.Source -dumpmachine
    $version = & $compiler.Source -dumpfullversion
    if ($target -ne 'x86_64-w64-mingw32' -or $version -ne '15.2.0') {
        throw "Expected GCC 15.2.0 x86_64-w64-mingw32. Found $version / $target."
    }
    $null = New-Item -ItemType Directory -Force -Path $Output
    $common = @('-std=c++20','-O2','-fmax-errors=8','-DNDEBUG','-DUNICODE','-D_UNICODE','-D_WIN32_WINNT=0x0A00','-DNOMINMAX','-Ivendor','-Isrc','-Wno-multichar')
    $winlibs = @('-lbcrypt','-lcrypt32','-lwinmm','-lole32','-lwinhttp','-ladvapi32','-lcomdlg32','-lgdiplus','-lgdi32','-luser32','-ldwmapi','-luxtheme','-lshell32','-lcabinet')
    $objDir = Join-Path $Output 'obj'
    $null = New-Item -ItemType Directory -Force -Path $objDir
    $objects = @()
    $headers = Get-ChildItem -Path src,vendor -Recurse -File -Include *.h,*.hpp,*.inc | Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1
    foreach ($item in $sources) {
        $obj = Join-Path $objDir ($item.BaseName+'.o')
        $old = Get-Item -LiteralPath $obj -ErrorAction SilentlyContinue
        if (!$old -or $old.LastWriteTimeUtc -lt $item.LastWriteTimeUtc -or $old.LastWriteTimeUtc -lt $headers.LastWriteTimeUtc) {
            $step += 1
            Show-BuildStep "Compiling $($item.Name)"
            & $compiler.Source @common '-c' $item.FullName '-o' $obj
            if ($LASTEXITCODE) { throw "Compile failed: $($item.Name)" }
        } else {
            $step += 1
            Show-BuildStep "Reusing $($item.Name) (up to date)"
        }
        $objects += $obj
    }
    $step += 1
    Show-BuildStep 'Compiling Windows resources'
    & windres.exe '-I' 'src' 'src/tbda.rc' '-O' 'coff' '-o' (Join-Path $objDir 'tbda-res.o')
    if ($LASTEXITCODE) { throw 'Windows resource compilation failed' }
    $objects += Join-Path $objDir 'tbda-res.o'
    $step += 1
    Show-BuildStep 'Linking TBDA.exe'
    & $compiler.Source '-static' '-municode' '-mwindows' '-Wl,--no-insert-timestamp' @objects @winlibs '-o' (Join-Path $Output 'TBDA.exe')
    if ($LASTEXITCODE) { throw 'Link failed' }
    if ($Tests) {
        $step += 1
        Show-BuildStep 'Building the VST3 test fixture'
        & $compiler.Source @common '-shared' '-static' '-Wl,--no-insert-timestamp' 'tests/vst_fixture.cpp' '-lcomdlg32' '-lgdi32' '-luser32' '-o' (Join-Path $Output 'TBDATest.vst3')
        if ($LASTEXITCODE) { throw 'VST3 fixture build failed' }
        $coreObjects = $objects | Where-Object { [IO.Path]::GetFileName($_) -notin @('main.o','ui.o','transport.o','tbda-res.o') }
        $step += 1
        Show-BuildStep 'Building core tests'
        & $compiler.Source @common '-static' 'tests/core_tests.cpp' @coreObjects @winlibs '-o' (Join-Path $Output 'core-tests.exe')
        if ($LASTEXITCODE) { throw 'Self-tests build failed' }
        $step += 1
        Show-BuildStep 'Running core tests'
        & (Join-Path $Output 'core-tests.exe') (Join-Path $Output 'testdata')
        if ($LASTEXITCODE) { throw 'Core tests failed' }
        $step += 1
        Show-BuildStep 'Running integration tests'
        & python.exe 'tests/integration.py' (Join-Path $Output 'TBDA.exe') (Join-Path $Output 'TBDATest.vst3') (Join-Path $Output 'testdata')
        if ($LASTEXITCODE) { throw 'Integration tests failed' }
    }
} finally {
    if (!$logProgress) { Write-Progress -Activity 'Building TBDA' -Completed }
}
Write-Host "Build complete: $(Join-Path $Output 'TBDA.exe')"
