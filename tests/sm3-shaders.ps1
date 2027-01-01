# Compiles sm3-shaders.hlsl for sm3-check.c, or another file of this folder: sm3-shaders.ps1 speed-shaders
param([string]$Name = 'sm3-shaders')
$ErrorActionPreference = 'Stop'
$fxc = "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.0.19041.0\x64\fxc.exe"
$source = "$PSScriptRoot\$Name.hlsl"
$out = @("// Made from $Name.hlsl by sm3-shaders.ps1")
foreach ($m in [regex]::Matches((Get-Content -Raw $source), '(?m)^\w+ ((vs|ps)_\w+)\(')) {
    $entry = $m.Groups[1].Value
    $temp = [IO.Path]::GetTempFileName()
    & $fxc /nologo /T "$($m.Groups[2].Value)_3_0" /E $entry /Fo $temp $source | Out-Null
    if ($LASTEXITCODE) { throw "$entry does not compile" }
    $b = [IO.File]::ReadAllBytes($temp)
    Remove-Item $temp
    $words = for ($i = 0; $i -lt $b.Length; $i += 4) { '0x{0:x8}' -f [BitConverter]::ToUInt32($b, $i) }
    $out += "static const DWORD $entry[] = {"
    for ($i = 0; $i -lt $words.Count; $i += 10) { $out += '   ' + ($words[$i..([Math]::Min($i + 9, $words.Count - 1))] -join ', ') + ',' }
    $out += '};'
}
[IO.File]::WriteAllText("$PSScriptRoot\$Name.h", ($out -join "`n") + "`n")
