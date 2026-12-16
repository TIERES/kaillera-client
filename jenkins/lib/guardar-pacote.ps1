<#
Guarda o pacote completo da versao que acabou de ser publicada no atualizador em C:\Jenkins\cache\pacote-base:
e a base do proximo release (montar-pacote.ps1), sem baixar do archive.org. Fica so o ultimo: o resto do
cache (completo e pasta extraida da versao anterior) e apagado.

  guardar-pacote.ps1 -Pacote saida\pacote\pacote.json
#>
param(
    [Parameter(Mandatory)][string]$Pacote,
    [string]$Cache = 'C:\Jenkins\cache\pacote-base'
)
. "$PSScriptRoot\Comum.ps1"

$p = Get-Content $Pacote -Raw | ConvertFrom-Json
$zip = $p.completo.arquivo
if (-not (Test-Path $zip)) { throw "nao achei o completo $zip" }
if ((Get-Md5 $zip) -ne $p.completo.md5) { throw "o $zip nao tem o md5 do pacote.json ($($p.completo.md5))" }

Write-Etapa "Guardar o completo $($p.novo) (base do proximo release)"
New-Item -ItemType Directory -Force -Path $Cache | Out-Null
$destino = Join-Path $Cache "$($p.novo).zip"
Copy-Item $zip "$destino.part" -Force
if ((Get-Md5 "$destino.part") -ne $p.completo.md5) { Remove-Item "$destino.part"; throw "a copia em $destino.part nao confere" }
Move-Item "$destino.part" $destino -Force
Get-ChildItem $Cache | Where-Object Name -ne "$($p.novo).zip" | ForEach-Object {
    Write-Host "  removendo $($_.Name)"
    Remove-Item $_.FullName -Recurse -Force
}
Write-Host ("  {0} ({1:N0} MB, md5 {2})" -f $destino, ((Get-Item $destino).Length / 1MB), $p.completo.md5)
