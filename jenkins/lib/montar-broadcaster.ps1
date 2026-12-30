<#
Gera o zip de uma versao nova do WE Camp Broadcaster com o tools\broadcaster\atualizar-pacote.ps1
do proprio branch feature/wecamp-broadcaster (pega o zip da ultima versao e troca
retroarch.exe e kailleraclient.dll; com -Agente, tambem os scripts do agente) e passa o Defender.

  montar-broadcaster.ps1 -Kc C:\w\_kc-broadcaster -Exe C:\w\_fork-broadcaster\out\retroarch.exe `
                         -Dll saida\dll\kailleraclient-x64.dll -Saida saida\broadcaster [-Versao 2026.12.09] [-Agente]
O -Exe fica na pasta do fork (out\retroarch.exe): o BUILD.txt leva o commit do git dois niveis acima dele.
Tambem gera o pacote light (WE-Camp-Broadcaster-<versao>-light.zip, so os arquivos que uma versao troca)
e o manifesto broadcaster-light.json que o agente dos broadcasters le para se atualizar sozinho.
A base e o ultimo zip publicado, guardado em C:\Jenkins\cache\broadcaster-base (guardar-broadcaster.ps1);
so baixa (do servidor, ou do archive.org depois de confirmado la) se ele faltar ou nao for mais o atual.
Resultado em <Saida>\broadcaster.json.
#>
param(
    [Parameter(Mandatory)][string]$Kc,
    [Parameter(Mandatory)][string]$Exe,
    [Parameter(Mandatory)][string]$Dll,
    [Parameter(Mandatory)][string]$Saida,
    [string]$Versao,
    [switch]$Agente,
    [string]$Cache = 'C:\Jenkins\cache\broadcaster-base'
)
. "$PSScriptRoot\Comum.ps1"

$script = Join-Path $Kc 'tools\broadcaster\atualizar-pacote.ps1'
if (-not (Test-Path $script)) { throw "nao achei $script" }
if (Test-Path $Saida) { Remove-Item -Recurse -Force $Saida }
New-Item -ItemType Directory -Force -Path $Saida | Out-Null

Write-Etapa 'atualizar-pacote.ps1 (branch do broadcaster)'
$a = @{ RetroArch = (Resolve-Path $Exe).Path; KailleraDll = (Resolve-Path $Dll).Path; Saida = (Resolve-Path $Saida).Path }
if ($Versao) { $a.Versao = $Versao }
if ($Agente) { $a.Agente = $true }
$base = Get-ChildItem $Cache -Filter '*.zip' -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | Select-Object -First 1
if ($base) {
    # o md5 do broadcaster.zip que esta no ar (um pacote enviado pelo site nao passa por aqui)
    $noAr = ''
    $servidor = Get-ManifestoBroadcaster
    if ($servidor -and $servidor.pendente) {
        # a ultima versao ainda esta a caminho do archive.org: a de la e a anterior
        $noAr = [string]$servidor.completo.md5
    } else { try {
        $meta = Invoke-RestMethod 'https://archive.org/metadata/one-two-iso/files' -TimeoutSec 60 -UseBasicParsing
        $noAr = [string]($meta.result | Where-Object { $_.name -eq 'broadcaster/broadcaster.zip' } | Select-Object -First 1).md5
    } catch { Write-Host "  aviso: nao consegui conferir a base no archive.org: $($_.Exception.Message)" } }
    if ($noAr -and (Get-Md5 $base.FullName) -ne $noAr) {
        Write-Host "  a base guardada ($($base.Name)) nao e mais a ultima publicada: baixando"
    } else {
        Write-Host "  base: $($base.FullName)"
        $a.Base = $base.FullName
    }
}
& $script @a 6>&1 | ForEach-Object { Write-Host "  $_" }

$zip = Get-ChildItem $Saida -Filter 'WE-Camp-Broadcaster-*.zip' | Select-Object -First 1
if (-not $zip) { throw 'o atualizar-pacote.ps1 nao gerou o zip' }
$v = $zip.BaseName.Substring('WE-Camp-Broadcaster-'.Length)

Write-Etapa 'Windows Defender'
Invoke-Defender $zip.FullName

$res = [ordered]@{ versao = $v; nome = $zip.Name; arquivo = $zip.FullName; md5 = (Get-Md5 $zip.FullName); bytes = $zip.Length }

# Light: so os arquivos que uma versao nova troca, tirados do zip completo que acabou de sair (sem a
# pasta de cima), para a atualizacao automatica do agente (agent.ps1, Step-Update). Mesma lista que o
# agente aceita ($UpdateFiles no agent.ps1): mude as duas juntas.
Write-Etapa 'Pacote light (atualizacao automatica)'
$lightRe = '^(retroarch\.exe|SDL2\.dll|kailleraclient\.dll|cores/pcsx_rearmed_libretro\.dll|start-broadcast\.cmd|ffmpeg-jogo\.cmd|BUILD\.txt|agent/(agent\.ps1|instalar-agente\.ps1|autorizar-youtube\.cmd)|midia/(base[24]|rotulo-[1-4])\.png)$'
$lightNome = "WE-Camp-Broadcaster-$v-light.zip"
$lightZip = Join-Path $Saida $lightNome
$arquivos = [ordered]@{}
$md5 = [Security.Cryptography.MD5]::Create()
$src = [IO.Compression.ZipFile]::OpenRead($zip.FullName)
try {
    # (nao $exe: e o parametro -Exe, [string])
    $entradaExe = $src.Entries | Where-Object { $_.FullName -match '(^|/)retroarch\.exe$' } | Select-Object -First 1
    if (-not $entradaExe) { throw 'o zip completo nao tem retroarch.exe' }
    $prefixo = $entradaExe.FullName.Substring(0, $entradaExe.FullName.Length - 'retroarch.exe'.Length)
    $dst = [IO.Compression.ZipFile]::Open($lightZip, [IO.Compression.ZipArchiveMode]::Create)
    try {
        foreach ($e in $src.Entries | Sort-Object FullName) {
            if (-not $e.FullName.StartsWith($prefixo) -or $e.FullName.EndsWith('/')) { continue }
            $rel = $e.FullName.Substring($prefixo.Length)
            if ($rel -notmatch $lightRe) { continue }
            $s = $e.Open()
            try { $arquivos[$rel] = ([BitConverter]::ToString($md5.ComputeHash($s)) -replace '-', '').ToLowerInvariant() } finally { $s.Dispose() }
            $novo = $dst.CreateEntry($rel, [IO.Compression.CompressionLevel]::Optimal)
            $novo.LastWriteTime = $e.LastWriteTime
            $in = $e.Open(); $out = $novo.Open()
            try { $in.CopyTo($out) } finally { $out.Dispose(); $in.Dispose() }
        }
    } finally { $dst.Dispose() }
} finally { $src.Dispose() }
foreach ($obrig in 'retroarch.exe', 'kailleraclient.dll', 'agent/agent.ps1') {
    if (-not $arquivos.Contains($obrig)) { throw "o pacote light ficou sem $obrig" }
}
Invoke-Defender $lightZip
$li = Get-Item -LiteralPath $lightZip
$manifesto = [ordered]@{
    versao   = $v
    url      = "https://archive.org/download/$Script:Item/broadcaster/$lightNome"
    md5      = (Get-Md5 $lightZip)
    bytes    = $li.Length
    gerado   = (Get-Date).ToString('o')
    arquivos = $arquivos
}
$manifestoArq = Join-Path $Saida 'broadcaster-light.json'
Save-Texto $manifestoArq ($manifesto | ConvertTo-Json -Depth 4)
$res.light = [ordered]@{ nome = $lightNome; arquivo = $li.FullName; md5 = $manifesto.md5; bytes = $li.Length; manifesto = $manifestoArq }
foreach ($k in $arquivos.Keys) { Write-Host "  $k  $($arquivos[$k])" }

Save-Texto (Join-Path $Saida 'broadcaster.json') ($res | ConvertTo-Json -Depth 4)
Write-Etapa 'Resumo'
Write-Host ("  {0}  {1:N1} MB  md5 {2}" -f $res.nome, ($res.bytes / 1MB), $res.md5)
Write-Host ("  {0}  {1:N1} MB  md5 {2}" -f $lightNome, ($li.Length / 1MB), $manifesto.md5)
