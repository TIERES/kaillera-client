<#
Grava as novidades do card do RetroArch na pagina inicial do WE Camp (parametro NOVIDADES
do release): o site mostra "Baixe o RetroArch FFW TIERES <versao> completo, novidades: " + texto. Roda depois do Atualizador: o servidor (wecamp-novidades,
pelo comando "novidades" do porteiro) so aceita a versao do pacote que o atualizador serve.

  publicar-novidades.ps1 -Pacote RetroArch-1.16.0.FFW.TIERES.0.20 -Texto <texto>
#>
param([Parameter(Mandatory)][string]$Pacote, [string]$Texto)
. "$PSScriptRoot\Comum.ps1"

$linhas = Get-Novidades $Texto
if (-not $linhas.Count) { Write-Host 'sem NOVIDADES: nada a gravar'; return }
if ($Pacote -notmatch '^RetroArch-1\.16\.0\.FFW\.TIERES\.([0-9]+\.[0-9]+)$') { throw "nome de pacote inesperado: '$Pacote'" }
$versao = $Matches[1]

Write-Etapa "Site: novidades da $versao"
$arquivo = Join-Path (Get-Location) 'saida\novidades.txt'
Save-Texto $arquivo (($linhas -join "`n") + "`n")
# stdin pelo redirecionamento do cmd (binario, sem conversao), como o Send-Gate
$a = (Get-SshArgs | ForEach-Object { if ($_ -match '\s') { "`"$_`"" } else { $_ } }) -join ' '
$saida = Invoke-Nativo { cmd.exe /d /c "ssh.exe $a `"novidades $versao`" < `"$arquivo`"" }
$codigo = $LASTEXITCODE
$saida | ForEach-Object { Write-Host "  | $_" }
if ($codigo -ne 0) { throw "o servidor recusou as novidades da $versao (codigo $codigo)" }
