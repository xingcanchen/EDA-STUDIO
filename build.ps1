param(
    [switch]$Clean,
    [switch]$RunTests
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
# Avoid cmd.exe splitting paths containing commas (e.g. C:\GPT_6,3\...) inside Ninja's vs_link_exe rules
$safeRoot = $root
$buildDir = Join-Path $root 'build'
if ($root -match ',') {
    $linkRoot = 'D:\eda\eda_studio_src'
    New-Item -ItemType Directory -Force -Path 'D:\eda' | Out-Null
    if (-not (Test-Path -LiteralPath $linkRoot)) {
        cmd /c "mklink /J `"$linkRoot`" `"$root`"" | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "Failed to create build junction $linkRoot -> $root" }
    }
    $safeRoot = $linkRoot
    $buildDir = 'D:\eda\eda_studio_build'
}
$venvPy = Join-Path $safeRoot '.venv\Scripts\python.exe'
if (-not (Test-Path -LiteralPath $venvPy)) {
    throw "Missing venv Python: $venvPy"
}
$vcvars = 'C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path -LiteralPath $vcvars)) {
    throw "Missing VS2022 vcvars64.bat at $vcvars"
}
$cmakeDir = ((& $venvPy -c "import cmake; print(cmake.CMAKE_BIN_DIR)").Trim())
$ninjaDir = ((& $venvPy -c "import ninja; print(ninja.BIN_DIR)").Trim())
$pybindDir = ((& $venvPy -c "import pybind11; print(pybind11.get_cmake_dir())").Trim())
$cmakeExe = (Join-Path $cmakeDir 'cmake.exe') -replace '^C:\\GPT_6,3\\13_EDA_Studio', $safeRoot
$ninjaExe = (Join-Path $ninjaDir 'ninja.exe') -replace '^C:\\GPT_6,3\\13_EDA_Studio', $safeRoot
$pybindDir = $pybindDir -replace '^C:\\GPT_6,3\\13_EDA_Studio', $safeRoot
$cmakeExe = $cmakeExe -replace '^C:/GPT_6,3/13_EDA_Studio', ($safeRoot -replace '\\','/')
if ($Clean -and (Test-Path -LiteralPath $buildDir)) {
    Remove-Item -Recurse -Force -LiteralPath $buildDir
}
$cmd = @"
call "$vcvars" >nul
if errorlevel 1 exit /b 1
"$cmakeExe" -S "$safeRoot" -B "$buildDir" -G Ninja -DCMAKE_MAKE_PROGRAM="$ninjaExe" -DCMAKE_BUILD_TYPE=Release -DPython3_EXECUTABLE="$venvPy" -Dpybind11_DIR="$pybindDir" -DCMAKE_LINKER_TYPE=DEFAULT
if errorlevel 1 exit /b 1
"$cmakeExe" --build "$buildDir" --parallel
if errorlevel 1 exit /b 1
"@

$batPath = Join-Path $env:TEMP 'edastudio_build.bat'
Set-Content -Path $batPath -Value $cmd -Encoding ASCII
cmd /c "`"$batPath`""
if ($LASTEXITCODE -ne 0) {
    throw "C++ build failed with exit code $LASTEXITCODE"
}

Write-Output "Build succeeded: _edastudio_core + test_core"
if ($RunTests) {
    & (Join-Path $buildDir 'test_core.exe')
    if ($LASTEXITCODE -ne 0) { throw "test_core failed" }
}
