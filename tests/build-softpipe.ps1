# Run in a separate PowerShell process. Assumes mesa/ is next to the src/ checkout.
param([string]$Msys = 'C:\MSYS2', [int]$Jobs = 10)
$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..\..')
$python = (Get-Command python.exe).Source
$bin = "$Msys\mingw32\bin"
$env:Path = "$(Split-Path $python);$bin;$Msys\usr\bin;$env:Path"
$env:PYTHONPATH = "$PWD\.build-tools"
$env:CC = 'gcc'
$env:CXX = 'g++'
if ((gcc -dumpmachine) -ne 'i686-w64-mingw32') { throw 'Expected MinGW i686' }
if (!(Test-Path .build-tools/mesonbuild)) {
    & $python -m pip install --target .build-tools meson==1.8.5
    if ($LASTEXITCODE) { throw 'Meson installation failed' }
}
if (!(Test-Path build-sp/build.ninja)) {
    $py = $python.Replace('\','/')
    Set-Content sp-native.ini -Encoding ascii -Value @('[binaries]', "python3 = '$py'", "python = '$py'")
    & $python -m mesonbuild.mesonmain setup build-sp mesa --native-file sp-native.ini `
        --buildtype=release --wrap-mode=nodownload -Dplatforms=windows `
        -Dgallium-drivers=softpipe '-Dvulkan-drivers=[]' -Dllvm=disabled `
        -Dmin-windows-version=7 -Dglx=disabled -Degl=disabled -Dgles1=disabled `
        -Dgles2=disabled -Dxmlconfig=disabled -Dzstd=disabled -Dshared-glapi=enabled `
        -Dlibunwind=disabled -Dgallium-extra-hud=false
    if ($LASTEXITCODE) { throw 'Mesa configuration failed' }
}
ninja -C build-sp -j $Jobs src/gallium/targets/libgl-gdi/opengl32.dll
if ($LASTEXITCODE) { throw 'Mesa build failed' }
$out = 'softpipe-x86'
New-Item -ItemType Directory -Force $out | Out-Null
Copy-Item build-sp/src/gallium/targets/libgl-gdi/opengl32.dll $out
Copy-Item build-sp/src/gallium/targets/wgl/libgallium_wgl.dll $out
gcc -Wall -Wextra -Werror -O2 -static -o "$out/softpipe-check.exe" `
    "$PSScriptRoot/softpipe.c" -lopengl32 -lgdi32 -luser32
if ($LASTEXITCODE) { throw 'Test build failed' }

# Resolve only the known MinGW runtime imports, including their dependencies.
$seen = @{}
function Copy-RuntimeDependencies([string]$file) {
    if ($seen[$file]) { return }
    $seen[$file] = $true
    $imports = & "$bin\objdump.exe" -p $file | Select-String 'DLL Name:'
    if ($LASTEXITCODE) { throw "Failed to inspect $file" }
    foreach ($line in $imports) {
        if ($line -match 'DLL Name:\s+(libgcc_s_dw2-1|libstdc\+\+-6|libwinpthread-1|zlib1|libsystre-0|libtre-5|libintl-8|libiconv-2)\.dll\s*$') {
            $dll = "$($Matches[1]).dll"
            Copy-Item "$bin\$dll" $out
            Copy-RuntimeDependencies "$out\$dll"
        }
    }
}
Copy-RuntimeDependencies "$out\opengl32.dll"
Copy-RuntimeDependencies "$out\libgallium_wgl.dll"
Copy-Item "$PSScriptRoot\SOFTPIPE.md" $out
$licenses = "$out\licenses"
New-Item -ItemType Directory -Force $licenses | Out-Null
Copy-Item mesa/docs/license.rst $licenses
New-Item -ItemType Directory -Force "$licenses\mesa" | Out-Null
Copy-Item mesa/licenses/* -Destination "$licenses\mesa" -Recurse -Force
foreach ($package in 'gcc-libs','gettext-runtime','libiconv','libsystre','libtre','libwinpthread','zlib') {
    Copy-Item "$Msys\mingw32\share\licenses\$package" $licenses -Recurse -Force
}
$env:Path = "$env:SystemRoot\System32;$env:SystemRoot"
$env:GALLIUM_DRIVER = 'softpipe'
& ".\$out\softpipe-check.exe"
if ($LASTEXITCODE) { throw "WGL check failed ($LASTEXITCODE)" }
