<#
Publica uma versao no atualizador do WE Camp (o que o kailleraclient.dll baixa sozinho), pelo
usuario restrito "deploy" do kaillera. Mesma logica do deploy\publish_release.sh:

  - as duas DLLs tem que dizer "N02 <versao>";
  - com -Light: o manifesto x64.txt sai do light (so .exe/.dll/.lck), o DLL do light tem que ser
    a mesma versao, e so os arquivos que o site ainda nao tem (pelo sha256) sao enviados;
  - sem -Light: so as DLLs (o "--so-dll").

  publicar-atualizador.ps1 -Versao v.TIERES.0.41 -Dlls saida\dll [-Light x.light.zip] [-Simular]
#>
param(
    [Parameter(Mandatory)][string]$Versao,
    [Parameter(Mandatory)][string]$Dlls,
    [string]$Light,
    [switch]$Simular,
    [string]$Trabalho = 'saida\atualizador'
)
. "$PSScriptRoot\Comum.ps1"
if ($Versao -notmatch '^v[A-Za-z0-9.+_-]+$') { throw "versao invalida: $Versao" }

Write-Etapa "Atualizador: $Versao $(if ($Light) { '(com o pacote light)' } else { '(so o DLL)' })"
$x64 = Join-Path $Dlls 'kailleraclient-x64.dll'
$x86 = Join-Path $Dlls 'kailleraclient-x86.dll'
foreach ($d in $x64, $x86) {
    $v = Get-VersaoDll $d
    if ($v -ne $Versao) { throw "$(Split-Path $d -Leaf) diz '$v', nao $Versao" }
}
$atual = (& curl.exe -s -f "$Script:Site/updates/pacote/x64.txt") -join "`n"
$dllSite = ((& curl.exe -s -f "$Script:Site/updates/latest?arch=x64") -join '').Split("`t")[0]
Write-Host "  site agora: DLL $dllSite, pacote $(([regex]::Match($atual, '(?m)^pacote\t(.+)$')).Groups[1].Value)"

if (Test-Path $Trabalho) { Remove-Item -Recurse -Force $Trabalho }
New-Item -ItemType Directory -Force -Path $Trabalho | Out-Null
$novos = @()
if ($Light) {
    $dir = Join-Path $Trabalho 'light'
    [IO.Compression.ZipFile]::ExtractToDirectory((Resolve-Path $Light).Path, $dir)
    $vl = Get-VersaoDll (Join-Path $dir 'kailleraclient.dll')
    if ($vl -ne $Versao) { throw "o kailleraclient.dll do light e '$vl', nao $Versao" }
    $pacote = (Split-Path $Light -Leaf) -replace '\.light\.zip$', ''
    $linhas = @("versao`t$Versao", "pacote`t$pacote")
    $base = (Resolve-Path $dir).Path.TrimEnd('\') + '\'
    $arquivos = Get-ChildItem $dir -Recurse -File | ForEach-Object {
        [pscustomobject]@{ Caminho = $_.FullName.Substring($base.Length).Replace('\', '/'); Arquivo = $_.FullName; Bytes = $_.Length }
    }
    # mesma ordem do "LC_ALL=C sort" do publish_release.sh
    $ordenados = [System.Linq.Enumerable]::OrderBy([object[]]$arquivos, [Func[object, string]] { param($a) $a.Caminho }, [StringComparer]::Ordinal)
    foreach ($a in $ordenados) {
        if ($a.Caminho -notmatch '^[A-Za-z0-9._ /-]+\.(exe|dll|lck)$') { throw "o light tem '$($a.Caminho)': so .exe/.dll/.lck podem ir no pacote" }
        $sha = Get-Sha256 $a.Arquivo
        $linhas += "arquivo`t$sha`t$($a.Bytes)`t$($a.Caminho)"
        $noSite = $atual -match "(?m)^arquivo\t$sha\t"
        Write-Host ("  {0,-40} {1,10} bytes  {2}" -f $a.Caminho, $a.Bytes, $(if ($noSite) { 'igual ao do site' } else { 'NOVO - vai ser enviado' }))
        if (-not $noSite) { $novos += [pscustomobject]@{ Sha = $sha; Arquivo = $a.Arquivo } }
    }
    if (-not ($linhas | Where-Object { $_ -match "`tretroarch\.exe$" })) { throw 'o light nao tem retroarch.exe' }
    $manifesto = Join-Path $Trabalho 'x64.txt'
    Save-Texto $manifesto (($linhas -join "`n") + "`n")
    Write-Host "  manifesto:"; Get-Content $manifesto | ForEach-Object { Write-Host "    $_" }
}

if ($Simular) {
    Write-Host "== simulacao: nada enviado (DLLs x64/x86$(if ($Light) { ", x64.txt e $($novos.Count) arquivo(s) do pacote" })) =="
    return
}

Write-Etapa 'Enviando ao servidor (usuario deploy)'
Assert-Gate 'limpar' | Out-Null
Send-Gate $x64 'kailleraclient-x64.dll'
Send-Gate $x86 'kailleraclient-x86.dll'
if ($Light) {
    Send-Gate $manifesto 'x64.txt'
    foreach ($n in $novos) { Send-Gate $n.Arquivo "pacote-novos/$($n.Sha)" }
}
Write-Etapa 'Publicando'
Assert-Gate "publicar $Versao $(if ($Light) { 'com-pacote' } else { 'so-dll' })" | Out-Null
Assert-Gate 'limpar' | Out-Null

Write-Etapa 'Conferindo o que o site serve'
$dllAgora = ((& curl.exe -s -f "$Script:Site/updates/latest?arch=x64") -join '').Split("`t")
if ($dllAgora[0] -ne $Versao -or [int64]$dllAgora[1] -ne (Get-Item $x64).Length) { throw "o site diz DLL '$($dllAgora -join ' ')', esperava $Versao" }
Write-Host "  /updates/latest x64: $($dllAgora -join ' ')"
if ($Light) {
    $agora = ((& curl.exe -s -f "$Script:Site/updates/pacote/x64.txt") -join "`n").TrimEnd() + "`n"
    if ($agora -ne (Get-Content $manifesto -Raw)) { throw 'o manifesto do site e diferente do publicado' }
    Write-Host '  /updates/pacote/x64.txt: igual ao publicado'
}
Write-Host "== $Versao publicado no atualizador =="
