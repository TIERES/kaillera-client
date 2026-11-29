# WE Camp broadcaster - compara presets do x264 com a carga real do notebook: duas
# sessoes ao mesmo tempo (as 2 vagas), 640x480 a 4000k, gravando em arquivo.
#   powershell -ExecutionPolicy Bypass -File teste-preset.ps1 -Preset superfast -Seconds 180
# Mede a CPU da maquina toda (GetSystemTimes, como o agente), a de cada processo e,
# no fim, a velocidade (speed=) e os quadros perdidos (drop=) de cada ffmpeg.
# So encerra os RetroArch que ele mesmo abriu.
param([string]$Preset = 'veryfast', [int]$Seconds = 180, [string]$From = '', [string]$Tag = '', [string]$Size = '',
      [string[]]$Sessions = @('7956-1795919592', '232-1795913104'),
      [string[]]$Games = @('games\Winning Eleven 2002 (PS1) Brasileirao 2008.bin',
                           'games\Master Liga 12 Temporada Liga OneTwo Final.bin'))
$ErrorActionPreference = 'Continue'
# -From '18810;18120': o quadro de inicio de cada sessao (texto: a virgula de um array viraria
# separador de milhar no Windows em portugues). Vazio = do comeco.
[int[]]$FromFrames = @($From -split '[;\s]+' | Where-Object { $_ } | ForEach-Object { [int]$_ })
while ($FromFrames.Count -lt $Sessions.Count) { $FromFrames += 0 }
Set-Location C:\broadcaster
New-Item -ItemType Directory -Force out\teste-preset | Out-Null

if (-not ('WECampTestCpu' -as [type])) {
    Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices;
public static class WECampTestCpu {
    [StructLayout(LayoutKind.Sequential)] struct FT { public uint L; public uint H; }
    [DllImport("kernel32.dll")] static extern bool GetSystemTimes(out FT i, out FT k, out FT u);
    static ulong V(FT f) { return ((ulong)f.H << 32) | f.L; }
    public static ulong[] Read() { FT i, k, u; GetSystemTimes(out i, out k, out u); return new ulong[] { V(i), V(k), V(u) }; }
}
'@
}

$running = Get-Process retroarch -ErrorAction SilentlyContinue
if ($running) { "ABORTADO: ja ha RetroArch rodando (transmissao de verdade?): $($running.Id -join ', ')"; exit 1 }

# -Size 960x720: uma copia temporaria do start-broadcast.cmd com o tamanho trocado (o
# original fixa 640x480 e nao muda); apagada no fim. Sem -Size, o start-broadcast.cmd.
$launcherCmd = 'start-broadcast.cmd'
if ($Size) {
    if ($Size -notmatch '^\d+x\d+$') { "Size invalido: $Size"; exit 1 }
    $orig = Get-Content start-broadcast.cmd
    if (-not ($orig -match '^set "WECAMP_STREAM_SIZE=')) { "nao achei a linha do tamanho no start-broadcast.cmd"; exit 1 }
    $orig -replace '^set "WECAMP_STREAM_SIZE=.*"$', "set `"WECAMP_STREAM_SIZE=$Size`"" | Set-Content start-broadcast-teste.cmd -Encoding ASCII
    $launcherCmd = 'start-broadcast-teste.cmd'
}
$env:WECAMP_STREAM_PRESET = $Preset
$launched = @()
for ($i = 0; $i -lt $Sessions.Count; $i++) {
    $s = $Sessions[$i]; $name = "preset-$Preset$Tag-$($i + 1)"
    $out = "C:\broadcaster\out\teste-preset\$name.flv"
    Remove-Item $out, "logs\retroarch-$name.log", "logs\ffmpeg-$name.log" -ErrorAction SilentlyContinue
    $env:WECAMP_LOG_NAME = $name
    if ($FromFrames[$i] -gt 0) { $env:WECAMP_BROADCAST_FROM_FRAME = "$($FromFrames[$i])" } else { Remove-Item Env:WECAMP_BROADCAST_FROM_FRAME -ErrorAction SilentlyContinue }
    $launched += [pscustomobject]@{ Name = $name; Out = $out; Cmd = (Start-Process cmd -ArgumentList "/c $launcherCmd $s `"$($Games[$i])`" $out" -PassThru -WindowStyle Hidden) }
}
Remove-Item Env:WECAMP_LOG_NAME, Env:WECAMP_STREAM_PRESET, Env:WECAMP_BROADCAST_FROM_FRAME -ErrorAction SilentlyContinue
Start-Sleep 3
$ras = foreach ($l in $launched) { Get-CimInstance Win32_Process -Filter "Name='retroarch.exe' AND ParentProcessId=$($l.Cmd.Id)" }
"preset ${Preset}: $($launched.Count) sessoes; RetroArch PIDs: $(($ras | ForEach-Object ProcessId) -join ', ')"

# Com -FromFrames, o RetroArch avanca rapido (sem gravar) ate o quadro: a medicao so
# comeca quando os dois arquivos estao crescendo de verdade (mais de 500 KB).
if (($FromFrames | Measure-Object -Maximum).Maximum -gt 0) {
    $t0 = Get-Date
    while ((Get-Date) - $t0 -lt [TimeSpan]::FromMinutes(12)) {
        $ready = @($launched | Where-Object { (Test-Path $_.Out) -and (Get-Item $_.Out).Length -gt 500KB }).Count
        if ($ready -eq $launched.Count) { break }
        if (-not (Get-Process retroarch -ErrorAction SilentlyContinue)) { "RetroArch saiu antes de comecar a gravar"; break }
        Start-Sleep 5
    }
    "avanco rapido ate os quadros $($FromFrames -join ', '): {0:N0} s" -f ((Get-Date) - $t0).TotalSeconds
}
$ncpu = [Environment]::ProcessorCount; $prev = @{}; $prevSys = [WECampTestCpu]::Read(); $samples = @()
foreach ($pr in Get-Process retroarch, ffmpeg -ErrorAction SilentlyContinue) { $prev[$pr.Id] = $pr.CPU }
for ($t = 10; $t -le $Seconds; $t += 10) {
    Start-Sleep 10
    $sys = [WECampTestCpu]::Read()
    $idle = $sys[0] - $prevSys[0]; $total = ($sys[1] - $prevSys[1]) + ($sys[2] - $prevSys[2]); $prevSys = $sys
    $machine = if ($total) { 100.0 * ($total - $idle) / $total } else { 0 }
    $ra = 0; $ff = 0
    foreach ($pr in Get-Process retroarch, ffmpeg -ErrorAction SilentlyContinue) {
        $d = $pr.CPU - [double]$prev[$pr.Id]; $prev[$pr.Id] = $pr.CPU
        $u = 100 * $d / 10 / $ncpu
        if ($pr.Name -eq 'retroarch') { $ra += $u } else { $ff += $u }
    }
    if ($t -gt 0) { $samples += [pscustomobject]@{ M = $machine; R = $ra; F = $ff } }
    "t={0,3}s maquina={1,3:N0}%  retroarch={2,3:N0}%  ffmpeg={3,3:N0}%" -f $t, $machine, $ra, $ff
}
foreach ($r in $ras) { Stop-Process -Id $r.ProcessId -Force -ErrorAction SilentlyContinue }
Start-Sleep 6
"== media da medicao inteira: maquina {0:N0}% (max {1:N0}%), retroarch {2:N0}%, ffmpeg {3:N0}%" -f `
    ($samples | Measure-Object M -Average).Average, ($samples | Measure-Object M -Maximum).Maximum,
    ($samples | Measure-Object R -Average).Average, ($samples | Measure-Object F -Average).Average
foreach ($l in $launched) {
    $log = "logs\ffmpeg-$($l.Name).log"
    $text = if (Test-Path $log) { Get-Content $log -Raw } else { '' }
    $speeds = [regex]::Matches($text, 'speed=\s*([\d.]+)x') | ForEach-Object { [double]$_.Groups[1].Value }
    $tail = $speeds | Select-Object -Last 12
    $drop = [regex]::Matches($text, 'drop=\s*(\d+)') | Select-Object -Last 1 | ForEach-Object { $_.Groups[1].Value }
    $dup = [regex]::Matches($text, 'dup=\s*(\d+)') | Select-Object -Last 1 | ForEach-Object { $_.Groups[1].Value }
    $mb = if (Test-Path $l.Out) { [math]::Round((Get-Item $l.Out).Length / 1MB, 1) } else { 0 }
    "{0}: speed final {1}x (min dos ultimos {2}: {3}x), drop={4} dup={5}, {6} MB" -f $l.Name,
        ($speeds | Select-Object -Last 1), $tail.Count, (($tail | Measure-Object -Minimum).Minimum), $drop, $dup, $mb
}
if ($Size) { Remove-Item start-broadcast-teste.cmd -ErrorAction SilentlyContinue }
"== processos que sobraram: retroarch=" + [bool](Get-Process retroarch -ErrorAction SilentlyContinue) + " ffmpeg=" + [bool](Get-Process ffmpeg -ErrorAction SilentlyContinue)
