<#
Publica uma versao do broadcaster no servidor do WE Camp (kaillera) e termina. O resto e com ele
(wecamp-broadcaster-pacote, desde 2026-12-29: o archive.org chega a levar horas para confirmar):
- os broadcasters se atualizam de la (o agente le https://we2002.wgs.dev.br/updates/broadcaster/broadcaster-light.json);
- o "Baixar a ultima versao" de /admin/transmissoes ja aponta para la;
- ele envia ao archive.org e, com o md5 de tudo confirmado, exclui a copia dele.
Rodar de novo com a mesma versao (job com REPUBLICAR) nao muda nada se ela ja esta publicada.

  publicar-broadcaster.ps1 -Info saida\broadcaster\broadcaster.json
#>
param([Parameter(Mandatory)][string]$Info)
. "$PSScriptRoot\Comum.ps1"

$b = Get-Content $Info -Raw | ConvertFrom-Json
# REPUBLICAR (os artefatos de um build anterior): os arquivos estao ao lado do broadcaster.json, nao
# necessariamente no caminho gravado nele.
$pasta = Split-Path (Resolve-Path $Info).Path
function Resolve-Pacote([string]$caminho) {
    if (Test-Path -LiteralPath $caminho) { return $caminho }
    $ao_lado = Join-Path $pasta (Split-Path $caminho -Leaf)
    if (Test-Path -LiteralPath $ao_lado) { return $ao_lado }
    throw "arquivo do pacote nao encontrado: $caminho"
}
$b.arquivo = Resolve-Pacote $b.arquivo
if (-not $b.light) { throw 'este pacote nao tem o light: gere uma versao nova' }
$b.light.arquivo = Resolve-Pacote $b.light.arquivo
$b.light.manifesto = Resolve-Pacote $b.light.manifesto

Write-Etapa "Servidor: enviar o broadcaster $($b.versao)"
Wait-SemTransmissao
Send-Gate $b.arquivo $b.nome
Send-Gate $b.light.arquivo $b.light.nome
Send-Gate $b.light.manifesto 'broadcaster-light.json'

Write-Etapa 'Servidor: publicar'
Assert-Gate "publicar-broadcaster $($b.versao)" | Out-Null
Write-Host "  Os broadcasters passam para $($b.versao) na proxima consulta (ate 30 min, sem transmissao no ar)."
Write-Host '  O envio ao archive.org fica com o servidor: andamento em /admin/transmissoes ou "journalctl -t wecamp-deploy".'
