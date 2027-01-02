# Runs once in the guest at the first logon, from the CD that build-image.sh made. Turns a fresh Windows Server Core into
# the IIS FTP test image and shuts it down. Sites and fixtures are not part of the image, every start brings them in.
# Everything it says goes to the serial port, which build-image.sh reads. The last line is "provision: done" or
# "provision: failed", "expires=" says when the evaluation ends.
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$media = Split-Path -Parent $MyInvocation.MyCommand.Path
$root = 'C:\nui-sftp-iis'
# The host behind QEMU's user network.
$hostAddress = '10.0.2.2'

$serial = New-Object System.IO.Ports.SerialPort 'COM1', 115200
$serial.Open()
$watch = [Diagnostics.Stopwatch]::StartNew()
function Write-Serial([string]$text) { $serial.WriteLine($text) }
function Step([string]$text) { Write-Serial ('[{0,4:N0} s] {1}' -f $watch.Elapsed.TotalSeconds, $text) }

function Install-Ssh {
    if (-not (Get-Service sshd -ErrorAction SilentlyContinue)) {
        Step 'ssh is not part of this Windows, installing it'
        Add-WindowsCapability -Online -Name 'OpenSSH.Server~~~~0.0.1.0' | Out-Null
    }
    New-Item -ItemType Directory -Force 'C:\ProgramData\ssh' | Out-Null
    $keys = 'C:\ProgramData\ssh\administrators_authorized_keys'
    Copy-Item "$media\authorized_keys" $keys -Force
    # sshd refuses the file when others than Administrators and SYSTEM may write it.
    & icacls.exe $keys /inheritance:r /grant '*S-1-5-32-544:F' /grant '*S-1-5-18:F' | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'icacls failed' }
    Set-Service sshd -StartupType Automatic
}

function Install-Ftp {
    # Takes almost four minutes, most of them idle: Windows is still busy with itself after the setup.
    $result = Install-WindowsFeature Web-Ftp-Service, Web-Scripting-Tools
    if (-not $result.Success) { throw 'the FTP feature did not install' }
    # Started once its sites are there.
    Set-Service ftpsvc -StartupType Manual
    Get-Service w3svc -ErrorAction SilentlyContinue | Set-Service -StartupType Disabled
}

try {
    Step "started on $((Get-CimInstance Win32_OperatingSystem).Caption), build $([Environment]::OSVersion.Version)"
    # The clock of the VM runs in UTC, whatever the time zone of the host is.
    Set-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control\TimeZoneInformation' RealTimeIsUniversal 1 -Type DWord

    Step 'ssh'
    Install-Ssh
    Step 'IIS FTP'
    Install-Ftp

    Step 'user, certificate, firewall'
    $password = ConvertTo-SecureString (Get-Content "$media\ftp-password" -TotalCount 1) -AsPlainText -Force
    New-LocalUser ftptest -Password $password -PasswordNeverExpires -UserMayNotChangePassword | Out-Null
    Add-LocalGroupMember -SID 'S-1-5-32-545' -Member ftptest
    New-Item -ItemType Directory -Force "$root\ftp\workspaces" | Out-Null
    New-SelfSignedCertificate -Subject 'CN=nui-sftp-ftp-test-iis' -DnsName 'nui-sftp-ftp-test-iis' `
        -CertStoreLocation Cert:\LocalMachine\My -NotAfter (Get-Date).AddYears(20) | Out-Null
    # Only the host reaches the guest, on its loopback.
    New-NetFirewallRule -Name 'nui-sftp-test' -DisplayName 'nui-sftp test host' -Direction Inbound -Protocol TCP `
        -LocalPort 22, 21, 990, '2100-2199', '20000-20099' -RemoteAddress $hostAddress -Action Allow | Out-Null

    Step 'activating the evaluation'
    (& cscript.exe //nologo C:\Windows\System32\slmgr.vbs /ato) | Where-Object { $_ } | ForEach-Object { Write-Serial "  $_" }
    (& cscript.exe //nologo C:\Windows\System32\slmgr.vbs /dlv) | Where-Object { $_ -match 'Status|Expir|rearm' } |
        ForEach-Object { Write-Serial "  $_" }

    $license = Get-CimInstance SoftwareLicensingProduct -Filter 'PartialProductKey IS NOT NULL' |
        Where-Object Name -like 'Windows*' | Select-Object -First 1
    # Without an activation this is the end of the first ten days.
    Write-Serial ('expires={0:yyyy-MM-dd}' -f (Get-Date).AddMinutes($license.GracePeriodRemaining))

    Step 'cleaning up'
    & dism.exe /Online /Cleanup-Image /StartComponentCleanup /ResetBase /Quiet
    if ($LASTEXITCODE -notin 0, 3010) { throw "dism failed with $LASTEXITCODE" }
    Optimize-Volume -DriveLetter C -ReTrim
    $volume = Get-Volume -DriveLetter C
    Step ('{0:N1} GB used on C:' -f (($volume.Size - $volume.SizeRemaining) / 1GB))
    Write-Serial 'provision: done'
} catch {
    Write-Serial "  $_ $($_.InvocationInfo.PositionMessage)"
    Write-Serial 'provision: failed'
}
$serial.Close()
& shutdown.exe /s /t 0
