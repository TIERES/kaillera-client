<#
Gera o zip de uma versao nova do WE Camp Broadcaster com o tools\broadcaster\atualizar-pacote.ps1
do proprio branch feature/wecamp-broadcaster (baixa o broadcaster.zip atual do archive.org e troca
retroarch.exe e kailleraclient.dll; com -Agente, tambem os scripts do agente) e passa o Defender.

  montar-broadcaster.ps1 -Kc C:\w\_kc-broadcaster -Exe C:\w\_fork-broadcaster\out\retroarch.exe `
                         -Dll saida\dll\kailleraclient-x64.dll -Saida saida\broadcaster [-Versao 2026.12.09] [-Agente]
O -Exe fica na pasta do fork (out\retroarch.exe): o BUILD.txt leva o commit do git dois niveis acima dele.
Resultado em <Saida>\broadcaster.json.
#>
param(
    [Parameter(Mandatory)][string]$Kc,
    [Parameter(Mandatory)][string]$Exe,
    [Parameter(Mandatory)][string]$Dll,
    [Parameter(Mandatory)][string]$Saida,
    [string]$Versao,
    [switch]$Agente
)
. "$PSScriptRoot\Comum.ps1"

$script = Join-Path $Kc 'tools\broadcaster\atualizar-pacote.ps1'
if (-not (Test-Path $script)) { throw "nao achei $script" }
if (Test-Path $Saida) { Remove-Item -Recurse -Force $Saida }
New-Item -ItemType Directory -Force -Path $Saida | Out-Null

Write-Etapa 'atualizar-pacote.ps1 (branch do broadcaster)'
$a = @{ RetroArch = (Resolve-Path $Exe).Path; KailleraDll = (Resolve-Path $Dll).Path; Saida = (Resolve-Path $Saida).Path }
if ($Versao) { $a.Versao = $Versao }
if ($Agente) { $a.Agente = $true }
& $script @a 6>&1 | ForEach-Object { Write-Host "  $_" }

$zip = Get-ChildItem $Saida -Filter 'WE-Camp-Broadcaster-*.zip' | Select-Object -First 1
if (-not $zip) { throw 'o atualizar-pacote.ps1 nao gerou o zip' }
$v = $zip.BaseName.Substring('WE-Camp-Broadcaster-'.Length)

Write-Etapa 'Windows Defender'
Invoke-Defender $zip.FullName

$res = [ordered]@{ versao = $v; nome = $zip.Name; arquivo = $zip.FullName; md5 = (Get-Md5 $zip.FullName); bytes = $zip.Length }
Save-Texto (Join-Path $Saida 'broadcaster.json') ($res | ConvertTo-Json)
Write-Etapa 'Resumo'
Write-Host ("  {0}  {1:N1} MB  md5 {2}" -f $res.nome, ($res.bytes / 1MB), $res.md5)
