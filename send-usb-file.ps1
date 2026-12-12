[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Path,
    [Parameter(Mandatory)][string]$Destination,
    [string]$Port
)

$ErrorActionPreference = 'Stop'
if ($Destination -notmatch '^/[^\r\n]+$' -or [Text.Encoding]::UTF8.GetByteCount($Destination) -gt 990) {
    throw 'Use an absolute path on the card, for example /Roms/gb/Example.gb.'
}
if (-not $Port) {
    $devices = @(Get-PnpDevice -PresentOnly -Class Ports | Where-Object InstanceId -Like 'USB\VID_CAFE&PID_4001*')
    if ($devices.Count -ne 1 -or $devices[0].FriendlyName -notmatch '\((COM\d+)\)') {
        throw 'Connect one MODEL S running the file transfer firmware.'
    }
    $Port = $Matches[1]
}

if (-not ('ModelSFileCrc' -as [type])) {
    Add-Type @'
using System.IO;
public static class ModelSFileCrc {
    public static uint Calculate(Stream input) {
        var table = new uint[256];
        for (uint i = 0; i < table.Length; i++) {
            uint value = i;
            for (int bit = 0; bit < 8; bit++) {
                value = (value >> 1) ^ ((value & 1) != 0 ? 0xedb88320u : 0u);
            }
            table[i] = value;
        }
        uint crc = uint.MaxValue;
        byte[] buffer = new byte[16384];
        int count;
        while ((count = input.Read(buffer, 0, buffer.Length)) > 0) {
            for (int i = 0; i < count; i++) crc = (crc >> 8) ^ table[(crc ^ buffer[i]) & 255];
        }
        return ~crc;
    }
}
'@
}

$file = [IO.File]::OpenRead((Resolve-Path -LiteralPath $Path).Path)
$serial = [IO.Ports.SerialPort]::new($Port, 115200)
$serial.DtrEnable = $true
$serial.Encoding = [Text.Encoding]::UTF8
$serial.ReadTimeout = 30000
$serial.WriteTimeout = 10000
$transferStarted = $false

function Read-Response {
    $response = $serial.ReadLine().Trim()
    if ($response -like '*RAM probe ready') { $response = $serial.ReadLine().Trim() }
    $response
}

try {
    if ($file.Length -gt [uint32]::MaxValue) { throw 'The file does not fit in FAT32.' }
    if ($Destination -ieq '/RETROGO.BIN') {
        $header = [byte[]]::new(12)
        if ($file.Read($header, 0, $header.Length) -ne $header.Length -or
            [Text.Encoding]::ASCII.GetString($header, 0, 4) -cne 'RTGO' -or
            [BitConverter]::ToUInt32($header, 4) -ne $file.Length - 12 -or
            [BitConverter]::ToUInt32($header, 8) -ne [ModelSFileCrc]::Calculate($file)) {
            throw 'This is not a valid MODEL S SD boot payload.'
        }
        $file.Position = 0
    }
    $crc = [ModelSFileCrc]::Calculate($file).ToString('x8')
    $file.Position = 0
    $serial.Open()
    $serial.WriteLine("put $($file.Length) $crc $Destination")
    $ready = Read-Response
    if ($ready -ne 'put=ready') { throw "The MODEL S refused the transfer. $ready" }
    $transferStarted = $true
    $block = [byte[]]::new(384)
    while (($length = $file.Read($block, 0, $block.Length)) -gt 0) {
        $offset = ($file.Position - $length).ToString('x8')
        $hex = [BitConverter]::ToString($block, 0, $length).Replace('-', '')
        $serial.WriteLine("data $offset $hex")
        $ack = Read-Response
        if ($ack -ne "put=offset $($file.Position)") { throw "Transfer interrupted. $ack" }
    }
    $serial.WriteLine('commit')
    $result = Read-Response
    if ($result -ne "put=ok $($file.Length) $crc") { throw "SD verification failed. $result" }
    $transferStarted = $false
    "Verified $($file.Length) bytes on microSD ($crc) at $Destination"
} finally {
    if ($transferStarted -and $serial.IsOpen) {
        try { $serial.WriteLine('abort') } catch { }
    }
    $serial.Dispose()
    $file.Dispose()
}
