<#
Envia ao archive.org (item one-two-iso) os zips de uma versao e espera o archive.org confirmar
o md5 de cada um (o link do completo costuma levar ~90 s para responder; em dia lento, bem mais).

  publicar-archive.ps1 -Pacote saida\pacote\pacote.json        light + completo + graficos que mudaram
  publicar-archive.ps1 -Arquivo x.zip -Nome 'broadcaster/x-2026.12.09.zip,broadcaster/broadcaster.zip'
                                                               um arquivo, com um ou mais nomes

Se o archive.org ja tem o mesmo nome com o mesmo md5, nao envia de novo. Um arquivo com varios nomes
sobe uma vez so: os outros nomes sao copias feitas dentro do archive.org (Copy-Archive; se ele recusar,
envia de novo). Com o mesmo nome e outro md5
so substitui com -Substituir (nunca para os zips com numero de versao, que nao deveriam existir ainda).
Excecao (-Pacote): release retomado. Se o atualizador ainda nao serve essa versao, ninguem baixa esses
zips ainda (o card do site segue o atualizador), entao os zips da versao sao substituidos pelos deste
build. O exe recompilado tem outro md5 (data do build), e o archive.org precisa ter o mesmo exe que o
atualizador vai publicar.
#>
param(
    [string]$Pacote,
    [string]$Arquivo,
    [string]$Nome,
    [switch]$Substituir,
    [int]$Minutos = 180
)
. "$PSScriptRoot\Comum.ps1"

$envios = @()
if ($Pacote) {
    $p = Get-Content $Pacote -Raw | ConvertFrom-Json
    $envios += @{ Arquivo = $p.light.arquivo; Nome = $p.light.nome; Fixo = $false }
    $envios += @{ Arquivo = $p.completo.arquivo; Nome = $p.completo.nome; Fixo = $false }
    foreach ($g in $p.graficos) { if ($g.enviar) { $envios += @{ Arquivo = $g.arquivo; Nome = $g.nome; Fixo = $true } } }
}
if ($Arquivo) {
    foreach ($n in $Nome -split ',') {
        # nomes com versao nao podem existir ainda com outro conteudo; os fixos (broadcaster.zip) sao substituidos
        $envios += @{ Arquivo = (Resolve-Path $Arquivo).Path; Nome = $n.Trim(); Fixo = ($n -notmatch '[0-9]{4}\.[0-9]{2}\.[0-9]{2}|TIERES\.[0-9]') }
    }
}
if (-not $envios) { throw 'nada para enviar' }

Write-Etapa 'archive.org'
Wait-SemTransmissao   # o envio usa o mesmo upload de internet das lives
$lista = Get-ArchiveArquivos
# release retomado: a versao ja tem zips no archive.org, mas o atualizador ainda nao a serve
$retomado = $false
if ($Pacote) {
    $m = (& curl.exe -s -f "$Script:Site/updates/pacote/x64.txt") -join "`n"
    $publicado = ([regex]::Match($m, '(?m)^pacote\t(.+)$')).Groups[1].Value.Trim()
    $retomado = [bool]$publicado -and $p.novo -and $p.novo -ne $publicado
}
$esperar = @()
# md5 -> o 1o nome com esse conteudo (ja no archive.org ou enviado agora): os outros nomes do mesmo
# arquivo (broadcaster.zip) sao copiados dele dentro do archive.org, sem mandar os bytes de novo -
# um 2o envio de 129 MB pelo upload do notebook levava meia hora e o archive.org chegou a derrubar a
# conexao no meio (build 15 do broadcaster, curl 55).
$origem = @{}
foreach ($e in $envios) {
    if ($e.Nome -notmatch '^[A-Za-z0-9][A-Za-z0-9._/-]*$') { throw "nome invalido: $($e.Nome)" }
    $md5 = Get-Md5 $e.Arquivo
    $la = $lista[$e.Nome]
    if ($la -and $la.md5 -eq $md5) {
        Write-Host "  $($e.Nome): ja esta no archive.org com o mesmo md5 - nao reenviado"
    } else {
        if ($la -and -not $e.Fixo -and -not $Substituir) {
            if (-not $retomado) {
                throw "$($e.Nome) ja existe no archive.org com outro md5 ($($la.md5)); confira antes (ou rode com -Substituir)"
            }
            Write-Warning "$($e.Nome) ja existe no archive.org com outro md5 ($($la.md5)), mas o atualizador ainda serve $($publicado): release retomado, substituido pelo deste build"
        }
        $de = $origem[$md5]
        $copiado = $false
        if ($de) {
            # a copia precisa do original ja processado no item
            Wait-Archive $de $md5 $Minutos
            $copiado = Copy-Archive $de $e.Nome
        }
        if (-not $copiado) { Send-Archive $e.Arquivo $e.Nome }
    }
    if (-not $origem.ContainsKey($md5)) { $origem[$md5] = $e.Nome }
    $esperar += @{ Nome = $e.Nome; Md5 = $md5 }
}
Write-Host '  esperando o archive.org confirmar...'
foreach ($e in $esperar) { Wait-Archive $e.Nome $e.Md5 $Minutos }
