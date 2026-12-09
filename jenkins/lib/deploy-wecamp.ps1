<#
Deploy do site wg-camp (TIERES/wg-camp) no kaillera pelo usuario restrito "deploy". O servidor baixa
o codigo do proprio GitHub (a Jenkins so escolhe o commit) e faz o roteiro dos deploys manuais:
backup dos arquivos trocados + banco, copia, HUP e teste das paginas; se o teste falhar, desfaz.

  deploy-wecamp.ps1 -Ref main -Modo simular              mostra o que mudaria e grava o commit em -Arquivo
  deploy-wecamp.ps1 -Commit <sha> -Modo aplicar [-Forcar]
Com -Modo aplicar e envio ao archive.org em andamento no site, espera (ate -EsperarMin) e tenta de novo.
#>
param(
    [string]$Ref = 'main',
    [string]$Commit,
    [Parameter(Mandatory)][ValidateSet('simular', 'aplicar')][string]$Modo,
    [switch]$Forcar,
    [string]$Arquivo = 'saida\wecamp-commit.txt',
    [int]$EsperarMin = 60
)
. "$PSScriptRoot\Comum.ps1"

if (-not $Commit) {
    if ($Ref -notmatch '^[A-Za-z0-9._/-]+$') { throw "ref invalida: $Ref" }
    $c = Invoke-GitHub "repos/TIERES/wg-camp/commits/$Ref"
    $Commit = $c.sha
    Write-Host "  wg-camp $Ref = $($Commit.Substring(0, 7)) $(($c.commit.message -split "`n")[0]) ($($c.commit.author.date))"
}
if ($Commit -notmatch '^[0-9a-f]{40}$') { throw "commit invalido: $Commit" }
Save-Texto $Arquivo "$Commit`n"

Write-Etapa "Deploy wg-camp $($Commit.Substring(0, 7)) ($Modo)"
$cmd = "site $Commit $Modo$(if ($Forcar) { ' forcar' })"
$t0 = Get-Date
while ($true) {
    $r = Invoke-Gate $cmd
    if ($r.Codigo -eq 0) { break }
    if ($r.Codigo -eq 3 -and $Modo -eq 'aplicar' -and ((Get-Date) - $t0).TotalMinutes -lt $EsperarMin) {
        Write-Host '  site ocupado (envio ao archive.org em andamento?); tento de novo em 2 min'
        Start-Sleep 120
        continue
    }
    $porque = switch ($r.Codigo) { 3 { 'ocupado' } 4 { 'recusado' } 6 { 'falhou e foi desfeito' } default { "codigo $($r.Codigo)" } }
    throw "deploy do wg-camp: $porque (veja as linhas acima)"
}
