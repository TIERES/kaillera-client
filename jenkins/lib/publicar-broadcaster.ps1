<#
Publica o zip do broadcaster: archive.org (broadcaster/WE-Camp-Broadcaster-<versao>.zip e
broadcaster/broadcaster.zip), espera o md5 dos dois e aponta o "Baixar a ultima versao" de
/admin/transmissoes para ela (usuario restrito deploy do kaillera; o servidor confere o md5 de novo).

  publicar-broadcaster.ps1 -Info saida\broadcaster\broadcaster.json
#>
param([Parameter(Mandatory)][string]$Info)
. "$PSScriptRoot\Comum.ps1"

$b = Get-Content $Info -Raw | ConvertFrom-Json
& "$PSScriptRoot\publicar-archive.ps1" -Arquivo $b.arquivo -Nome "broadcaster/$($b.nome),broadcaster/broadcaster.zip"

Write-Etapa 'Site: pacote do broadcaster'
Assert-Gate "broadcaster $($b.versao) $($b.md5) $($b.bytes)" | Out-Null
