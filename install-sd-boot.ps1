#Requires -RunAsAdministrator
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidatePattern('^[A-Za-z]$')][string]$DriveLetter,
    [Parameter(Mandatory)][uint64]$CardSize
)

$ErrorActionPreference = 'Stop'
$stage = Join-Path $PSScriptRoot 'build/sd-boot'
$partition = Get-Partition -DriveLetter $DriveLetter
$disk = Get-Disk -Number $partition.DiskNumber
$volume = Get-Volume -DriveLetter $DriveLetter
if ($disk.IsBoot -or $disk.IsSystem -or $disk.IsReadOnly -or $disk.Size -ne $CardSize -or
    $disk.PartitionStyle -ne 'MBR' -or $disk.LogicalSectorSize -ne 512 -or
    $volume.FileSystem -notin @('FAT', 'FAT32')) {
    throw 'Expected the selected FAT SD card on an MBR disk with 512-byte sectors.'
}

$spl = [IO.File]::ReadAllBytes((Join-Path $stage 'model-s-spl.bin'))
$bootOffset = 8192
$bootEnd = $bootOffset + $spl.Length
if ($spl.Length -lt 512 -or $spl.Length -gt 16384 -or ($spl.Length % 512) -ne 0 -or
    [Text.Encoding]::ASCII.GetString($spl, 4, 8) -ne 'eGON.BT0' -or
    [BitConverter]::ToUInt32($spl, 16) -ne $spl.Length -or $partition.Offset -lt $bootEnd) {
    throw 'The loader does not fit before the FAT partition.'
}

$mbr = New-Object byte[] 512
$before = New-Object byte[] $spl.Length
$after = New-Object byte[] $spl.Length
$devicePath = '\\.\PhysicalDrive' + $disk.Number
$device = [IO.File]::Open($devicePath, 'Open', 'ReadWrite', 'ReadWrite')
try {
    if ($device.Read($mbr, 0, $mbr.Length) -ne $mbr.Length -or $mbr[510] -ne 0x55 -or $mbr[511] -ne 0xaa) {
        throw 'Unable to verify the SD card MBR.'
    }
    foreach ($entry in 0..3) {
        $position = 446 + 16 * $entry
        if ($mbr[$position + 4] -ne 0 -and
            512L * [BitConverter]::ToUInt32($mbr, $position + 8) -lt $bootEnd) {
            throw 'The loader would overlap an MBR partition or its extended-partition record.'
        }
    }
    $device.Position = $bootOffset
    if ($device.Read($before, 0, $before.Length) -ne $before.Length) {
        throw 'Unable to back up the original boot area.'
    }
    $backup = Join-Path $stage ('boot-area-before-' + (Get-Date -Format 'yyyyMMdd-HHmmss-fff') + '.bin')
    [IO.File]::WriteAllBytes($backup, $before)

    $payload = Join-Path $stage 'RETROGO.BIN'
    $destination = "${DriveLetter}:\RETROGO.BIN"
    $payloadHash = (Get-FileHash -LiteralPath $payload).Hash
    if (Test-Path -LiteralPath $destination) {
        if ((Get-FileHash -LiteralPath $destination).Hash -ne $payloadHash) {
            throw 'The card already contains a different RETROGO.BIN.'
        }
    } else {
        Copy-Item -LiteralPath $payload -Destination $destination
        if ((Get-FileHash -LiteralPath $destination).Hash -ne $payloadHash) {
            throw 'The Retro-Go payload readback failed.'
        }
    }

    $device.Position = $bootOffset
    $device.Write($spl, 0, $spl.Length)
    $device.Flush($true)
    $device.Position = $bootOffset
    if ($device.Read($after, 0, $after.Length) -ne $after.Length -or
        [Convert]::ToBase64String($after) -cne [Convert]::ToBase64String($spl)) {
        throw 'The SD boot loader readback failed.'
    }
    Write-Output "Boot area verified on disk $($disk.Number), drive ${DriveLetter}:"
    Write-Output "Previous boot area: $backup"
} finally {
    $device.Dispose()
}
