# WE Camp broadcaster - teste de verdade no YouTube: duas lives ao mesmo tempo, com o codigo
# do proprio agente (agent.ps1 carregado so com as funcoes, como o test-videos.ps1): cria a
# live (privacidade -Privacy), miniatura, video "aguarde" enquanto avanca ate o quadro, um
# trecho do jogo (-Minutes) e o video "fim"; depois encerra a live no YouTube.
# Nao fala com o site (nao aparece em /admin/transmissoes) e nao mexe no agente que esta rodando.
param([string]$Privacy = 'private', [double]$Minutes = 2.5, [int]$MaxMinutes = 15,
      [string]$Agent = 'C:\broadcaster\agent\agent.ps1')
$ErrorActionPreference = 'Stop'
Set-Location C:\broadcaster
$TestLog = 'C:\broadcaster\logs\teste-youtube-720.log'
Remove-Item $TestLog -ErrorAction SilentlyContinue

. $Agent
function Write-Log([string]$msg) {
    $line = '{0} {1}' -f (Get-Date -Format 'HH:mm:ss'), $msg
    Add-Content -Path $TestLog -Value $line -Encoding UTF8
    Write-Host $line
}
function Resolve-Game($job) { return (Join-Path $GamesDir $job.game_file) }

if (Get-Process retroarch -ErrorAction SilentlyContinue) { Write-Log 'ABORTADO: ja ha RetroArch rodando (transmissao de verdade?)'; exit 1 }
Write-Log "Agente carregado: $AgentVersion, tamanho $StreamSize"
foreach ($name in 'aguarde', 'fim', 'interrompida') { $null = Get-Clip $name }

$frames = [int]($Minutes * 60 * 60)
$tests = @(
    @{ id = 990201; session = '7956-1795919592'; game = 'Winning Eleven 2002 (PS1) Brasileirao 2008.bin'; start = 18810
       title = 'TESTE 720p (privado) - warleyvieira x TIERES - Brasileirao 2008' },
    @{ id = 990202; session = '232-1795913104'; game = 'Master Liga 12 Temporada Liga OneTwo Final.bin'; start = 18120
       title = 'TESTE 720p (privado) - TIERES x machupichu - Master Liga 12' }
)
foreach ($t in $tests) {
    Remove-Item "logs\retroarch-job-$($t.id).log", "logs\ffmpeg-job-$($t.id).log" -ErrorAction SilentlyContinue
    $a = [pscustomobject]@{ id = $t.id; action = 'start'; session_id = $t.session; room = ''; game_file = $t.game
        start_frame = $t.start; stop_frame = $t.start + $frames; replay = $false; title = $t.title
        description = "Teste do broadcaster WE Camp: 960x720, 4000k, x264 ultrafast, duas lives ao mesmo tempo. Trecho de ${Minutes} min de uma partida ja jogada."
        privacy = $Privacy; iso = $null; ending = 'fim'; checkpoint = 0 }
    Start-Job2 $a
}

$t0 = Get-Date; $nextCpu = (Get-Date).AddSeconds(15); $cpuSamples = @(); $prevSys = $null
while (@($script:Jobs.Values | Where-Object { $_.state -notin 'ended', 'failed' }).Count -gt 0 -and ((Get-Date) - $t0).TotalMinutes -lt $MaxMinutes) {
    foreach ($job in @($script:Jobs.Values)) { if ($job.state -notin 'ended', 'failed') { Step-Job $job } }
    if ((Get-Date) -ge $nextCpu) {
        $sys = [WECampSystemCpuTimes]::Read()
        if ($prevSys) {
            $idle = $sys[0] - $prevSys[0]; $total = ($sys[1] - $prevSys[1]) + ($sys[2] - $prevSys[2])
            $cpu = [int](100.0 * ($total - $idle) / [Math]::Max(1, $total))
            $states = ($script:Jobs.Values | ForEach-Object { "$($_.id)=$($_.state)$(if ($_.streamed) { '/jogo' })" }) -join ' '
            Write-Log "CPU $cpu% | $states"
            if (@($script:Jobs.Values | Where-Object { $_.streamed -and $_.state -eq 'running' }).Count -eq 2) { $cpuSamples += $cpu }
        }
        $prevSys = $sys; $nextCpu = (Get-Date).AddSeconds(15)
    }
    Start-Sleep -Milliseconds 250
}
foreach ($job in @($script:Jobs.Values)) {
    if ($job.state -notin 'ended', 'failed') {
        Write-Log "TIMEOUT no trabalho $($job.id)"; Stop-Tree $job.proc; Stop-Intro $job; Complete-Broadcast $job.youtube_id $true
    }
}
"== resultado:"
foreach ($job in $script:Jobs.Values | Sort-Object { $_.id }) { "{0}: {1} {2} - {3}" -f $job.id, $job.state, $job.error, $job.youtube_url }
if ($cpuSamples) { "== CPU com os dois jogos no ar: media {0:N0}%, max {1}%" -f ($cpuSamples | Measure-Object -Average).Average, ($cpuSamples | Measure-Object -Maximum).Maximum }
foreach ($job in $script:Jobs.Values | Sort-Object { $_.id }) {
    "== RetroArch $($job.id) ([WE Camp]):"
    Get-Content "logs\retroarch-job-$($job.id).log" -ErrorAction SilentlyContinue | Select-String '\[WE Camp\]' | ForEach-Object { ($_.Line -replace 'live2/[^ ]+', 'live2/<chave>') }
}
"== processos que sobraram: retroarch=" + [bool](Get-Process retroarch -ErrorAction SilentlyContinue) + " ffmpeg=" + [bool](Get-Process ffmpeg -ErrorAction SilentlyContinue)
