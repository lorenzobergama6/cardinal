param(
    [ValidateSet('desktop', 'cli', 'test')][string]$Variant = 'desktop',
    [ValidateSet('test')][string]$Action
)
if ($Variant -eq 'test') {
    if ($Action) { throw 'Specify test only once' }
    $Variant = 'desktop'
    $Action = 'test'
}
$testing = if ($Action) { 'ON' } else { 'OFF' }
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root "build/windows-$Variant"
$options = @("-DBUILD_TESTING:BOOL=$testing", '-DCARDINAL_INSTALLER:BOOL=OFF', '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded')
if ($Variant -eq 'cli') {
    $options += '-DCARDINAL_BUILD_GUI:BOOL=OFF'
} else {
    $options += '-DCARDINAL_BUILD_GUI:BOOL=ON'
}

cmake -S $root -B $build -A x64 @options
if ($LASTEXITCODE) { exit $LASTEXITCODE }
if (!(Select-String -Quiet -Path "$build/CPackConfig.cmake" -SimpleMatch "windows-x86_64-$Variant")) {
    throw "Expected a Windows x64 $Variant package"
}
cmake --build $build --config Release --parallel
if ($LASTEXITCODE) { exit $LASTEXITCODE }
if ($Action) {
    ctest --test-dir $build -C Release --output-on-failure --no-tests=error
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}
cpack --config "$build/CPackConfig.cmake" -C Release
exit $LASTEXITCODE
