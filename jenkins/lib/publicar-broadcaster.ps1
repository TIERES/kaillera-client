<#
Publica uma versao do broadcaster no archive.org, nesta ordem:
1. o pacote light (broadcaster/WE-Camp-Broadcaster-<versao>-light.zip, ~10 MB) e, quando ele ja responde
   no archive.org, o manifesto broadcaster/broadcaster-light.json: e ele que faz os broadcasters se
   atualizarem sozinhos (o agente le a cada 30 min). Vai primeiro porque e pequeno: com o upload
   lento do notebook, o completo leva horas;
2. o zip completo (broadcaster/WE-Camp-Broadcaster-<versao>.zip e broadcaster/broadcaster.zip, para
   maquina nova - este copiado do outro dentro do archive.org), espera o md5 dos dois e aponta o
   "Baixar a ultima versao" de /admin/transmissoes para ela (usuario restrito deploy do kaillera; o
   servidor confere o md5 de novo).
O que ja esta no archive.org com o mesmo md5 nao e reenviado: rodar de novo (job com REPUBLICAR)
termina uma publicacao que parou no meio.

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
if ($b.light) {
    $b.light.arquivo = Resolve-Pacote $b.light.arquivo
    $b.light.manifesto = Resolve-Pacote $b.light.manifesto
}

if ($b.light) {
    & "$PSScriptRoot\publicar-archive.ps1" -Arquivo $b.light.arquivo -Nome "broadcaster/$($b.light.nome)"
    # o manifesto so depois do zip confirmado: um agente que o leia acha o zip la
    & "$PSScriptRoot\publicar-archive.ps1" -Arquivo $b.light.manifesto -Nome 'broadcaster/broadcaster-light.json'
    Write-Host "  Os broadcasters com atualizacao automatica passam para $($b.versao) na proxima consulta (ate 30 min, sem transmissao no ar)."
}

& "$PSScriptRoot\publicar-archive.ps1" -Arquivo $b.arquivo -Nome "broadcaster/$($b.nome),broadcaster/broadcaster.zip"

Write-Etapa 'Site: pacote do broadcaster'
Assert-Gate "broadcaster $($b.versao) $($b.md5) $($b.bytes)" | Out-Null
