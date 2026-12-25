# Get what build-icd.ps1 needs, once: 32-bit GCC, the Python modules of Mesa and LLVM.
# Everything lands in mesa_winsys\toolchain and mesa_winsys\llvm, which Git ignores.
# Nothing on the PC is changed. build-icd.ps1 runs this by itself.
#
# MSYS2 dropped its 32-bit compiler, but its server still has the old packages. These fit
# together and are checked against their SHA-256. LLVM 20 was built with this GCC.
param(
    [string]$Msys = 'C:\msys64',
    [switch]$NoLlvm
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path # Windows 7 has no $PSScriptRoot in scripts
$root = Join-Path $here 'toolchain'
$store = Join-Path $root 'packages'
$tools = "$Msys\usr\bin"
foreach ($tool in 'bsdtar', 'curl', 'bison', 'flex', 'm4', 'grep') {
    if (!(Test-Path "$tools\$tool.exe")) {
        throw "$tools\$tool.exe is missing. Install MSYS2 (https://www.msys2.org) and run in its shell: pacman -S --needed bison flex curl"
    }
}
New-Item -ItemType Directory -Force $store | Out-Null

$mingw = 'https://repo.msys2.org/mingw/mingw32/mingw-w64-i686-{0}-any.pkg.tar.zst'
$compiler = @(
    @('gcc-15.2.0-8', 'd4f61384fe9e60df922ecb398add897d81fe6293dd86665c55c29b6b71f1dc37'),
    @('gcc-libs-15.2.0-8', '414a102b12cb004fcf3de1a2ee3266b648a490669316b8962e4e10765ca15838'),
    @('binutils-2.45-2', 'c8bfcbe16da9e059bfbb93156128807ede12dcbf4e1c47f9f0eedc5c4dff89ba'),
    @('headers-git-13.0.0.r91.gfc0b67305-1', 'f1f9e2ea345c49db8020e40886ca6f5d1a3dac49a2cda8654592be800b86a4ce'),
    @('crt-git-13.0.0.r91.gfc0b67305-1', '512da09c746632c3030fe80cad2f3bc041728f3f595af70c830956ab3c1db3fc'),
    @('winpthreads-13.0.0.r91.gfc0b67305-1', 'f55e9904a6a6f827c5baf74abd1b855aef75320421c1c6714b704ee4b2b3afa6'),
    @('libwinpthread-13.0.0.r91.gfc0b67305-1', 'ae553e397e42951924b692523755df115e683f19da70d8c3b02cdb7e43676ac9'),
    @('zlib-1.3.1-1', 'e1a5c74f5056e147fa0f48ce5f7b99bbf1dc67a4c7b60d0ffbb3ab1594a74e7b'),
    @('zstd-1.5.7-1', 'b934f5b99d6456bb2923536b8fdbb2fa38cf9e070662094b058771ba64970649'),
    @('gmp-6.3.0-2', 'cb23f87b33c20ae2de9638145a56bffdddf01a2afce2cb6dc43753d4e27bc448'),
    @('mpfr-4.2.2-1', 'aa1d791bc828a76ebd089d25546c650efb3cc7255b98e1eb90b2ba88d5d9f589'),
    @('mpc-1.3.1-2', 'b3c29722ceb35f6e53454e6801bdafeceb6c9fddc1fb2679bebb499f044744b5'),
    @('isl-0.27-1', 'd32b3748682ea09a2136e9a2d7bd7b194d9e94af1f04cdc6434e3b322451a969'),
    @('libiconv-1.18-1', '6ce489232c534da825d130f8c7874a9d8793c903721ad52cfd2ed20720f6c4cd'),
    @('gettext-runtime-0.26-1', '1483798154da0b914074320c58eb51c5f1a942ff1efd6dd5e60cd00806515e49'),
    @('libsystre-1.0.2-1', '085c4da092eaafdf41b82326e109bd0508aeb8864f92a5b804af673ea477d45e'),
    @('libtre-git-r177.07e66d0-2', '1696426f6ffecd239e4664c0f64b460144a90da440cf680e9bc32f32b71ceafb'),
    @('windows-default-manifest-6.4-4', 'd17fe93371dde88f46ccdee399320b9e5b4d9a9dcc5f090d1e333d2d6989b105')
)
$llvm = @('llvm-20.1.8-2', '37d141fde9fdfc1be0df2fb95cfdc850d11bdb40c9ab4f4b41b45da9f951a297')
# All of them run without a compiled part, so any Python from 3.9 on will do.
$pypi = 'https://files.pythonhosted.org/packages/'
$modules = @(
    @('22/a3/9b9ca250146b2eace017d7931cabb44a65c04b79f6f046d74e9c94bd5da3/meson-1.8.5-py3-none-any.whl', '15ab2cca08271bc055bc33a4929b7c58f15ad67df4c1fa65dc223e822b882bef'),
    @('87/fb/99f81ac72ae23375f22b7afdb7642aba97c00a713c217124420147681a2f/mako-1.3.10-py3-none-any.whl', 'baef24a52fc4fc514a0887ac600f9f1cff3d82c61d4d700a1fa84d597b88db59'),
    @('20/12/38679034af332785aac8774540895e234f4d07f7545804097de4b666afd8/packaging-25.0-py3-none-any.whl', '29572ef2b1f17581046b3a2227d5c611fb25ec70ca1ba8554b24b0e69331a484'),
    @('b2/97/5d42485e71dfc078108a86d6de8fa46db44a1a9295e89c5d6d4a06e23a62/markupsafe-3.0.2.tar.gz', 'ee55d3edf80167e48ea11a923c7386f4669df67d7994554387f84e7d8b0a2bf0'),
    @('54/ed/79a089b6be93607fa5cdaedf301d7dfb23af5f25c398d5ead2525b063e17/pyyaml-6.0.2.tar.gz', 'd584d9ec91ad65861cc08d42e834324ef890a082e591037abe114850ff7bbc3e')
)

function Get-Sum([string]$path) {
    $sha = [Security.Cryptography.SHA256]::Create()
    $file = [IO.File]::OpenRead($path)
    try { -join ($sha.ComputeHash($file) | ForEach-Object { $_.ToString('x2') }) } finally { $file.Close() }
}

function Get-Package([string]$url, [string]$sum) {
    $path = Join-Path $store ($url -split '/')[-1]
    if ((Test-Path $path) -and (Get-Sum $path) -eq $sum) { return $path }
    Write-Host "  $(Split-Path $path -Leaf)"
    # The PowerShell of Windows 7 may not know TLS 1.2
    & "$tools\curl.exe" -fsSL --retry 3 -o "$path.part".Replace('\', '/') $url
    if ($LASTEXITCODE) { throw "Downloading $url failed" }
    if ((Get-Sum "$path.part") -ne $sum) { throw "$url is not the expected file" }
    Move-Item -Force "$path.part" $path
    $path
}

$path = $env:Path
try {
    $env:Path = "$tools;$env:SystemRoot\System32"
    if (!(Test-Path "$root\compiler.ok")) {
        Write-Host 'Getting the 32-bit compiler'
        foreach ($p in $compiler) {
            $file = Get-Package ($mingw -f $p[0]) $p[1]
            & "$tools\bsdtar.exe" -xf $file.Replace('\', '/') -C $root.Replace('\', '/') mingw32
            if ($LASTEXITCODE) { throw "Unpacking $file failed" }
        }
        Set-Content "$root\compiler.ok" $compiler[0][0]
    }
    if (!(Test-Path "$root\python.ok")) {
        Write-Host 'Getting the Python modules'
        New-Item -ItemType Directory -Force "$root\python" | Out-Null
        foreach ($m in $modules) {
            $file = (Get-Package ($pypi + $m[0]) $m[1]).Replace('\', '/')
            $to = "$root\python".Replace('\', '/')
            if ($file.EndsWith('.whl')) { & "$tools\bsdtar.exe" -xf $file -C $to }
            elseif ($file -match 'markupsafe') { & "$tools\bsdtar.exe" -xf $file -C $to --strip-components 2 '*/src/markupsafe' }
            else { & "$tools\bsdtar.exe" -xf $file -C $to --strip-components 2 '*/lib/yaml' }
            if ($LASTEXITCODE) { throw "Unpacking $file failed" }
        }
        Set-Content "$root\python.ok" 'ok'
    }
    if (!$NoLlvm -and !(Test-Path "$here\llvm\mingw32\lib\libLLVMFri915Once.a")) {
        Write-Host 'Getting LLVM'
        $file = Get-Package ($mingw -f $llvm[0]) $llvm[1]
        & (Join-Path $here 'prepare-llvm.ps1') -Package $file -Msys $Msys -Mingw "$root\mingw32"
    }
} finally {
    $env:Path = $path
}
