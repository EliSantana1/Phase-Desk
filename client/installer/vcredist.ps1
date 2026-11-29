# Phase Desk setup: install Microsoft's Visual C++ runtime when this computer lacks it.
#
# Same as Moonlight's setup bundle (wix/MoonlightSetup/Bundle.wxs): nothing happens
# when the pinned version or a newer one is installed; otherwise the pinned
# vc_redist is downloaded from Microsoft, checked against its SHA-512, and run quietly.
#
# Exit codes: 0 done (or not needed), 3010 done and Windows must restart, other: failed.
param(
    [Parameter(Mandatory)] [ValidateSet('x64', 'arm64')] [string]$Arch,
    [Parameter(Mandatory)] [string]$Version,
    [Parameter(Mandatory)] [string]$Url,
    [Parameter(Mandatory)] [string]$Sha512
)
$ErrorActionPreference = 'Stop'

# Microsoft's documented detection key for the 2015-2022 runtime.
$key = "HKLM:\SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\$Arch"
$installed = Get-ItemProperty -Path $key -ErrorAction SilentlyContinue
if ($installed -and $installed.Installed -eq 1) {
    $have = [version]::new($installed.Major, $installed.Minor, $installed.Bld)
    $want = [version]$Version
    $want = [version]::new($want.Major, $want.Minor, $want.Build)
    if ($have -ge $want) {
        Write-Output "Visual C++ runtime $have is installed"
        exit 0
    }
}

$file = Join-Path $env:TEMP "phase-desk-vc_redist.$Arch.exe"
try {
    Write-Output "Downloading the Visual C++ runtime $Version from Microsoft"
    [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
    $ProgressPreference = 'SilentlyContinue'
    Invoke-WebRequest -UseBasicParsing -Uri $Url -OutFile $file
    $hash = (Get-FileHash -LiteralPath $file -Algorithm SHA512).Hash
    if ($hash -ne $Sha512.ToUpperInvariant()) {
        Write-Output "The downloaded runtime does not match its SHA-512"
        exit 2
    }
    $p = Start-Process -FilePath $file -ArgumentList '/install', '/quiet', '/norestart' -Wait -PassThru
    # 1638: a newer version is installed, which is fine.
    if ($p.ExitCode -eq 0 -or $p.ExitCode -eq 1638) { exit 0 }
    Write-Output "The runtime installer ended with $($p.ExitCode)"
    exit $p.ExitCode
} catch {
    Write-Output "Could not install the Visual C++ runtime: $($_.Exception.Message)"
    exit 1
} finally {
    Remove-Item -LiteralPath $file -Force -ErrorAction SilentlyContinue
}
