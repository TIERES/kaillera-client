<#
Manda ao servidor do WE Camp (kaillera) os zips de um release: completo, light e os graficos que
mudaram. O job nao espera o archive.org: o servidor serve os zips aos jogadores (o card da pagina
inicial aponta para la), envia ao archive.org depois que o atualizador passa a servir a versao e, com
tudo confirmado la, exclui a copia dele (wecamp-release-zips).
Roda ANTES do publicar-atualizador.ps1: quando a versao troca, os zips ja estao no ar. Se o release
parar entre os dois, nada foi publicado; o proximo build manda os zips dele no lugar destes.

  publicar-zips.ps1 -Pacote saida\pacote\pacote.json
#>
param([Parameter(Mandatory)][string]$Pacote)
. "$PSScriptRoot\Comum.ps1"

$p = Get-Content $Pacote -Raw | ConvertFrom-Json
$zips = @($p.completo, $p.light) + @($p.graficos | Where-Object { $_.enviar })
foreach ($z in $zips) {
    if ((Get-Md5 $z.arquivo) -ne $z.md5) { throw "o $($z.nome) nao tem o md5 do pacote.json ($($z.md5))" }
}
$info = Join-Path (Split-Path (Resolve-Path $Pacote).Path) 'zips.json'
Save-Texto $info ([ordered]@{
    pacote   = $p.novo
    arquivos = @($zips | ForEach-Object { [ordered]@{ nome = $_.nome; md5 = $_.md5; bytes = $_.bytes } })
} | ConvertTo-Json -Depth 4)

Write-Etapa "Servidor: zips do $($p.novo)"
Assert-Gate 'limpar' | Out-Null
foreach ($z in $zips) { Send-Gate $z.arquivo $z.nome }
Send-Gate $info 'zips.json'
Assert-Gate "zips $($p.novo)" | Out-Null

Write-Etapa 'Conferindo os downloads'
foreach ($z in $zips) {
    $url = "$Script:Site/updates/release/$($p.novo)/$($z.nome)"
    $r = "$(& curl.exe -s -I -o NUL -w '%{http_code} %header{content-length}' $url)"
    if ($r -ne "200 $($z.bytes)") { throw "$url respondeu '$r' (esperava 200 e $($z.bytes) bytes)" }
    Write-Host "  $url  ($($z.bytes) bytes)"
}
