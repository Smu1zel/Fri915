# Build the OpenGL driver (igfxicd32.dll), its D3DKMT bridge (fri915-kmt.dll) and the
# Direct3D driver (igfxumd32.dll), which is Gallium Nine behind the D3DDDI interface.
# All land in mesa_winsys\out, where kmd\igfxkmd.vcxproj picks them up for the package.
#
# setup.ps1 downloads the compiler and Mesa's Python modules at the first run. Still
# needed on the PC: MSYS2 with bison and flex, Python 3.9 or later, Visual Studio 2019 and the
# Windows 10 2004 SDK and WDK (19041). The bridge and the headers of Direct3D come from those.
# Vertex shaders run on the CPU. Mesa's draw_vs_sse.c compiles them, without LLVM.
# Every change of the settings here starts the Mesa build over by itself.
param(
    [string]$Msys = 'C:\msys64',
    [ValidateSet('x86', 'x64')][string]$Arch = 'x86',
    [string]$Mesa,
    [string]$Build,
    [string]$Mingw,
    # x86: from the Pentium M of the first 915GM laptops and Socket 478 boards to the Atom of
    # Pineview. 32-bit programs may call the drivers with a 4-byte aligned stack, hence -mstackrealign.
    # x64: all 64-bit Intel CPUs paired with Gen 3 graphics support SSE3, including Bonnell.
    [string[]]$Flags,
    [string]$Kit = "${env:ProgramFiles(x86)}\Windows Kits\10\Include\10.0.19041.0",
    [string]$FlagList, # The same separated by commas, from mesa.vcxproj
    [switch]$Rebuild,
    [switch]$Clean,
    [int]$Jobs = [Math]::Max(2, [Environment]::ProcessorCount - 2)
)
$ErrorActionPreference = 'Stop'
trap { Write-Host "error : $_"; exit 1 } # The PowerShell of Windows 7 would report success
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$is64 = $Arch -eq 'x64'
$bits = if ($is64) { '64' } else { '32' }
$kmtDll = if ($is64) { 'fri915-kmt64.dll' } else { 'fri915-kmt.dll' }
$umdDll = "igfxumd$bits.dll"
$icdDll = "igfxicd$bits.dll"
# Another Mesa or architecture gets a build folder of its own, so changing between them is quick.
if (!$Build) {
    $suffix = if ($is64) { '-x64' } else { '' }
    $Build = Join-Path $here $(if ($Mesa) { "build-$(Split-Path -Leaf $Mesa)$suffix" } else { "build$suffix" })
}
$other = !!$Mesa
if (!$Mesa) { $Mesa = Join-Path $here '..\..\mesa-fri915' }
if (!$Mingw) { $Mingw = if ($is64) { Join-Path $Msys 'mingw64' } else { Join-Path $here 'toolchain\mingw32' } }
if (!(Test-Path "$Mesa\src\gallium\targets\d3d9umd")) { throw "No mesa-fri915 in $Mesa. Clone it next to Fri915 or pass -Mesa." }
$Mesa = (Resolve-Path $Mesa).Path
if (!$other -and [IO.File]::ReadAllText("$Mesa\VERSION") -like '25.1*') {
    Write-Host "build-icd.ps1 : warning : $Mesa is on the old branch 25.1. The current one is 26.3 (git checkout 26.3)."
}
if ($FlagList) { $Flags = $FlagList -split ',' }
elseif (!$Flags -or !$Flags.Count) {
    $Flags = if ($is64) { @('-march=x86-64', '-msse3', '-mtune=generic') }
             else { @('-march=pentium-m', '-mtune=generic', '-mfpmath=sse', '-mstackrealign') }
}
if ($Clean) {
    # Only the results. The compiled files of Mesa stay until the next rebuild.
    $umdDll, $icdDll, $kmtDll | ForEach-Object { Join-Path $here "out\$_" } |
        Where-Object { Test-Path $_ } | Remove-Item
    $licOut = Join-Path $here 'out\licenses'
    if (Test-Path $licOut) { Remove-Item -Recurse -Force $licOut }
    return
}
& (Join-Path $here 'setup.ps1') -Msys $Msys -Arch $Arch
if ($is64 -and !(Test-Path "$Mingw\bin\gcc.exe")) {
    throw "$Mingw\bin\gcc.exe is missing. Run in the MSYS2 shell: pacman -S --needed mingw-w64-x86_64-gcc mingw-w64-x86_64-zlib mingw-w64-x86_64-libtre mingw-w64-x86_64-libsystre mingw-w64-x86_64-gettext-runtime mingw-w64-x86_64-libiconv"
}
$root = (Resolve-Path (Join-Path $here '..')).Path
$out = Join-Path $here 'out'
New-Item -ItemType Directory -Force $out, $Build | Out-Null
$path = $env:Path
$savedArch = $env:PROCESSOR_ARCHITECTURE, $env:PROCESSOR_ARCHITEW6432
$ninja = @("$Msys\mingw64\bin\ninja.exe", "$Msys\ucrt64\bin\ninja.exe") + @(Get-Command ninja.exe -ErrorAction SilentlyContinue |
    ForEach-Object { $_.Definition }) | Where-Object { Test-Path $_ } | Select-Object -First 1
# Not Python for the MSYS shell in usr\bin: it does not take Windows paths.
$python = @("$Msys\mingw64\bin\python.exe", "$Msys\ucrt64\bin\python.exe") + @(Get-Command python.exe -ErrorAction SilentlyContinue |
    ForEach-Object { $_.Definition }) | Where-Object {
        (Test-Path $_) -and $_ -notmatch 'WindowsApps|\\usr\\bin\\' -and
        (& $_ -c 'import sys; print(sys.version_info >= (3, 9))') -eq 'True' } | Select-Object -First 1
if (!$python) { throw 'Python 3.9 or later is missing (https://www.python.org)' }

try {
    # Meson and Python are 64-bit. The compiler and libraries match $Arch.
    $env:Path = "$Mingw\bin;$(Split-Path $python);$Msys\usr\bin;$env:SystemRoot\System32"
    $env:PKG_CONFIG_LIBDIR = "$Mingw\lib\pkgconfig"
    $env:PYTHONPATH = Join-Path $here 'toolchain\python'
    if (!$ninja) { throw 'Ninja is missing. Run in the MSYS2 shell: pacman -S --needed mingw-w64-x86_64-ninja' }
    $env:NINJA = $ninja # For Meson, which only looks in the PATH
    # Meson takes the processor from here, so pin it to the target architecture.
    $env:PROCESSOR_ARCHITECTURE = if ($is64) { 'AMD64' } else { 'x86' }
    $env:PROCESSOR_ARCHITEW6432 = $null
    $expectedMachine = if ($is64) { 'x86_64-w64-mingw32' } else { 'i686-w64-mingw32' }
    if ((& "$Mingw\bin\gcc.exe" -dumpmachine) -ne $expectedMachine) { throw "Expected MinGW $expectedMachine" }

    if (!(Test-Path "$Kit\um\d3dumddi.h")) { throw "No WDK headers in $Kit" }
    $k = $Kit.Replace('\', '/')
    $common = $root.Replace('\', '/') + '/common'
    $m = $Mingw.Replace('\', '/')
    $u = $Msys.Replace('\', '/') + '/usr/bin'
    $p = $python.Replace('\', '/')
    $machine = @(
        '[binaries]', "c = '$m/bin/gcc.exe'", "cpp = '$m/bin/g++.exe'",
        "ar = '$m/bin/ar.exe'", "windres = '$m/bin/windres.exe'",
        "python = '$p'", "python3 = '$p'",
        "flex = '$u/flex.exe'", "bison = '$u/bison.exe'")
    # Link everything statically: an ICD is loaded into programs that bring
    # their own copies of zlib and the GCC runtime. The -u flags pull TRE in
    # before libregex asks for it (x86 COFF symbols carry a leading underscore; x64 does not).
    $symPrefix = if ($is64) { '' } else { '_' }
    $link = "['-static','-Wl,-u,${symPrefix}tre_regcomp','-Wl,-u,${symPrefix}tre_regexec'," +
            "'-Wl,-u,${symPrefix}tre_regerror','-Wl,-u,${symPrefix}tre_regfree','-ltre','-lintl','-liconv']"
    $compile = "['" + ($Flags -join "','") + "']"
    $options = @('-Dgallium-nine=true', "-Dgallium-d3d9umd-kmd-include=$common",
        "-Dgallium-d3d9umd-kit-include=['$k/um','$k/shared']",
        '--buildtype=release', '-Db_ndebug=true', '-Dprefer_static=true', '--wrap-mode=nodownload',
        '-Dplatforms=windows', '-Dgallium-drivers=i915,crocus,softpipe', '-Dvulkan-drivers=[]', '-Dllvm=disabled',
        '-Dmin-windows-version=7', '-Dglx=disabled', '-Degl=disabled', '-Dgles1=disabled', '-Dgles2=disabled',
        '-Dxmlconfig=disabled', '-Dzstd=disabled', '-Dshared-glapi=enabled', '-Dlibunwind=disabled',
        '-Dgallium-extra-hud=false', "-Dc_args=$compile", "-Dcpp_args=$compile", "-Dc_link_args=$link", "-Dcpp_link_args=$link")
    # Ninja notices changed sources and Meson files, but not another setting, compiler or branch.
    $settings = (@($Mesa, [IO.File]::ReadAllText("$Mesa\VERSION").Trim(), (& "$Mingw\bin\gcc.exe" -dumpfullversion)) + $machine + $options) -join "`n"
    $stamp = "$Build\settings.txt"
    $same = !$Rebuild -and (Test-Path "$Build\build.ninja") -and (Test-Path $stamp) -and ([IO.File]::ReadAllText($stamp) -eq $settings)
    if (!$same) {
        [IO.File]::WriteAllText("$Build.ini", ($machine -join "`n") + "`n")
        # Start over in an empty folder. Meson's --wipe would keep the options of the last time.
        if (Test-Path "$Build\meson-private") {
            Remove-Item -Recurse -Force $Build
            New-Item -ItemType Directory $Build | Out-Null
        }
        & $python -m mesonbuild.mesonmain setup $Build $Mesa --native-file "$Build.ini" @options
        if ($LASTEXITCODE) { throw 'Mesa configuration failed' }
        [IO.File]::WriteAllText($stamp, $settings)
    }
    $wgl = 'src/gallium/targets/wgl/libgallium_wgl.dll'
    $umd = "src/gallium/targets/d3d9umd/$umdDll"
    & $ninja -C $Build -j $Jobs $wgl $umd 'src/gallium/targets/libgl-gdi/opengl32.dll'
    if ($LASTEXITCODE) { throw 'Mesa build failed' }
    & "$Mingw\bin\strip.exe" -o "$out\$icdDll" "$Build\$wgl"
    if ($LASTEXITCODE) { throw 'strip failed' }
    & "$Mingw\bin\strip.exe" -o "$out\$umdDll" "$Build\$umd"
    if ($LASTEXITCODE) { throw 'strip failed' }
} finally {
    $env:Path = $path
    $env:PKG_CONFIG_LIBDIR = $env:PYTHONPATH = $env:NINJA = $null
    $env:PROCESSOR_ARCHITECTURE, $env:PROCESSOR_ARCHITEW6432 = $savedArch
}

$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -products * -latest -version '[16,17)' -property installationPath
if (!$vs) { throw 'Visual Studio 2019 is missing' }
$wddm = "$Mesa\src\gallium\winsys\i915\wddm"
$vcvars = if ($is64) { 'vcvars64.bat' } else { 'vcvars32.bat' }
Set-Content "$Build\bridge.cmd" -Encoding ascii -Value @(
    "@call `"$vs\VC\Auxiliary\Build\$vcvars`" 10.0.19041.0 >nul",
    "@cl /nologo /W4 /WX /MT /O2 /LD `"/I$root\common`" `"/I$wddm`" `"/Fo:$Build\kmt.obj`" `"/Fe:$out\$kmtDll`" `"$wddm\kmt.c`" gdi32.lib user32.lib /link /SUBSYSTEM:WINDOWS,6.00 `"/IMPLIB:$Build\kmt.lib`"")
& "$env:SystemRoot\System32\cmd.exe" /c "$Build\bridge.cmd"
if ($LASTEXITCODE) { throw 'Bridge build failed' }

# Stage Mesa and statically linked MinGW library licenses for the driver package.
$licOut = Join-Path $out 'licenses'
New-Item -ItemType Directory -Force $licOut | Out-Null
$licMap = [ordered]@{
    'Mesa-MIT.txt'              = @("$Mesa\licenses\MIT")
    'Mesa-BSL-1.0.txt'          = @("$Mesa\licenses\BSL-1.0")
    'Mesa-SGI-B-2.0.txt'        = @("$Mesa\licenses\SGI-B-2.0")
    'Mesa-Apache-2.0.txt'       = @("$Mesa\licenses\Apache-2.0")
    'zlib.txt'                  = @("$Mingw\share\licenses\zlib\LICENSE")
    'libtre.txt'                = @("$Mingw\share\licenses\libtre\LICENSE")
    'libsystre.txt'             = @("$Mingw\share\licenses\libsystre\LICENSE")
    'libintl-LGPL-2.1.txt'      = @("$Mingw\share\licenses\gettext-runtime\intl\COPYING.LIB", "$Mingw\share\licenses\gettext-runtime\COPYING")
    'libiconv-LGPL-2.1.txt'     = @("$Mingw\share\licenses\libiconv\COPYING.LIB")
    'winpthreads.txt'           = @("$Mingw\share\licenses\winpthreads\COPYING", "$Mingw\share\licenses\libwinpthread\COPYING")
    'gcc-GPL-3.0.txt'           = @("$Mingw\share\licenses\libgcc\COPYING3", "$Mingw\share\licenses\gcc-libs\COPYING3")
    'gcc-RUNTIME-EXCEPTION.txt' = @("$Mingw\share\licenses\libgcc\COPYING.RUNTIME", "$Mingw\share\licenses\gcc-libs\COPYING.RUNTIME")
}
foreach ($name in $licMap.Keys) {
    $src = $licMap[$name] | Where-Object { Test-Path $_ } | Select-Object -First 1
    if ($src) { Copy-Item -Force $src (Join-Path $licOut $name) }
    else { Write-Host "build-icd.ps1 : warning : missing license file for $name" }
}

Get-ChildItem $out -Filter *.dll | Select-Object Name, Length
