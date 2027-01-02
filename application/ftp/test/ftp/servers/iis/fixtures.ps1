# The tree of ../common/fixtures.sh as far as NTFS holds it ("a -> b.txt" cannot exist there). Tests work on copies of it.
$ErrorActionPreference = 'Stop'
$fixtures = 'C:\nui-sftp-iis\fixtures'
if (Test-Path -LiteralPath $fixtures) { cmd /c "rd /s /q $fixtures" }
New-Item -ItemType Directory -Force "$fixtures\directory\nested", "$fixtures\unwritable" | Out-Null
function Write-Bytes([string]$name, [byte[]]$bytes) { [IO.File]::WriteAllBytes("\\?\$fixtures\$name", $bytes) }
function Write-Text([string]$name, [string]$text) { Write-Bytes $name ([Text.Encoding]::ASCII.GetBytes($text)) }
$unit = [Text.Encoding]::ASCII.GetBytes("nui-sftp`n")
$large = New-Object byte[] 10485760
for ($filled = 0; $filled -lt $large.Length;) {
    if ($filled -eq 0) { [Array]::Copy($unit, $large, $unit.Length); $filled = $unit.Length }
    else { $count = [Math]::Min($filled, $large.Length - $filled); [Array]::Copy($large, 0, $large, $filled, $count); $filled += $count }
}
foreach ($file in @(@('empty.bin', 0), @('one.bin', 1), @('almost-a-chunk.bin', 16383), @('chunk.bin', 16384), @('large.bin', 10485760))) {
    $part = New-Object byte[] $file[1]
    [Array]::Copy($large, $part, $part.Length)
    Write-Bytes $file[0] $part
}
Write-Text 'plain.txt' "plain text`n"
Write-Text 'directory\nested\inside.txt' "nested`n"
Write-Text 'name with spaces.txt' "spaces`n"
Write-Text ' leading space.txt' "leading`n"
$umlauts = -join [char[]](0xFC, 0x6E, 0xEF, 0x63, 0xF6, 0x64, 0xE9, 0x2D, 0x540D, 0x524D)
Write-Text "$umlauts.txt" "utf8`n"
Write-Text (('n' * 251) + '.txt') "long`n"
Write-Text '.hidden' "hidden`n"
Write-Text 'unreadable.txt' "secret`n"
Write-Text 'unwritable\file.txt' "inside`n"
cmd /c "cd /d $fixtures && mklink link-to-plain.txt plain.txt && mklink /d link-to-directory directory && mklink dangling-link does-not-exist" | Out-Null
