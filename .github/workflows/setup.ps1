# Install the Visual Studio 2019 Build Tools and the WDK for Windows 10 2004 on a runner of GitHub.
$ErrorActionPreference = 'Stop'

function Install-Program([string]$name, [string]$url, [string[]]$options) {
    $file = "$env:RUNNER_TEMP\$name"
    & curl.exe -fsSL --retry 3 -o $file $url
    if ($LASTEXITCODE) { throw "Downloading $url failed" }
    $signature = Get-AuthenticodeSignature $file
    if ($signature.Status -ne 'Valid' -or $signature.SignerCertificate.Subject -notmatch 'O=Microsoft Corporation') {
        throw "$name is not signed by Microsoft"
    }
    $process = Start-Process $file $options -Wait -PassThru
    if ($process.ExitCode -notin 0, 3010) { throw "$name failed with $($process.ExitCode)" }
}

# The newer WDK of the runner has files in common with this one, which then stay the newer ones.
Get-ChildItem 'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall' | Get-ItemProperty |
    Where-Object { $_.DisplayName -like 'Windows Driver Kit - Windows*' -and $_.BundleCachePath } | ForEach-Object {
        Write-Host "Removing $($_.DisplayName) $($_.DisplayVersion)"
        $process = Start-Process $_.BundleCachePath '/uninstall', '/quiet', '/norestart' -Wait -PassThru
        if ($process.ExitCode -notin 0, 3010) { throw "Removing it failed with $($process.ExitCode)" }
    }

Install-Program 'vs_buildtools.exe' 'https://aka.ms/vs/16/release/vs_buildtools.exe' @(
    '--quiet', '--wait', '--norestart', '--nocache',
    '--add', 'Microsoft.VisualStudio.Workload.VCTools',
    '--add', 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64')
Install-Program 'wdksetup.exe' 'https://go.microsoft.com/fwlink/?linkid=2128854' @('/features', '+', '/quiet', '/norestart', '/ceip', 'off')

# The extension with the driver toolset does not install into the Build Tools. Its files are enough.
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -products * -latest -version '[16,17)' -property installationPath
if (!$vs) { throw 'The Build Tools are missing' }
$kit = "${env:ProgramFiles(x86)}\Windows Kits\10"
$vsix = "$kit\Vsix\VS2019\WDK.vsix"
foreach ($file in $vsix, "$kit\Include\10.0.19041.0\km\ntddk.h", "$kit\DesignTime\CommonConfiguration\Neutral\WDK\WDK.Legacy.props") {
    if (!(Test-Path $file)) { throw "The WDK is incomplete: no $file" }
}
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = [IO.Compression.ZipFile]::OpenRead($vsix)
foreach ($entry in $zip.Entries) {
    $path = [Uri]::UnescapeDataString($entry.FullName)
    if ($path -notlike '$MSBuild/*' -or $path.EndsWith('/')) { continue }
    $to = Join-Path "$vs\MSBuild" $path.Substring(9)
    New-Item -ItemType Directory -Force (Split-Path $to) | Out-Null
    [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $to, $true)
}
$zip.Dispose()
