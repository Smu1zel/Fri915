# Give the thumbprint of the test certificate "Fri915 Test" that signs the package. The WDK would
# make one that carries the name of the user. It is made at the first build and stays in the
# certificate store of the user, so a PC that trusts it takes later builds, too.
# To sign with another one, import its .pfx file first (certutil -user -importpfx).
param([string]$Bin = "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.0.19041.0\x86")
$ErrorActionPreference = 'Stop'
trap { Write-Host "error : $_"; exit 1 }
$name = 'Fri915 Test'
function Find-Certificate {
    $my = New-Object Security.Cryptography.X509Certificates.X509Store 'My', 'CurrentUser'
    $my.Open('ReadOnly')
    $my.Certificates | Where-Object { $_.Subject -eq "CN=$name" -and $_.HasPrivateKey -and $_.NotAfter -gt (Get-Date) } |
        Sort-Object NotAfter -Descending | Select-Object -First 1
    $my.Close()
}
$certificate = Find-Certificate
if (!$certificate) {
    # sha1, because Windows 7 only accepts sha256 after an update (KB3033929)
    & "$Bin\makecert.exe" -r -pe -a sha1 -len 2048 -sky signature -ss My -sr CurrentUser `
        -eku 1.3.6.1.5.5.7.3.3 -e 12/31/2039 -n "CN=$name" | Out-Null
    $certificate = Find-Certificate
    if (!$certificate) { throw "No test certificate from $Bin\makecert.exe" }
}
$certificate.Thumbprint
