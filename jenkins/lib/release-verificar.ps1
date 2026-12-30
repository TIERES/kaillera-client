<#
Primeira etapa do release: confere os parametros antes de compilar qualquer coisa.
  release-verificar.ps1 -Modo completo|so-dll -DllTag v.TIERES.0.41 [-ForkRef v1.16.0.K.FFW.TIERES.0.19] [-Novidades <texto>]
#>
param(
    [Parameter(Mandatory)][ValidateSet('completo', 'so-dll')][string]$Modo,
    [Parameter(Mandatory)][string]$DllTag,
    [string]$ForkRef,
    [string]$Novidades,
    [switch]$Ensaio
)
. "$PSScriptRoot\Comum.ps1"

Write-Etapa 'Conferindo o que vai sair'
if ($DllTag -notmatch '^v\.TIERES\.[0-9]+(\.[0-9]+)*$') { throw "DLL_TAG invalida: '$DllTag' (ex.: v.TIERES.0.41)" }
if (-not (Test-GitHub "repos/TIERES/kaillera-client/releases/tags/$DllTag")) {
    throw "o kaillera-client nao tem GitHub Release $DllTag. Crie a tag (o CI compila e publica o Release) e rode de novo."
}
$rel = Invoke-GitHub "repos/TIERES/kaillera-client/releases/tags/$DllTag"
Write-Host "  DLL: Release $DllTag de $($rel.published_at) com $(@($rel.assets).Count) arquivo(s)"

if ($Modo -eq 'completo') {
    if ($ForkRef -notmatch '^v[0-9]+\.[0-9]+\.[0-9]+\.K\.FFW\.TIERES\.[0-9]+(\.[0-9]+)*$') {
        throw "FORK_REF invalida: '$ForkRef' (ex.: v1.16.0.K.FFW.TIERES.0.19)"
    }
    if (-not (Test-GitHub "repos/TIERES/retroarch-k3-ffw/git/ref/tags/$ForkRef")) {
        throw "o retroarch-k3-ffw nao tem a tag $ForkRef no GitHub"
    }
    Write-Host "  fork: tag $ForkRef"
    $nome = Get-NomePacote ($ForkRef.Substring(1))
    $lista = Get-ArchiveArquivos
    $publicado = ([regex]::Match(((& curl.exe -s -f "$Script:Site/updates/pacote/x64.txt") -join "`n"), '(?m)^pacote\t(.+)$')).Groups[1].Value.Trim()
    # logo depois de um release o archive.org ainda nao tem os zips: quem diz se a versao saiu e o atualizador
    if ($publicado -eq $nome -and -not $Ensaio) { throw "o atualizador ja serve ${nome}: essa versao ja saiu" }
    if ($lista["$nome.zip"] -or $lista["$nome.light.zip"]) {
        if ($Ensaio) {
            Write-Warning "o archive.org ja tem $nome (ensaio: segue sem publicar nada)"
        } else {
            # sobra de um release antigo que parou no meio (ate 2026-12-30 os zips iam antes do atualizador)
            Write-Warning "o archive.org ja tem $nome, mas o atualizador ainda serve $($publicado): os zips de la vao ser substituidos pelos deste build"
        }
    } else {
        Write-Host "  pacote novo: $nome (ainda nao existe no archive.org)"
    }
}
$atual = (& curl.exe -s -f "$Script:Site/updates/pacote/x64.txt") -join "`n"
$dllSite = ((& curl.exe -s -f "$Script:Site/updates/latest?arch=x64") -join '').Split("`t")[0]
Write-Host "  site hoje: DLL $dllSite, pacote $(([regex]::Match($atual, '(?m)^pacote\t(.+)$')).Groups[1].Value)"
if ($dllSite -eq $DllTag -and $Modo -eq 'so-dll') { Write-Warning "o site ja serve $DllTag" }

$linhas = Get-Novidades $Novidades
if ($linhas.Count -and $Modo -ne 'completo') {
    Write-Warning 'NOVIDADES so vale no modo completo (sao da versao do pacote); no so-dll o texto e ignorado'
} elseif ($linhas.Count) {
    Write-Host "  card do site: Baixe o RetroArch FFW TIERES <versao> completo, novidades: + ($($linhas.Count) paragrafo(s)):"
    $linhas | ForEach-Object { Write-Host "    > $_" }
} elseif ($Modo -eq 'completo') {
    Write-Host '  sem NOVIDADES: o card do site mantem as novidades anteriores'
}
