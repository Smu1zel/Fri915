# Build the OpenGL driver (igfxicd32.dll), its D3DKMT bridge (fri915-kmt.dll) and the
# Direct3D driver (igfxumd32.dll), which is Gallium Nine behind the D3DDDI interface.
# All land in mesa_winsys\out, where kmd\igfxkmd.vcxproj picks them up for the package.
#
# MSYS2 packages: mingw-w64-i686-gcc mingw-w64-i686-zlib mingw-w64-i686-pkgconf
#   mingw-w64-i686-libsystre bison flex mingw-w64-x86_64-meson
#   mingw-w64-x86_64-python-mako mingw-w64-x86_64-python-yaml
#   mingw-w64-x86_64-python-packaging
#   mingw-w64-i686-zstd
# Vertex shaders run on the CPU and need LLVM to be fast. Run prepare-llvm.ps1 first.
# -NoLlvm builds the slow interpreter instead, which makes the file about 60 MB smaller.
# The bridge needs Visual Studio 2019 and the Windows 10 2004 SDK/WDK.
# The Direct3D driver uses the WDK headers too.
param(
    [string]$Msys = 'C:\msys64',
    [string]$Mesa = (Join-Path $PSScriptRoot '..\..\mesa-fri915'),
    [string]$Build = (Join-Path $PSScriptRoot 'build'),
    [string]$Llvm = (Join-Path $PSScriptRoot 'llvm\mingw32'),
    [string]$Kit = "${env:ProgramFiles(x86)}\Windows Kits\10\Include\10.0.19041.0",
    [switch]$NoLlvm,
    [int]$Jobs = [Math]::Max(2, [Environment]::ProcessorCount - 2)
)
$ErrorActionPreference = 'Stop'
$Mesa = (Resolve-Path $Mesa).Path
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$out = Join-Path $PSScriptRoot 'out'
New-Item -ItemType Directory -Force $out, $Build | Out-Null
$path = $env:Path
$python = "$Msys\mingw64\bin\python.exe"
$llvmOptions = @('-Dllvm=disabled')
if (!$NoLlvm) {
    if (!(Test-Path "$Llvm\lib\libLLVMFri915Once.a")) { throw "No prepared LLVM in $Llvm. Run prepare-llvm.ps1 or pass -NoLlvm." }
    $dir = (Resolve-Path $Llvm).Path.Replace('\', '/')
    $llvmOptions = @('-Dllvm=enabled', '-Dshared-llvm=disabled', '-Ddraw-use-llvm=true', "-Dllvm:llvm-dir=$dir")
}

try {
    # Meson and Python are 64-bit. The compiler and the libraries are 32-bit.
    $env:Path = "$Msys\mingw32\bin;$Msys\mingw64\bin;$Msys\usr\bin;$env:SystemRoot\System32"
    $env:PKG_CONFIG_LIBDIR = "$Msys\mingw32\lib\pkgconfig"
    if ((& "$Msys\mingw32\bin\gcc.exe" -dumpmachine) -ne 'i686-w64-mingw32') { throw 'Expected MinGW i686' }

    if (!(Test-Path "$Kit\um\d3dumddi.h")) { throw "No WDK headers in $Kit" }
    # A build folder from before the Direct3D driver needs its options added.
    $configured = Test-Path "$Build\build.ninja"
    if (!$configured -or !(Select-String "$Build\build.ninja" -Pattern 'igfxumd32.dll' -SimpleMatch -Quiet)) {
        $again = @()
        if ($configured) {
            # Meson has to read the option list again before it accepts new ones.
            $again += '--reconfigure'
            & $python -m mesonbuild.mesonmain setup @again $Build $Mesa
            if ($LASTEXITCODE) { throw 'Mesa configuration failed' }
        }
        $k = $Kit.Replace('\', '/')
        $common = $root.Replace('\', '/') + '/common'
        $m = $Msys.Replace('\', '/')
        Set-Content "$Build\native.ini" -Encoding ascii -Value @(
            '[binaries]', "c = '$m/mingw32/bin/gcc.exe'", "cpp = '$m/mingw32/bin/g++.exe'",
            "ar = '$m/mingw32/bin/ar.exe'", "python = '$m/mingw64/bin/python.exe'",
            "python3 = '$m/mingw64/bin/python.exe'", "flex = '$m/usr/bin/flex.exe'", "bison = '$m/usr/bin/bison.exe'")
        # Link everything statically: an ICD is loaded into programs that bring
        # their own copies of zlib and the GCC runtime. The -u flags pull TRE in
        # before libregex asks for it.
        $link = "['-static','-Wl,-u,_tre_regcomp','-Wl,-u,_tre_regexec','-Wl,-u,_tre_regerror'," +
                "'-Wl,-u,_tre_regfree','-ltre','-lintl','-liconv']"
        & $python -m mesonbuild.mesonmain setup @again $Build $Mesa --native-file "$Build\native.ini" `
            -Dgallium-nine=true "-Dgallium-d3d9umd-kmd-include=$common" `
            "-Dgallium-d3d9umd-kit-include=['$k/um','$k/shared']" `
            --buildtype=release -Db_ndebug=true -Dprefer_static=true --wrap-mode=nodownload `
            -Dplatforms=windows '-Dgallium-drivers=i915,softpipe' '-Dvulkan-drivers=[]' @llvmOptions `
            -Dmin-windows-version=7 -Dglx=disabled -Degl=disabled -Dgles1=disabled -Dgles2=disabled `
            -Dxmlconfig=disabled -Dzstd=disabled -Dshared-glapi=enabled -Dlibunwind=disabled `
            -Dgallium-extra-hud=false "-Dc_link_args=$link" "-Dcpp_link_args=$link"
        if ($LASTEXITCODE) { throw 'Mesa configuration failed' }
    }
    $wgl = 'src/gallium/targets/wgl/libgallium_wgl.dll'
    $umd = 'src/gallium/targets/d3d9umd/igfxumd32.dll'
    & "$Msys\mingw64\bin\ninja.exe" -C $Build -j $Jobs $wgl $umd 'src/gallium/targets/libgl-gdi/opengl32.dll'
    if ($LASTEXITCODE) { throw 'Mesa build failed' }
    & "$Msys\mingw32\bin\strip.exe" -o "$out\igfxicd32.dll" "$Build\$wgl"
    if ($LASTEXITCODE) { throw 'strip failed' }
    & "$Msys\mingw32\bin\strip.exe" -o "$out\igfxumd32.dll" "$Build\$umd"
    if ($LASTEXITCODE) { throw 'strip failed' }
} finally {
    $env:Path = $path
    $env:PKG_CONFIG_LIBDIR = $null
}

$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -version '[16,17)' -property installationPath
if (!$vs) { throw 'Visual Studio 2019 is missing' }
$wddm = "$Mesa\src\gallium\winsys\i915\wddm"
Set-Content "$Build\bridge.cmd" -Encoding ascii -Value @(
    "@call `"$vs\VC\Auxiliary\Build\vcvars32.bat`" 10.0.19041.0 >nul",
    "@cl /nologo /W4 /WX /MT /O2 /LD `"/I$root\common`" `"/I$wddm`" `"/Fo:$Build\kmt.obj`" `"/Fe:$out\fri915-kmt.dll`" `"$wddm\kmt.c`" gdi32.lib user32.lib /link /SUBSYSTEM:WINDOWS,6.01 `"/IMPLIB:$Build\kmt.lib`"")
& "$env:SystemRoot\System32\cmd.exe" /c "$Build\bridge.cmd"
if ($LASTEXITCODE) { throw 'Bridge build failed' }
Get-ChildItem $out -Filter *.dll | Select-Object Name, Length
