# MS-PL. Writes kmd\hw\gen4\gen4_gdi_shaders.hxx anew after a change in gen4-gdi-shaders.c.
# Needs mesa-fri915 next to Fri915 and its finished 64-bit build (build.cmd Release x64).
param([string]$Msys = 'C:\msys64', [string]$Mesa = "$PSScriptRoot\..\..\mesa-fri915")
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..").Path
$build = "$root\mesa_winsys\build-x64"
$header = "$root\kmd\hw\gen4\gen4_gdi_shaders.hxx"
if (!(Test-Path "$build\build.ninja")) { throw "Build the 64-bit driver first: build.cmd Release x64" }

# With the options that Mesa's own files got
$lines = [IO.File]::ReadAllLines("$build\build.ninja")
$at = 0
while ($lines[$at] -notlike 'build src/intel/compiler/elk/libintel_compiler_elk.a.p/elk_compile_sf.c.obj:*') { ++$at }
while ($lines[$at] -notlike ' ARGS = *') { ++$at }
$options = $lines[$at].Substring(8) -replace '\\', '/' -replace '\\"', '"' -replace '/"', '\"' -replace '"-std=c11"', '"-std=gnu11"'
$libraries = 'src/intel/compiler/elk/libintel_compiler_elk.a', 'src/intel/compiler/libintel_compiler_nir.a', 'src/intel/common/libintel_common.a',
    'src/intel/dev/libintel_dev.a', 'src/intel/isl/libisl.a', 'src/intel/mda/libmda.a', 'src/compiler/nir/libnir.a', 'src/compiler/libcompiler.a',
    'src/compiler/spirv/libvtn.a', 'src/util/libmesa_util.a', 'src/util/libxmlconfig.a', 'src/util/libmesa_util_simd.a', 'src/util/libmesa_util_clflush.a', 'src/util/libmesa_util_clflushopt.a',
    'src/util/blake3/libblake3.a', 'src/c11/impl/libmesa_util_c11.a'
$exe = "$build\gen4-gdi-shaders.exe"
$source = "$PSScriptRoot\gen4-gdi-shaders.c" -replace '\\', '/'
$path = $env:Path
Push-Location $build
try {
    $env:Path = "$Msys\mingw64\bin;$env:Path"
    [IO.File]::WriteAllText("$build\gen4-gdi-shaders.rsp", ($options, "`"$source`"", '-Wno-missing-prototypes', '-Wl,--start-group', ($libraries -join ' '),
        '-lz -lregex -ltre -lintl -liconv -lws2_32 -ladvapi32 -lole32 -lshell32 -Wl,--end-group -lstdc++ -static', "-o `"$($exe -replace '\\', '/')`"") -join "`n")
    & "$Msys\mingw64\bin\gcc.exe" '@gen4-gdi-shaders.rsp'
    if ($LASTEXITCODE) { throw 'The tool does not compile' }
    & $exe "$header.new"
    if ($LASTEXITCODE) { throw 'The tool failed' }
    # Line ends like the other sources
    $text = [IO.File]::ReadAllText("$header.new") -replace "`r`n", "`n" -replace "`n", "`r`n"
    [IO.File]::WriteAllText($header, $text)
    Remove-Item "$header.new"
    Write-Host "Wrote $header"
} finally {
    $env:Path = $path
    Pop-Location
}
