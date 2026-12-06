param(
    [string] $Output = 'build',
    [switch] $Tests
)
$ErrorActionPreference = 'Stop'
Set-Location -LiteralPath $PSScriptRoot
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
foreach ($item in Get-ChildItem -LiteralPath src -Filter '*.cpp' | Sort-Object Name) {
    $obj = Join-Path $objDir ($item.BaseName+'.o')
    $old = Get-Item -LiteralPath $obj -ErrorAction SilentlyContinue
    if (!$old -or $old.LastWriteTimeUtc -lt $item.LastWriteTimeUtc -or $old.LastWriteTimeUtc -lt $headers.LastWriteTimeUtc) {
        & $compiler.Source @common '-c' $item.FullName '-o' $obj
        if ($LASTEXITCODE) { throw "Compile failed: $($item.Name)" }
    }
    $objects += $obj
}
& windres.exe '-I' 'src' 'src/tbda.rc' '-O' 'coff' '-o' (Join-Path $objDir 'tbda-res.o')
if ($LASTEXITCODE) { throw 'Windows resource compilation failed' }
$objects += Join-Path $objDir 'tbda-res.o'
& $compiler.Source '-static' '-municode' '-mwindows' '-Wl,--no-insert-timestamp' @objects @winlibs '-o' (Join-Path $Output 'TBDA.exe')
if ($LASTEXITCODE) { throw 'Link failed' }
if ($Tests) {
    & $compiler.Source @common '-shared' '-static' '-Wl,--no-insert-timestamp' 'tests/vst_fixture.cpp' '-lcomdlg32' '-lgdi32' '-luser32' '-o' (Join-Path $Output 'TBDATest.vst3')
    if ($LASTEXITCODE) { throw 'VST3 fixture build failed' }
    $coreObjects = $objects | Where-Object { [IO.Path]::GetFileName($_) -notin @('main.o','ui.o','transport.o','tbda-res.o') }
    & $compiler.Source @common '-static' 'tests/core_tests.cpp' @coreObjects @winlibs '-o' (Join-Path $Output 'core-tests.exe')
    if ($LASTEXITCODE) { throw 'Self-tests build failed' }
    & (Join-Path $Output 'core-tests.exe') (Join-Path $Output 'testdata')
    if ($LASTEXITCODE) { throw 'Core tests failed' }
    & python.exe 'tests/integration.py' (Join-Path $Output 'TBDA.exe') (Join-Path $Output 'TBDATest.vst3') (Join-Path $Output 'testdata')
    if ($LASTEXITCODE) { throw 'Integration tests failed' }
}
