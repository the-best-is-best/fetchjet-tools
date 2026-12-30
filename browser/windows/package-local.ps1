param(
    [Parameter(Mandatory=$true)][string] $Browser,
    [Parameter(Mandatory=$true)][ValidatePattern('^\d+\.\d+\.\d+$')][string] $Version,
    [string] $Wix = 'C:\Program Files (x86)\WiX Toolset v3.14\bin'
)
$ErrorActionPreference = 'Stop'
$file = Get-Item -LiteralPath $Browser
if ($file.Name -cne 'FetchJetBrowser.exe' -or $file.Length -lt 1 -or $file.Length -gt 8388608) {
    throw 'Unexpected helper file'
}
$out = Join-Path $PSScriptRoot ('build-phase1/private-' + [guid]::NewGuid())
New-Item -ItemType Directory -Path $out | Out-Null
$obj = Join-Path $out 'browser.wixobj'
$msi = Join-Path $out 'FetchJetBrowserSetup.msi'
& "$Wix\candle.exe" -nologo -wx -arch x64 "-dBrowser=$($file.FullName)" "-dVersion=$Version" -out $obj "$PSScriptRoot\browser.wxs"
if ($LASTEXITCODE) { throw 'MSI compile failed' }
& "$Wix\light.exe" -nologo -wx -out $msi $obj
if ($LASTEXITCODE) { throw 'MSI link or validation failed' }
$review = Join-Path $out 'review.wxs'
& "$Wix\dark.exe" -nologo -x "$out/unpacked" -out $review $msi
if ($LASTEXITCODE) { throw 'MSI inspection failed' }
[xml]$source = Get-Content -LiteralPath $review -Raw
$entries = $source.SelectNodes("//*[local-name()='File']")
$actions = $source.SelectNodes("//*[local-name()='CustomAction']")
if ($entries.Count -ne 1 -or $actions.Count -ne 0 -or $entries[0].Name -cne 'FetchJetBrowser.exe' -or
    $entries[0].ParentNode.ParentNode.Name -cne 'Browser-v1' -or
    $entries[0].ParentNode.ParentNode.ParentNode.Name -cne 'FetchJetTools' -or
    $entries[0].ParentNode.ParentNode.ParentNode.ParentNode.Id -cne 'ProgramFiles64Folder') {
    throw 'Unexpected MSI layout or custom action'
}
if ((Get-FileHash -LiteralPath "$out/unpacked/File/Executable").Hash -ne (Get-FileHash -LiteralPath $file.FullName).Hash) {
    throw 'MSI payload mismatch'
}
Write-Output "PASS private unsigned MSI for inspection only $msi"
