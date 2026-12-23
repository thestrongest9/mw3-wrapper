# Copies the music tracks out of a disc image (.cue with its .bin) into WAV files for the wrapper.
#   powershell -ExecutionPolicy Bypass -File extract-music.ps1 "D:\Images\Game.cue" "C:\Games\Mech3\music"
# An .iso file never contains music. The disc image is only read, never changed.
param([Parameter(Mandatory)][string]$Cue, [Parameter(Mandatory)][string]$Out)
$ErrorActionPreference = 'Stop'
$SECTOR = 2352
$tracks = @(); $file = $null; $track = $null
foreach ($line in Get-Content -LiteralPath $Cue) {
    if ($line -match '^\s*FILE\s+"?(.+?)"?\s+(\S+)\s*$') {
        if ($Matches[2] -ne 'BINARY') { throw "Only BINARY images are supported, this one uses $($Matches[2])." }
        $file = Join-Path (Split-Path -Parent (Resolve-Path -LiteralPath $Cue)) $Matches[1]
    } elseif ($line -match '^\s*TRACK\s+(\d+)\s+(\S+)') {
        $track = [pscustomobject]@{ Number = [int]$Matches[1]; Type = $Matches[2]; File = $file; First = -1; Start = -1 }
        $tracks += $track
        if ($track.Type -notmatch '^AUDIO$|/2352$') { throw "Track $($track.Number) has the unsupported type $($track.Type)." }
    } elseif ($line -match '^\s*INDEX\s+(\d+)\s+(\d+):(\d+):(\d+)') {
        $at = ([int]$Matches[2] * 60 + [int]$Matches[3]) * 75 + [int]$Matches[4]
        if ($track.First -lt 0) { $track.First = $at }          # includes the gap before the track
        if ([int]$Matches[1] -eq 1) { $track.Start = $at }
    }
}
if (-not ($tracks | Where-Object Type -eq 'AUDIO')) { throw 'This image has no music tracks.' }
New-Item -ItemType Directory -Force -Path $Out | Out-Null
$Out = (Resolve-Path -LiteralPath $Out).ProviderPath
for ($i = 0; $i -lt $tracks.Count; $i++) {
    $t = $tracks[$i]
    if ($t.Type -ne 'AUDIO') { continue }
    $source = [IO.File]::OpenRead($t.File)
    try {
        $begin = [long]$t.Start * $SECTOR
        $end = $source.Length
        if ($i + 1 -lt $tracks.Count -and $tracks[$i + 1].File -eq $t.File) { $end = [long]$tracks[$i + 1].First * $SECTOR }
        $left = $end - $begin
        if ($t.Start -lt 0 -or $left -le 0) { Write-Warning "Track $($t.Number) is empty."; continue }
        $path = Join-Path $Out ('Track{0:00}.wav' -f $t.Number)
        if (Test-Path -LiteralPath $path) { Write-Warning "$path already exists, skipped."; continue }
        $target = [IO.File]::Create($path)
        $w = New-Object IO.BinaryWriter $target
        try {
            $ascii = [Text.Encoding]::ASCII
            $w.Write($ascii.GetBytes('RIFF')); $w.Write([uint32]($left + 36)); $w.Write($ascii.GetBytes('WAVEfmt '))
            $w.Write([uint32]16); $w.Write([uint16]1); $w.Write([uint16]2); $w.Write([uint32]44100); $w.Write([uint32]176400)
            $w.Write([uint16]4); $w.Write([uint16]16); $w.Write($ascii.GetBytes('data')); $w.Write([uint32]$left)
            [void]$source.Seek($begin, 'Begin')
            $buffer = New-Object byte[] 1MB
            while ($left -gt 0) {
                $n = $source.Read($buffer, 0, [int][math]::Min($left, $buffer.Length))
                if ($n -eq 0) { throw 'The image ended too early.' }
                $w.Write($buffer, 0, $n); $left -= $n
            }
        } finally { $w.Dispose() }
        '{0}  {1:mm\:ss}' -f $path, [timespan]::FromSeconds(($end - $begin) / 176400)
    } finally { $source.Dispose() }
}
