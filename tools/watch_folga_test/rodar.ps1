# Uma rodada: o fake_live.py e um fake_emu.exe por folga de -Folgas, todos
# lendo a mesma sessao ao mesmo tempo (0 = sem folga). Os espectadores entram
# -Atraso segundos depois do host, como o broadcaster (comeca ~20 s atras do
# ao vivo: kickoff - 10 s, mais o tempo ate o agente pegar o trabalho).
#   powershell -ExecutionPolicy Bypass -File rodar.ps1 [-Escala 1] [-Folgas 0,5,10] [-Atraso 20] [-Seed 1] [-RedeRuim]
param([double]$Escala = 1.0, [int[]]$Folgas = @(0, 5, 10), [double]$Atraso = 20, [int]$Seed = 1, [switch]$RedeRuim)
$ErrorActionPreference = 'Stop'
$aqui = $PSScriptRoot
$dll = Join-Path $aqui 'out\dll\kailleraclient.dll'
$emu = Join-Path $aqui 'out\fake_emu.exe'
$run = Join-Path $aqui ('out\rodada-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
New-Item -ItemType Directory -Force $run | Out-Null

$args_py = @('-u', "`"$aqui\fake_live.py`"", '--escala', $Escala, '--seed', $Seed)
if ($RedeRuim) { $args_py += '--rede-ruim' }
$py = Start-Process python -ArgumentList $args_py `
    -WorkingDirectory $run -PassThru -NoNewWindow -RedirectStandardOutput "$run\fake_live.txt" -RedirectStandardError "$run\fake_live.err"
Start-Sleep -Seconds ($Atraso * $Escala)
$emus = @()
foreach ($f in $Folgas) {
    $d = "$run\folga-$f"
    New-Item -ItemType Directory -Force $d | Out-Null
    $emus += Start-Process $emu -ArgumentList @("`"$dll`"", "`"$run\folga-$f.csv`"", $f) -WorkingDirectory $d -PassThru -NoNewWindow `
        -RedirectStandardOutput "$d\saida.txt"
}
$limite = (Get-Date).AddSeconds(360 * $Escala + 120)
while ((@($emus + $py) | Where-Object { -not $_.HasExited }) -and (Get-Date) -lt $limite) { Start-Sleep 2 }
foreach ($p in @($emus + $py)) { if (-not $p.HasExited) { "TIMEOUT: matando $($p.Id)"; Stop-Process -Id $p.Id -Force } }

"== pasta: $run"
"== fake_live:"; Get-Content "$run\fake_live.txt", "$run\fake_live.err" -ErrorAction SilentlyContinue
foreach ($f in $Folgas) {
    "== folga de $f s:"; Get-Content "$run\folga-$f\saida.txt"
    Get-Content "$run\folga-$f\logs\folga.log" -ErrorAction SilentlyContinue
}
Push-Location $run
python "$aqui\analisar.py" --escala $Escala @($Folgas | ForEach-Object { "folga-$_.csv" })
Pop-Location
