# Build the kernel driver with the VS2019 x86 compiler and the Windows 7 WDK.
# Use this when the Windows 10 WDK's VS integration is unavailable.
param(
    [string]$Wdk = 'D:\wdk71\root\WinDDK\7600.16385.win7_wdk.100208-1538',
    [ValidateSet('Debug','Release')][string]$Configuration = 'Debug'
)
$ErrorActionPreference = 'Stop'
$kmd = $PSScriptRoot
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -version '[16,17)' -property installationPath
$msvc = Get-ChildItem "$vs\VC\Tools\MSVC" -Directory | Sort-Object Name | Select-Object -Last 1
$bin = "$($msvc.FullName)\bin\Hostx64\x86"
$env:Path = "$bin;$($msvc.FullName)\bin\Hostx64\x64;$env:Path"
$out = "$kmd\build\wdk7\$Configuration"
$obj = "$out\obj"
New-Item -ItemType Directory -Force $obj | Out-Null

# Only WDK headers are visible. Mixing in the Windows 10 SDK changes DDI structures.
$env:INCLUDE = "$Wdk\inc\ddk;$Wdk\inc\api;$Wdk\inc\crt"
$env:LIB = "$Wdk\lib\win7\i386"

$flags = @('/nologo','/c','/Zi',"/Fd$obj\igfxkmd.pdb",'/W3','/WX-','/Gz','/GR-','/GF','/Gy','/Zp8',
    '/Oy-','/std:c++17','/Zc:threadSafeInit-','/Zc:sizedDealloc-','/Zc:wchar_t-','/X','/arch:IA32','/GS',
    '/FIwdk7_compat.h',"/I$kmd","/I$kmd\core","/I$kmd\hw","/I$kmd\..\common",
    "/I$Wdk\inc\ddk","/I$Wdk\inc\api","/I$Wdk\inc\crt",
    '/D_X86_=1','/Di386=1','/DSTD_CALL','/DWIN32=100','/D_WIN32_WINNT=0x0601','/DWINVER=0x0601',
    '/DNTDDI_VERSION=0x06010000','/DWINNT=1','/D_NT1X_=100','/DCONDITION_HANDLING=1','/D_CRT_SECURE_CPP_OVERLOAD_SECURE_NAMES=0','/DWIN32_LEAN_AND_MEAN=1')
if ($Configuration -eq 'Debug') { $flags += '/Od','/Oi','/DDBG=1' } else { $flags += '/O2','/DDBG=0','/DNDEBUG' }

$sources = 'core\bdd.cxx','core\bdd_ddi.cxx','core\bdd_dmm.cxx','core\bdd_util.cxx','core\bltfuncs.cxx',
    'core\memory.cxx','core\wddm_render.cxx','hw\intel_hw.cxx','hw\gen3_hw.cxx','hw\gen3_sdvo.cxx','hw\gen3_cursor.cxx','hw\gen3_power.cxx','hw\gen3_panel.cxx'
$objects = foreach ($source in $sources) {
    $object = "$obj\$([IO.Path]::GetFileNameWithoutExtension($source)).obj"
    & "$bin\cl.exe" @flags "/Fo$object" "$kmd\$source" | Out-Host
    if ($LASTEXITCODE) { throw "Compilation failed: $source" }
    $object
}

& "$bin\link.exe" /nologo /DRIVER /SUBSYSTEM:NATIVE,6.01 /OSVERSION:6.1 /VERSION:6.1 /MACHINE:X86 `
    /BASE:0x10000 /ENTRY:GsDriverEntry@8 /NODEFAULTLIB /INCREMENTAL:NO /OPT:REF /OPT:ICF /RELEASE /DEBUG `
    "/PDB:$out\igfxkmd.pdb" "/OUT:$out\igfxkmd.sys" "/MAP:$out\igfxkmd.map" `
    /MERGE:_PAGE=PAGE /MERGE:_TEXT=.text /SECTION:INIT,d `
    @objects displib.lib ntoskrnl.lib hal.lib BufferOverflowK.lib ntstrsafe.lib
if ($LASTEXITCODE) { throw 'Link failed' }
Get-Item "$out\igfxkmd.sys"
