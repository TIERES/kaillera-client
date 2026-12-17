<#
Guarda o zip completo do broadcaster que acabou de ser publicado em C:\Jenkins\cache\broadcaster-base:
e a base da proxima versao (montar-broadcaster.ps1), sem baixar do archive.org. Fica so o ultimo.

  guardar-broadcaster.ps1 -Info saida\broadcaster\broadcaster.json
#>
param(
    [Parameter(Mandatory)][string]$Info,
    [string]$Cache = 'C:\Jenkins\cache\broadcaster-base'
)
. "$PSScriptRoot\Comum.ps1"

$b = Get-Content $Info -Raw | ConvertFrom-Json
$zip = Join-Path (Split-Path (Resolve-Path $Info).Path -Parent) $b.nome
if ((Get-Md5 $zip) -ne $b.md5) { throw "o $zip nao tem o md5 do broadcaster.json ($($b.md5))" }

Write-Etapa "Guardar o broadcaster $($b.versao) (base da proxima versao)"
New-Item -ItemType Directory -Force -Path $Cache | Out-Null
$destino = Join-Path $Cache "$($b.versao).zip"
Copy-Item $zip "$destino.part" -Force
if ((Get-Md5 "$destino.part") -ne $b.md5) { Remove-Item "$destino.part"; throw "a copia em $destino.part nao confere" }
Move-Item "$destino.part" $destino -Force
Get-ChildItem $Cache -File | Where-Object Name -ne "$($b.versao).zip" | Remove-Item -Force
Write-Host "  $destino (md5 $($b.md5))"
