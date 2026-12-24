[CmdletBinding()]
param(
    [string]$Xfel = (Join-Path $PSScriptRoot '.deps/xfel/xfel-windows-v1.4.0/xfel.exe'),
    [ValidateRange(1, 60)]
    [int]$UsbTimeoutSeconds = 20,
    [switch]$ReturnToFel,
    [switch]$ConnectOnly,
    [switch]$Packed,
    [switch]$RequireAllButtons,
    [switch]$TestAudio,
    [switch]$TestStorage,
    [switch]$FullRom,
    [switch]$PlayGimmick,
    [switch]$GameStatus,
    [switch]$MdLast,
    [ValidateRange(1, 60)]
    [int]$SampleSeconds = 1,
    [switch]$MenuStatus,
    [switch]$BootInfo,
    [ValidateSet('launch.txt','boot.log','kernel.log','easy.log','psx.log','handoff.log')]
    [string[]]$LinuxLog,
    [switch]$ResumeStatus,
    [switch]$UiStatus,
    [switch]$Restore,
    [string]$RomPath
)

$ErrorActionPreference = 'Stop'
if (-not $ConnectOnly -or $ReturnToFel) {
    $Xfel = (Get-Command $Xfel -CommandType Application -ErrorAction Stop).Source
}

function Invoke-Xfel([string[]]$Arguments) {
    $lines = & $Xfel @Arguments
    if ($LASTEXITCODE -ne 0 -or ($lines -match '\b(error|failed)\b')) {
        throw "xfel $($Arguments[0]) failed. $($lines -join ' ')"
    }
    $lines
}

if (-not $ConnectOnly) {
    $image = Join-Path $PSScriptRoot 'build/model-s-probe.bin'
    if ($Packed) {
        $image = Join-Path $PSScriptRoot 'build/sd-boot/packed.bin'
    }
    if (-not (Test-Path -LiteralPath $image -PathType Leaf)) {
        throw 'Build the RAM probe first with wsl -- sh ./build-probe.sh.'
    }
    $fel = @(Get-PnpDevice -PresentOnly |
        Where-Object InstanceId -Like 'USB\VID_1F3A&PID_EFE8\*')
    if ($fel.Count -ne 1 -or $fel[0].Status -ne 'OK') {
        throw 'Connect exactly one FEL device (1F3A:EFE8) with a working WinUSB driver.'
    }
    $chip = (Invoke-Xfel @('version')) -join "`n"
    $chip
    if ($chip -notmatch 'F1C100S|F1C200S|F1C500S') {
        throw 'XFEL did not identify an F1C100S-family device.'
    }

    $address = '0x80000000'
    $readback = New-TemporaryFile
    try {
        Invoke-Xfel @('ddr')
        Invoke-Xfel @('write', $address, $image)
        Invoke-Xfel @('read', $address, (Get-Item -LiteralPath $image).Length.ToString(), $readback.FullName)
        if ((Get-FileHash -LiteralPath $image).Hash -ne (Get-FileHash -LiteralPath $readback.FullName).Hash) {
            throw 'RAM readback hash differs from the input image.'
        }
        Write-Output 'RAM readback SHA-256 verified.'
    } finally {
        Remove-Item -LiteralPath $readback.FullName
    }
    Invoke-Xfel @('exec', $address)
}

$timer = [System.Diagnostics.Stopwatch]::StartNew()
do {
    $probe = Get-PnpDevice -PresentOnly -Class Ports -ErrorAction SilentlyContinue |
        Where-Object InstanceId -Like 'USB\VID_CAFE&PID_4001*' |
        Where-Object FriendlyName -Match '\((COM\d+)\)' |
        Select-Object -First 1
    if ($probe -and $probe.FriendlyName -match '\((COM\d+)\)') {
        $portName = $Matches[1]
        break
    }
    Start-Sleep -Milliseconds 350
} while ($timer.Elapsed.TotalSeconds -lt $UsbTimeoutSeconds)
if (-not $portName) {
    throw 'The probe USB serial port did not appear.'
}

$port = [System.IO.Ports.SerialPort]::new($portName, 115200)
$port.Encoding = [System.Text.Encoding]::UTF8
$port.DtrEnable = $true
$port.ReadTimeout = 3000
$port.WriteTimeout = 3000
$felAcknowledged = $false
try {
    $port.Open()
    $port.WriteLine('ping')
    $line = $port.ReadLine().TrimEnd("`r")
    if ($line -eq 'TRIMUI MODEL S RAM probe ready') {
        Write-Output "$portName $line"
        $line = $port.ReadLine().TrimEnd("`r")
    }
    if ($line -ne 'pong') {
        throw "Unexpected $portName response. Received '$line'."
    }
    $port.WriteLine('uptime')
    $uptime = $port.ReadLine().TrimEnd("`r")
    if ($uptime -notmatch '^uptime_ms=\d+$') {
        throw "Unexpected uptime response '$uptime'."
    }
    Write-Output $line, $uptime

    foreach ($name in $LinuxLog) {
        $data = [Collections.Generic.List[byte]]::new()
        while ($true) {
            $port.WriteLine("log $($data.Count) $name")
            $packet = $port.ReadLine().TrimEnd("`r")
            if ($packet -eq 'log=missing') { break }
            if ($packet -notmatch '^log=(\d+) ((?:[0-9a-f]{2})*)$' -or [int]$Matches[1] -ne $data.Count) {
                throw "Invalid log reply for $name ($packet). Return to the launcher before reading."
            }
            $hex = $Matches[2]
            if (!$hex) { break }
            for ($i = 0; $i -lt $hex.Length; $i += 2) {
                $data.Add([Convert]::ToByte($hex.Substring($i, 2), 16))
            }
        }
        Write-Output "--- $name ---"
        if ($packet -eq 'log=missing') { Write-Output '(missing)' }
        else { Write-Output ([Text.Encoding]::UTF8.GetString($data.ToArray())) }
    }

    if ($BootInfo) {
        $port.WriteLine('boot')
        $boot = $port.ReadLine().TrimEnd("`r")
        if ($boot -notmatch '^boot=(sd|ram) loader_ms=\d+ menu_ms=\d+$') {
            throw "Unexpected boot information '$boot'."
        }
        Write-Output $boot
    }

    $lcdPattern = '^lcd=320x240 vblanks=(\d+) frame=([0-9a-f]{8})$'
    $port.WriteLine('lcd')
    $lcdBefore = $port.ReadLine().TrimEnd("`r")
    if ($lcdBefore -notmatch $lcdPattern) {
        throw "Unexpected LCD response '$lcdBefore'."
    }
    $vblankBefore = [uint32]$Matches[1]
    Start-Sleep -Milliseconds 250
    $port.WriteLine('lcd')
    $lcdAfter = $port.ReadLine().TrimEnd("`r")
    if ($lcdAfter -notmatch $lcdPattern -or [uint32]$Matches[1] -eq $vblankBefore) {
        throw "LCD vertical blank counter did not advance. Received '$lcdBefore' and '$lcdAfter'."
    }
    Write-Output $lcdBefore, $lcdAfter

    $port.WriteLine('input')
    $buttons = $port.ReadLine().TrimEnd("`r")
    if ($buttons -notmatch '^held=[0-9a-f]{4} pressed=[0-9a-f]{4} released=[0-9a-f]{4}$') {
        throw "Unexpected input response '$buttons'."
    }
    Write-Output $buttons
    if ($RequireAllButtons -and $buttons -ne 'held=0000 pressed=1fff released=1fff') {
        throw 'Press and release each of the 13 buttons while the test is running, then check again.'
    }

    if ($TestAudio) {
        $port.WriteLine('tone')
        $tone = $port.ReadLine().TrimEnd("`r")
        if ($tone -ne 'tone=started') {
            throw "Speaker test did not start. Received '$tone'."
        }
        $timer.Restart()
        do {
            Start-Sleep -Milliseconds 200
            $port.WriteLine('audio')
            $audio = $port.ReadLine().TrimEnd("`r")
        } while ($audio -match '^audio=playing ' -and $timer.ElapsedMilliseconds -lt 3000)
        Write-Output $tone, $audio
        if ($audio -ne 'audio=done samples=19200') {
            throw "The DAC did not drain all 19200 samples. Received '$audio'."
        }
    }
    if ($TestStorage -or $FullRom) {
        $port.WriteLine('sd')
        $sd = $port.ReadLine().TrimEnd("`r")
        Write-Output $sd
        if ($sd -notmatch '^sd=ok fat=(12|16|32) sectors=[1-9]\d* lba0crc=[0-9a-f]{8}$') {
            throw "microSD FAT mount or sector read failed. Received '$sd'."
        }
        $port.ReadTimeout = 30000
        $port.WriteLine($(if ($FullRom) { 'romfull' } else { 'rom' }))
        $rom = $port.ReadLine().TrimEnd("`r")
        $port.ReadTimeout = 3000
        Write-Output $rom
        if ($rom -notmatch '^rom=ok bytes=[1-9]\d* crc=[0-9a-f]{8} path=/Roms/') {
            throw "The ROM read test failed. Received '$rom'."
        }
    }

    if ($MdLast) {
        $port.WriteLine('mdlast')
        $last = $port.ReadLine().TrimEnd("`r")
        Write-Output $last
        if ($last -match '^mdlast frames=(\d+) drawn=(\d+) dac=(\d+) replaced=(\d+) under=(\d+)$') {
            $seconds = [double]$Matches[3] / 16000.0
            'emulated={0:F2} fps drawn={1:F2} fps replaced={2} missing_samples={3}' -f (
                [double]$Matches[1] / $seconds), ([double]$Matches[2] / $seconds), $Matches[4], $Matches[5]
        } elseif ($last -ne 'mdlast=waiting') {
            throw 'Unexpected mdlast reply.'
        }
    }

    if ($MenuStatus) {
        $port.WriteLine('menu')
        $menu = $port.ReadLine().TrimEnd("`r")
        if ($menu -notmatch '^menu=ready entries=[0-9]+ cursor=[0-9]+ path=/Roms') {
            throw "Unexpected ROM menu response '$menu'."
        }
        Write-Output $menu
    }

    if ($Restore) {
        $port.ReadTimeout = 45000
        $port.WriteLine('restore')
        $result = $port.ReadLine().TrimEnd("`r")
        $port.ReadTimeout = 3000
        if ($result -ne 'restore=ok') {
            throw "Saved state did not resume. Received '$result'."
        }
        Write-Output $result
    }

    if ($ResumeStatus) {
        $port.WriteLine('resume')
        $resume = $port.ReadLine().TrimEnd("`r")
        if ($resume -notmatch '^resume=[a-z-]+ generation=\d+ bytes=\d+ ms=\d+ restored=[01] irq=[0-9a-f]{8}$') {
            throw "Unexpected resume information '$resume'."
        }
        Write-Output $resume
    }

    if ($UiStatus) {
        $port.WriteLine('ui')
        $ui = $port.ReadLine().TrimEnd("`r")
        if ($ui -notmatch '^ui=(closed|options|game|reset) cursor=\d+ scale=\w+ ') {
            throw "Unexpected UI information '$ui'."
        }
        Write-Output $ui
    }

    if ($PlayGimmick -or $RomPath) {
        if ($RomPath -and ($RomPath -cnotmatch '^/Roms/[^\r\n]+$' -or
            [System.Text.Encoding]::UTF8.GetByteCount($RomPath) -gt 1021)) {
            throw 'Specify a ROM path within /Roms on the inserted microSD.'
        }
        $port.ReadTimeout = 45000
        $port.WriteLine($(if ($RomPath) { "play $RomPath" } else { 'game' }))
        $game = $port.ReadLine().TrimEnd("`r")
        $port.ReadTimeout = 3000
        Write-Output $game
        if ($game -notmatch '^game=ok (mapper=\d+|system=(GB|GBC|SNES|MD|GG|SMS|PCE)) crc=[0-9a-f]{8} hz=(50|60)$') {
            throw "The ROM did not start. Received '$game'."
        }
    }
    if ($PlayGimmick -or $GameStatus -or $RomPath -or $Restore) {
        $gamePattern = '^game=running (?:system=\w+ )?frames=(\d+) drawn=(\d+) dac=(\d+)(?: psg=\d+)? input=[0-9a-f]{2,4} under=(\d+)(?: dsp=\w+)?$'
        $previousGame = $null
        foreach ($sample in 1..2) {
            $port.WriteLine('gameinfo')
            $line = $port.ReadLine().TrimEnd("`r")
            Write-Output $line
            if ($line -notmatch $gamePattern) {
                throw "Expected a running game. Received '$line'."
            }
            $currentGame = @{
                Frames = [uint32]$Matches[1]; Drawn = [uint32]$Matches[2]; Dac = [uint32]$Matches[3]
                Under = [uint32]$Matches[4]
            }
            if ($previousGame -and ($currentGame.Frames -le $previousGame.Frames -or
                $currentGame.Drawn -le $previousGame.Drawn -or $currentGame.Dac -le $previousGame.Dac)) {
                throw 'Emulation, LCD updates, or audio playback stalled.'
            }
            if ($previousGame -and $line -match '^game=running system=(SNES|MD|GG|SMS|PCE) ') {
                # Measure the actual interval including USB response latency.
                $elapsed = ($currentGame.Dac - $previousGame.Dac) / 16000.0
                $emulated = $currentGame.Frames - $previousGame.Frames
                $drawn = $currentGame.Drawn - $previousGame.Drawn
                '{4} emulated={0:F2} fps drawn={1:F2} fps skipped={2} missing_samples={3}' -f (
                    $emulated / $elapsed), ($drawn / $elapsed), ($emulated - $drawn), ($currentGame.Under - $previousGame.Under), $Matches[1]
            }
            $previousGame = $currentGame
            if ($sample -eq 1) { Start-Sleep -Seconds $SampleSeconds }
        }
        $port.WriteLine('gameaudio')
        $channels = $port.ReadLine().TrimEnd("`r")
        Write-Output $channels
        if ($channels -notmatch '^gameaudio (apu=[0-9a-f]{2} psg_a=\d+ psg_b=\d+ psg_c=\d+ lost=0|pcm=\d+ under=\d+)$') {
            throw 'Could not verify the NES audio channels or the mapper lost register writes.'
        }
    }

    if ($ReturnToFel) {
        $port.WriteLine('fel')
        $reply = $port.ReadLine().TrimEnd("`r")
        if ($reply -ne 'returning to FEL') {
            throw "Unexpected FEL response '$reply'."
        }
        $felAcknowledged = $true
        Write-Output $reply
    }
} finally {
    try {
        $port.Dispose()
    } catch [System.IO.IOException] {
        # USB may already be gone. Confirm the Boot ROM appears below.
        if (-not $felAcknowledged) {
            throw
        }
    }
}

if ($ReturnToFel) {
    $timer.Restart()
    do {
        Start-Sleep -Milliseconds 350
        $fel = Get-PnpDevice -PresentOnly |
            Where-Object InstanceId -Like 'USB\VID_1F3A&PID_EFE8\*' |
            Where-Object Status -EQ 'OK'
        if ($fel) {
            Invoke-Xfel @('version')
            return
        }
    } while ($timer.Elapsed.TotalSeconds -lt $UsbTimeoutSeconds)
    throw 'The probe acknowledged the FEL command, but the Boot ROM USB device did not appear.'
}
