# Use Windows PowerShell with Windows Python, Mako, packaging and PyYAML.
param([string]$Msys = 'C:\MSYS2', [int]$Jobs = 10)
$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..\..')
$python = (Get-Command python.exe).Source
$env:Path = "$(Split-Path $python);$Msys\mingw32\bin;$Msys\usr\bin;$env:Path"
$env:PYTHONPATH = "$PWD\.build-tools"
$env:CC = 'gcc'
$env:CXX = 'g++'
if ((gcc -dumpmachine) -ne 'i686-w64-mingw32') { throw 'Expected MinGW i686' }
if (!(Test-Path mesa/src/gallium/drivers/i915/i915_screen_check.c)) {
    throw 'Apply the Fri915 Mesa patch first. See mesa_winsys/PLAN.md.'
}
if (!(Test-Path .build-tools/mesonbuild)) {
    & $python -m pip install --target .build-tools meson==1.8.5
    if ($LASTEXITCODE) { throw 'Meson installation failed' }
}
if (!(Test-Path build-i915/build.ninja)) {
    $py = $python.Replace('\','/')
    Set-Content i915-native.ini -Encoding ascii -Value @('[binaries]', "python3 = '$py'", "python = '$py'")
    & $python -m mesonbuild.mesonmain setup build-i915 mesa --native-file i915-native.ini `
        --buildtype=release --wrap-mode=nodownload -Dplatforms=windows `
        '-Dgallium-drivers=i915,softpipe' '-Dvulkan-drivers=[]' -Dllvm=disabled `
        -Dmin-windows-version=7 -Dglx=disabled -Degl=disabled -Dgles1=disabled `
        -Dgles2=disabled -Dxmlconfig=disabled -Dzstd=disabled -Dshared-glapi=enabled `
        -Dlibunwind=disabled -Dgallium-extra-hud=false
    if ($LASTEXITCODE) { throw 'Mesa configuration failed' }
}
$target = 'src/gallium/drivers/i915'
ninja -C build-i915 -j $Jobs "$target/i915-screen-check.exe"
if ($LASTEXITCODE) { throw 'i915 link failed' }
& ".\build-i915\$target\i915-screen-check.exe"
if ($LASTEXITCODE) { throw "Screen check failed ($LASTEXITCODE)" }

# Ninja uses a thin archive. Repack the exact members for use outside this build tree.
$members = @(ar t "build-i915/$target/libi915.a")
if ($LASTEXITCODE -or !$members.Count) { throw 'Missing i915 objects' }
$archive = "build-i915/libi915-$PID.a"
ar crs $archive @members
if ($LASTEXITCODE) { throw 'Archive creation failed' }
Move-Item -LiteralPath $archive -Destination build-i915/libi915.a -Force
