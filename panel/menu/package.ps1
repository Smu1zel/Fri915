# Make fri915-menu.msix from fri915-menu.dll and sign it like the driver.
param([Parameter(Mandatory)][string]$Dll, [string]$Certificate,
      [string]$Bin = "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.0.19041.0")
$ErrorActionPreference = 'Stop'
trap { Write-Host "error : $_"; exit 1 }
$panel = Split-Path $PSScriptRoot
$out = Split-Path $Dll
$package = "$out\fri915-menu.msix"
$files = "$out\menu"
if (!$Certificate) { $Certificate = & "$(Split-Path $panel)\kmd\testcert.ps1" -Bin "$Bin\x86" }
$subject = (Get-Item "Cert:\CurrentUser\My\$Certificate").Subject

New-Item -ItemType Directory -Force $files | Out-Null
Copy-Item $Dll $files
$manifest = New-Object Xml.XmlDocument
$manifest.PreserveWhitespace = $true
$manifest.Load("$PSScriptRoot\AppxManifest.xml")
$manifest.Package.Identity.Publisher = $subject
$manifest.Save("$files\AppxManifest.xml")
Add-Type -AssemblyName System.Drawing
$icon = New-Object Drawing.Icon "$panel\panel.ico", 48, 48
$picture = $icon.ToBitmap()
$picture.Save("$files\logo.png", [Drawing.Imaging.ImageFormat]::Png)
$picture.Dispose()
$icon.Dispose()

# /nv: this Windows SDK does not know the menu of the desktop yet.
$text = & "$Bin\x64\makeappx.exe" pack /o /nv /d $files /p $package
if ($LASTEXITCODE) { throw "makeappx: $($text -match 'Reason:|error: 0x')" }
$text = & "$Bin\x64\signtool.exe" sign /q /fd sha256 /sha1 $Certificate $package
if ($LASTEXITCODE) { throw "signtool cannot sign $package" }
Write-Host "  $package"
