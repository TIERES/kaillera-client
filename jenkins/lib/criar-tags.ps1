<#
Etapa "Tags" do job release: a Jenkins cria no GitHub (API, credencial github-tieres) as tags que
ainda nao existem e espera o CI do kaillera-client publicar o Release do DLL.

  criar-tags.ps1 -Modo completo|so-dll [-DllTag v.TIERES.0.42] [-ForkRef v1.16.0.K.FFW.TIERES.0.20] [-Ensaio] -Saida saida\tags.json

DLL_TAG (TIERES/kaillera-client):
  ja existe    -> usa (se o Release ainda nao saiu, espera o CI);
  nao existe   -> tag anotada "Kaillera client <tag>" no master atual; o CI compila e publica o Release;
  em branco    -> a ultima v.TIERES.* se o master nao mudou desde ela; senao a seguinte (0.41 -> 0.42).
FORK_REF (TIERES/retroarch-k3-ffw, so no modo completo):
  ja existe    -> usa;
  nao existe   -> commit "Versao 1.16.0.K.FFW.TIERES.0.N" no version.all do master + tag anotada
                  "RetroArch FFW TIERES 0.N" nesse commit;
  em branco    -> a ultima tag se o master nao mudou desde ela; senao a seguinte (0.19 -> 0.20).
ENSAIO nao cria nada: mostra o que criaria e segue com as ultimas tags que ja existem.
Grava em -Saida: { "dll": <tag>, "fork": <tag ou "">, "criadas": [...] }.
#>
param(
    [Parameter(Mandatory)][ValidateSet('completo', 'so-dll')][string]$Modo,
    [string]$DllTag,
    [string]$ForkRef,
    [switch]$Ensaio,
    [Parameter(Mandatory)][string]$Saida
)
. "$PSScriptRoot\Comum.ps1"

$KC = 'TIERES/kaillera-client'
$RK = 'TIERES/retroarch-k3-ffw'
$criadas = New-Object System.Collections.Generic.List[string]

function Get-Curto([string]$sha) { $sha.Substring(0, 7) }

# Compara "0.41" com "0.9" numero a numero: 1 (a maior), 0 ou -1.
function Compare-Versao([string]$a, [string]$b) {
    $x = [int[]]$a.Split('.'); $y = [int[]]$b.Split('.')
    for ($i = 0; $i -lt [Math]::Max($x.Count, $y.Count); $i++) {
        $p = if ($i -lt $x.Count) { $x[$i] } else { 0 }
        $q = if ($i -lt $y.Count) { $y[$i] } else { 0 }
        if ($p -ne $q) { return [Math]::Sign($p - $q) }
    }
    0
}

# A versao seguinte: "0.41" -> "0.42".
function Get-Seguinte([string]$v) {
    $n = [int[]]$v.Split('.')
    $n[$n.Count - 1]++
    $n -join '.'
}

# As tags <prefixo><versao> do repo, da mais nova para a mais velha.
function Get-Tags([string]$repo, [string]$prefixo) {
    $re = '^refs/tags/' + [regex]::Escape($prefixo) + '([0-9]+(\.[0-9]+)*)$'
    $refs = Invoke-GitHub "repos/$repo/git/matching-refs/tags/$prefixo"   # PS 5.1: a lista JSON vem como 1 objeto
    $lista = foreach ($r in @($refs)) {
        if ($r.ref -match $re) {
            [pscustomobject]@{ Tag = $r.ref.Substring(10); Versao = $Matches[1]; Sha = $r.object.sha; Tipo = $r.object.type }
        }
    }
    $lista = @($lista)
    for ($i = 1; $i -lt $lista.Count; $i++) {          # insercao: poucas dezenas de tags
        $t = $lista[$i]; $j = $i - 1
        while ($j -ge 0 -and (Compare-Versao $lista[$j].Versao $t.Versao) -lt 0) { $lista[$j + 1] = $lista[$j]; $j-- }
        $lista[$j + 1] = $t
    }
    if (-not $lista.Count) { throw "nenhuma tag $prefixo* em $repo" }
    ,$lista
}

# O commit para onde a tag aponta (anotada: segue o objeto da tag).
function Get-CommitDaTag([string]$repo, $t) {
    $sha = $t.Sha; $tipo = $t.Tipo
    while ($tipo -eq 'tag') {
        $o = Invoke-GitHub "repos/$repo/git/tags/$sha"
        $sha = $o.object.sha; $tipo = $o.object.type
    }
    $sha
}

function Get-Master([string]$repo) { (Invoke-GitHub "repos/$repo/git/ref/heads/master").object.sha }

$Script:Tagger = $null
function Get-Tagger {
    if (-not $Script:Tagger) {
        $u = Invoke-GitHub 'user'
        $nome = if ($u.name) { $u.name } else { $u.login }
        $Script:Tagger = @{ name = $nome; email = "$($u.id)+$($u.login)@users.noreply.github.com" }
    }
    $Script:Tagger + @{ date = (Get-Date).ToUniversalTime().ToString('yyyy-MM-ddTHH:mm:ssZ') }
}

function New-Tag([string]$repo, [string]$tag, [string]$mensagem, [string]$commit) {
    $o = Send-GitHub POST "repos/$repo/git/tags" @{ tag = $tag; message = $mensagem; object = $commit; type = 'commit'; tagger = (Get-Tagger) }
    Send-GitHub POST "repos/$repo/git/refs" @{ ref = "refs/tags/$tag"; sha = $o.sha } | Out-Null
    $criadas.Add("$repo $tag")
    Write-Host "  criada: $tag em $(Get-Curto $commit) ($repo)"
}

# Espera o CI (push da tag) publicar o Release com os zips x64 e x86.
function Wait-Release([string]$tag, [int]$minutos = 25) {
    Write-Host "  esperando o CI do GitHub publicar o Release $tag..."
    $inicio = Get-Date
    while ($true) {
        if (Test-GitHub "repos/$KC/releases/tags/$tag") {
            $rel = Invoke-GitHub "repos/$KC/releases/tags/$tag"
            if (@($rel.assets | Where-Object { $_.name -like 'kailleraclient-*.zip' }).Count -ge 2) {
                Write-Host ("  Release {0} publicado ({1:N0} s)" -f $tag, ((Get-Date) - $inicio).TotalSeconds)
                return
            }
        }
        $runs = @((Invoke-GitHub "repos/$KC/actions/runs?event=push&branch=$tag&per_page=10").workflow_runs)
        $ruim = $runs | Where-Object { $_.status -eq 'completed' -and $_.conclusion -ne 'success' } | Select-Object -First 1
        if ($ruim) {
            throw "o CI de $tag terminou com '$($ruim.conclusion)': $($ruim.html_url) - corrija no master, apague a tag $tag no GitHub e rode o job de novo"
        }
        $min = ((Get-Date) - $inicio).TotalMinutes
        if (-not $runs.Count -and $min -gt 5) { throw "o GitHub nao iniciou o CI de $tag em 5 min (Actions desligado na organizacao TIERES?)" }
        if ($min -gt $minutos) {
            throw "o Release $tag nao saiu em $minutos min: $(@($runs | ForEach-Object { "$($_.status) $($_.html_url)" }) -join ', ')"
        }
        Start-Sleep -Seconds 20
    }
}

# ---------- DLL ----------
Write-Etapa 'Tag do DLL (kaillera-client)'
$tags = Get-Tags $KC 'v.TIERES.'
$ultima = $tags[0]
$commitUltima = Get-CommitDaTag $KC $ultima
$master = Get-Master $KC
Write-Host "  ultima: $($ultima.Tag) em $(Get-Curto $commitUltima); master em $(Get-Curto $master)"
$existe = $null
if ($DllTag) {
    if ($DllTag -notmatch '^v\.TIERES\.([0-9]+(\.[0-9]+)*)$') { throw "DLL_TAG invalida: '$DllTag' (ex.: v.TIERES.0.42, ou em branco para a Jenkins escolher)" }
    $versao = $Matches[1]
    $existe = $tags | Where-Object { $_.Tag -eq $DllTag } | Select-Object -First 1
} elseif ($master -eq $commitUltima) {
    $DllTag = $ultima.Tag; $existe = $ultima
    Write-Host "  DLL_TAG em branco e o master nao mudou desde $($ultima.Tag): usa ela"
} else {
    $versao = Get-Seguinte $ultima.Versao
    $DllTag = "v.TIERES.$versao"
    Write-Host "  DLL_TAG em branco: o master mudou desde $($ultima.Tag), a proxima e $DllTag"
}
if ($existe) {
    Write-Host "  $DllTag ja existe no GitHub"
    if (-not (Test-GitHub "repos/$KC/releases/tags/$DllTag")) {
        if ($Ensaio) { Write-Warning "ensaio: $DllTag ainda nao tem Release" } else { Wait-Release $DllTag }
    }
} else {
    if ((Compare-Versao $versao $ultima.Versao) -le 0) { throw "DLL_TAG $DllTag nao existe e nao e maior que a ultima ($($ultima.Tag))" }
    if ($master -eq $commitUltima) {
        throw "o master do kaillera-client nao mudou desde $($ultima.Tag): nao ha DLL nova para $DllTag (deixe DLL_TAG em branco para usar a $($ultima.Tag))"
    }
    if ($Ensaio) {
        Write-Warning "ensaio: criaria $DllTag no master $(Get-Curto $master); o ensaio segue com $($ultima.Tag)"
        $DllTag = $ultima.Tag
    } else {
        New-Tag $KC $DllTag "Kaillera client $DllTag" $master
        Wait-Release $DllTag
    }
}

# ---------- fork ----------
if ($Modo -eq 'completo') {
    Write-Etapa 'Tag do fork (retroarch-k3-ffw)'
    $prefixo = 'v1.16.0.K.FFW.TIERES.'
    $tags = Get-Tags $RK $prefixo
    $ultima = $tags[0]
    $commitUltima = Get-CommitDaTag $RK $ultima
    $master = Get-Master $RK
    Write-Host "  ultima: $($ultima.Tag) em $(Get-Curto $commitUltima); master em $(Get-Curto $master)"
    $existe = $null
    if ($ForkRef) {
        if ($ForkRef -notmatch '^v1\.16\.0\.K\.FFW\.TIERES\.([0-9]+(\.[0-9]+)*)$') {
            throw "FORK_REF invalida: '$ForkRef' (ex.: v1.16.0.K.FFW.TIERES.0.20, ou em branco para a Jenkins escolher)"
        }
        $versao = $Matches[1]
        $existe = $tags | Where-Object { $_.Tag -eq $ForkRef } | Select-Object -First 1
    } elseif ($master -eq $commitUltima) {
        $ForkRef = $ultima.Tag; $existe = $ultima
        Write-Host "  FORK_REF em branco e o master nao mudou desde $($ultima.Tag): usa ela"
    } else {
        $versao = Get-Seguinte $ultima.Versao
        $ForkRef = "$prefixo$versao"
        Write-Host "  FORK_REF em branco: o master mudou desde $($ultima.Tag), a proxima e $ForkRef"
    }
    if ($existe) {
        Write-Host "  $ForkRef ja existe no GitHub"
    } else {
        if ((Compare-Versao $versao $ultima.Versao) -le 0) { throw "FORK_REF $ForkRef nao existe e nao e maior que a ultima ($($ultima.Tag))" }
        if ($master -eq $commitUltima) {
            throw "o master do fork nao mudou desde $($ultima.Tag): nao ha exe novo para $ForkRef (deixe FORK_REF em branco para usar a $($ultima.Tag))"
        }
        $versaoExe = "1.16.0.K.FFW.TIERES.$versao"
        $nome = Get-NomePacote $versaoExe
        $lista = Get-ArchiveArquivos
        if (-not $Ensaio -and ($lista["$nome.zip"] -or $lista["$nome.light.zip"])) { throw "o archive.org ja tem $($nome): essa versao ja saiu?" }
        if ($Ensaio) {
            Write-Warning "ensaio: criaria o commit 'Versao $versaoExe' (version.all) e a tag $ForkRef no master $(Get-Curto $master); o ensaio segue com $($ultima.Tag)"
            $ForkRef = $ultima.Tag
        } else {
            $arq = Invoke-GitHub "repos/$RK/contents/version.all?ref=$master"
            $texto = $Script:Latin1.GetString([Convert]::FromBase64String(($arq.content -replace '\s', '')))
            $re = '1\.16\.0\.K\.FFW\.TIERES\.[0-9]+(\.[0-9]+)*'
            if (-not [regex]::IsMatch($texto, $re)) { throw 'o version.all do master do fork nao tem a versao 1.16.0.K.FFW.TIERES.*' }
            $novo = [regex]::Replace($texto, $re, $versaoExe)
            if ($novo -ceq $texto) {
                $commit = $master
                Write-Host "  o version.all do master ja diz $versaoExe"
            } else {
                $r = Send-GitHub PUT "repos/$RK/contents/version.all" @{
                    message = "Vers$([char]0xE3)o $versaoExe"
                    content = [Convert]::ToBase64String($Script:Latin1.GetBytes($novo))
                    sha     = $arq.sha
                    branch  = 'master'
                }
                $commit = $r.commit.sha
                Write-Host "  commit $(Get-Curto $commit) 'Versao $versaoExe' (version.all) no master"
            }
            New-Tag $RK $ForkRef "RetroArch FFW TIERES $versao" $commit
        }
    }
} else {
    $ForkRef = ''
}

$r = [ordered]@{ dll = $DllTag; fork = $ForkRef; criadas = @($criadas) }
Save-Texto $Saida ($r | ConvertTo-Json)
Write-Host ''
Write-Host "  o release segue com: DLL $DllTag$(if ($ForkRef) { " + fork $ForkRef" })$(if (-not $criadas.Count) { ' (nenhuma tag criada)' })"
