# Creates one site per server variant in the guest and starts IIS FTP. Runs at every start of the VM.
$ErrorActionPreference = 'Stop'
$root = 'C:\nui-sftp-iis'
$appcmd = "$env:windir\System32\inetsrv\appcmd.exe"
$thumbprint = (Get-ChildItem Cert:\LocalMachine\My | Where-Object Subject -eq 'CN=nui-sftp-ftp-test-iis').Thumbprint

function Invoke-AppCmd {
    $output = & $appcmd @args
    if ($LASTEXITCODE -ne 0) { throw "appcmd $args failed: $output" }
}

function New-FtpSite([string]$name, [string]$bindings, [string[]]$settings) {
    Invoke-AppCmd add site /name:$name "/bindings:$bindings" "/physicalPath:$root\ftp"
    $all = @(
        "security.ssl.serverCertHash:$thumbprint"
        'security.ssl.controlChannelPolicy:SslAllow'
        'security.ssl.dataChannelPolicy:SslAllow'
        'security.authentication.basicAuthentication.enabled:true'
    ) + $settings | ForEach-Object { "/[name='$name'].ftpServer.$_" }
    Invoke-AppCmd set config /section:system.applicationHost/sites @all /commit:apphost
}

New-FtpSite 'default' 'ftp/*:21:,ftp/*:990:' @()
New-FtpSite 'limits' 'ftp/*:2100:' @(
    'connections.maxConnections:3', 'connections.controlChannelTimeout:15', 'connections.dataChannelTimeout:10')
New-FtpSite 'keep' 'ftp/*:2101:' @('fileHandling.keepPartialUploads:true', 'fileHandling.allowReplaceOnRename:true')

Invoke-AppCmd set config /section:system.ftpServer/security/authorization `
    "/+[accessType='Allow',users='ftptest',permissions='Read,Write']" /commit:apphost
Invoke-AppCmd set config /section:system.ftpServer/firewallSupport /lowDataChannelPort:20000 /highDataChannelPort:20099 /commit:apphost
& icacls.exe "$root\ftp" /grant 'ftptest:(OI)(CI)M' | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'icacls failed' }
Start-Service ftpsvc
