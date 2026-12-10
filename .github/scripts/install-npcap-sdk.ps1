# Installs the Npcap SDK 1.17 (headers and import libraries) into -Destination.
# The zip is checked against a SHA-256 pinned here before it is extracted.
# npcap.com publishes no checksums: the hash was taken from a verified download.
param(
    [Parameter(Mandatory = $true)]
    [string]$Destination
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$ProgressPreference = 'SilentlyContinue'

$url = 'https://npcap.com/dist/npcap-sdk-1.17.zip'
$sha256 = 'ab7e1a6cb8d07427e0071ec11be380bd9d2bb19ae6ab3f5ede0698c301638258'

if (Test-Path -LiteralPath $Destination) {
    throw "'$Destination' already exists; refusing to overwrite it."
}

$tmp = Join-Path ([System.IO.Path]::GetTempPath()) ('npcap-download-' + [System.Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $tmp | Out-Null

try {
    $zip = Join-Path $tmp 'npcap-sdk-1.17.zip'
    Write-Host "Downloading $url"
    Invoke-WebRequest -Uri $url -OutFile $zip -MaximumRetryCount 3 -RetryIntervalSec 10

    $actual = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($actual -ne $sha256) {
        throw "SHA-256 mismatch for npcap-sdk-1.17.zip: expected $sha256, got $actual."
    }
    Write-Host 'SHA-256 OK: npcap-sdk-1.17.zip'

    Expand-Archive -LiteralPath $zip -DestinationPath $Destination

    foreach ($rel in @('Include\pcap.h', 'Lib\x64\wpcap.lib', 'Lib\x64\Packet.lib')) {
        if (-not (Test-Path -LiteralPath (Join-Path $Destination $rel))) {
            throw "Expected file missing after extraction: $rel"
        }
    }
    Write-Host "Npcap SDK installed in $Destination"
}
finally {
    Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
}
