# Funcoes comuns dos jobs da Jenkins WE Camp. Use com: . "$PSScriptRoot\Comum.ps1"
# Credenciais chegam por variavel de ambiente (withCredentials):
#   GH_TOKEN               github-tieres (opcional: so aumenta o limite da API)
#   CHAVE, USUARIO         ssh-kaillera-deploy (arquivo da chave e usuario "deploy")
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
[Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem

$Script:Item = 'one-two-iso'
$Script:Site = 'https://we2002.wgs.dev.br'
$Script:Servidor = '147.15.40.184'
$Script:KnownHosts = 'C:/Jenkins/ssh/known_hosts'
$Script:Bash = 'C:\msys64\usr\bin\bash.exe'
$Script:Latin1 = [Text.Encoding]::GetEncoding(28591)
$Script:Utf8 = New-Object Text.UTF8Encoding $false

function Write-Etapa([string]$t) { Write-Host ""; Write-Host "== $t ==" }

# Roda um programa nativo sem o PS 5.1 transformar stderr em erro fatal. Devolve as linhas.
function Invoke-Nativo([scriptblock]$Bloco) {
    $old = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try { & $Bloco 2>&1 | ForEach-Object { "$_" } } finally { $ErrorActionPreference = $old }
}

function Get-Md5([string]$p) { (Get-FileHash -LiteralPath $p -Algorithm MD5).Hash.ToLowerInvariant() }
function Get-Sha256([string]$p) { (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash.ToLowerInvariant() }

function Get-Texto([string]$p) { $Script:Latin1.GetString([IO.File]::ReadAllBytes($p)) }

# "N02 <versao>" que o build grava no DLL (N02_WINDOW_TITLE)
function Get-VersaoDll([string]$p) {
    $m = [regex]::Match((Get-Texto $p), 'N02 (v[A-Za-z0-9.+_-]+|dev)')
    if ($m.Success) { $m.Groups[1].Value } else { '' }
}

# "1.16.0.K.FFW.TIERES.0.18" do retroarch.exe do fork
function Get-VersaoExe([string]$p) {
    $m = [regex]::Match((Get-Texto $p), '[0-9]+\.[0-9]+\.[0-9]+\.K\.FFW\.TIERES\.[0-9]+(?:\.[0-9]+)*')
    if ($m.Success) { $m.Value } else { '' }
}

# 1.16.0.K.FFW.TIERES.0.19 -> RetroArch-1.16.0.FFW.TIERES.0.19 (mesma regra do empacotar.ps1)
function Get-NomePacote([string]$versaoExe) { 'RetroArch-' + ($versaoExe -replace '\.K\.', '.') }

function Test-Marcador([string]$p, [string]$marcador) {
    (Get-Texto $p).IndexOf($marcador, [StringComparison]::Ordinal) -ge 0
}

function Get-Json([string]$url, [string[]]$Cabecalhos = @()) {
    $h = @(); foreach ($c in $Cabecalhos) { $h += '-H'; $h += $c }
    $t = & curl.exe -s -f -L --retry 3 @h $url
    if ($LASTEXITCODE -ne 0) { throw "falhou: $url (curl $LASTEXITCODE)" }
    ($t -join "`n") | ConvertFrom-Json
}

# ---------- GitHub ----------
function Invoke-GitHub([string]$rota) {
    $h = @('Accept: application/vnd.github+json')
    if ($env:GH_TOKEN) { $h += "Authorization: Bearer $env:GH_TOKEN" }
    Get-Json "https://api.github.com/$rota" $h
}

# Escrita na API do GitHub (criar tag, commit do version.all): precisa do GH_TOKEN com
# "Contents: write" nos dois repos. Devolve o JSON da resposta; erro com o status e a mensagem.
function Send-GitHub([string]$metodo, [string]$rota, $corpo) {
    if (-not $env:GH_TOKEN) { throw 'credencial github-tieres ausente (GH_TOKEN): sem ela a Jenkins nao cria tags' }
    $id = [guid]::NewGuid().ToString('N')
    $arq = Join-Path $env:TEMP "gh-$id.json"
    $resp = Join-Path $env:TEMP "gh-$id.out"
    try {
        [IO.File]::WriteAllText($arq, ($corpo | ConvertTo-Json -Depth 6 -Compress), $Script:Utf8)
        $code = & curl.exe -s -o $resp -w '%{http_code}' -X $metodo -H 'Accept: application/vnd.github+json' `
            -H "Authorization: Bearer $env:GH_TOKEN" -H 'Content-Type: application/json; charset=utf-8' `
            --data-binary "@$arq" "https://api.github.com/$rota"
        $texto = if (Test-Path $resp) { [IO.File]::ReadAllText($resp, [Text.Encoding]::UTF8) } else { '' }
        if ("$code" -notmatch '^2') {
            $dica = if ("$code" -in '401', '403', '404') { ' (o token github-tieres tem "Contents: write" neste repo?)' } else { '' }
            throw "GitHub $metodo $rota respondeu $($code)$($dica): $($texto.Substring(0, [Math]::Min(300, $texto.Length)))"
        }
        if ($texto.Trim()) { $texto | ConvertFrom-Json }
    } finally {
        Remove-Item $arq, $resp -ErrorAction SilentlyContinue
    }
}

function Test-GitHub([string]$rota) {
    $h = @('-H', 'Accept: application/vnd.github+json')
    if ($env:GH_TOKEN) { $h += '-H'; $h += "Authorization: Bearer $env:GH_TOKEN" }
    (& curl.exe -s -o NUL -w '%{http_code}' @h "https://api.github.com/$rota") -eq '200'
}

# O manifesto da versao que o servidor do WE Camp serve aos broadcasters; $null se nao houver.
# Com .pendente, o zip completo dela (.completo) ainda esta la, a caminho do archive.org.
function Get-ManifestoBroadcaster {
    $u = "$Script:Site/updates/broadcaster/broadcaster-light.json"
    try { Get-Json $u } catch { Write-Host "  aviso: nao consegui ler $u"; $null }
}

function Save-Url([string]$url, [string]$destino, [string[]]$Cabecalhos = @()) {
    $h = @(); foreach ($c in $Cabecalhos) { $h += '-H'; $h += $c }
    New-Item -ItemType Directory -Force -Path (Split-Path $destino) | Out-Null
    & curl.exe -f -L -sS --retry 3 -o $destino @h $url
    if ($LASTEXITCODE -ne 0) { throw "download falhou: $url (curl $LASTEXITCODE)" }
}

# ---------- archive.org ----------
function Get-ArchiveArquivos {
    $r = Get-Json "https://archive.org/metadata/$Script:Item/files"
    $d = @{}
    foreach ($f in $r.result) { $d[$f.name] = $f }
    $d
}

# ---------- servidor kaillera (usuario restrito deploy) ----------
function Get-SshArgs {
    if (-not $env:CHAVE -or -not $env:USUARIO) { throw 'credencial ssh-kaillera-deploy ausente (CHAVE/USUARIO)' }
    @('-i', $env:CHAVE, '-o', "UserKnownHostsFile=$Script:KnownHosts", '-o', 'StrictHostKeyChecking=yes',
      '-o', 'BatchMode=yes', '-o', 'ConnectTimeout=20', '-o', 'ServerAliveInterval=30', "$($env:USUARIO)@$Script:Servidor")
}

# Roda um comando do porteiro (wecamp-deploy-gate). Devolve @{ Codigo; Saida }.
function Invoke-Gate([string]$comando, [switch]$Quieto) {
    $a = Get-SshArgs
    $saida = Invoke-Nativo { & ssh.exe @a $comando }
    $codigo = $LASTEXITCODE
    if (-not $Quieto) { $saida | ForEach-Object { Write-Host "  | $_" } }
    @{ Codigo = $codigo; Saida = $saida }
}

function Assert-Gate([string]$comando) {
    $r = Invoke-Gate $comando
    if ($r.Codigo -ne 0) { throw "servidor recusou '$comando' (codigo $($r.Codigo))" }
    $r
}

# Envia um arquivo pelo "receber" do porteiro (redirecionamento do cmd: binario sem conversao).
function Send-Gate([string]$arquivo, [string]$nome) {
    $a = (Get-SshArgs | ForEach-Object { if ($_ -match '\s') { "`"$_`"" } else { $_ } }) -join ' '
    $linha = "ssh.exe $a `"receber $nome`" < `"$arquivo`""
    $saida = Invoke-Nativo { cmd.exe /d /c $linha }
    if ($LASTEXITCODE -ne 0) { throw "envio de $nome ao servidor falhou: $($saida -join ' ')" }
    $esperado = Get-Sha256 $arquivo
    if (-not ($saida -join ' ').Contains($esperado)) { throw "o servidor recebeu $nome com outro sha256: $($saida -join ' ')" }
    Write-Host "  enviado $nome ($((Get-Item -LiteralPath $arquivo).Length) bytes)"
}

# ---------- MSYS2 ----------
# Roda um script bash (MINGW64) na pasta indicada. Lanca erro se sair com codigo != 0.
function Invoke-Msys([string]$pasta, [string]$script) {
    $f = Join-Path $pasta '.jenkins-msys.sh'
    [IO.File]::WriteAllText($f, ($script -replace "`r", ''), $Script:Utf8)
    $env:MSYSTEM = 'MINGW64'; $env:CHERE_INVOKING = '1'
    Push-Location $pasta
    try {
        $old = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
        & $Script:Bash -l ./.jenkins-msys.sh 2>&1 | ForEach-Object { Write-Host "$_" }
        $codigo = $LASTEXITCODE
        $ErrorActionPreference = $old
        if ($codigo -ne 0) { throw "script MSYS2 saiu com $codigo" }
    } finally { Pop-Location; Remove-Item $f -ErrorAction SilentlyContinue }
}

# ---------- zip ----------
function Get-ZipNomes([string]$zip) {
    $z = [IO.Compression.ZipFile]::OpenRead($zip)
    try { @($z.Entries | ForEach-Object { $_.FullName }) } finally { $z.Dispose() }
}

# nome -> md5 do conteudo (para zips pequenos: graficos, light)
function Get-ZipMd5s([string]$zip) {
    $d = @{}
    $md5 = [Security.Cryptography.MD5]::Create()
    $z = [IO.Compression.ZipFile]::OpenRead($zip)
    try {
        foreach ($e in $z.Entries) {
            if ($e.FullName.EndsWith('/')) { continue }
            $s = $e.Open()
            try { $d[$e.FullName] = ([BitConverter]::ToString($md5.ComputeHash($s)) -replace '-', '').ToLowerInvariant() } finally { $s.Dispose() }
        }
    } finally { $z.Dispose() }
    $d
}

function Test-MesmoConteudo([hashtable]$a, [hashtable]$b) {
    if ($a.Count -ne $b.Count) { return $false }
    foreach ($k in $a.Keys) { if ($b[$k] -ne $a[$k]) { return $false } }
    $true
}

function Invoke-Defender([string]$caminho) {
    $mp = Join-Path $env:ProgramFiles 'Windows Defender\MpCmdRun.exe'
    if (-not (Test-Path $mp)) { throw 'MpCmdRun.exe nao encontrado: o Defender nao rodou' }
    $abs = (Resolve-Path -LiteralPath $caminho).Path   # o MpCmdRun so aceita caminho absoluto
    $saida = Invoke-Nativo { & $mp -Scan -ScanType 3 -File $abs -DisableRemediation }
    $codigo = $LASTEXITCODE
    $saida | Where-Object { $_ -match '\S' } | Select-Object -Last 4 | ForEach-Object { Write-Host "  | $_" }
    $texto = $saida -join "`n"
    # o codigo 2 vale tanto para "achou ameaca" quanto para erro: decide pelo texto
    if ($texto -match 'found no threats') { Write-Host "  Defender: nada encontrado em $abs"; return }
    if ($texto -match 'found (\d+) threat') { throw "o Windows Defender achou $($Matches[1]) ameaca(s) em $abs" }
    throw "o Windows Defender nao concluiu a verificacao de $abs (codigo $codigo); veja as linhas acima"
}

function Save-Texto([string]$p, [string]$texto) {
    New-Item -ItemType Directory -Force -Path (Split-Path $p) | Out-Null
    [IO.File]::WriteAllText($p, $texto, $Script:Utf8)
}

# ---------- novidades do card (parametro NOVIDADES do release) ----------
# Mesma regra do wecamp-novidades do servidor: uma linha = um paragrafo, sem caracteres de
# controle, espacos juntados, linhas vazias fora; ate 20 paragrafos de 2000 caracteres.
function Get-Novidades([string]$texto) {
    if (-not $texto) { return ,@() }
    $linhas = @($texto.TrimStart([char]0xFEFF) -split '\r\n|\n|\r' |
        ForEach-Object { (($_ -replace '[\x00-\x1f\x7f-\x9f]', ' ') -split '\s+' | Where-Object { $_ }) -join ' ' } |
        Where-Object { $_ })
    if ($linhas.Count -gt 20) { throw "NOVIDADES com $($linhas.Count) paragrafos (maximo 20; uma linha = um paragrafo)" }
    foreach ($l in $linhas) {
        if ($l.Length -gt 2000) { throw "NOVIDADES: paragrafo com $($l.Length) caracteres (maximo 2000): $($l.Substring(0, 60))..." }
    }
    if ($Script:Utf8.GetByteCount(($linhas -join "`n")) -gt 8000) { throw 'NOVIDADES: texto grande demais (maximo ~8 KB)' }
    ,$linhas
}
