# Creates one site per server variant in the guest and starts IIS FTP. Runs at every start of the VM.
$ErrorActionPreference = 'Stop'
$root = 'C:\nui-sftp-iis'
$appcmd = "$env:windir\System32\inetsrv\appcmd.exe"
$thumbprint = (Get-ChildItem Cert:\LocalMachine\My | Where-Object Subject -eq 'CN=nui-sftp-ftp-test-iis').Thumbprint

function Invoke-AppCmd {
    $output = & $appcmd @args
    if ($LASTEXITCODE -ne 0) { throw "appcmd $args failed: $output" }
}

# Each site has an address of its own, because IIS speaks implicit TLS on port 990 alone. vm/start-vm.sh forwards to them.
function New-FtpSite([string]$name, [string]$address, [string[]]$settings) {
    if (-not (Get-NetIPAddress -IPAddress $address -ErrorAction SilentlyContinue)) {
        & netsh.exe interface ipv4 add address $interface $address 255.255.255.0 | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "adding the address $address failed" }
    }
    Invoke-AppCmd add site /name:$name "/bindings:ftp/${address}:21:,ftp/${address}:990:" "/physicalPath:$root\ftp"
    $all = @(
        "security.ssl.serverCertHash:$thumbprint"
        'security.ssl.controlChannelPolicy:SslAllow'
        'security.ssl.dataChannelPolicy:SslAllow'
        'security.authentication.basicAuthentication.enabled:true'
    ) + $settings | ForEach-Object { "/[name='$name'].ftpServer.$_" }
    Invoke-AppCmd set config /section:system.applicationHost/sites @all /commit:apphost
}

$interface = (Get-NetIPAddress -IPAddress 10.0.2.15).InterfaceIndex
& netsh.exe interface ipv4 set interface $interface dhcpstaticipcoexistence=enabled | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'allowing further addresses failed' }

New-FtpSite 'default' '10.0.2.15' @()
# IIS ends an idle login about 10 s after its timeout.
New-FtpSite 'limits' '10.0.2.16' @(
    'connections.maxConnections:3', 'connections.controlChannelTimeout:5', 'connections.dataChannelTimeout:10')
New-FtpSite 'keep' '10.0.2.17' @('fileHandling.keepPartialUploads:true', 'fileHandling.allowReplaceOnRename:true')

Invoke-AppCmd set config /section:system.ftpServer/security/authorization `
    "/+[accessType='Allow',users='ftptest',permissions='Read,Write']" /commit:apphost
Invoke-AppCmd set config /section:system.ftpServer/firewallSupport /lowDataChannelPort:20000 /highDataChannelPort:20099 /commit:apphost
& icacls.exe "$root\ftp" /grant 'ftptest:(OI)(CI)M' | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'icacls failed' }
Start-Service ftpsvc
