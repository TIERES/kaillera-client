<#
Monta os zips de uma versao nova do RetroArch TIERES a partir do pacote completo publicado:

  1. base = o pacote que o atualizador do site serve hoje (linha "pacote" de /updates/pacote/x64.txt):
     o <base>.zip completo que a Jenkins guardou em C:\Jenkins\cache\pacote-base quando publicou essa
     versao (guardar-pacote.ps1, so o ultimo), extraido ali mesmo - nao baixa do archive.org;
  2. copia a base para a pasta da versao nova e troca retroarch.exe e kailleraclient.dll
     (o nucleo continua o da base);
  3. roda o pkg\tieres\empacotar.ps1 do fork (na mesma revisao do exe): light, completo e graficos;
  4. confere o light, compara os graficos com os do archive.org (so os que mudaram vao ser enviados),
     compara a lista de arquivos do completo com a da base e passa o Windows Defender.

  montar-pacote.ps1 -Exe saida\exe\retroarch.exe -Dll saida\dll\kailleraclient-x64.dll -Fork C:\w\_fork `
                    -Trabalho pacote -Saida saida\pacote

Resultado em <Saida>\pacote.json (lido pelos passos de publicacao) e resumo no log.
#>
param(
    [Parameter(Mandatory)][string]$Exe,
    [Parameter(Mandatory)][string]$Dll,
    [Parameter(Mandatory)][string]$Fork,
    [Parameter(Mandatory)][string]$Trabalho,
    [Parameter(Mandatory)][string]$Saida,
    [string]$Cache = 'C:\Jenkins\cache\pacote-base',
    [switch]$Ensaio
)
. "$PSScriptRoot\Comum.ps1"

$Exe = (Resolve-Path $Exe).Path; $Dll = (Resolve-Path $Dll).Path; $Fork = (Resolve-Path $Fork).Path
$versaoExe = Get-VersaoExe $Exe
if (-not $versaoExe) { throw "nao achei a versao TIERES no $Exe" }
$novo = Get-NomePacote $versaoExe
$empacotar = Join-Path $Fork 'pkg\tieres\empacotar.ps1'
if (-not (Test-Path $empacotar)) { throw "nao achei $empacotar" }

# ---------- release interrompido ----------
# Um release que parou depois de enviar os zips ao archive.org (antes de publicar no atualizador)
# roda de novo com o mesmo exe e a mesma DLL: os zips do build anterior, iguais aos do archive.org,
# sao usados de novo (montar outra vez daria outro md5 para os mesmos nomes, que o envio recusa).
$anterior = Join-Path $Saida 'pacote.json'
if (-not $Ensaio -and (Test-Path $anterior)) {
    $p = Get-Content $anterior -Raw | ConvertFrom-Json
    $md5 = @{}
    foreach ($t in @($p.trocas)) { $md5[$t.arquivo] = $t.depois }
    $mesmos = $p.novo -eq $novo -and $md5['retroarch.exe'] -eq (Get-Md5 $Exe) -and $md5['kailleraclient.dll'] -eq (Get-Md5 $Dll) -and
              (Test-Path $p.light.arquivo) -and (Test-Path $p.completo.arquivo)
    if ($mesmos -and (Get-Md5 $p.light.arquivo) -eq $p.light.md5 -and (Get-Md5 $p.completo.arquivo) -eq $p.completo.md5) {
        $lista = Get-ArchiveArquivos
        $la = $lista[$p.light.nome]; $lc = $lista[$p.completo.nome]
        if ($la -and $lc -and $la.md5 -eq $p.light.md5 -and $lc.md5 -eq $p.completo.md5) {
            Write-Etapa 'Release interrompido: zips do build anterior'
            Write-Host "  o archive.org ja tem $($p.light.nome) e $($p.completo.nome) com o md5 do build anterior"
            Write-Host "  (mesmo exe e mesma DLL): reaproveitados, sem montar de novo"
            return
        }
    }
}

# ---------- base ----------
Write-Etapa 'Base: pacote que o site serve hoje'
$manifesto = (& curl.exe -s -f "$Script:Site/updates/pacote/x64.txt") -join "`n"
$base = ([regex]::Match($manifesto, "(?m)^pacote\t(.+)$")).Groups[1].Value.Trim()
if (-not $base) { throw 'o site nao informou o pacote atual (/updates/pacote/x64.txt)' }
Write-Host "  site: $base   nova versao: $novo"
if ($base -eq $novo) {
    if (-not $Ensaio) { throw "o exe e a mesma versao do pacote publicado ($novo): suba a versao do fork (version.all) antes" }
    Write-Warning "ensaio: o exe e a mesma versao do pacote publicado ($novo); a base e o proprio $novo"
}

$dirBase = Join-Path $Cache $base
$pastaBase = Join-Path $dirBase $base
$nomesBase = Join-Path $dirBase 'nomes.txt'
if (-not (Test-Path (Join-Path $pastaBase 'retroarch.exe'))) {
    # A base e o completo que a propria Jenkins guardou no release que publicou essa versao
    # (guardar-pacote.ps1, so o ultimo); nao baixa mais do archive.org (150 MB que caiam no meio).
    # Na falta dele no cache, serve o completo que o build anterior deixou em <Saida>.
    $zipBase = Join-Path $Cache "$base.zip"
    $doBuild = Join-Path $Saida "$base.zip"
    if (-not (Test-Path $zipBase) -and (Test-Path $doBuild)) {
        New-Item -ItemType Directory -Force -Path $Cache | Out-Null
        Copy-Item $doBuild $zipBase -Force
        Write-Host "  completo do build anterior guardado em $zipBase"
    }
    if (-not (Test-Path $zipBase)) {
        throw "a Jenkins nao tem o pacote completo $base.zip ($zipBase). Ele fica guardado pelo release que publica a versao; para repor, copie o $base.zip para $Cache"
    }
    try { $info = (Get-ArchiveArquivos)["$base.zip"] } catch { $info = $null; Write-Warning "nao consegui conferir o md5 com o archive.org: $_" }
    $md5 = Get-Md5 $zipBase
    if ($info -and $md5 -ne $info.md5) { throw "o $zipBase (md5 $md5) nao e o $base.zip publicado (md5 $($info.md5))" }
    Write-Host ("  base: {0} ({1:N0} MB, md5 {2}{3})" -f $zipBase, ((Get-Item $zipBase).Length / 1MB), $md5, $(if ($info) { ', igual ao archive.org' } else { '' }))
    if (Test-Path $dirBase) { Remove-Item -Recurse -Force $dirBase }
    New-Item -ItemType Directory -Force -Path $dirBase | Out-Null
    [IO.Compression.ZipFile]::ExtractToDirectory($zipBase, $dirBase)
    Save-Texto $nomesBase ((Get-ZipNomes $zipBase) -join "`n")
    if (-not (Test-Path (Join-Path $pastaBase 'retroarch.exe'))) { throw "o zip base nao tem $base\retroarch.exe" }
} else {
    Write-Host "  (base ja estava em $dirBase)"
}

# ---------- pasta da versao nova ----------
Write-Etapa "Pasta $novo"
if (Test-Path $Trabalho) { Remove-Item -Recurse -Force $Trabalho }
if (Test-Path $Saida) { Remove-Item -Recurse -Force $Saida }
New-Item -ItemType Directory -Force -Path $Trabalho, $Saida | Out-Null
$pasta = Join-Path $Trabalho $novo
$null = Invoke-Nativo { robocopy $pastaBase $pasta /E /COPY:DAT /R:1 /W:1 /NFL /NDL /NJH /NJS /NP }
if ($LASTEXITCODE -ge 8) { throw "robocopy da base falhou ($LASTEXITCODE)" }
$trocas = @()
foreach ($t in @(@{ Nome = 'retroarch.exe'; De = $Exe }, @{ Nome = 'kailleraclient.dll'; De = $Dll })) {
    $alvo = Join-Path $pasta $t.Nome
    $antes = Get-Md5 $alvo
    Copy-Item $t.De $alvo -Force
    $trocas += [ordered]@{ arquivo = $t.Nome; antes = $antes; depois = (Get-Md5 $alvo) }
    Write-Host ("  {0}: {1} -> {2}" -f $t.Nome, $antes, (Get-Md5 $alvo))
}
$core = Join-Path $pasta 'cores\pcsx_rearmed_libretro.dll'
Write-Host "  nucleo (da base): $(Get-Md5 $core)"
Write-Host "  exe: $versaoExe   dll: $(Get-VersaoDll $Dll)"

# ---------- empacotar.ps1 do fork ----------
Write-Etapa 'empacotar.ps1'
& $empacotar -Pasta $pasta -Saida $Saida -Substituir 6>&1 | ForEach-Object { Write-Host "  $_" }

$light = Join-Path $Saida "$novo.light.zip"
$full = Join-Path $Saida "$novo.zip"
foreach ($z in $light, $full) { if (-not (Test-Path $z)) { throw "o empacotar.ps1 nao gerou $z" } }

# ---------- conferencias ----------
Write-Etapa 'Conferencias'
$lightMd5s = Get-ZipMd5s $light
$esperado = @('cores/pcsx_rearmed_libretro.dll', 'cores/pcsx_rearmed_libretro.dll.lck', 'kailleraclient.dll', 'retroarch.exe')
$sobra = @($lightMd5s.Keys | Where-Object { $_ -notin $esperado })
if ($sobra) { throw "o light tem arquivos a mais: $($sobra -join ', ')" }
if ($lightMd5s['retroarch.exe'] -ne (Get-Md5 $Exe)) { throw 'o retroarch.exe do light nao e o compilado' }
if ($lightMd5s['kailleraclient.dll'] -ne (Get-Md5 $Dll)) { throw 'o kailleraclient.dll do light nao e o do Release' }
Write-Host "  light: $($lightMd5s.Count) arquivos ($($lightMd5s.Keys -join ', '))"

$nomesNovo = Get-ZipNomes $full
$nomesVelho = if (Test-Path $nomesBase) { @(Get-Content $nomesBase | ForEach-Object { $_ -replace [regex]::Escape("$base/"), "$novo/" }) } else { @() }
$setNovo = [System.Collections.Generic.HashSet[string]]::new([string[]]$nomesNovo)
$setVelho = [System.Collections.Generic.HashSet[string]]::new([string[]]$nomesVelho)
$entrou = @($nomesNovo | Where-Object { -not $setVelho.Contains($_) })
$saiu = @($nomesVelho | Where-Object { -not $setNovo.Contains($_) })
Write-Host "  completo: $($nomesNovo.Count) entradas (base $($nomesVelho.Count)); novas $($entrou.Count), removidas $($saiu.Count)"
$entrou | Select-Object -First 20 | ForEach-Object { Write-Host "    + $_" }
$saiu | Select-Object -First 20 | ForEach-Object { Write-Host "    - $_" }

$lista = Get-ArchiveArquivos
$graficos = @()
foreach ($g in Get-ChildItem $Saida -Filter 'RetroArch-TIERES-Graficos-*.zip') {
    $mudou = $true
    if ($lista[$g.Name]) {
        $ref = Join-Path $Trabalho "ref-$($g.Name)"
        Save-Url "https://archive.org/download/$Script:Item/$($g.Name)" $ref
        $mudou = -not (Test-MesmoConteudo (Get-ZipMd5s $g.FullName) (Get-ZipMd5s $ref))
    }
    Write-Host ("  {0}: {1}" -f $g.Name, $(if ($mudou) { 'MUDOU - vai ser enviado' } else { 'igual ao do archive.org - nao vai ser enviado' }))
    $graficos += [ordered]@{ nome = $g.Name; arquivo = $g.FullName; md5 = (Get-Md5 $g.FullName); bytes = $g.Length; enviar = $mudou }
}

Write-Etapa 'Windows Defender'
Invoke-Defender $Saida

$res = [ordered]@{
    base = $base; novo = $novo; versao_exe = $versaoExe; versao_dll = (Get-VersaoDll $Dll)
    light = [ordered]@{ nome = (Split-Path $light -Leaf); arquivo = $light; md5 = (Get-Md5 $light); bytes = (Get-Item $light).Length }
    completo = [ordered]@{ nome = (Split-Path $full -Leaf); arquivo = $full; md5 = (Get-Md5 $full); bytes = (Get-Item $full).Length }
    graficos = $graficos; trocas = $trocas
}
Save-Texto (Join-Path $Saida 'pacote.json') ($res | ConvertTo-Json -Depth 5)
Write-Etapa 'Resumo'
Write-Host ("  {0}  {1:N1} MB  md5 {2}" -f $res.light.nome, ($res.light.bytes / 1MB), $res.light.md5)
Write-Host ("  {0}  {1:N1} MB  md5 {2}" -f $res.completo.nome, ($res.completo.bytes / 1MB), $res.completo.md5)
