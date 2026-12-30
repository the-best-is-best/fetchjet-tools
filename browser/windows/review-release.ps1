#requires -Version 7.0
# Post-signing candidate inventory only: does not sign, install, update pins or publish.
param(
    [Parameter(Mandatory=$true)][string] $App,
    [Parameter(Mandatory=$true)][string] $Tag,
    [Parameter(Mandatory=$true)][string] $Browser,
    [Parameter(Mandatory=$true)][string] $Installer,
    [Parameter(Mandatory=$true)][string] $PublisherSha256,
    [Parameter(Mandatory=$true)][string] $SignTool
)
$ErrorActionPreference = "Stop"
if ($PublisherSha256 -notmatch '^[0-9a-fA-F]{64}$') { throw "Expected approved publisher certificate SHA-256" }
if (-not [IO.Path]::IsPathRooted($SignTool) -or -not (Test-Path -LiteralPath $SignTool -PathType Leaf)) {
    throw "Provide the approved Windows SDK SignTool path"
}
foreach ($asset in @($Browser, $Installer)) {
    $item = Get-Item -LiteralPath $asset -ErrorAction Stop
    if ($item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Reject nonregular release asset"
    }
    $signature = Get-AuthenticodeSignature -LiteralPath $item.FullName
    if ($signature.Status -ne "Valid" -or $null -eq $signature.SignerCertificate -or
        $null -eq $signature.TimeStamperCertificate) {
        throw "Trusted Authenticode signature and timestamp required: $($item.Name)"
    }
    $actualPublisher = $signature.SignerCertificate.GetCertHashString([Security.Cryptography.HashAlgorithmName]::SHA256)
    if ($actualPublisher -ine $PublisherSha256) { throw "Unapproved publisher: $($item.Name)" }
    & $SignTool verify /pa /all /tw /v $item.FullName
    if ($LASTEXITCODE -ne 0) { throw "SignTool rejected $($item.Name)" }
}
# The manifest includes the final bytes signed by the already trusted FetchJet ECDSA key.
& python -B "$PSScriptRoot/inventory.py" $App $Tag $Browser --installer $Installer
if ($LASTEXITCODE -ne 0) { throw "Release candidate inventory rejected" }
