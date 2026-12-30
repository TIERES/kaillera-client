<#
WE Camp broadcaster - gera uma versao nova do pacote do broadcaster.

Baixa a ultima versao do archive.org (one-two-iso/broadcaster/broadcaster.zip),
troca os arquivos compilados e compacta como WE-Camp-Broadcaster-<versao>.zip.
Depois envie o zip em https://we2002.wgs.dev.br/admin/transmissoes ("Pacote do
broadcaster"): o site manda para o archive.org com o nome da versao e tambem
como broadcaster.zip, a ultima versao que este script baixa na proxima vez.

Arquivos trocados (o resto do zip - agente, FFmpeg, videos, runtimes - fica como esta):
  retroarch.exe       -RetroArch   (padrao: ..\retroarch-k3\out\retroarch.exe, branch feature/wecamp-broadcaster)
  SDL2.dll            da mesma pasta do retroarch.exe, se existir
  kailleraclient.dll  -KailleraDll (padrao: x64\Release\kailleraclient.dll deste repo, compilada com build.bat
                                    NESTE branch - so ela tem o modo headless WECAMP_BROADCASTER)
  cores\pcsx_rearmed_libretro.dll  so com -Core
  agent\agent.ps1, agent\instalar-agente.ps1, agent\autorizar-youtube.cmd, start-broadcast.cmd,
  ffmpeg-jogo.cmd     so com -Agente (os scripts deste branch)
  midia\base2.png, base4.png, rotulo-1..4.png  sempre (as pecas do overlay dos nicks)
  retroarch.cfg       sempre (o deste branch: headless, avanco rapido sem limite, info\)
  info\pcsx_rearmed_libretro.info  sempre: sem ele o RetroArch nao sabe que o core e o
                      "PCSX ReARMed", a DLL nao acha "PCSX ReARMed: <ISO>" na lista de jogos e
                      abre um seletor de arquivo invisivel (o broadcaster sai em 120 s, "did not
                      start in time"). Faltava no pacote de 2026.12.22: so o notebook antigo,
                      montado a mao, tinha.
  BUILD.txt           refeito: versao, data, commits e MD5 dos arquivos trocados
O agente nunca troca retroarch.cfg nem info\ (nao estao no pacote light): estes dois valem
para as maquinas novas instaladas com o zip.
No fim, confere se o zip tem o que uma maquina nova precisa (exe, DLL, core, .info, cfg,
ffmpeg, scripts do agente) e recusa o pacote se faltar algo.

Uso (PowerShell):
  .\tools\broadcaster\atualizar-pacote.ps1
  .\tools\broadcaster\atualizar-pacote.ps1 -Versao 2026.11.29 -Core D:\pcsx_rearmed\pcsx_rearmed_libretro.dll
Sem -Versao, a versao e a data de hoje (aaaa.MM.dd); se ela ja existir no archive.org
ou na pasta de saida, ganha -2, -3...
#>
param(
    [string]$Versao,
    [string]$RetroArch,
    [string]$KailleraDll,
    [string]$Core,
    [switch]$Agente,
    [string]$Base,
    [string]$Saida
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
[Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem

$Item = 'one-two-iso'
$LatestUrl = "https://archive.org/download/$Item/broadcaster/broadcaster.zip"
# A ultima versao publicada pela Jenkins fica no servidor ate o archive.org confirmar (.pendente).
$ServerManifest = 'https://we2002.wgs.dev.br/updates/broadcaster/broadcaster-light.json'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path

if (-not $RetroArch) { $RetroArch = Join-Path (Split-Path $repo -Parent) 'retroarch-k3\out\retroarch.exe' }
if (-not $KailleraDll) { $KailleraDll = Join-Path $repo 'x64\Release\kailleraclient.dll' }
if (-not $Saida) { $Saida = Join-Path $repo 'dist\broadcaster' }

function Assert-File([string]$path, [string]$what) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "$what nao encontrado: $path" }
    return (Resolve-Path -LiteralPath $path).Path
}

# Um texto ASCII que so existe no build do broadcaster: evita empacotar a DLL/o exe do master.
function Assert-Marker([string]$path, [string]$marker, [string]$hint) {
    $text = [Text.Encoding]::GetEncoding(28591).GetString([IO.File]::ReadAllBytes($path))
    if ($text.IndexOf($marker, [StringComparison]::Ordinal) -lt 0) {
        throw "$path nao e o build do broadcaster (nao tem '$marker'). $hint"
    }
}

function Get-Md5([string]$path) { (Get-FileHash -LiteralPath $path -Algorithm MD5).Hash.ToLowerInvariant() }

function Get-GitInfo([string]$dir) {
    try {
        $branch = (& git -C $dir rev-parse --abbrev-ref HEAD 2>$null) -join ''
        $commit = (& git -C $dir rev-parse --short HEAD 2>$null) -join ''
        if (-not $commit) { return 'desconhecido' }
        $dirty = (& git -C $dir status --porcelain --untracked-files=no 2>$null) -join ''
        $info = "$branch $commit"
        if ($dirty) { $info += ' (com alteracoes nao commitadas)' }
        return $info
    } catch { return 'desconhecido' }
}

# --- Arquivos compilados ------------------------------------------------------------
$RetroArch = Assert-File $RetroArch 'retroarch.exe'
$KailleraDll = Assert-File $KailleraDll 'kailleraclient.dll'
Assert-Marker $RetroArch 'WECAMP_STREAM_URL' 'Compile o retroarch-k3 no branch feature/wecamp-broadcaster.'
Assert-Marker $KailleraDll 'WECAMP_BROADCASTER' 'Compile com build.bat no branch feature/wecamp-broadcaster do kaillera-client.'

$replace = [ordered]@{}   # caminho dentro do pacote -> arquivo local
$replace['retroarch.exe'] = $RetroArch
$sdl = Join-Path (Split-Path $RetroArch -Parent) 'SDL2.dll'
if (Test-Path -LiteralPath $sdl -PathType Leaf) { $replace['SDL2.dll'] = (Resolve-Path -LiteralPath $sdl).Path }
$replace['kailleraclient.dll'] = $KailleraDll
if ($Core) { $replace['cores/pcsx_rearmed_libretro.dll'] = Assert-File $Core 'Core' }
if ($Agente) {
    foreach ($name in @('agent.ps1', 'instalar-agente.ps1', 'autorizar-youtube.cmd')) {
        $replace["agent/$name"] = Assert-File (Join-Path $PSScriptRoot "agent\$name") "agent\$name"
    }
    # O tamanho, a taxa e o preset da live (960x720, 4000k, ultrafast) ficam nele.
    $replace['start-broadcast.cmd'] = Assert-File (Join-Path $PSScriptRoot 'start-broadcast.cmd') 'start-broadcast.cmd'
    # Para o video "Aguarde" antes do jogo sair (o agente usa se existir).
    $replace['ffmpeg-jogo.cmd'] = Assert-File (Join-Path $PSScriptRoot 'ffmpeg-jogo.cmd') 'ffmpeg-jogo.cmd'
}
# As pecas do overlay dos nicks (agente 2026-12-09.2): sempre - sem o agente novo, nao fazem nada.
foreach ($png in Get-ChildItem (Join-Path $PSScriptRoot 'midia') -Filter '*.png' -ErrorAction SilentlyContinue | Where-Object { $_.Name -match '^(base[24]|rotulo-[1-4])\.png$' }) {
    $replace["midia/$($png.Name)"] = $png.FullName
}
# Uma maquina nova so funciona com estes dois (o pacote de 2026.12.22 tinha um cfg reduzido e
# nenhum .info): sempre os deste branch.
$replace['retroarch.cfg'] = Assert-File (Join-Path $PSScriptRoot 'retroarch.cfg') 'retroarch.cfg'
$replace['info/pcsx_rearmed_libretro.info'] = Assert-File (Join-Path $PSScriptRoot 'info\pcsx_rearmed_libretro.info') 'info\pcsx_rearmed_libretro.info'
foreach ($linha in 'libretro_info_path = ":\info"', 'fastforward_ratio = "0.0"', 'content_history_path = ":\content_history.lpl"') {
    if (-not (Select-String -LiteralPath $replace['retroarch.cfg'] -SimpleMatch $linha -Quiet)) { throw "retroarch.cfg sem a linha: $linha" }
}
if (-not (Select-String -LiteralPath $replace['info/pcsx_rearmed_libretro.info'] -SimpleMatch '(PCSX ReARMed)' -Quiet)) {
    throw 'info\pcsx_rearmed_libretro.info sem o display_name "... (PCSX ReARMed)": e ele que da o "PCSX ReARMed:" dos jogos no Kaillera.'
}

# --- Versao -------------------------------------------------------------------------
New-Item -ItemType Directory -Force -Path $Saida | Out-Null
$Saida = (Resolve-Path -LiteralPath $Saida).Path
$remoteNames = @()
try {
    $meta = Invoke-RestMethod -Uri "https://archive.org/metadata/$Item/files" -TimeoutSec 60
    $remoteNames = @($meta.result | ForEach-Object { $_.name })
} catch {
    Write-Warning "Nao foi possivel listar o archive.org ($($_.Exception.Message)); a versao nao foi conferida la."
}
try {
    $served = Invoke-RestMethod -Uri $ServerManifest -TimeoutSec 60
    $remoteNames += "broadcaster/WE-Camp-Broadcaster-$($served.versao).zip"
    if ($served.pendente) { $LatestUrl = [string]$served.completo.url }
} catch {
    Write-Warning "Nao foi possivel ler $ServerManifest ($($_.Exception.Message)); a versao nao foi conferida la."
}
function Test-VersionTaken([string]$v) {
    $name = "WE-Camp-Broadcaster-$v.zip"
    return ($remoteNames -contains "broadcaster/$name") -or (Test-Path -LiteralPath (Join-Path $Saida $name))
}
if ($Versao) {
    if ($Versao -notmatch '^[0-9A-Za-z][0-9A-Za-z._-]{0,39}$') { throw "Versao invalida: $Versao (letras, numeros, . _ -)" }
    if (Test-VersionTaken $Versao) { throw "A versao $Versao ja existe (no archive.org, no servidor ou em $Saida)." }
} else {
    $day = Get-Date -Format 'yyyy.MM.dd'
    $Versao = $day
    $n = 2
    while (Test-VersionTaken $Versao) { $Versao = "$day-$n"; $n++ }
}
$zipPath = Join-Path $Saida "WE-Camp-Broadcaster-$Versao.zip"

# --- Base: a ultima versao publicada -------------------------------------------
$work = Join-Path ([IO.Path]::GetTempPath()) ('wecamp-broadcaster-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force -Path $work | Out-Null
try {
    if ($Base) {
        $basePath = Assert-File $Base 'Zip base'
    } else {
        $basePath = Join-Path $work 'broadcaster.zip'
        Write-Host "Baixando $LatestUrl ..."
        # o archive.org corta conexoes no meio (curl 56): tenta de novo continuando de onde parou
        & curl.exe -fL --retry 8 --retry-delay 20 --retry-all-errors -C - --silent --show-error -o $basePath $LatestUrl
        if ($LASTEXITCODE -ne 0) { throw "O download falhou (curl $LASTEXITCODE)." }
    }
    $baseMd5 = Get-Md5 $basePath

    $source = [IO.Compression.ZipFile]::OpenRead($basePath)
    try {
        # A pasta de cima do pacote ("broadcaster/"): onde esta o retroarch.exe.
        $exeEntry = $source.Entries | Where-Object { $_.FullName -match '(^|/)retroarch\.exe$' } | Select-Object -First 1
        if (-not $exeEntry) { throw "O zip base nao tem retroarch.exe: $basePath" }
        $prefix = $exeEntry.FullName.Substring(0, $exeEntry.FullName.Length - 'retroarch.exe'.Length)

        $build = @(
            "WE Camp Broadcaster $Versao",
            "Gerado em: $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss zzz') ($env:COMPUTERNAME)",
            "Base: $LatestUrl (md5 $baseMd5)",
            "RetroArch (retroarch-k3): $(Get-GitInfo (Split-Path (Split-Path $RetroArch -Parent) -Parent))",
            "kailleraclient.dll (kaillera-client): $(Get-GitInfo $repo)",
            '',
            'Arquivos trocados nesta versao (md5):'
        )
        foreach ($key in $replace.Keys) { $build += "  $key  $(Get-Md5 $replace[$key])" }
        $build += ''
        $build += 'Jogos, BIOS e segredos (token do site, OAuth/tokens do YouTube) nao fazem parte do pacote.'
        $buildFile = Join-Path $work 'BUILD.txt'
        [IO.File]::WriteAllLines($buildFile, [string[]]$build, (New-Object Text.UTF8Encoding($true)))
        $replace['BUILD.txt'] = $buildFile

        $replaceFull = @{}
        foreach ($key in $replace.Keys) { $replaceFull[$prefix + $key] = $replace[$key] }

        Write-Host "Montando $zipPath ..."
        $target = [IO.Compression.ZipFile]::Open($zipPath, [IO.Compression.ZipArchiveMode]::Create)
        try {
            foreach ($entry in $source.Entries) {
                if ($replaceFull.ContainsKey($entry.FullName)) { continue }
                $copy = $target.CreateEntry($entry.FullName, [IO.Compression.CompressionLevel]::Optimal)
                $copy.LastWriteTime = $entry.LastWriteTime
                if ($entry.FullName.EndsWith('/')) { continue }
                $in = $entry.Open(); $out = $copy.Open()
                try { $in.CopyTo($out) } finally { $out.Dispose(); $in.Dispose() }
            }
            foreach ($name in $replaceFull.Keys) {
                [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
                    $target, $replaceFull[$name], $name, [IO.Compression.CompressionLevel]::Optimal)
            }
        } finally {
            $target.Dispose()
        }

        # O que uma maquina nova precisa para transmitir (INSTALAR.md): sem um deles, nao sai.
        $check = [IO.Compression.ZipFile]::OpenRead($zipPath)
        try {
            $names = @{}
            foreach ($e in $check.Entries) { $names[$e.FullName] = $true }
            $faltam = @('retroarch.exe', 'SDL2.dll', 'kailleraclient.dll', 'retroarch.cfg', 'start-broadcast.cmd',
                        'ffmpeg-jogo.cmd', 'cores/pcsx_rearmed_libretro.dll', 'info/pcsx_rearmed_libretro.info',
                        'ffmpeg/ffmpeg.exe', 'agent/agent.ps1', 'agent/instalar-agente.ps1',
                        'agent/autorizar-youtube.cmd', 'agent/config.example.json') |
                      Where-Object { -not $names.ContainsKey($prefix + $_) }
            if ($faltam) { throw "O pacote ficou sem: $($faltam -join ', ')" }
        } finally {
            $check.Dispose()
        }
    } finally {
        $source.Dispose()
    }
} catch {
    if ($zipPath -and (Test-Path -LiteralPath $zipPath)) { Remove-Item -LiteralPath $zipPath -Force }
    throw
} finally {
    Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
}

$size = [Math]::Round((Get-Item -LiteralPath $zipPath).Length / 1MB, 1)
Write-Host ''
Write-Host "Pacote criado: $zipPath ($size MB, md5 $(Get-Md5 $zipPath))"
foreach ($key in $replace.Keys) { if ($key -ne 'BUILD.txt') { Write-Host "  trocado: $key" } }
Write-Host 'Envie em https://we2002.wgs.dev.br/admin/transmissoes (Pacote do broadcaster > Enviar para o archive.org).'
