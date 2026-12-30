# Funcoes comuns dos jobs da Jenkins WE Camp. Use com: . "$PSScriptRoot\Comum.ps1"
# Credenciais chegam por variavel de ambiente (withCredentials):
#   GH_TOKEN               github-tieres (opcional: so aumenta o limite da API)
#   IA_ACCESS, IA_SECRET   archive-org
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

function Wait-SemTransmissao {
    $avisou = $false
    while (Get-Process retroarch, ffmpeg -ErrorAction SilentlyContinue) {
        if (-not $avisou) { Write-Host 'Transmissao em andamento no notebook; esperando acabar (checa a cada 1 min)...'; $avisou = $true }
        Start-Sleep 60
    }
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

function Send-Archive([string]$arquivo, [string]$nome) {
    if (-not $env:IA_ACCESS -or -not $env:IA_SECRET) { throw 'credencial archive-org ausente (IA_ACCESS/IA_SECRET)' }
    $bytes = (Get-Item -LiteralPath $arquivo).Length
    Write-Host ("  enviando {0} ({1:N1} MB) -> {2}/{3}" -f (Split-Path $arquivo -Leaf), ($bytes / 1MB), $Script:Item, $nome)
    $t0 = Get-Date
    $tipo = if ($nome -like '*.json') { 'application/json' } else { 'application/zip' }
    # --retry-all-errors: o archive.org as vezes derruba a conexao no meio de um zip grande (curl 55,
    # "Connection was reset"), e sem ele o curl nao repete esse erro.
    $code = & curl.exe -s -S -o NUL -w '%{http_code}' --retry 5 --retry-delay 30 --retry-all-errors -T $arquivo `
        -H "authorization: LOW $($env:IA_ACCESS):$($env:IA_SECRET)" `
        -H "x-archive-size-hint: $bytes" -H "Content-Type: $tipo" `
        -H 'x-archive-queue-derive: 0' `
        "https://s3.us.archive.org/$Script:Item/$nome"
    if ($LASTEXITCODE -ne 0 -or $code -ne '200') { throw "envio ao archive.org falhou: $nome (curl $LASTEXITCODE, HTTP $code)" }
    Write-Host ("  HTTP 200 em {0:N0} s" -f ((Get-Date) - $t0).TotalSeconds)
}

# Copia, dentro do item, um arquivo que ja esta no archive.org para outro nome (o S3 do archive.org:
# PUT com x-amz-copy-source, como o "ia copy"), sem enviar os bytes de novo pelo upload lento do
# notebook. $true se o archive.org aceitou; quem chama confere o md5 do novo nome (Wait-Archive).
function Copy-Archive([string]$origem, [string]$nome) {
    if (-not $env:IA_ACCESS -or -not $env:IA_SECRET) { throw 'credencial archive-org ausente (IA_ACCESS/IA_SECRET)' }
    Write-Host ("  copiando no archive.org {0}/{1} -> {2}" -f $Script:Item, $origem, $nome)
    $resp = Join-Path $env:TEMP "ia-copia-$PID.out"
    try {
        $code = & curl.exe -s -S -o $resp -w '%{http_code}' --retry 3 --retry-delay 20 --retry-all-errors -X PUT `
            -H "authorization: LOW $($env:IA_ACCESS):$($env:IA_SECRET)" `
            -H "x-amz-copy-source: /$Script:Item/$origem" -H 'x-amz-metadata-directive: COPY' `
            -H 'x-archive-queue-derive: 0' -H 'Content-Length: 0' `
            "https://s3.us.archive.org/$Script:Item/$nome"
        if ($LASTEXITCODE -eq 0 -and $code -eq '200') { Write-Host '  copia aceita'; return $true }
        $texto = if (Test-Path $resp) { (Get-Content $resp -Raw) } else { '' }
        if ($texto.Length -gt 300) { $texto = $texto.Substring(0, 300) }
        Write-Warning "o archive.org recusou a copia (curl $LASTEXITCODE, HTTP $code): $texto"
        return $false
    } finally {
        Remove-Item $resp -ErrorAction SilentlyContinue
    }
}

# Espera o archive.org listar o arquivo com o md5 certo e o link de download responder.
function Wait-Archive([string]$nome, [string]$md5, [int]$minutos = 120) {
    $t0 = Get-Date
    $url = "https://archive.org/download/$Script:Item/$nome"
    while ($true) {
        $ok = $false
        try {
            $f = (Get-ArchiveArquivos)[$nome]
            if ($f -and $f.md5 -eq $md5) {
                $code = & curl.exe -s -o NUL -r 0-0 -w '%{http_code}' -L $url
                $ok = $code -in '200', '206'
            }
        } catch { }
        if ($ok) { Write-Host ("  {0}: md5 {1} confere e o link responde ({2:N0} s)" -f $nome, $md5, ((Get-Date) - $t0).TotalSeconds); return }
        if (((Get-Date) - $t0).TotalMinutes -ge $minutos) { throw "o archive.org nao confirmou $nome com md5 $md5 em $minutos min" }
        Start-Sleep 30
    }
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
