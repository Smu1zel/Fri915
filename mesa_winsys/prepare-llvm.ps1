# Unpack MSYS2's last MINGW32 build of LLVM 20 for build-icd.ps1. setup.ps1 downloads the
# package, checks it and calls this.
param(
    [Parameter(Mandatory = $true)][string]$Package,
    [string]$Msys = 'C:\msys64',
    [string]$Mingw,
    [string]$Out
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
if (!$Mingw) { $Mingw = Join-Path $here 'toolchain\mingw32' }
if (!$Out) { $Out = Join-Path $here 'llvm' }
$path = $env:Path
try {
    $env:Path = "$Mingw\bin;$Msys\usr\bin;$env:SystemRoot\System32"
    $Package = (Resolve-Path $Package).Path
    # Unpacking again also completes what an earlier attempt has left.
    New-Item -ItemType Directory -Force $Out | Out-Null
    & "$Msys\usr\bin\bsdtar.exe" -xf $Package.Replace('\', '/') -C $Out.Replace('\', '/') mingw32/include mingw32/lib
    if ($LASTEXITCODE) { throw 'Unpacking failed' }

    # GCC 15 built the package with emulated thread-local storage. GCC 16 uses the
    # native kind, so its libstdc++ lacks the two variables that std::call_once
    # shares with __once_proxy. Give LLVM its own set of all three.
    Set-Location "$Out\mingw32\lib"
    Set-Content once.map -Encoding ascii -Value @(
        '___emutls_v._ZSt11__once_call ___emutls_v.llvm_once_call',
        '___emutls_v._ZSt15__once_callable ___emutls_v.llvm_once_callable',
        '___once_proxy _llvm_once_proxy')
    foreach ($name in & "$Msys\usr\bin\grep.exe" -l 'emutls_v._ZSt11__once_call' @(Get-ChildItem libLLVM*.a | ForEach-Object { $_.Name })) {
        & "$Mingw\bin\objcopy.exe" --redefine-syms=once.map $name
        if ($LASTEXITCODE) { throw "objcopy failed for $name" }
    }
    Set-Content once.c -Encoding ascii -Value @(
        '// Control records of libgcc''s emulated TLS: size, alignment, state, initial value',
        'struct emutls { unsigned size, align; void *state, *initial; };',
        'extern void *__emutls_get_address(struct emutls *);',
        'struct emutls callable __asm__("___emutls_v.llvm_once_callable") = {4, 4, 0, 0};',
        'struct emutls call __asm__("___emutls_v.llvm_once_call") = {4, 4, 0, 0};',
        'void llvm_once_proxy(void) { (*(void (**)(void))__emutls_get_address(&call))(); }')
    & "$Mingw\bin\gcc.exe" -O2 -c once.c -o once.o
    if ($LASTEXITCODE) { throw 'The compiler failed' }
    & "$Mingw\bin\ar.exe" crs libLLVMFri915Once.a once.o
    if ($LASTEXITCODE) { throw 'ar failed' }
    Remove-Item once.map, once.c, once.o
} finally {
    $env:Path = $path
    Set-Location $here
}
"LLVM is ready in $Out\mingw32"
