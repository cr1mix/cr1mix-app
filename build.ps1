param([switch]$SkipGen, [ValidateSet('msvc', 'mingw')][string]$Toolchain = 'msvc')
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$tc   = Join-Path $root ".tools\llvm-mingw-20261104-ucrt-x86_64"
$py   = Join-Path $tc "python\bin\python.exe"
if (-not (Test-Path $py)) { $py = (Get-Command python.exe -ErrorAction Stop).Source }
$out  = Join-Path $root "build"
$obj  = Join-Path $out $(if ($Toolchain -eq 'msvc') { "obj-msvc" } else { "obj" })
New-Item -ItemType Directory -Force $out, $obj | Out-Null
$env:CPFILE = Join-Path $root "tools\ms_codepoints.txt"
$srcs = Get-ChildItem (Join-Path $root "src") -Filter *.cpp
$exe  = Join-Path $out "cr1mix.exe"
$inst = Join-Path $out "cr1mix-app-installer.exe"
function Done($f) { Write-Host ("OK  {0}  ({1:N1} MB)" -f $f, ((Get-Item $f).Length / 1MB)) -ForegroundColor Green }

if (-not $SkipGen) {
  Write-Host "[1/4] resources" -ForegroundColor Cyan
  & $py -I (Join-Path $root "tools\make_res.py") $root
  if ($LASTEXITCODE) { throw "make_res.py failed" }
}

if ($Toolchain -eq 'msvc') {
  $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
  if (-not (Test-Path $vswhere)) { throw "vswhere.exe not found. Install Visual Studio Build Tools with the C++ workload, or run with -Toolchain mingw" }
  $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
  if (-not $vs) { throw "MSVC x64 tools not found. Install the C++ build tools workload, or run with -Toolchain mingw" }
  $vcvars = Join-Path $vs "VC\Auxiliary\Build\vcvars64.bat"
  $env:PATH = "$(Split-Path $vswhere);$env:PATH"
  cmd /c "`"$vcvars`" >nul 2>&1 && set" | ForEach-Object { if ($_ -match '^([^=]+)=(.*)$') { Set-Item "env:$($matches[1])" $matches[2] } }
  if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) { throw "vcvars64.bat did not set up cl.exe" }
  Write-Host ("      MSVC {0}, Windows SDK {1}" -f $env:VCToolsVersion, $env:WindowsSDKVersion.TrimEnd('\')) -ForegroundColor DarkGray

  $cflags = @('/nologo', '/c', '/std:c++20', '/permissive-', '/Zc:__cplusplus', '/Zc:inline', '/utf-8', '/O2', '/GL', '/Gy', '/Gw', '/MT', '/EHsc', '/GS', '/guard:cf', '/Zi', '/FS', '/W3', '/wd4244', '/wd4267', '/wd4305', '/wd4996', '/DUNICODE', '/D_UNICODE', '/D_CRT_SECURE_NO_WARNINGS', '/DNDEBUG')
  $lflags = @('/nologo', '/LTCG', '/OPT:REF', '/OPT:ICF', '/INCREMENTAL:NO', '/SUBSYSTEM:WINDOWS', '/MACHINE:X64', '/DYNAMICBASE', '/NXCOMPAT', '/HIGHENTROPYVA', '/GUARD:CF', '/CETCOMPAT', '/DEPENDENTLOADFLAG:0x800', '/MANIFEST:NO', '/DEBUG', '/PDBALTPATH:%_PDB%', '/RELEASE')
  $libs = @('d3d11.lib', 'dxgi.lib', 'd2d1.lib', 'dwrite.lib', 'dcomp.lib', 'windowscodecs.lib', 'dwmapi.lib', 'ole32.lib', 'oleaut32.lib', 'shell32.lib', 'advapi32.lib', 'user32.lib', 'gdi32.lib', 'pdh.lib', 'psapi.lib', 'iphlpapi.lib', 'winhttp.lib', 'ws2_32.lib', 'cabinet.lib', 'uuid.lib', 'shlwapi.lib', 'powrprof.lib', 'setupapi.lib', 'cfgmgr32.lib', 'wevtapi.lib', 'taskschd.lib', 'shcore.lib', 'wintrust.lib', 'version.lib', 'msi.lib', 'bcrypt.lib')
  $instLibs = @('d3d11.lib', 'dxgi.lib', 'd2d1.lib', 'dwrite.lib', 'dcomp.lib', 'windowscodecs.lib', 'dwmapi.lib', 'ole32.lib', 'oleaut32.lib', 'shell32.lib', 'advapi32.lib', 'user32.lib', 'gdi32.lib', 'winhttp.lib', 'uuid.lib', 'shcore.lib')

  Write-Host "[2/4] resource script" -ForegroundColor Cyan
  Push-Location (Join-Path $root "res")
  & rc.exe /nologo /fo (Join-Path $obj "res.res") cr1mix.rc
  $rc = $LASTEXITCODE
  if (-not $rc) { & rc.exe /nologo /fo (Join-Path $obj "installer.res") installer.rc; $rc = $LASTEXITCODE }
  Pop-Location
  if ($rc) { throw "rc.exe failed" }

  Write-Host "[3/4] compile + link" -ForegroundColor Cyan
  Push-Location $obj
  & cl.exe @cflags '/MP' '/Fo.\' '/Fdvc.pdb' @($srcs | ForEach-Object { $_.FullName }) (Join-Path $root "installer\installer.cpp") | Where-Object { $_ -match ': (fatal )?error |: warning C' }
  $cc = $LASTEXITCODE
  Pop-Location
  if ($cc) { throw "compile failed" }
  $objs = $srcs | ForEach-Object { Join-Path $obj ($_.BaseName + ".obj") }
  & link.exe @lflags "/OUT:$exe" "/PDB:$(Join-Path $out 'cr1mix.pdb')" @objs (Join-Path $obj "res.res") @libs
  if ($LASTEXITCODE) { throw "link failed" }
  Done $exe

  Write-Host "[4/4] installer" -ForegroundColor Cyan
  $instObjs = @('installer', 'gfx', 'ui', 'theme') | ForEach-Object { Join-Path $obj "$_.obj" }
  & link.exe @lflags "/OUT:$inst" "/PDB:$(Join-Path $out 'cr1mix-app-installer.pdb')" @instObjs (Join-Path $obj "installer.res") @instLibs
  if ($LASTEXITCODE) { throw "installer link failed" }
  Done $inst
  return
}

$bin = Join-Path $tc "bin"
$env:PATH = "$bin;$env:PATH"
Write-Host "[2/4] resource script" -ForegroundColor Cyan
Push-Location (Join-Path $root "res")
& windres.exe cr1mix.rc -O coff -o (Join-Path $obj "res.o")
$rc = $LASTEXITCODE
if (-not $rc) { & windres.exe installer.rc -O coff -o (Join-Path $obj "installer_res.o"); $rc = $LASTEXITCODE }
Pop-Location
if ($rc) { throw "windres failed" }

Write-Host "[3/4] compile + link" -ForegroundColor Cyan
$flags = @('-std=c++20', '-O2', '-flto', '-DUNICODE', '-D_UNICODE', '-municode', '-mwindows', '-fno-exceptions', '-ffunction-sections', '-fdata-sections', '-Wno-everything')
$objs = @()
$jobs = @()
foreach ($src in $srcs) {
  $o = Join-Path $obj ($src.BaseName + ".o")
  $objs += $o
  $jobs += Start-Process -FilePath (Join-Path $bin "clang++.exe") -ArgumentList ($flags + @('-c', "`"$($src.FullName)`"", '-o', "`"$o`"")) -NoNewWindow -PassThru -RedirectStandardError (Join-Path $obj ($src.BaseName + ".err"))
}
$jobs | Wait-Process
$fail = $false
foreach ($src in $srcs) {
  $e = Join-Path $obj ($src.BaseName + ".err")
  $o = Join-Path $obj ($src.BaseName + ".o")
  if (-not (Test-Path $o) -or ((Test-Path $e) -and (Get-Content $e -Raw) -match 'error')) { $fail = $true; Write-Host "--- $($src.Name)" -ForegroundColor Red; Get-Content $e | Select-String 'error' | Select-Object -First 25 | ForEach-Object { $_.Line } }
}
if ($fail) { throw "compile failed" }
$libs = @('-ld3d11', '-ldxgi', '-ld2d1', '-ldwrite', '-ldcomp', '-lwindowscodecs', '-ldwmapi', '-lole32', '-loleaut32', '-lshell32', '-ladvapi32', '-luser32', '-lgdi32', '-lpdh', '-lpsapi', '-liphlpapi', '-lwinhttp', '-lws2_32', '-lcabinet', '-luuid', '-lshlwapi', '-lpowrprof', '-lsetupapi', '-lcfgmgr32', '-lwevtapi', '-ltaskschd', '-lshcore', '-lwintrust', '-lversion', '-lmsi', '-lbcrypt')
& clang++.exe @flags @objs (Join-Path $obj "res.o") -o $exe -static -s '-Wl,--gc-sections' '-Wl,--dynamicbase,--nxcompat,--high-entropy-va' @libs
if ($LASTEXITCODE) { throw "link failed" }
Done $exe

Write-Host "[4/4] installer" -ForegroundColor Cyan
$instObj = Join-Path $obj "installer.o"
& clang++.exe @flags -c (Join-Path $root "installer\installer.cpp") -o $instObj
if ($LASTEXITCODE) { throw "installer compile failed" }
$instLibs = @('-ld3d11', '-ldxgi', '-ld2d1', '-ldwrite', '-ldcomp', '-lwindowscodecs', '-ldwmapi', '-lole32', '-loleaut32', '-lshell32', '-ladvapi32', '-luser32', '-lgdi32', '-lwinhttp', '-lcabinet', '-luuid', '-lshcore')
& clang++.exe @flags $instObj (Join-Path $obj "gfx.o") (Join-Path $obj "ui.o") (Join-Path $obj "theme.o") (Join-Path $obj "installer_res.o") -o $inst -static -s '-Wl,--gc-sections' '-Wl,--dynamicbase,--nxcompat,--high-entropy-va' @instLibs
if ($LASTEXITCODE) { throw "installer link failed" }
Done $inst
