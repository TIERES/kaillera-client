<#
  WE Camp broadcaster - agent (Windows PowerShell 5.1, nothing to install).

  Loop, every few seconds:
    1. tells the WE Camp site (POST /api/broadcaster/poll) what it is running;
    2. receives what to start / stop;
    3. start: makes sure the match ISO is in games\ (downloads it from the site's
       ISO registry when missing), creates the YouTube live (title/description
       from the site), binds it to this machine's YouTube stream and runs
       start-broadcast.cmd (RetroArch broadcaster -> ffmpeg -> YouTube);
    4. stop: writes "stop_frame=N" to the job's control file - RetroArch ends
       the stream when the game reaches that frame and quits;
    5. reports when RetroArch quits (ended / failed with the log tail).
  Around the game, on the same YouTube stream (one sender at a time):
    - before it, the "Aguarde" video (midia\aguarde.mp4, in a loop) from the moment
      the live is created; RetroArch's ffmpeg is started through ffmpeg-jogo.cmd,
      which stops it right before the game goes out;
    - after it, "fim" (the match ended at the final whistle) or "interrompida"
      (someone left, the host's session ended early, cancelled, failed) - then the
      live is ended on YouTube.
    The live's thumbnail is midia\miniatura.jpg.
  Over the game, the players' nicks, following the sides picked in the game (see New-OverlayKit).
  Every hour it also checks the ISO registry (GET /api/broadcaster/isos):
  updated ISOs it holds are downloaded again, and missing ones too
  ("sync_all"), while the disk keeps "min_free_gb" free.
  Every "update_minutes" (30) it checks the WE Camp server for a new broadcaster version
  (/updates/broadcaster/broadcaster-light.json, published by the Jenkins "broadcaster" job) and,
  with nothing on the air, swaps the files that changed - see Step-Update.

  "Melhores momentos" (2026-12-21): RetroArch also keeps a local copy of what goes out and marks
  each goal (WECAMP_STREAM_RECORD / WECAMP_HIGHLIGHT_MARKS, record_wecamp.c). When it quits, a
  separate process (agent.ps1 -Highlights <job>-<start>, idle priority: never in the way of a live) cuts
  every goal from $HighlightBefore s before it to the kickoff after it, joins them in one vertical
  video (1080x1920, for TikTok / Instagram) and sends it to the site, which keeps it for 48 h on
  the match's card. See Build-Highlights.

  "ISOs de mercado" (2026-12-31): the ISOs an organizer sends to the site for a "Temporada" are kept on
  this PC, in mercado\ (never opened by RetroArch). The site lists what to store or delete in the poll
  answer; a separate process (agent.ps1 -Market) does it, in parts of a few MB. See Sync-Market.

  When the site says so (nothing to broadcast for a while - each broadcaster's setting in
  /admin/transmissoes), it shuts this PC down; the site wakes it by Wake on LAN for the next
  match. Never with something going on here - see Get-Busy.

  Usage:
    agent.ps1               run (the scheduled task does this)
    agent.ps1 -Authorize    once, in a desktop session with a browser logged in
                            to the channel's Google account: YouTube consent
    agent.ps1 -Check        config, YouTube token/stream and the site, then exit
    agent.ps1 -Highlights <job>-<start> the job's "melhores momentos" (the agent runs it when RetroArch quits)
    agent.ps1 -Market       stores / deletes the ISOs in run\mercado.json (the agent runs it when the site asks)
#>
param([switch]$Authorize, [switch]$Check, [switch]$Once, [string]$Highlights = '', [switch]$Market)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

$AgentVersion = 'agent-2026.12.31-2'
$AgentDir = $PSScriptRoot
$Root = Split-Path $AgentDir -Parent
$StateDir = Join-Path $AgentDir 'state'
$RunDir = Join-Path $Root 'run'
$LogDir = Join-Path $Root 'logs'
foreach ($d in $StateDir, $RunDir, $LogDir) { if (-not (Test-Path $d)) { New-Item -ItemType Directory -Force $d | Out-Null } }
$LogFile = Join-Path $LogDir 'agent.log'

function Write-Log([string]$msg) {
    $line = '{0} {1}' -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'), $msg
    try {
        if ((Test-Path $LogFile) -and (Get-Item $LogFile).Length -gt 5MB) { Move-Item -Force $LogFile ($LogFile + '.1') }
        Add-Content -Path $LogFile -Value $line -Encoding UTF8
    } catch { }
    Write-Host $line
}

# --- config -----------------------------------------------------------------------
$ConfigPath = Join-Path $AgentDir 'config.json'
if (-not (Test-Path $ConfigPath)) { throw "Falta $ConfigPath (copie config.example.json e preencha o token)." }
$Config = Get-Content $ConfigPath -Raw -Encoding UTF8 | ConvertFrom-Json
function Get-Cfg([string]$name, $default) { if ($null -ne $Config.$name -and "$($Config.$name)" -ne '') { return $Config.$name } return $default }
$Server = ([string](Get-Cfg 'server' 'https://we2002.wgs.dev.br')).TrimEnd('/')
$GamesDir = [string](Get-Cfg 'games_dir' (Join-Path $Root 'games'))
$Slots = [int](Get-Cfg 'slots' 1)
$MinFreeGB = [double](Get-Cfg 'min_free_gb' 5)
$SyncAll = [bool](Get-Cfg 'sync_all' $true)
$MaxJobHours = [double](Get-Cfg 'max_job_hours' 3)
$ClientSecretPath = [string](Get-Cfg 'client_secret' '')
$MediaDir = [string](Get-Cfg 'media_dir' (Join-Path $Root 'midia'))
$IntroMaxMinutes = [double](Get-Cfg 'intro_max_minutes' 30)   # an orphan "Aguarde" (agent killed) stops by itself
$EndDelaySeconds = [int](Get-Cfg 'end_delay_seconds' 15)      # after the end video, before ending the live
# The live's picture size, for the game (start-broadcast.cmd gets it as WECAMP_STREAM_SIZE) and for
# the 'aguarde'/'fim' videos, which go out on the same YouTube stream: one size for all. 960x720 =
# 3x the 320x240 game, the 4:3 720p (YouTube then offers 720p); '640x480' for the old 480p.
$StreamSize = [string](Get-Cfg 'stream_size' '960x720')
$FfmpegExe = [string](Get-Cfg 'ffmpeg' '')
if (-not $FfmpegExe) {
    $found = Get-Command ffmpeg.exe -ErrorAction SilentlyContinue
    $FfmpegExe = if ($found) { $found.Source } else {
        'C:\Program Files\WinGet\Packages\Gyan.FFmpeg.Shared_Microsoft.Winget.Source_8wekyb3d8bbwe\ffmpeg-9.0.2-full_build-shared\bin\ffmpeg.exe' }
}
$FfprobeExe = Join-Path (Split-Path $FfmpegExe -Parent) 'ffprobe.exe'
$GameFfmpeg = Join-Path $Root 'ffmpeg-jogo.cmd'
# Automatic update (Walter, 2026-12-15): the light package's manifest. Since 2026-12-29 on
# the WE Camp server: archive.org takes hours to confirm a file, so the server sends it there later.
$AutoUpdate = [bool](Get-Cfg 'auto_update' $true)
$UpdateUrl = [string](Get-Cfg 'update_url' "$Server/updates/broadcaster/broadcaster-light.json")
$UpdateArchive = 'https://archive.org/download/one-two-iso/broadcaster/'
$UpdateMinutes = [double](Get-Cfg 'update_minutes' 30)
$JenkinsHome = [string](Get-Cfg 'jenkins_home' 'C:\Jenkins\home')
# "Melhores momentos" (Walter, 2026-12-21): each goal from $HighlightBefore s before it to the
# kickoff after it (+ $HighlightAfter s); without a kickoff seen, $HighlightMax s after the goal.
$HighlightsOn = [bool](Get-Cfg 'highlights' $true)
$HighlightBefore = [double](Get-Cfg 'highlight_before' 20)
$HighlightAfter = [double](Get-Cfg 'highlight_after' 2)
$HighlightMax = [double](Get-Cfg 'highlight_max' 60)
$HighlightIntro = [double](Get-Cfg 'highlight_intro' 2.5)    # the cover (logo, teams, final score): s on screen, 0 = none
$HighlightPkMax = [double](Get-Cfg 'highlight_pk_max' 300)   # the penalty shootout's cut: its last N s at most
$HighlightSeek = 5.0   # s read before each cut: at least one keyframe (every 2 s) before its start
$HighlightTries = 3   # a failed cut / upload is tried again (10 min later) this many times in all
# The ISOs of the site's "Temporadas", kept here for it (Sync-Market).
$MarketDir = [string](Get-Cfg 'market_dir' (Join-Path $Root 'mercado'))
if (-not $ClientSecretPath) {
    # The newest one, if a new OAuth client was created later.
    $found = Get-ChildItem (Join-Path $Root 'assets') -Filter 'client_secret_*.json' -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if ($found) { $ClientSecretPath = $found.FullName }
}
if (-not (Test-Path $GamesDir)) { New-Item -ItemType Directory -Force $GamesDir | Out-Null }

# --- HTTP (UTF-8 both ways; PowerShell 5.1's Invoke-RestMethod guesses the charset) --
function Invoke-Http([string]$method, [string]$url, $body = $null, [hashtable]$headers = @{}, [string]$contentType = 'application/json') {
    $req = [Net.HttpWebRequest]::Create($url)
    $req.Method = $method
    $req.KeepAlive = $false   # the server closes idle connections: a reused one failed a poll
    $req.Timeout = 60000
    $req.ReadWriteTimeout = 60000
    $req.UserAgent = "WECampBroadcaster/$AgentVersion"
    foreach ($k in $headers.Keys) { $req.Headers[$k] = $headers[$k] }
    if ($body -is [byte[]]) {
        $bytes = $body   # a file (the thumbnail): as is
        $req.ContentType = $contentType
        $req.ContentLength = $bytes.Length
        $s = $req.GetRequestStream(); $s.Write($bytes, 0, $bytes.Length); $s.Close()
    } elseif ($null -ne $body) {
        $text = if ($body -is [string]) { $body } else { $body | ConvertTo-Json -Depth 10 -Compress }
        $bytes = [Text.Encoding]::UTF8.GetBytes($text)
        $req.ContentType = "$contentType; charset=utf-8"
        $req.ContentLength = $bytes.Length
        $s = $req.GetRequestStream(); $s.Write($bytes, 0, $bytes.Length); $s.Close()
    } elseif ($method -ne 'GET') { $req.ContentLength = 0 }
    try {
        $resp = $req.GetResponse()
    } catch [Net.WebException] {
        $r = $_.Exception.Response
        if ($null -eq $r) { throw }
        $msg = (New-Object IO.StreamReader($r.GetResponseStream(), [Text.Encoding]::UTF8)).ReadToEnd()
        throw ("HTTP {0} em {1}: {2}" -f [int]$r.StatusCode, ($url -replace '\?.*', ''), $msg.Substring(0, [Math]::Min(400, $msg.Length)))
    }
    $text = (New-Object IO.StreamReader($resp.GetResponseStream(), [Text.Encoding]::UTF8)).ReadToEnd()
    $resp.Close()
    if ($text.Trim()) { return $text | ConvertFrom-Json }
    return $null
}

function Invoke-Site([string]$method, [string]$path, $body = $null) {
    return Invoke-Http $method ($Server + $path) $body @{ 'Authorization' = 'Bearer ' + $Config.token }
}

function ConvertTo-Form([hashtable]$values) {
    return (($values.Keys | ForEach-Object { [Uri]::EscapeDataString($_) + '=' + [Uri]::EscapeDataString([string]$values[$_]) }) -join '&')
}

# --- YouTube (OAuth "installed app" + Data API v3) ---------------------------------
$TokenPath = Join-Path $StateDir 'youtube-token.json'
$StreamPath = Join-Path $StateDir 'youtube-stream.json'
$YT = 'https://www.googleapis.com/youtube/v3'

function Get-Client {
    if (-not $ClientSecretPath -or -not (Test-Path $ClientSecretPath)) { throw 'Credencial do Google nao encontrada (assets\client_secret_*.json).' }
    $j = Get-Content $ClientSecretPath -Raw | ConvertFrom-Json
    if ($j.installed) { return $j.installed } else { return $j.web }
}

function Save-Json($obj, [string]$path) { $obj | ConvertTo-Json -Depth 10 | Set-Content -Path $path -Encoding UTF8 }

function Get-AccessToken {
    if (-not (Test-Path $TokenPath)) { throw 'YouTube nao autorizado - rode autorizar-youtube.cmd numa sessao com navegador.' }
    $t = Get-Content $TokenPath -Raw | ConvertFrom-Json
    $now = [DateTimeOffset]::UtcNow.ToUnixTimeSeconds()
    if ($t.access_token -and [int64]$t.expires_at -gt ($now + 120)) { return $t.access_token }
    $c = Get-Client
    $r = Invoke-Http 'POST' $c.token_uri (ConvertTo-Form @{ client_id = $c.client_id; client_secret = $c.client_secret;
            refresh_token = $t.refresh_token; grant_type = 'refresh_token' }) @{} 'application/x-www-form-urlencoded'
    $t | Add-Member -Force NoteProperty access_token $r.access_token
    $t | Add-Member -Force NoteProperty expires_at ($now + [int64]$r.expires_in)
    Save-Json $t $TokenPath
    return $t.access_token
}

function Invoke-YouTube([string]$method, [string]$path, $body = $null) {
    return Invoke-Http $method ($YT + $path) $body @{ 'Authorization' = 'Bearer ' + (Get-AccessToken) }
}

function Start-Authorization {
    $c = Get-Client
    $rng = [Security.Cryptography.RandomNumberGenerator]::Create()
    $buf = New-Object byte[] 48; $rng.GetBytes($buf)
    $verifier = [Convert]::ToBase64String($buf).TrimEnd('=').Replace('+', '-').Replace('/', '_')
    $sha = [Security.Cryptography.SHA256]::Create().ComputeHash([Text.Encoding]::ASCII.GetBytes($verifier))
    $challenge = [Convert]::ToBase64String($sha).TrimEnd('=').Replace('+', '-').Replace('/', '_')
    # The browser opens http://localhost:<port>: listen on 127.0.0.1 and on ::1 (same port).
    $v4 = New-Object Net.Sockets.TcpListener([Net.IPAddress]::Loopback, 0)
    $v4.Start()
    $port = $v4.LocalEndpoint.Port
    $listeners = @($v4)
    try { $v6 = New-Object Net.Sockets.TcpListener([Net.IPAddress]::IPv6Loopback, $port); $v6.Start(); $listeners += $v6 } catch { }
    $redirect = "http://localhost:$port"
    $url = 'https://accounts.google.com/o/oauth2/v2/auth?' + (ConvertTo-Form @{ client_id = $c.client_id; redirect_uri = $redirect;
            response_type = 'code'; scope = 'https://www.googleapis.com/auth/youtube'; access_type = 'offline'; prompt = 'consent';
            code_challenge = $challenge; code_challenge_method = 'S256' })
    Write-Host "Abrindo o navegador para autorizar o canal do YouTube (porta $port)..."
    Write-Host "Se nao abrir, cole este endereco no navegador DESTA maquina:`n$url`n"
    Start-Process $url
    $deadline = (Get-Date).AddMinutes(5); $code = $null
    while (-not $code -and (Get-Date) -lt $deadline) {
        foreach ($l in $listeners) {
            if (-not $l.Pending()) { continue }
            $client = $l.AcceptTcpClient(); $stream = $client.GetStream()
            $reader = New-Object IO.StreamReader($stream); $first = $reader.ReadLine()
            $ok = $first -match 'code=([^&\s]+)'
            if ($ok) { $code = [Uri]::UnescapeDataString($Matches[1]) }
            $msg = if ($ok) { 'Pronto! O broadcaster do WE Camp foi autorizado. Pode fechar esta aba.' } else { 'Autorizacao recusada ou com erro: ' + $first }
            $html = [Text.Encoding]::UTF8.GetBytes("<html><body style='font-family:sans-serif'><h2>$msg</h2></body></html>")
            $head = [Text.Encoding]::ASCII.GetBytes("HTTP/1.1 200 OK`r`nContent-Type: text/html; charset=utf-8`r`nContent-Length: $($html.Length)`r`nConnection: close`r`n`r`n")
            $stream.Write($head, 0, $head.Length); $stream.Write($html, 0, $html.Length); $stream.Flush(); $client.Close()
        }
        Start-Sleep -Milliseconds 200
    }
    $listeners | ForEach-Object { $_.Stop() }
    if (-not $code) { throw 'Nao recebi a autorizacao em 5 minutos.' }
    $r = Invoke-Http 'POST' $c.token_uri (ConvertTo-Form @{ code = $code; client_id = $c.client_id; client_secret = $c.client_secret;
            redirect_uri = $redirect; grant_type = 'authorization_code'; code_verifier = $verifier }) @{} 'application/x-www-form-urlencoded'
    if (-not $r.refresh_token) { throw 'O Google nao devolveu o refresh_token.' }
    Save-Json ([pscustomobject]@{ refresh_token = $r.refresh_token; access_token = $r.access_token;
            expires_at = [DateTimeOffset]::UtcNow.ToUnixTimeSeconds() + [int64]$r.expires_in }) $TokenPath
    $ch = Invoke-YouTube 'GET' '/channels?part=snippet&mine=true'
    Write-Host ("Autorizado para o canal: {0}" -f $ch.items[0].snippet.title)
}

$StreamsPath = Join-Path $StateDir 'youtube-streams.json'
$script:StreamChecked = @{}

function Get-FreeStream {
    # One reusable YouTube stream per simultaneous live (a stream feeds one live at
    # a time): the first one not used by a running job, or a new one. Their keys
    # never leave this machine.
    $busy = @($script:Jobs.Values | Where-Object { $_.state -in @('preparing', 'running', 'closing') -and $_.stream_id } |
            ForEach-Object { $_.stream_id })
    $saved = $null
    if (Test-Path $StreamsPath) { $saved = Get-Content $StreamsPath -Raw | ConvertFrom-Json }
    elseif (Test-Path $StreamPath) { $saved = Get-Content $StreamPath -Raw | ConvertFrom-Json }  # old single-stream file
    $keep = @(); $free = $null
    foreach ($s in $saved) {
        if (-not $s.id) { continue }
        if (-not $script:StreamChecked[$s.id]) {
            $found = Invoke-YouTube 'GET' "/liveStreams?part=id&id=$($s.id)"
            if ($found.items.Count -eq 0) { Write-Log "Stream do YouTube $($s.id) sumiu."; continue }
            $script:StreamChecked[$s.id] = $true
        }
        $keep += $s
        if (-not $free -and $busy -notcontains $s.id) { $free = $s }
    }
    if (-not $free) {
        $n = $keep.Count + 1
        $r = Invoke-YouTube 'POST' '/liveStreams?part=snippet,cdn,contentDetails' @{
            snippet = @{ title = "WE Camp broadcaster ($($Config.name)) $n" }
            cdn = @{ ingestionType = 'rtmp'; resolution = 'variable'; frameRate = 'variable' }
            contentDetails = @{ isReusable = $true } }
        $free = [pscustomobject]@{ id = $r.id; key = $r.cdn.ingestionInfo.streamName; address = $r.cdn.ingestionInfo.ingestionAddress }
        $script:StreamChecked[$free.id] = $true
        $keep += $free
        Write-Log "Stream do YouTube criado: $($free.id) ($n)"
    }
    ConvertTo-Json -InputObject @($keep) -Depth 5 | Set-Content -Path $StreamsPath -Encoding UTF8
    return $free
}

function Remove-StaleBroadcasts([string]$streamId) {
    # A live left "ready" on this stream takes the next data sent to it (YouTube auto-starts the
    # oldest live bound to a stream), and the new one never starts - then each following live on
    # the stream gets the previous one's match. It happens when a bind fails on our side but goes
    # through on YouTube's (an HTTP 503). Lives of this machine's running jobs are kept.
    $mine = @($script:Jobs.Values | ForEach-Object { $_.youtube_id } | Where-Object { $_ })
    try {
        $r = Invoke-YouTube 'GET' '/liveBroadcasts?part=id,status,contentDetails&broadcastStatus=upcoming&broadcastType=all&maxResults=50'
        foreach ($b in @($r.items)) {
            if ($b.contentDetails.boundStreamId -ne $streamId -or $mine -contains $b.id) { continue }
            if ($b.status.lifeCycleStatus -notin 'created', 'ready') { continue }
            Invoke-YouTube 'DELETE' "/liveBroadcasts?id=$($b.id)" | Out-Null
            Write-Log "Live $($b.id) esquecida no stream $streamId apagada do YouTube."
        }
    } catch { Write-Log "Aviso: nao consegui conferir as lives prontas do stream ${streamId}: $($_.Exception.Message)" }
}

function New-Broadcast($job) {
    $stream = Get-FreeStream
    Remove-StaleBroadcasts $stream.id
    $b = Invoke-YouTube 'POST' '/liveBroadcasts?part=snippet,status,contentDetails' @{
        snippet = @{ title = $job.title; description = $job.description; scheduledStartTime = [DateTime]::UtcNow.ToString('yyyy-MM-ddTHH:mm:ssZ') }
        status = @{ privacyStatus = $job.privacy; selfDeclaredMadeForKids = $false }
        contentDetails = @{ enableAutoStart = $true; enableAutoStop = $true; enableDvr = $true; recordFromStart = $true
            latencyPreference = 'normal'; monitorStream = @{ enableMonitorStream = $false } } }
    # The bind: an HTTP 5xx is tried again (binding twice is harmless); failing for good, the new
    # live is deleted - left behind, it would take the stream's next data (Remove-StaleBroadcasts).
    for ($try = 1; ; $try++) {
        try { Invoke-YouTube 'POST' "/liveBroadcasts/bind?part=id&id=$($b.id)&streamId=$($stream.id)" | Out-Null; break }
        catch {
            $why = $_.Exception.Message
            if ($try -lt 3 -and $why -match 'HTTP 5\d\d') { Write-Log "Aviso: ligar a live $($b.id) ao stream falhou ($try): tentando de novo."; Start-Sleep -Seconds (3 * $try); continue }
            try { Invoke-YouTube 'DELETE' "/liveBroadcasts?id=$($b.id)" | Out-Null; Write-Log "Live $($b.id) apagada: nao consegui liga-la ao stream." }
            catch { Write-Log "Aviso: nao consegui apagar a live $($b.id): $($_.Exception.Message)" }
            throw $why
        }
    }
    return [pscustomobject]@{ id = $b.id; url = "https://www.youtube.com/watch?v=$($b.id)"; stream_id = $stream.id
        rtmp = ($stream.address.TrimEnd('/') + '/' + $stream.key) }
}

function Set-Thumbnail([string]$id) {
    # The live's thumbnail (shown before it starts, in the channel's list and in shared links).
    # Needs a channel allowed to use custom thumbnails; otherwise just a warning.
    $img = @('miniatura.jpg', 'miniatura.png') | ForEach-Object { Join-Path $MediaDir $_ } |
        Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
    if (-not $img) { return }
    $type = if ($img -like '*.png') { 'image/png' } else { 'image/jpeg' }
    try {
        Invoke-Http 'POST' "https://www.googleapis.com/upload/youtube/v3/thumbnails/set?videoId=$id" ([IO.File]::ReadAllBytes($img)) `
            @{ 'Authorization' = 'Bearer ' + (Get-AccessToken) } $type | Out-Null
    } catch { Write-Log "Aviso: miniatura nao enviada para a live ${id}: $($_.Exception.Message)" }
}

function Complete-Broadcast([string]$id, [bool]$started) {
    if (-not $id) { return }
    try {
        $b = Invoke-YouTube 'GET' "/liveBroadcasts?part=status&id=$id"
        if ($b.items.Count -eq 0) { return }
        $life = $b.items[0].status.lifeCycleStatus
        if ($life -in 'live', 'liveStarting', 'testing') {
            Invoke-YouTube 'POST' "/liveBroadcasts/transition?broadcastStatus=complete&part=status&id=$id" | Out-Null
            Write-Log "Live $id encerrada no YouTube."
        } elseif (-not $started -and $life -in 'created', 'ready') {
            Invoke-YouTube 'DELETE' "/liveBroadcasts?id=$id" | Out-Null  # nunca transmitiu: nao fica uma live vazia no canal
            Write-Log "Live $id (sem transmissao) apagada do YouTube."
        }
    } catch { Write-Log "Aviso: nao consegui encerrar a live ${id}: $($_.Exception.Message)" }
}

# --- videos around the game: "aguarde" before it, "fim" / "interrompida" after it ---
# midia\<name>.mp4 (any size/format) is re-encoded once into midia\cache\<name>.flv the
# way record_wecamp sends the game ($StreamSize, 30 fps, H.264 with a 2 s GOP, AAC 44.1 kHz
# stereo), so it goes out with -c copy and YouTube sees one consistent stream. The end
# videos get $ClipHold s of their last frame, so ending the live doesn't cut them.
$ClipSize = $StreamSize; $ClipFps = 30; $ClipVBitrate = '2500k'; $ClipBufsize = '5000k'; $ClipABitrate = '128k'
$ClipRate = 44100; $ClipHold = 5

function Get-Clip([string]$name) {
    $src = Join-Path $MediaDir "$name.mp4"
    if (-not (Test-Path -LiteralPath $src)) { return $null }
    $cacheDir = Join-Path $MediaDir 'cache'
    if (-not (Test-Path $cacheDir)) { New-Item -ItemType Directory -Force $cacheDir | Out-Null }
    $out = Join-Path $cacheDir "$name.flv"
    $stampPath = Join-Path $cacheDir "$name.src"
    $f = Get-Item -LiteralPath $src
    # A replaced video (even with an older date) or another live size/bitrate is redone.
    $stamp = '{0}|{1}|{2}|{3}' -f $f.Length, $f.LastWriteTimeUtc.Ticks, $ClipSize, $ClipVBitrate
    if ((Test-Path -LiteralPath $out) -and (Test-Path -LiteralPath $stampPath) -and
            ((Get-Content -LiteralPath $stampPath -Raw).Trim() -eq $stamp)) { return $out }
    $w, $h = $ClipSize -split 'x'
    $vf = "scale=${w}:${h}:force_original_aspect_ratio=decrease,pad=${w}:${h}:(ow-iw)/2:(oh-ih)/2,setsar=1,fps=$ClipFps,format=yuv420p"
    $af = "aresample=$ClipRate"
    if ($name -ne 'aguarde') { $vf += ",tpad=stop_mode=clone:stop_duration=$ClipHold"; $af += ",apad=pad_dur=$ClipHold" }
    # 'Continue' here: under 'Stop', Windows PowerShell turns any stderr line of a native
    # command into an error, and the video would go out with silence instead of its sound.
    $ErrorActionPreference = 'Continue'
    $hasAudio = [bool](& $FfprobeExe -v error -select_streams a -show_entries stream=index -of csv=p=0 $src 2>$null)
    $ErrorActionPreference = 'Stop'
    $tmp = Join-Path $cacheDir "$name.tmp.flv"
    $a = @('-y', '-hide_banner', '-nostdin', '-loglevel', 'error', '-i', "`"$src`"")
    if ($hasAudio) { $a += @('-map', '0:v:0', '-map', '0:a:0') }
    else { $a += @('-f', 'lavfi', '-i', "anullsrc=r=${ClipRate}:cl=stereo", '-map', '0:v:0', '-map', '1:a:0', '-shortest') }
    $a += @('-vf', "`"$vf`"", '-af', "`"$af`"", '-c:v', 'libx264', '-preset', 'veryfast', '-b:v', $ClipVBitrate,
        '-maxrate', $ClipVBitrate, '-bufsize', $ClipBufsize, '-g', [string]($ClipFps * 2), '-keyint_min', [string]($ClipFps * 2),
        '-sc_threshold', '0', '-pix_fmt', 'yuv420p', '-c:a', 'aac', '-b:a', $ClipABitrate, '-ar', [string]$ClipRate, '-ac', '2',
        '-f', 'flv', "`"$tmp`"")
    $log = Join-Path $LogDir "video-$name.log"
    $p = Start-Process -FilePath $FfmpegExe -ArgumentList $a -PassThru -NoNewWindow -RedirectStandardError $log
    $null = $p.Handle
    if (-not $p.WaitForExit(180000)) { try { $p.Kill() } catch { }; throw "o preparo do video $name passou de 3 min" }
    if ($p.ExitCode -ne 0 -or -not (Test-Path -LiteralPath $tmp)) { throw "nao consegui preparar o video $name (ffmpeg $($p.ExitCode), veja $log)" }
    Move-Item -LiteralPath $tmp -Destination $out -Force
    Set-Content -LiteralPath $stampPath -Value $stamp -Encoding ASCII
    Write-Log "Video $name preparado para a live."
    return $out
}

function Start-Clip($job, [string]$name, [switch]$Loop) {
    # Sends a clip to the job's YouTube stream at its own pace (-re); returns the process.
    $clip = Get-Clip $name
    if (-not $clip) { Write-Log "Aviso: falta o video $name.mp4 em $MediaDir."; return $null }
    $a = @('-hide_banner', '-nostdin', '-loglevel', 'warning', '-re')
    if ($Loop) { $a += @('-stream_loop', '-1') }
    $a += @('-i', "`"$clip`"", '-c', 'copy')
    if ($Loop) { $a += @('-t', [string][int]($IntroMaxMinutes * 60)) }
    $a += @('-f', 'flv', '-flvflags', 'no_duration_filesize', "`"$($job.rtmp)`"")
    $log = Join-Path $LogDir "video-$name-job-$($job.id).log"
    $p = Start-Process -FilePath $FfmpegExe -ArgumentList $a -PassThru -NoNewWindow -RedirectStandardError $log
    $null = $p.Handle   # keeps the handle, or ExitCode stays empty
    return $p
}

function Stop-Intro($job) {
    # The "Aguarde" video: ffmpeg-jogo.cmd normally stopped it when the game went out
    # (and deleted the PID file); otherwise (RetroArch failed before that) it stops here.
    if ($job.intro -and -not $job.intro.HasExited) { try { $job.intro.Kill() } catch { } }
    Remove-Item -LiteralPath $job.intro_pidfile -Force -ErrorAction SilentlyContinue
}

# --- overlay over the game: the players' nicks ---------------------------------------
# The site sends the nicks in the room's order ("players": P1, P2... = the numbers over the players
# in the game). The agent makes the pieces (New-OverlayKit) and record_wecamp composes them over the
# game, centered at the top (WECAMP_STREAM_OVERLAY = the folder): the boxes follow the sides picked
# at the game's controller select (Walter, 2026-12-09) - before that, and in games without that
# table, P1/P3 left and P2/P4 right; a player on no side is left out. One player a side: the one-bar
# model (midia\base2.png = Walter's youtubeP1P2.png without the "P1"/"P2"); two: base4.png (two bars
# centered on the shield). midia\gerar_modelos.py makes base2/base4/rotulo-1..4 from youtubeP1P2.png
# (the positions below are repeated there). More than 4 players, no nicks (older site) or a piece
# missing: no overlay.
Add-Type -AssemblyName System.Drawing

function New-OverlayKit {
    # The two bars (base2.png, base4.png) and each player's tag - the number (rotulo-N.png) and the nick in
    # its box - for every box: pN-R-S.png, R = u (one bar) / a / b (top / bottom bar), S = e (left) / d
    # (right). All at the final size (420 px wide in 960x720), each tag already in its place.
    param([Parameter(Mandatory)][string[]]$Nicks, [Parameter(Mandatory)][string]$Modelos,
          [Parameter(Mandatory)][string]$Pasta, [int]$LarguraVideo = 960,
          [double]$Proporcao = 0.4375,          # overlay width / video width (420 px in 960)
          [string]$Fonte = 'Segoe UI Semibold', [double]$AlturaTexto = 0.50)
    $vis = @(0, 33, 2172, 636)                          # x, y, width, height shown (the same for both models)
    $barras = [ordered]@{ u = 247; a = 116; b = 334 }   # where each bar starts (base2: u; base4: a, b)
    $caixa = @{ e = @(179, 833); d = @(1341, 1993) }    # each side's light box; y = bar + 47 .. bar + 174
    $rotuloX = @{ e = 108; d = 2063 }                   # the number's center; y = bar + 109
    foreach ($f in @('base2.png', 'base4.png') + @(1..[Math]::Min(4, $Nicks.Count) | ForEach-Object { "rotulo-$_.png" })) {
        if (-not (Test-Path -LiteralPath (Join-Path $Modelos $f))) { throw "falta $f em $Modelos" }
    }
    if (Test-Path -LiteralPath $Pasta) { Remove-Item -LiteralPath $Pasta -Recurse -Force }
    New-Item -ItemType Directory -Force $Pasta | Out-Null
    $larg = [int][Math]::Round($LarguraVideo * $Proporcao)
    $alt = [int][Math]::Round($vis[3] * $larg / $vis[2])
    $att = [Drawing.Imaging.ImageAttributes]::new()
    $att.SetWrapMode([Drawing.Drawing2D.WrapMode]::TileFlipXY)
    $fmt = [Drawing.StringFormat]::new([Drawing.StringFormatFlags]::NoWrap)
    $fmt.Alignment = [Drawing.StringAlignment]::Center
    $fmt.LineAlignment = [Drawing.StringAlignment]::Center
    $fmt.Trimming = [Drawing.StringTrimming]::EllipsisCharacter
    $cor = [Drawing.SolidBrush]::new([Drawing.Color]::FromArgb(255, 22, 32, 46))
    # crop what shows and scale down to the final size - the same for the bars and every tag, so they line up
    $salvar = {
        param($img, [string]$nome)
        $out = [Drawing.Bitmap]::new($larg, $alt, [Drawing.Imaging.PixelFormat]::Format32bppArgb)
        $g = [Drawing.Graphics]::FromImage($out)
        try {
            $g.InterpolationMode = [Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
            $g.PixelOffsetMode = [Drawing.Drawing2D.PixelOffsetMode]::HighQuality
            $g.CompositingQuality = [Drawing.Drawing2D.CompositingQuality]::HighQuality
            $g.DrawImage($img, [Drawing.Rectangle]::new(0, 0, $larg, $alt), $vis[0], $vis[1], $vis[2], $vis[3],
                [Drawing.GraphicsUnit]::Pixel, $att)
            $out.Save((Join-Path $Pasta $nome), [Drawing.Imaging.ImageFormat]::Png)
        } finally { $g.Dispose(); $out.Dispose() }
    }
    $base2 = [Drawing.Bitmap]::new((Join-Path $Modelos 'base2.png'))
    $base4 = [Drawing.Bitmap]::new((Join-Path $Modelos 'base4.png'))
    try {
        & $salvar $base2 'base2.png'
        & $salvar $base4 'base4.png'
        for ($i = 0; $i -lt [Math]::Min(4, $Nicks.Count); $i++) {
            $nick = ("$($Nicks[$i])" -replace '\s+', ' ').Trim()
            $rot = [Drawing.Bitmap]::new((Join-Path $Modelos "rotulo-$($i + 1).png"))
            try {
                foreach ($r in $barras.Keys) {
                    $fonteBase = if ($r -eq 'u') { $base2 } else { $base4 }
                    $y = $barras[$r]
                    foreach ($s in 'e', 'd') {
                        $c = $caixa[$s]; $w = $c[1] - $c[0]; $h = 127
                        $tag = [Drawing.Bitmap]::new($base2.Width, $base2.Height, [Drawing.Imaging.PixelFormat]::Format32bppPArgb)
                        $g = [Drawing.Graphics]::FromImage($tag)
                        try {
                            $g.TextRenderingHint = [Drawing.Text.TextRenderingHint]::AntiAliasGridFit
                            $g.SmoothingMode = [Drawing.Drawing2D.SmoothingMode]::HighQuality
                            # the box as its bar has it (opaque: the nick is drawn on the real colors)
                            $area = [Drawing.Rectangle]::new($c[0] - 4, $y + 43, $w + 8, $h + 9)
                            $g.DrawImage($fonteBase, $area, $area, [Drawing.GraphicsUnit]::Pixel)
                            if ($nick) {
                                # capitals = $AlturaTexto of the box; a long nick shrinks (down to 60%), then ends in "..."
                                $folga = 28; $px = $h * $AlturaTexto / 0.70; $f = $null
                                for ($tam = $px; $tam -ge $px * 0.6; $tam -= 2) {
                                    if ($f) { $f.Dispose() }
                                    $f = [Drawing.Font]::new($Fonte, [single]$tam, [Drawing.FontStyle]::Regular, [Drawing.GraphicsUnit]::Pixel)
                                    if ($g.MeasureString($nick, $f, [Drawing.PointF]::new(0, 0), $fmt).Width -le $w - 2 * $folga) { break }
                                }
                                $g.DrawString($nick, $f, $cor, [Drawing.RectangleF]::new($c[0] + $folga, $y + 49, $w - 2 * $folga, $h), $fmt)
                                $f.Dispose()
                            }
                            # the number, on the bar's navy blue
                            $g.DrawImage($rot, [int]($rotuloX[$s] - $rot.Width / 2), [int]($y + 109 - $rot.Height / 2), $rot.Width, $rot.Height)
                        } finally { $g.Dispose() }
                        try { & $salvar $tag "p$($i + 1)-$r-$s.png" } finally { $tag.Dispose() }
                    }
                }
            } finally { $rot.Dispose() }
        }
    } finally { $base2.Dispose(); $base4.Dispose(); $att.Dispose(); $fmt.Dispose(); $cor.Dispose() }
    return $Pasta
}

function New-JobOverlay($job) {
    # '' = no overlay (the stream goes on without it).
    $nicks = @($job.info.players | ForEach-Object { ("$_" -replace '\s+', ' ').Trim() } | Where-Object { $_ })
    if ($nicks.Count -lt 1 -or $nicks.Count -gt 4) { return '' }
    $out = Join-Path $RunDir "job-$($job.id)-overlay"
    try {
        $width = 960
        if ($StreamSize -match '^(\d+)x\d+$') { $width = [int]$Matches[1] }
        New-OverlayKit -Nicks $nicks -Modelos $MediaDir -Pasta $out -LarguraVideo $width | Out-Null
        return $out
    } catch {
        Write-Log "Aviso: trabalho $($job.id) sem o overlay dos nicks: $($_.Exception.Message)"
        return ''
    }
}

# --- "melhores momentos": the goals of the match in one vertical video -------------------
# RetroArch (record_wecamp.c) writes, besides the live, a local copy of what goes out - one MPEG-TS
# per ffmpeg run, run\job-<key>-gravacao-<run>.ts - and a line per goal event in run\job-<key>-gols.txt
# (key = <job id>-<start time>: a Reconectar brings the same job id back while the first part is still cut):
#   gol <run> <t> <LOCAL> <VISITA> <phase> | reinicio <run> <t> | fim <run> <t>
# t = seconds into that run's .ts. When RetroArch quits, agent.ps1 -Highlights <key> (a process of its
# own, so the agent keeps polling, at idle priority, so a live never waits for it) cuts each goal from
# $HighlightBefore s before it to its kickoff + $HighlightAfter s (goals closer than that become one
# cut), puts each cut on a 1080x1920 canvas - the game in the middle over a blurred copy of itself,
# the match and the score above, "GOL!" below (System.Drawing PNGs, so any nick shows right) -,
# joins them and sends the MP4 to the site (POST /api/broadcaster/destaques/<id>). The local files
# go away when it's done; an agent that starts with some left (it died, the PC went off) runs it again.
$InvCulture = [Globalization.CultureInfo]::InvariantCulture
function Format-Sec([double]$s) { return $s.ToString('0.000', $InvCulture) }

function Get-HighlightPaths([string]$key) {
    # key = <job id>-<start time> (New-HighlightKey).
    return @{ key = $key; id = [int]($key -replace '-.*$', ''); record = Join-Path $RunDir "job-$key-gravacao"
              marks = Join-Path $RunDir "job-$key-gols.txt"; meta = Join-Path $RunDir "job-$key-destaques.json"
              pid = Join-Path $RunDir "job-$key-destaques.pid"; tries = Join-Path $RunDir "job-$key-destaques.tentativas"
              work = Join-Path $RunDir "job-$key-destaques"; log = Join-Path $LogDir "destaques-job-$key.log" }
}

function New-HighlightKey([int]$id) { return '{0}-{1}' -f $id, (Get-Date -Format 'yyyyMMddHHmmss') }

function Remove-HighlightFiles($hl) {
    Get-ChildItem -LiteralPath $RunDir -Filter ((Split-Path $hl.record -Leaf) + '-*.ts') -ErrorAction SilentlyContinue |
        Remove-Item -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $hl.marks, $hl.meta, $hl.pid, $hl.tries -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $hl.work -Recurse -Force -ErrorAction SilentlyContinue
}

function Get-HighlightProcess([string]$key) {
    # The cut, if it is running (the PID in its file, and a PowerShell).
    $pidFile = (Get-HighlightPaths $key).pid
    if (-not (Test-Path -LiteralPath $pidFile)) { return $null }
    $procId = [int]((Get-Content -LiteralPath $pidFile -Raw -ErrorAction SilentlyContinue) -replace '\D', '')
    if (-not $procId) { return $null }
    return Get-Process -Id $procId -ErrorAction SilentlyContinue | Where-Object { $_.ProcessName -eq 'powershell' }
}

function Test-HighlightsRunning([string]$key) { return [bool](Get-HighlightProcess $key) }

function Test-HighlightDisk {
    # A match is ~30 MB a minute (4000k): keep the ISOs' margin plus 3 GB.
    try { return (Get-FreeGB) -gt $MinFreeGB + 3 } catch { return $false }
}

function Start-Highlights([string]$key) {
    if (Test-HighlightsRunning $key) { return }
    $hl = Get-HighlightPaths $key
    try {
        $p = Start-Process -FilePath 'powershell.exe' -WindowStyle Hidden -PassThru -ArgumentList '-NoProfile',
            '-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`"", '-Highlights', $key
        Set-Content -LiteralPath $hl.pid -Value $p.Id -Encoding ASCII
        try { $p.PriorityClass = 'Idle' } catch { }
        Write-Log "Trabalho $($hl.id): melhores momentos sendo montados (processo $($p.Id), $key)."
    } catch { Write-Log "Aviso: trabalho $($hl.id) sem os melhores momentos: $($_.Exception.Message)" }
}

function Resume-Highlights {
    # Left by an agent that died, a PC that went off or a failed try (the upload: the site was
    # unreachable): run again, 10 min after the last try. The site keeps them 48 h - older ones go.
    # Not the one a running job is writing.
    $writing = @($script:Jobs.Values | Where-Object { $_.state -in @('preparing', 'running') } | ForEach-Object { $_.hl.key })
    foreach ($f in Get-ChildItem -LiteralPath $RunDir -Filter 'job-*-destaques.json' -ErrorAction SilentlyContinue) {
        if ($f.Name -notmatch '^job-(\d+-\d{14})-destaques\.json$') { continue }
        $key = $Matches[1]
        if ($writing -contains $key -or (Test-HighlightsRunning $key)) { continue }
        $hl = Get-HighlightPaths $key
        if (((Get-Date) - $f.LastWriteTime).TotalHours -gt 48) { Remove-HighlightFiles $hl; continue }
        $tries = Get-Item -LiteralPath $hl.tries -ErrorAction SilentlyContinue
        if ($tries -and ((Get-Date) - $tries.LastWriteTime).TotalMinutes -lt 10) { continue }
        Start-Highlights $key
    }
}

function Get-HighlightCuts([string]$marksPath, [hashtable]$durations) {
    # The marks -> the cuts: @{ run; start; end; goals = @(@{ t; score = @(L, V); side }) } in order;
    # the penalty shootout (a "penaltis" mark to the "fim" after it, its goals "pen" marks in between):
    # @{ run; start; end; pk = $true; score; pens0 = the shootout's score at the start (@() = unknown);
    # steps = @(@{ at = seconds into the cut; pens = @(L, V) }) }.
    $events = @()
    foreach ($line in Get-Content -LiteralPath $marksPath -ErrorAction SilentlyContinue) {
        $p = ($line.Trim() -split '\s+')
        if ($p.Count -lt 3 -or $p[0] -notin 'gol', 'reinicio', 'fim', 'penaltis', 'pen') { continue }
        $t = 0.0
        if (-not [double]::TryParse($p[2], [Globalization.NumberStyles]::Float, $InvCulture, [ref]$t)) { continue }
        $e = @{ kind = $p[0]; run = [int]$p[1]; t = $t }
        if ($p[0] -in 'gol', 'penaltis', 'pen' -and $p.Count -ge 5) { $e.score = @([int]$p[3], [int]$p[4]) }
        $events += $e
    }
    $cuts = @(); $last = @(0, 0)
    for ($i = 0; $i -lt $events.Count; $i++) {
        $g = $events[$i]
        if ($g.kind -eq 'penaltis') {
            # The whole shootout, one cut: to its end (or the run's), its last $HighlightPkMax s at most.
            $runLen = if ($durations.ContainsKey($g.run)) { $durations[$g.run] } else { $g.t + $HighlightPkMax }
            $kicks = @(); $j = $i + 1
            while ($j -lt $events.Count -and $events[$j].run -eq $g.run -and $events[$j].kind -eq 'pen') { $kicks += $events[$j]; $j++ }
            $next = if ($j -lt $events.Count) { $events[$j] } else { $null }
            $end = if ($next -and $next.run -eq $g.run) { [Math]::Min($next.t + $HighlightAfter, $runLen) } else { $runLen }
            $start = [Math]::Max([Math]::Max(0.0, $g.t - 1), $end - $HighlightPkMax)
            $pkScore = if ($g.score) { $g.score } else { $last }
            # The caption's shootout score, goal by goal (no "pen" marks: the engine doesn't say - none).
            $pens0 = if ($kicks.Count) { @(0, 0) } else { @() }
            $steps = @()
            foreach ($k in $kicks) {
                if (-not $k.score) { continue }
                if ($k.t -le $start) { $pens0 = $k.score } else { $steps += @{ at = $k.t - $start; pens = $k.score } }
            }
            if ($end - $start -ge 5) { $cuts += @{ run = $g.run; start = $start; end = $end; pk = $true; score = $pkScore; goals = @(); pens0 = $pens0; steps = $steps } }
            $i = $j - 1
            continue
        }
        if ($g.kind -ne 'gol') { continue }
        $runLen = if ($durations.ContainsKey($g.run)) { $durations[$g.run] } else { $g.t + $HighlightMax }
        $end = $g.t + $HighlightMax
        $next = if ($i + 1 -lt $events.Count) { $events[$i + 1] } else { $null }
        if ($next -and $next.run -eq $g.run) {
            if ($next.kind -eq 'gol') { $end = [Math]::Min($end, $next.t) }
            else { $end = [Math]::Min($end, $next.t + $HighlightAfter) }
        }
        $end = [Math]::Min($end, $runLen)
        $start = [Math]::Max(0.0, $g.t - $HighlightBefore)
        if ($end - $start -lt 1) { continue }
        $score = if ($g.score) { $g.score } else { $last }
        if ($score[0] -lt $last[0] -or $score[1] -lt $last[1]) { $last = @(0, 0) }   # a new match (Repeat)
        $side =if ($score[0] -gt $last[0]) { 0 } elseif ($score[1] -gt $last[1]) { 1 } else { -1 }
        $last = $score
        $goal = @{ t = $g.t; score = $score; side = $side }
        $prev = if ($cuts.Count) { $cuts[-1] } else { $null }
        if ($prev -and -not $prev.pk -and $prev.run -eq $g.run -and $start -le $prev.end) {
            # Two goals close together: one cut.
            $prev.end = [Math]::Max($prev.end, $end); $prev.goals += $goal
        } else { $cuts += @{ run = $g.run; start = $start; end = $end; goals = @($goal) } }
    }
    return , $cuts
}

function Get-CaptionChain([int]$i, $caps) {
    # The captions over cut $i ([c$i]): one, or one after another (each from its .from s on). Ends
    # with the label the fades go after: "[...]".
    $cur = "c$i"; $out = ''
    for ($j = 0; $j -lt $caps.Count; $j++) {
        $en = ''
        if ($caps.Count -gt 1) {
            $from = Format-Sec $caps[$j].from
            $en = if ($j + 1 -lt $caps.Count) { ":enable='gte(t,{0})*lt(t,{1})'" -f $from, (Format-Sec $caps[$j + 1].from) } else { ":enable='gte(t,$from)'" }
        }
        $out += "[$cur][$($caps[$j].idx):v]overlay=0:0$en[o${i}_$j];"
        $cur = "o${i}_$j"
    }
    return $out + "[$cur]"
}

function New-TextDrawer($g, $fmt, [int]$W) {
    # & $draw text font px color y h [min]: centered, shrunk (down to px*min) to fit, with a shadow.
    return {
        param([string]$text, [string]$font, [double]$px, [Drawing.Color]$color, [int]$y, [int]$h, [double]$min = 0.55)
        if (-not $text) { return }
        $f = $null
        for ($s = $px; $s -ge $px * $min; $s -= 2) {
            if ($f) { $f.Dispose() }
            $f = [Drawing.Font]::new($font, [single]$s, [Drawing.FontStyle]::Regular, [Drawing.GraphicsUnit]::Pixel)
            if ($g.MeasureString($text, $f, [Drawing.PointF]::new(0, 0), $fmt).Width -le $W - 120) { break }
        }
        $shadow = [Drawing.SolidBrush]::new([Drawing.Color]::FromArgb(160, 0, 0, 0))
        $brush = [Drawing.SolidBrush]::new($color)
        try {
            $g.DrawString($text, $f, $shadow, [Drawing.RectangleF]::new(63, $y + 4, $W - 120, $h), $fmt)
            $g.DrawString($text, $f, $brush, [Drawing.RectangleF]::new(60, $y, $W - 120, $h), $fmt)
        } finally { $f.Dispose(); $shadow.Dispose(); $brush.Dispose() }
    }.GetNewClosure()
}

function Get-SideNames($Meta) {
    # Each side: its team, or (unknown team) its players, or LOCAL / VISITA.
    $teams = @($Meta.teams); $nicks = @($Meta.players)
    $t0 = if ($teams.Count -ge 1 -and $teams[0]) { [string]$teams[0] } elseif ($nicks.Count -ge 1 -and $nicks[0]) { [string]$nicks[0] } else { 'LOCAL' }
    $t1 = if ($teams.Count -ge 2 -and $teams[1]) { [string]$teams[1] } elseif ($nicks.Count -ge 2 -and $nicks[1]) { [string]$nicks[1] } else { 'VISITA' }
    return @($t0, $t1)
}

function New-HighlightCaption {
    # 1080x1920, transparent: what goes over each cut. Above the game (y < 555): "MELHORES MOMENTOS",
    # the players, the context and the score; below it (y > 1365): "GOL!" (of the team), who scored
    # (or the own goal) and the assist, when the site knows them, and the site.
    # The penalty shootout (-Shootout): "PENALTIS" and, when the site knows it, the shootout's score.
    param([Parameter(Mandatory)][string]$Path, $Meta, [int[]]$Score, [int]$Side, [string]$Scorer = '', [string]$Assist = '',
        [switch]$Shootout, $Pens = $null)
    $W = 1080; $H = 1920
    $bmp = [Drawing.Bitmap]::new($W, $H, [Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [Drawing.Graphics]::FromImage($bmp)
    $fmt = [Drawing.StringFormat]::new([Drawing.StringFormatFlags]::NoWrap)
    $fmt.Alignment = [Drawing.StringAlignment]::Center; $fmt.LineAlignment = [Drawing.StringAlignment]::Center
    $fmt.Trimming = [Drawing.StringTrimming]::EllipsisCharacter
    $draw = New-TextDrawer $g $fmt $W
    try {
        $g.TextRenderingHint = [Drawing.Text.TextRenderingHint]::AntiAliasGridFit
        $g.SmoothingMode = [Drawing.Drawing2D.SmoothingMode]::HighQuality
        $gold = [Drawing.Color]::FromArgb(255, 245, 197, 24)
        $white = [Drawing.Color]::White
        $grey = [Drawing.Color]::FromArgb(255, 205, 212, 224)
        & $draw 'MELHORES MOMENTOS' 'Segoe UI Black' 46 $gold 60 70
        & $draw ([string]$Meta.title) 'Segoe UI Semibold' 64 $white 140 90
        & $draw ([string]$Meta.context) 'Segoe UI' 38 $grey 235 56
        $t0, $t1 = Get-SideNames $Meta
        $box = [Drawing.SolidBrush]::new([Drawing.Color]::FromArgb(190, 12, 20, 34))
        try { $g.FillRectangle($box, 40, 330, $W - 80, 170) } finally { $box.Dispose() }
        & $draw ('{0}  {1} x {2}  {3}' -f $t0.ToUpper(), $Score[0], $Score[1], $t1.ToUpper()) 'Segoe UI Black' 62 $white 345 140 0.4
        $who = if ($Side -eq 0) { $t0 } elseif ($Side -eq 1) { $t1 } else { '' }
        if ($Shootout) {
            $pk = 'P' + [char]0xCA + 'NALTIS'   # (this file is ASCII: PowerShell 5.1 reads it as ANSI)
            & $draw $pk 'Segoe UI Black' 150 $gold 1385 190
            $p = @($Pens)
            if ($p.Count -eq 2) { & $draw ('{0}  {1} x {2}  {3}' -f $t0.ToUpper(), $p[0], $p[1], $t1.ToUpper()) 'Segoe UI Black' 60 $white 1590 90 0.4 }
            & $draw ([string]$Meta.site) 'Segoe UI Semibold' 40 $grey 1780 70
        } elseif ($Scorer) {
            # GOL!, the team, the scorer and the assist: a little smaller, to fit.
            & $draw 'GOL!' 'Segoe UI Black' 140 $gold 1380 170
            if ($who) { & $draw $who.ToUpper() 'Segoe UI Black' 56 $white 1545 76 0.4 }
            & $draw $Scorer 'Segoe UI Semibold' 54 $gold 1625 74 0.45
            & $draw $Assist 'Segoe UI' 40 $grey 1700 60 0.5
            & $draw ([string]$Meta.site) 'Segoe UI Semibold' 36 $grey 1800 60
        } else {
            & $draw 'GOL!' 'Segoe UI Black' 170 $gold 1400 210
            if ($who) { & $draw $who.ToUpper() 'Segoe UI Black' 64 $white 1600 90 0.4 }
            & $draw ([string]$Meta.site) 'Segoe UI Semibold' 40 $grey 1780 70
        }
        $bmp.Save($Path, [Drawing.Imaging.ImageFormat]::Png)
    } finally { $g.Dispose(); $bmp.Dispose(); $fmt.Dispose() }
}

function Get-HighlightLogo {
    # The WE Camp logo for the cover (the site's, kept in midia\logo-wecamp.png); $null without it.
    $path = Join-Path $MediaDir 'logo-wecamp.png'
    if (-not (Test-Path -LiteralPath $path)) {
        try {
            New-Item -ItemType Directory -Force $MediaDir | Out-Null
            $wc = [Net.WebClient]::new()
            try { $wc.DownloadFile("$Server/static/images/logo/weCamp.png", "$path.part") } finally { $wc.Dispose() }
            Move-Item -LiteralPath "$path.part" -Destination $path -Force
        } catch {
            Remove-Item -LiteralPath "$path.part" -Force -ErrorAction SilentlyContinue
            Write-Log "Sem a logo do WE Camp para a abertura: $($_.Exception.Message)"
            return $null
        }
    }
    return $path
}

function New-HighlightCover {
    # 1080x1920, opaque: the video's first image (and the cover on Instagram): the WE Camp logo,
    # the players, the context, the teams and the final score - and the penalty shootout's, if any.
    param([Parameter(Mandatory)][string]$Path, $Meta, [int[]]$Score, $Pens = $null, [string]$Logo = '')
    $W = 1080; $H = 1920
    $bmp = [Drawing.Bitmap]::new($W, $H, [Drawing.Imaging.PixelFormat]::Format24bppRgb)
    $g = [Drawing.Graphics]::FromImage($bmp)
    $fmt = [Drawing.StringFormat]::new([Drawing.StringFormatFlags]::NoWrap)
    $fmt.Alignment = [Drawing.StringAlignment]::Center; $fmt.LineAlignment = [Drawing.StringAlignment]::Center
    $fmt.Trimming = [Drawing.StringTrimming]::EllipsisCharacter
    $draw = New-TextDrawer $g $fmt $W
    $img = $null
    try {
        $g.TextRenderingHint = [Drawing.Text.TextRenderingHint]::AntiAliasGridFit
        $g.SmoothingMode = [Drawing.Drawing2D.SmoothingMode]::HighQuality
        $g.InterpolationMode = [Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
        # The background: the logo's own (its corner), so the logo has no edge.
        $bg = [Drawing.Color]::FromArgb(255, 9, 14, 30)
        if ($Logo -and (Test-Path -LiteralPath $Logo)) {
            try { $img = [Drawing.Bitmap]::new($Logo); $bg = $img.GetPixel(4, 4) } catch { $img = $null }
        }
        $g.Clear($bg)
        if ($img) {
            # The shield (the middle of the 3:2 logo), 880 px wide.
            $sw = [Math]::Min($img.Width, [int]($img.Height * 1.125)); $sx = [int](($img.Width - $sw) / 2)
            $dh = [int](880 * $img.Height / $sw)
            $g.DrawImage($img, [Drawing.Rectangle]::new(100, 90, 880, $dh), [Drawing.Rectangle]::new($sx, 0, $sw, $img.Height), [Drawing.GraphicsUnit]::Pixel)
        } else {
            & $draw 'WE CAMP' 'Segoe UI Black' 150 ([Drawing.Color]::FromArgb(255, 24, 240, 140)) 350 220
        }
        $gold = [Drawing.Color]::FromArgb(255, 245, 197, 24)
        $white = [Drawing.Color]::White
        $grey = [Drawing.Color]::FromArgb(255, 205, 212, 224)
        & $draw 'MELHORES MOMENTOS' 'Segoe UI Black' 58 $gold 905 80
        & $draw ([string]$Meta.title) 'Segoe UI Semibold' 74 $white 990 100
        & $draw ([string]$Meta.context) 'Segoe UI' 40 $grey 1090 60
        $t0, $t1 = Get-SideNames $Meta
        $box = [Drawing.SolidBrush]::new([Drawing.Color]::FromArgb(255, 18, 30, 52))
        $line = [Drawing.Pen]::new([Drawing.Color]::FromArgb(255, 24, 240, 140), 4)
        # One team per line (long names stay big), the score between them.
        try { $g.FillRectangle($box, 40, 1170, $W - 80, 400); $g.DrawRectangle($line, 40, 1170, $W - 80, 400) }
        finally { $box.Dispose(); $line.Dispose() }
        & $draw 'PLACAR FINAL' 'Segoe UI Semibold' 36 $grey 1185 56
        & $draw $t0.ToUpper() 'Segoe UI Black' 64 $white 1245 86 0.5
        & $draw ('{0} x {1}' -f $Score[0], $Score[1]) 'Segoe UI Black' 120 $white 1325 150
        & $draw $t1.ToUpper() 'Segoe UI Black' 64 $white 1470 86 0.5
        $p = @($Pens)
        if ($p.Count -eq 2) {
            & $draw ('P' + [char]0xCA + 'NALTIS  {0} x {1}' -f $p[0], $p[1]) 'Segoe UI Black' 70 $gold 1595 96
            $winner = if ($p[0] -gt $p[1]) { $t0 } elseif ($p[1] -gt $p[0]) { $t1 } else { '' }
            if ($winner) { & $draw ($winner.ToUpper() + ' VENCE NOS P' + [char]0xCA + 'NALTIS') 'Segoe UI Semibold' 44 $white 1690 66 0.45 }
        }
        & $draw ([string]$Meta.site) 'Segoe UI Semibold' 40 $grey 1810 64
        $bmp.Save($Path, [Drawing.Imaging.ImageFormat]::Png)
    } finally { if ($img) { $img.Dispose() }; $g.Dispose(); $bmp.Dispose(); $fmt.Dispose() }
}

function Send-Highlights($hl, [string]$video, $info) {
    # The MP4 (or, when it failed, the error) to the site; curl.exe resumes nothing, so a few tries.
    $url = "$Server/api/broadcaster/destaques/$($hl.id)"
    $metaPath = Join-Path $hl.work 'envio.json'
    ($info | ConvertTo-Json -Depth 6 -Compress) | Set-Content -LiteralPath $metaPath -Encoding UTF8
    $a = @('-sS', '--fail-with-body', '--retry', '5', '--retry-delay', '30', '--retry-all-errors', '--max-time', '7200',
        '-H', "`"Authorization: Bearer $($Config.token)`"", '-F', "`"meta=<$metaPath`"")
    if ($video) { $a += @('-F', "`"video=@$video;type=video/mp4`"") }
    $a += "`"$url`""
    $out = Join-Path $hl.work 'envio.txt'
    $p = Start-Process -FilePath 'curl.exe' -ArgumentList $a -PassThru -WindowStyle Hidden -RedirectStandardOutput $out
    $null = $p.Handle
    $p.WaitForExit()
    if ($p.ExitCode -ne 0) { throw "o envio ao site falhou (curl $($p.ExitCode)): $((Get-Content -LiteralPath $out -Raw -ErrorAction SilentlyContinue))" }
}

function Build-Highlights([string]$key) {
    # agent.ps1 -Highlights <key>: the cuts, the video, the upload (see the section's comment).
    $hl = Get-HighlightPaths $key
    $id = $hl.id
    $script:LogFile = $hl.log
    $meta = if (Test-Path -LiteralPath $hl.meta) { Get-Content -LiteralPath $hl.meta -Raw -Encoding UTF8 | ConvertFrom-Json } else { $null }
    $tries = 1 + [int]("0" + ((Get-Content -LiteralPath $hl.tries -Raw -ErrorAction SilentlyContinue) -replace '\D', ''))
    Set-Content -LiteralPath $hl.tries -Value $tries -Encoding ASCII
    $done = $false
    try {
        New-Item -ItemType Directory -Force $hl.work | Out-Null
        if (-not (Test-Path -LiteralPath $hl.marks)) { Write-Log "Trabalho ${id}: nenhum gol marcado."; $done = $true; return }
        # Each run's length (ffprobe): a cut never goes past it.
        $durations = @{}
        foreach ($ts in Get-ChildItem -LiteralPath $RunDir -Filter ((Split-Path $hl.record -Leaf) + '-*.ts') -ErrorAction SilentlyContinue) {
            if ($ts.Name -notmatch '-(\d+)\.ts$') { continue }
            $ErrorActionPreference = 'Continue'
            $d = (& $FfprobeExe -v error -show_entries format=duration -of csv=p=0 $ts.FullName 2>$null | Select-Object -First 1)
            $ErrorActionPreference = 'Stop'
            $len = 0.0
            if ([double]::TryParse("$d".Trim(), [Globalization.NumberStyles]::Float, $InvCulture, [ref]$len)) { $durations[[int]$Matches[1]] = $len }
        }
        # (Get-HighlightCuts returns the list as one object: filtered after, not in its pipeline.)
        $all = Get-HighlightCuts $hl.marks $durations
        $cuts = @($all | Where-Object { $durations.ContainsKey($_.run) })
        if ($all.Count -gt $cuts.Count) { Write-Log "Trabalho ${id}: $($all.Count - $cuts.Count) corte(s) sem a gravacao do ffmpeg." }
        if (-not $cuts.Count) { Write-Log "Trabalho ${id}: nenhum gol na gravacao."; $done = $true; return }
        $goals = @($cuts | ForEach-Object { $_.goals }).Count
        Write-Log ("Trabalho ${id}: {0} gol(s) em {1} corte(s){2}." -f $goals, $cuts.Count, $(if (@($cuts | Where-Object { $_.pk }).Count) { ', com os penaltis' } else { '' }))

        # Who scored each goal (and the assist, or the own goal): the site has it from the game's RAM.
        # The n-th goal of a side is that side's n-th scorer. Without it, the caption is just "GOL!".
        $sides = $null; $site = $null
        try { $site = Invoke-Site 'GET' "/api/broadcaster/destaques/$id/gols"; $sides = @($site.sides) }
        catch { Write-Log "Trabalho ${id}: sem os autores dos gols: $($_.Exception.Message)" }

        # The cover, before the first cut (and crossfading into it): the final score - the site's, or
        # the last cut's - and the shootout's (the site's, or the last of its marks).
        $intro = $null
        if ($HighlightIntro -gt 1) {   # (more than the crossfade)
            $lastCut = $cuts[-1]
            $final = if ($site -and @($site.score).Count -eq 2) { @([int]$site.score[0], [int]$site.score[1]) }
                elseif ($lastCut.pk) { $lastCut.score } else { $lastCut.goals[-1].score }
            $pkCut = @($cuts | Where-Object { $_.pk }) | Select-Object -Last 1
            $pens = if ($site -and @($site.pens).Count -eq 2) { @([int]$site.pens[0], [int]$site.pens[1]) }
                elseif ($pkCut -and @($pkCut.steps).Count) { @($pkCut.steps)[-1].pens } else { $null }
            $intro = Join-Path $hl.work 'abertura.png'
            try { New-HighlightCover -Path $intro -Meta $meta -Score $final -Pens $pens -Logo (Get-HighlightLogo) }
            catch { Write-Log "Trabalho ${id}: sem a abertura: $($_.Exception.Message)"; $intro = $null }
        }
        $xf = 0.6   # the crossfade from the cover into the first cut

        # One ffmpeg: every cut and its caption. The input seek starts $HighlightSeek s early and the filters
        # trim both streams at the same instant of the same clock: the TS has a keyframe every 2 s, so a seek
        # right to the start gave the picture from the next keyframe on and the sound from the start, and
        # setting each one's first timestamp to 0 left the sound up to 2 s late (Walter, 2026-12-29).
        # The shootout's cut: one caption per score of it, each over its stretch (overlay's enable);
        # those extra captions are inputs after the cuts' own ones.
        $inputs = @(); $filter = @(); $n = $cuts.Count; $total = 0.0; $more = @()
        for ($i = 0; $i -lt $n; $i++) {
            $c = $cuts[$i]; $dur = $c.end - $c.start; $total += $dur
            $cap = Join-Path $hl.work "legenda-$i.png"
            $caps = @(@{ idx = $n + $i; from = 0.0 })
            if ($c.pk) {
                New-HighlightCaption -Path $cap -Meta $meta -Score $c.score -Side -1 -Shootout -Pens $c.pens0
                $k = 0
                foreach ($st in $c.steps) {
                    $k++
                    $capK = Join-Path $hl.work "legenda-$i-$k.png"
                    New-HighlightCaption -Path $capK -Meta $meta -Score $c.score -Side -1 -Shootout -Pens $st.pens
                    $caps += @{ idx = 2 * $n + $more.Count; from = $st.at }
                    $more += @{ path = $capK; dur = $dur }
                }
            } else {
            $last = $c.goals[-1]
            $scorer = ''; $assist = ''
            if ($sides -and $last.side -ge 0 -and $sides.Count -gt $last.side) {
                $list = @($sides[$last.side]); $n0 = $last.score[$last.side] - 1
                if ($n0 -ge 0 -and $n0 -lt $list.Count -and $list[$n0]) { $scorer = [string]$list[$n0].scorer; $assist = [string]$list[$n0].assist }
            }
            New-HighlightCaption -Path $cap -Meta $meta -Score $last.score -Side $last.side -Scorer $scorer -Assist $assist
            }
            $pre = [Math]::Min($HighlightSeek, $c.start)
            $inputs += @('-ss', (Format-Sec ($c.start - $pre)), '-t', (Format-Sec ($pre + $dur)), '-i', "`"$($hl.record)-$($c.run).ts`"")
            $fadeOut = Format-Sec ([Math]::Max(0, $dur - 0.3))
            # The first cut comes from the cover (crossfade), not from black.
            $fadeIn = if ($i -eq 0 -and $intro) { '' } else { 'fade=t=in:st=0:d=0.3,' }
            $afadeIn = if ($i -eq 0 -and $intro) { '' } else { 'afade=t=in:st=0:d=0.3,' }
            $filter += ("[{0}:v]trim=start={3}:end={4},setpts=PTS-{3}/TB,fps=30:start_time=0,split[a{0}][b{0}];" +
                "[a{0}]scale=1080:810:flags=bicubic,setsar=1[g{0}];" +
                "[b{0}]scale=360:270,boxblur=8:2,scale=2560:1920,crop=1080:1920,eq=brightness=-0.22:saturation=0.75,setsar=1[bg{0}];" +
                "[bg{0}][g{0}]overlay=0:555[c{0}];{1}{5}fade=t=out:st={2}:d=0.3,format=yuv420p[v{0}];" +
                "[{0}:a]atrim=start={3}:end={4},asetpts=PTS-{3}/TB,aresample=44100:async=1:first_pts=0,aformat=sample_fmts=fltp:channel_layouts=stereo,{6}afade=t=out:st={2}:d=0.3[s{0}]") -f $i, (Get-CaptionChain $i $caps), $fadeOut, (Format-Sec $pre), (Format-Sec ($pre + $dur)), $fadeIn, $afadeIn
        }
        for ($i = 0; $i -lt $n; $i++) {
            $inputs += @('-loop', '1', '-framerate', '30', '-t', (Format-Sec ($cuts[$i].end - $cuts[$i].start)), '-i', "`"$(Join-Path $hl.work "legenda-$i.png")`"")
        }
        foreach ($m in $more) { $inputs += @('-loop', '1', '-framerate', '30', '-t', (Format-Sec $m.dur), '-i', "`"$($m.path)`"") }
        $parts = @(0..($n - 1) | ForEach-Object { "[v$_][s$_]" })
        if ($intro) {
            # The cover (silent) is the last input; it and the first cut become the first part.
            $k = 2 * $n + $more.Count
            $inputs += @('-loop', '1', '-framerate', '30', '-t', (Format-Sec $HighlightIntro), '-i', "`"$intro`"")
            $filter += ("[{0}:v]fps=30,scale=1080:1920,setsar=1,format=yuv420p[vi];" +
                "anullsrc=r=44100:cl=stereo,atrim=0:{1},aformat=sample_fmts=fltp:channel_layouts=stereo[si];" +
                "[vi][v0]xfade=transition=fade:duration={2}:offset={3}[vx];[si][s0]acrossfade=d={2}[sx]") -f $k,
                (Format-Sec $HighlightIntro), (Format-Sec $xf), (Format-Sec ($HighlightIntro - $xf))
            $parts[0] = '[vx][sx]'
            $total += $HighlightIntro - $xf
        }
        $filter += ($parts -join '') + "concat=n=${n}:v=1:a=1[v][a]"
        $filterPath = Join-Path $hl.work 'filtro.txt'
        [IO.File]::WriteAllText($filterPath, ($filter -join ";`n"), [Text.UTF8Encoding]::new($false))
        $video = Join-Path $hl.work "melhores-momentos-$id.mp4"
        $a = @('-y', '-hide_banner', '-nostdin', '-loglevel', 'warning') + $inputs + @('-/filter_complex', "`"$filterPath`"",
            '-map', '[v]', '-map', '[a]', '-c:v', 'libx264', '-preset', 'veryfast', '-crf', '23', '-maxrate', '4M', '-bufsize', '8M',
            '-pix_fmt', 'yuv420p', '-r', '30', '-g', '60', '-c:a', 'aac', '-b:a', '128k', '-ar', '44100', '-ac', '2',
            '-movflags', '+faststart', "`"$video`"")
        $ffLog = Join-Path $hl.work 'ffmpeg.log'
        $started = Get-Date
        $p = Start-Process -FilePath $FfmpegExe -ArgumentList $a -PassThru -NoNewWindow -RedirectStandardError $ffLog
        $null = $p.Handle
        try { $p.PriorityClass = 'Idle' } catch { }
        if (-not $p.WaitForExit(3 * 3600 * 1000)) { try { $p.Kill() } catch { }; throw 'a montagem passou de 3 h' }
        if ($p.ExitCode -ne 0 -or -not (Test-Path -LiteralPath $video)) {
            throw "o ffmpeg falhou ($($p.ExitCode)): $((Get-Content -LiteralPath $ffLog -Tail 5 -ErrorAction SilentlyContinue) -join ' | ')"
        }
        $size = (Get-Item -LiteralPath $video).Length
        Write-Log ("Trabalho ${id}: video pronto em {0:0} s ({1:0.0} MB, {2:0} s); enviando ao site." -f ((Get-Date) - $started).TotalSeconds, ($size / 1MB), $total)
        Send-Highlights $hl $video @{ goals = $goals; duration = [Math]::Round($total, 1); cuts = $cuts.Count }
        Write-Log "Trabalho ${id}: melhores momentos enviados ao site."
        $done = $true
    } catch {
        $err = $_.Exception.Message
        $last = $tries -ge $HighlightTries
        Write-Log ("Trabalho ${id}: os melhores momentos falharam (tentativa {0} de {1}): {2}" -f $tries, $HighlightTries, $err)
        if ($last) {
            try { Send-Highlights $hl $null @{ error = $err.Substring(0, [Math]::Min(500, $err.Length)) } }
            catch { Write-Log "Trabalho ${id}: nem o erro chegou ao site: $($_.Exception.Message)" }
            $done = $true
        }
    } finally {
        # Done (or out of tries): everything goes. Otherwise the agent tries again (Resume-Highlights).
        if ($done) { Remove-HighlightFiles $hl }
        else { Remove-Item -LiteralPath $hl.pid -Force -ErrorAction SilentlyContinue }
    }
}

# --- ISOs -------------------------------------------------------------------------
$IndexPath = Join-Path $StateDir 'isos.json'
$DownloadDir = Join-Path $GamesDir '.baixando'
$script:Index = @{}      # md5 -> @{ path; ref; size; mtime; aliases = @() }
$script:Download = $null # @{ md5; url; file; ref; size; part; proc; started }
$script:Wanted = @()     # registry ISOs waiting to be downloaded (queue)
$script:RetryAt = @{}    # md5 -> not before (a failed download, resumed later)
$script:Urgent = @{}     # md5 -> a match is waiting for it (goes first, pauses a background one)

function Save-Index { Save-Json $script:Index $IndexPath }

function Load-Index {
    $script:Index = @{}
    if (Test-Path $IndexPath) {
        $j = Get-Content $IndexPath -Raw | ConvertFrom-Json
        foreach ($p in $j.PSObject.Properties) {
            $v = $p.Value
            $script:Index[$p.Name] = @{ path = $v.path; ref = $v.ref; size = [int64]$v.size; mtime = [string]$v.mtime; aliases = @($v.aliases | Where-Object { $_ }) }
        }
    }
}

function Update-Index {
    # Files placed by hand: hash once (size+date unchanged = same file).
    $changed = $false
    foreach ($md5 in @($script:Index.Keys)) {
        $e = $script:Index[$md5]
        if (-not (Test-Path -LiteralPath $e.path)) { $script:Index.Remove($md5); $changed = $true }
    }
    $known = @{}
    foreach ($e in $script:Index.Values) { $known[$e.path.ToLower()] = $true; foreach ($a in $e.aliases) { $known[$a.ToLower()] = $true } }
    foreach ($f in Get-ChildItem -LiteralPath $GamesDir -File -ErrorAction SilentlyContinue) {
        if ($f.Extension -notin '.bin', '.chd', '.iso', '.img', '.pbp') { continue }
        if ($known[$f.FullName.ToLower()]) { continue }
        $md5 = (Get-FileHash -LiteralPath $f.FullName -Algorithm MD5).Hash.ToLower()
        if ($script:Index[$md5]) { $script:Index[$md5].aliases += $f.FullName }
        else { $script:Index[$md5] = @{ path = $f.FullName; ref = ''; size = $f.Length; mtime = $f.LastWriteTimeUtc.ToString('o'); aliases = @() } }
        Write-Log "ISO encontrada em games: $($f.Name) ($md5)"
        $changed = $true
    }
    if ($changed) { Save-Index }
}

function Get-FreeGB { return [Math]::Round(([IO.DriveInfo]::new((Split-Path $GamesDir -Qualifier))).AvailableFreeSpace / 1GB, 1) }

function Request-Iso($iso, [bool]$urgent) {
    if (-not $iso -or $script:Index[$iso.md5]) { return }
    if ($script:Download -and $script:Download.md5 -eq $iso.md5) { return }
    $script:Wanted = @($script:Wanted | Where-Object { $_.md5 -ne $iso.md5 })
    if ($urgent) {
        $script:Urgent[$iso.md5] = $true
        $script:RetryAt.Remove($iso.md5)
        $script:Wanted = @($iso) + $script:Wanted
        if ($script:Download -and -not $script:Download.urgent -and -not $script:Download.paused) {
            # A match needs another ISO: the background one pauses (resumed later with -C -).
            $script:Download.paused = $true
            try { $script:Download.proc.Kill() } catch { }
        }
    } else { $script:Wanted += $iso }
}

function Complete-Download($d) {
    $script:Urgent.Remove($d.md5)
    $md5 = (Get-FileHash -LiteralPath $d.part -Algorithm MD5).Hash.ToLower()
    if ($md5 -ne $d.md5) { Remove-Item -LiteralPath $d.part -Force; Write-Log "Download de $($d.file) com MD5 errado ($md5) - descartado."; return }
    $target = Join-Path $GamesDir $d.file
    # Older version of the same registry ISO (same ref): it is replaced, with its aliases.
    foreach ($old in @($script:Index.Keys)) {
        $e = $script:Index[$old]
        if (($d.ref -and $e.ref -eq $d.ref) -or $e.path -ieq $target) {
            foreach ($p in @($e.path) + $e.aliases) { Remove-Item -LiteralPath $p -Force -ErrorAction SilentlyContinue }
            $script:Index.Remove($old)
            Write-Log "ISO $($d.file): versao antiga ($old) substituida."
        }
    }
    Move-Item -LiteralPath $d.part -Destination $target -Force
    $f = Get-Item -LiteralPath $target
    $script:Index[$md5] = @{ path = $target; ref = $d.ref; size = $f.Length; mtime = $f.LastWriteTimeUtc.ToString('o'); aliases = @() }
    Save-Index
    Write-Log "ISO baixada: $($d.file) ($md5)"
}

function Step-Downloads {
    $d = $script:Download
    if ($d) {
        if (-not $d.proc.HasExited) {
            if (((Get-Date) - $d.started).TotalHours -gt 2) { try { $d.proc.Kill() } catch { }; Write-Log "Download de $($d.file) passou de 2 h: cancelado." }
            return
        }
        $script:Download = $null
        if ($d.paused) {
            $script:Wanted += $d.iso
            Write-Log "Download de $($d.file) pausado para baixar a ISO de uma partida."
        } elseif ($d.proc.ExitCode -ne 0 -or -not (Test-Path -LiteralPath $d.part)) {
            # archive.org drops connections now and then: back to the queue, resumed (-C -) in 2 min.
            $script:RetryAt[$d.md5] = (Get-Date).AddMinutes(2)
            $script:Wanted += $d.iso
            Write-Log "Download de $($d.file) falhou (curl $($d.proc.ExitCode)) - continuo em 2 min."
        } else {
            Complete-Download $d
        }
    }
    $later = @()
    while ($script:Wanted.Count -gt 0 -and -not $script:Download) {
        $iso = $script:Wanted[0]; $script:Wanted = @($script:Wanted | Select-Object -Skip 1)
        if ($script:Index[$iso.md5]) { continue }
        if ($script:RetryAt[$iso.md5] -and (Get-Date) -lt $script:RetryAt[$iso.md5]) { $later += $iso; continue }
        if ((Get-FreeGB) - ([double]$iso.size / 1GB) -lt $MinFreeGB) { Write-Log "Sem espaco para baixar $($iso.file) (min. $MinFreeGB GB livres)."; continue }
        if (-not (Test-Path $DownloadDir)) { New-Item -ItemType Directory -Force $DownloadDir | Out-Null }
        $part = Join-Path $DownloadDir ($iso.md5 + '.part')
        $curlArgs = @('-L', '--fail', '--silent', '--show-error', '--retry', '5', '--retry-delay', '15', '--retry-all-errors',
            '-C', '-', '-o', "`"$part`"", "`"$($iso.url)`"")
        $proc = Start-Process -FilePath 'curl.exe' -ArgumentList $curlArgs -PassThru -WindowStyle Hidden
        $null = $proc.Handle  # keeps the handle, or ExitCode stays empty
        $script:Download = @{ md5 = $iso.md5; url = $iso.url; file = $iso.file; ref = $iso.ref; part = $part; proc = $proc;
                              started = Get-Date; iso = $iso; urgent = [bool]$script:Urgent[$iso.md5]; paused = $false }
        Write-Log "Baixando a ISO $($iso.file) ($([Math]::Round([double]$iso.size / 1MB)) MB)."
    }
    if ($later.Count) { $script:Wanted += $later }
}

function Sync-Registry {
    $r = Invoke-Site 'GET' '/api/broadcaster/isos'
    $refs = @{}
    foreach ($e in $script:Index.Values) { if ($e.ref) { $refs[$e.ref] = $true } }
    foreach ($iso in $r.isos) {
        $have = $script:Index[$iso.md5]
        if ($have) {
            if ($have.ref -ne $iso.ref) { $have.ref = $iso.ref; Save-Index }
            continue
        }
        if ($refs[$iso.ref]) { Write-Log "ISO atualizada no cadastro: $($iso.name) - baixando a nova."; Request-Iso $iso $false }
        elseif ($SyncAll) { Request-Iso $iso $false }
    }
}

# --- "ISOs de mercado" (the site's Temporadas) ------------------------------------------
$MarketJob = Join-Path $RunDir 'mercado.json'   # what the site asked for, read by the -Market process
$MarketPid = Join-Path $RunDir 'mercado.pid'
$script:NextMarket = [DateTime]::MinValue

function Test-MarketRunning {
    if (-not (Test-Path -LiteralPath $MarketPid)) { return $false }
    $procId = [int]((Get-Content -LiteralPath $MarketPid -Raw -ErrorAction SilentlyContinue) -replace '\D', '')
    return [bool]($procId -and (Get-Process -Id $procId -ErrorAction SilentlyContinue | Where-Object { $_.ProcessName -eq 'powershell' }))
}

function Start-Market($items) {
    # The site repeats an item until it hears that it is done: at most one process, every 2 min.
    if (-not @($items).Count -or (Get-Date) -lt $script:NextMarket -or (Test-MarketRunning)) { return }
    $script:NextMarket = (Get-Date).AddMinutes(2)
    Save-Json @{ items = @($items) } $MarketJob
    $p = Start-Process -FilePath 'powershell.exe' -WindowStyle Hidden -PassThru -ArgumentList '-NoProfile',
        '-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`"", '-Market'
    Set-Content -LiteralPath $MarketPid -Value $p.Id -Encoding ASCII
    try { $p.PriorityClass = 'Idle' } catch { }
}

function Save-MarketIso($iso) {
    $target = Join-Path $MarketDir $iso.file
    $part = $target + '.part'
    if (-not (Test-Path -LiteralPath $target)) {
        $have = if (Test-Path -LiteralPath $part) { (Get-Item -LiteralPath $part).Length } else { 0 }
        if ($have -gt $iso.size) { Remove-Item -LiteralPath $part -Force; $have = 0 }
        if ((Get-FreeGB) - (([double]$iso.size - $have) / 1GB) -lt $MinFreeGB) { throw "sem espaco no broadcaster (minimo de $MinFreeGB GB livres)" }
        Write-Log "ISO de mercado $($iso.file): baixando ($([Math]::Round([double]$iso.size / 1MB)) MB)."
        $out = [IO.File]::Open($part, [IO.FileMode]::Append)
        try {
            while ($have -lt $iso.size) {
                $req = [Net.HttpWebRequest]::Create("$Server/api/broadcaster/mercado/$($iso.key)?pos=$have")
                $req.KeepAlive = $false; $req.Timeout = 60000; $req.ReadWriteTimeout = 60000
                $req.UserAgent = "WECampBroadcaster/$AgentVersion"
                $req.Headers['Authorization'] = 'Bearer ' + $Config.token
                $resp = $req.GetResponse()
                try { $resp.GetResponseStream().CopyTo($out) } finally { $resp.Close() }
                $out.Flush()
                if ($out.Length -le $have) { throw 'o site nao mandou a parte pedida' }
                $have = $out.Length
                Start-Sleep -Milliseconds 500   # the matches use the same server
            }
        } finally { $out.Close() }
        Move-Item -LiteralPath $part -Destination $target -Force
    }
    $md5 = (Get-FileHash -LiteralPath $target -Algorithm MD5).Hash.ToLower()
    if ($md5 -ne $iso.md5) { Remove-Item -LiteralPath $target -Force; throw 'o arquivo chegou com o MD5 errado' }
    $null = Invoke-Site 'POST' "/api/broadcaster/mercado/$($iso.key)" @{ state = 'stored'; md5 = $md5 }
    Write-Log "ISO de mercado guardada: $($iso.file)."
}

function Sync-Market {
    if (-not (Test-Path -LiteralPath $MarketDir)) { New-Item -ItemType Directory -Force $MarketDir | Out-Null }
    foreach ($iso in (Get-Content -LiteralPath $MarketJob -Raw | ConvertFrom-Json).items) {
        # Only names the site makes: letters, digits, dot, underscore and hyphen, ending in the key.
        if ($iso.key -notmatch '^m[0-9a-f]{12}$' -or $iso.file -notmatch "^[A-Za-z0-9._-]+-$($iso.key)\.bin$") { continue }
        try {
            if ($iso.action -eq 'store') { Save-MarketIso $iso }
            elseif ($iso.action -eq 'drop') {
                foreach ($f in Get-ChildItem -LiteralPath $MarketDir -File | Where-Object { $_.Name -match "-$($iso.key)\.bin(\.part)?$" }) { Remove-Item -LiteralPath $f.FullName -Force }
                $null = Invoke-Site 'POST' "/api/broadcaster/mercado/$($iso.key)" @{ state = 'dropped' }
                Write-Log "ISO de mercado excluida no site: $($iso.file) apagada."
            }
        } catch {
            Write-Log "ISO de mercado $($iso.file): $($_.Exception.Message)"
            try { $null = Invoke-Site 'POST' "/api/broadcaster/mercado/$($iso.key)" @{ state = 'error'; error = $_.Exception.Message } } catch { }
        }
    }
}

function Resolve-Game($job) {
    # The file RetroArch must open has the room's name (the Kaillera game name is
    # "PCSX ReARMed: <file>"). Same content under another name: a hard link.
    $target = Join-Path $GamesDir $job.game_file
    $iso = $job.iso
    if (-not $iso) {
        if (Test-Path -LiteralPath $target) { return $target }
        throw "ISO da sala nao esta no cadastro nem em games: $($job.game_file)"
    }
    $e = $script:Index[$iso.md5]
    if (-not $e) { Request-Iso $iso $true; return $null }   # baixando
    if ($e.path -ieq $target) { return $target }
    if ($e.aliases | Where-Object { $_ -ieq $target }) { if (Test-Path -LiteralPath $target) { return $target } }
    if (Test-Path -LiteralPath $target) {
        # A different file with the room's name (another version): keep it aside.
        Move-Item -LiteralPath $target -Destination ($target + '.outra-versao') -Force
    }
    New-Item -ItemType HardLink -Path $target -Target $e.path | Out-Null
    $e.aliases = @($e.aliases) + $target
    Save-Index
    Write-Log "ISO $($job.game_file) ligada a $(Split-Path $e.path -Leaf)."
    return $target
}

# --- jobs -------------------------------------------------------------------------
$script:Jobs = @{}   # id -> job state

function Get-LogTail([string]$path, [int]$lines = 15) {
    if (-not (Test-Path -LiteralPath $path)) { return '' }
    return ((Get-Content -LiteralPath $path -Tail 400 -ErrorAction SilentlyContinue | Where-Object { $_ -match 'WE Camp|ERROR|Kaillera' } |
            Select-Object -Last $lines) -join "`n")
}

function Start-Job2($a) {
    $id = [int]$a.id
    if ($script:Jobs[$id]) { return }
    $job = @{ id = $id; info = $a; state = 'preparing'; youtube_id = $null; youtube_url = $null; proc = $null; error = '';
              created = Get-Date; started = $null; streamed = $false; reported_final = 0
              intro = $null; onair = $false; outro = $null; ending = $null; final_state = $null; closing_since = $null }
    # ending: the end video the site chose ("fim" / "interrompida"); empty = decided when RetroArch quits.
    if ($a.ending) { $job.ending = [string]$a.ending }
    $job.control = Join-Path $RunDir "job-$id.ctl"
    $job.intro_pidfile = Join-Path $RunDir "job-$id.intro"
    $job.log = Join-Path $LogDir "retroarch-job-$id.log"
    Remove-Item -LiteralPath $job.control, $job.intro_pidfile -Force -ErrorAction SilentlyContinue
    # "Melhores momentos": the local copy (<base>-<ffmpeg run>.ts) and the goals' marks, named by the
    # job and its start (a Reconectar brings the same job back while the first part is still cut).
    $job.hl = Get-HighlightPaths (New-HighlightKey $id)
    Remove-Item -LiteralPath (Join-Path $RunDir "job-$id-overlay"), (Join-Path $RunDir "job-$id-overlay.png") -Recurse -Force -ErrorAction SilentlyContinue
    if ($null -ne $a.stop_frame) {
        # Reprise (partida encerrada): o fim ja vem no inicio.
        Set-Content -LiteralPath $job.control -Value "stop_frame=$($a.stop_frame)" -Encoding ASCII
        $job.stop_frame = [int]$a.stop_frame
    }
    $script:Jobs[$id] = $job
    Write-Log "Trabalho ${id}: sessao $($a.session_id), $($a.title)"
}

function Step-Job($job) {
    if ($job.state -eq 'preparing') {
        try {
            $game = Resolve-Game $job.info
            if (-not $game) { return }   # waiting for the ISO
            if (-not $job.youtube_id) {
                $b = New-Broadcast $job.info
                $job.youtube_id = $b.id; $job.youtube_url = $b.url; $job.rtmp = $b.rtmp; $job.stream_id = $b.stream_id
                Write-Log "Trabalho $($job.id): live criada $($b.url)"
                Set-Thumbnail $b.id
            }
            # "Aguarde" until the game goes out (the catch-up to the kickoff takes a while). Only
            # with ffmpeg-jogo.cmd, which stops it before RetroArch's ffmpeg sends the game.
            $useWrapper = Test-Path -LiteralPath $GameFfmpeg
            if ($useWrapper -and -not $job.intro) {
                try { $job.intro = Start-Clip $job 'aguarde' -Loop }
                catch { Write-Log "Aviso: trabalho $($job.id) sem o video de espera: $($_.Exception.Message)" }
                if ($job.intro) {
                    Set-Content -LiteralPath $job.intro_pidfile -Value $job.intro.Id -Encoding ASCII
                    $job.onair = $true
                    Write-Log "Trabalho $($job.id): video de espera no ar."
                }
            }
            $env:WECAMP_BROADCAST_FROM_FRAME = [string]$job.info.start_frame
            # The card's savestate from the host's PC (site 2026-11-22): RetroArch loads it and
            # streams from there at once - no fast-forward (0 = none: fast-forward as before).
            $checkpoint = 0
            if ($job.info.checkpoint) { $checkpoint = [int]$job.info.checkpoint }
            $env:WECAMP_BROADCAST_CHECKPOINT = [string]$checkpoint
            $env:WECAMP_CONTROL_FILE = $job.control
            $env:WECAMP_LOG_NAME = "job-$($job.id)"
            $env:WECAMP_STREAM_SIZE = $StreamSize   # the same size as the videos around the game
            $job.overlay = New-JobOverlay $job       # the players' nicks over the game
            if ($job.overlay) { $env:WECAMP_STREAM_OVERLAY = $job.overlay }
            # "Melhores momentos": the local copy and the goals' marks (an older retroarch.exe ignores them).
            $job.hl_on = $HighlightsOn -and $job.info.highlight -and (Test-HighlightDisk)
            if ($job.hl_on) {
                $env:WECAMP_STREAM_RECORD = $job.hl.record
                $env:WECAMP_HIGHLIGHT_MARKS = $job.hl.marks
                Save-Json $job.info.highlight $job.hl.meta
            }
            if ($useWrapper) {
                $env:WECAMP_FFMPEG = $GameFfmpeg
                $env:WECAMP_FFMPEG_REAL = $FfmpegExe
                $env:WECAMP_INTRO_PIDFILE = $job.intro_pidfile
            }
            try {
                $rel = 'games\' + (Split-Path $game -Leaf)
                $job.proc = Start-Process -FilePath 'cmd.exe' -WorkingDirectory $Root -WindowStyle Hidden -PassThru `
                    -ArgumentList '/c', 'start-broadcast.cmd', $job.info.session_id, "`"$rel`"", $job.rtmp
            } finally {
                Remove-Item Env:WECAMP_BROADCAST_FROM_FRAME, Env:WECAMP_BROADCAST_CHECKPOINT, Env:WECAMP_CONTROL_FILE, Env:WECAMP_LOG_NAME, Env:WECAMP_STREAM_SIZE, Env:WECAMP_FFMPEG,
                    Env:WECAMP_FFMPEG_REAL, Env:WECAMP_INTRO_PIDFILE, Env:WECAMP_STREAM_OVERLAY, Env:WECAMP_STREAM_RECORD,
                    Env:WECAMP_HIGHLIGHT_MARKS -ErrorAction SilentlyContinue
            }
            $job.state = 'running'; $job.started = Get-Date
            Write-Log "Trabalho $($job.id): broadcaster iniciado (a partir do quadro $($job.info.start_frame)$(if ($checkpoint) { ', pelo state save do host' })$(if ($job.overlay) { ', com os nicks no video' }))."
        } catch {
            $job.state = 'failed'; $job.error = $_.Exception.Message
            Write-Log "Trabalho $($job.id) falhou ao preparar: $($job.error)"
            Stop-Intro $job
            Complete-Broadcast $job.youtube_id $job.onair
        }
        return
    }
    if ($job.state -eq 'closing') {
        # The end video is on: when it is over (plus a margin for the viewers' delay), end the live.
        $done = $job.outro.HasExited
        $age = ((Get-Date) - $job.closing_since).TotalSeconds
        if (-not $done -and $age -lt 90) { return }
        if (-not $done) { try { $job.outro.Kill() } catch { } }
        if (-not $job.outro_done) { $job.outro_done = Get-Date }
        if (((Get-Date) - $job.outro_done).TotalSeconds -lt $EndDelaySeconds) { return }
        Complete-Broadcast $job.youtube_id $true
        $job.state = $job.final_state
        Write-Log "Trabalho $($job.id): $($job.state)."
        return
    }
    if ($job.state -eq 'running') {
        if (-not $job.streamed -and (Test-Path -LiteralPath $job.log)) {
            if (Select-String -LiteralPath $job.log -Pattern '\[WE Camp\]: streaming' -Quiet) { $job.streamed = $true; Write-Log "Trabalho $($job.id): transmitindo." }
        }
        if (((Get-Date) - $job.started).TotalHours -gt $MaxJobHours) {
            Write-Log "Trabalho $($job.id) passou de $MaxJobHours h: encerrando."
            Set-Content -LiteralPath $job.control -Value 'stop_frame=0' -Encoding ASCII
            if (((Get-Date) - $job.started).TotalHours -gt $MaxJobHours + 0.1) { Stop-Tree $job.proc }
        }
        if ($job.proc.HasExited) {
            Stop-Intro $job
            if ($job.overlay) { Remove-Item -LiteralPath $job.overlay -Recurse -Force -ErrorAction SilentlyContinue }
            if ($job.hl_on) { Start-Highlights $job.hl.key }
            $tail = Get-LogTail $job.log
            $final = 'ended'
            if ($tail -notmatch 'stream finished|session ended|reached stop frame') {
                $final = 'failed'; $job.error = 'O RetroArch fechou sem terminar a transmissao.'
            }
            $job.tail = $tail
            # The end video: the site's choice; without it, "fim" only when the match ran to the
            # stop frame (or a replay to its end) - the host's session ending first = "interrompida".
            $ending = $job.ending
            if ($ending -notin 'fim', 'interrompida') {
                $ending = if ($final -eq 'ended' -and ($tail -match 'reached stop frame' -or $job.info.replay)) { 'fim' } else { 'interrompida' }
            }
            if ($job.onair -or $job.streamed) {
                try { $job.outro = Start-Clip $job $ending }
                catch { Write-Log "Aviso: trabalho $($job.id) sem o video de encerramento: $($_.Exception.Message)" }
                if ($job.outro) {
                    $job.final_state = $final; $job.state = 'closing'; $job.closing_since = Get-Date
                    Write-Log "Trabalho $($job.id): video de encerramento ($ending) no ar."
                    return
                }
            }
            $job.state = $final
            Complete-Broadcast $job.youtube_id ($job.streamed -or $job.onair)
            Write-Log "Trabalho $($job.id): $($job.state)."
        }
    }
}

function Stop-Tree($proc) {
    if (-not $proc) { return }
    try { & taskkill.exe /PID $proc.Id /T /F | Out-Null } catch { }
}

function Stop-Job2($a) {
    $job = $script:Jobs[[int]$a.id]
    if (-not $job) { return }
    $frame = [int]$a.stop_frame
    if ($a.ending -and $job.ending -ne [string]$a.ending) {
        $job.ending = [string]$a.ending   # the latest word from the site counts (when RetroArch quits)
        Write-Log "Trabalho $($job.id): video de encerramento = $($job.ending)."
    }
    if ($job.state -eq 'preparing' -and $frame -eq 0) {
        # Quadro 0 = cancelada (pelo administrador, ou deu a vaga a uma partida ao vivo).
        $job.state = 'ended'; $job.error = 'Parada antes de comecar.'
        Complete-Broadcast $job.youtube_id $false
        Write-Log "Trabalho $($job.id): parado antes de comecar."
        return
    }
    if (($job.state -in @('preparing', 'running')) -and ($job.stop_frame -ne $frame)) {
        # Preparando: o RetroArch le o arquivo quando abrir.
        Set-Content -LiteralPath $job.control -Value "stop_frame=$frame" -Encoding ASCII
        $job.stop_frame = $frame
        Write-Log "Trabalho $($job.id): parar no quadro $frame."
    }
}

function Get-Reports {
    $list = @()
    foreach ($job in $script:Jobs.Values) {
        $state = switch ($job.state) {
            'preparing' { 'starting' }
            'running' { if ($job.streamed -or $job.onair) { 'live' } else { 'starting' } }
            'closing' { 'live' }   # the end video is still on
            default { $job.state } }
        $err = $job.error
        if ($job.state -eq 'failed' -and $job.tail) { $err = $err + "`n" + $job.tail }
        $list += @{ id = $job.id; state = $state; youtube_id = $job.youtube_id; youtube_url = $job.youtube_url; error = $err }
    }
    return , $list
}

# GetSystemTimes reports cumulative idle, kernel and user times in 100 ns units.
# Kernel time includes idle time, so CPU usage is 1 - (idle delta / total delta).
if (-not ('WECampSystemCpuTimes' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;

public static class WECampSystemCpuTimes
{
    [StructLayout(LayoutKind.Sequential)]
    private struct FILETIME
    {
        public uint Low;
        public uint High;
    }

    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool GetSystemTimes(out FILETIME idle, out FILETIME kernel, out FILETIME user);

    private static ulong ToUInt64(FILETIME value)
    {
        return ((ulong)value.High << 32) | value.Low;
    }

    public static ulong[] Read()
    {
        FILETIME idle, kernel, user;
        if (!GetSystemTimes(out idle, out kernel, out user))
            throw new Win32Exception(Marshal.GetLastWin32Error());

        return new ulong[] { ToUInt64(idle), ToUInt64(kernel), ToUInt64(user) };
    }
}
'@
}

$script:PreviousCpuTimes = $null

function Get-CpuPercent {
    try {
        $times = [WECampSystemCpuTimes]::Read()
        # [uint64], not [ulong]: Windows PowerShell 5.1 (the scheduled task) has no [ulong] accelerator -
        # it threw, the catch returned $null and the site always showed "CPU None%".
        $current = @([uint64]$times[0], [uint64]$times[1], [uint64]$times[2])
        $previous = $script:PreviousCpuTimes
        $script:PreviousCpuTimes = $current

        # First sample (or a counter reset) establishes a baseline only.
        if ($null -eq $previous) { return $null }
        if ($current[0] -lt $previous[0] -or $current[1] -lt $previous[1] -or $current[2] -lt $previous[2]) { return $null }

        $idleDelta = $current[0] - $previous[0]
        $totalDelta = ($current[1] - $previous[1]) + ($current[2] - $previous[2])
        if ($totalDelta -eq 0 -or $idleDelta -gt $totalDelta) { return $null }

        $busyDelta = $totalDelta - $idleDelta
        return [int][Math]::Round(100.0 * [double]$busyDelta / [double]$totalDelta)
    } catch {
        return $null
    }
}

# --- power ---------------------------------------------------------------------------
# What must not be interrupted by a shutdown ('' = nothing). Reported to the site on every poll
# ("ocupado"): the idle time there only counts with nothing here.
function Get-Busy {
    if (@($script:Jobs.Values | Where-Object { $_.state -in @('preparing', 'running', 'closing') }).Count) { return 'transmissao' }
    if ($script:Download) { return 'baixando ISO' }
    if ($script:Update) { return 'atualizando' }
    if (Test-MarketRunning) { return 'ISO de mercado' }
    if (Get-Process retroarch, ffmpeg -ErrorAction SilentlyContinue) { return 'RetroArch/ffmpeg' }
    # "Melhores momentos" being cut or sent (curl), or waiting for another try.
    foreach ($f in Get-ChildItem -LiteralPath $RunDir -Filter 'job-*-destaques.pid' -ErrorAction SilentlyContinue) {
        if ($f.Name -match '^job-(\d+-\d{14})-destaques\.pid$' -and (Test-HighlightsRunning $Matches[1])) { return 'melhores momentos' }
    }
    if (Get-ChildItem -LiteralPath $RunDir -Filter 'job-*-destaques.tentativas' -ErrorAction SilentlyContinue) { return 'melhores momentos' }
    # A Jenkins build writes its log all along (builds\<n>\log), the waits included.
    $limit = (Get-Date).AddMinutes(-15)
    if (Test-Path -LiteralPath $JenkinsHome) {
        foreach ($log in Get-ChildItem -Path (Join-Path $JenkinsHome 'jobs\*\builds\*\log') -ErrorAction SilentlyContinue) {
            # (The file's own date: the folder listing may lag behind while it is open.)
            if ([IO.File]::GetLastWriteTime($log.FullName) -gt $limit) { return 'Jenkins' }
        }
        # A long silent step (a compile, an upload): a process started by Jenkins (its java) is running.
        $all = @(Get-CimInstance Win32_Process -Property ProcessId, ParentProcessId, Name -ErrorAction SilentlyContinue)
        $java = @($all | Where-Object { $_.Name -eq 'java.exe' } | ForEach-Object { $_.ProcessId })
        if (@($all | Where-Object { $java -contains $_.ParentProcessId -and $_.Name -notin @('java.exe', 'conhost.exe') }).Count) { return 'Jenkins' }
    }
    if (Get-NetTCPConnection -LocalPort 22 -State Established -ErrorAction SilentlyContinue) { return 'acesso por SSH' }
    return ''
}

$script:BusyWith = 'iniciando'
$script:NextBusyCheck = [DateTime]::MinValue
function Get-BusyCached {
    if ((Get-Date) -ge $script:NextBusyCheck) {
        # Not knowing = busy: better on for nothing than off in the middle of something.
        try { $script:BusyWith = Get-Busy } catch { $script:BusyWith = 'verificacao falhou' }
        $script:NextBusyCheck = (Get-Date).AddSeconds(30)
    }
    return $script:BusyWith
}

# True: Windows is shutting down (in 60 s, with a notice on the screen - "shutdown /a" cancels it).
# A full shutdown (no /hybrid): Wake on LAN needs it.
function Stop-Machine {
    $script:NextBusyCheck = [DateTime]::MinValue
    $busy = Get-BusyCached
    if ($busy) { Write-Log "O site mandou desligar, mas ha algo em andamento ($busy): continua ligado."; return $false }
    & shutdown.exe /s /t 60 /d p:0:0 /c 'WE Camp: sem partidas para transmitir. Desligando em 1 minuto (shutdown /a cancela).'
    if ($LASTEXITCODE -ne 0) { Write-Log "O shutdown falhou (codigo $LASTEXITCODE)."; return $false }
    Write-Log 'Sem partidas para transmitir: o site mandou desligar o PC (ele o liga de novo na proxima).'
    return $true
}

function Get-Status {
    $cpu = Get-CpuPercent
    $yt = if (Test-Path $TokenPath) { 'autorizado' } else { 'nao autorizado' }
    $dl = if ($script:Download) { $script:Download.file } else { '' }
    return @{ cpu = $cpu; youtube = $yt; isos = $script:Index.Count; downloading = $dl; disk_free_gb = (Get-FreeGB);
              waiting_isos = $script:Wanted.Count; pacote = $script:Package; atualizacao = $script:UpdateNote;
              desliga = $true; mercado = $true; ocupado = (Get-BusyCached) }
}

# --- automatic update ------------------------------------------------------------------
# The Jenkins "broadcaster" job publishes on the WE Camp server, besides the full zip, a light one
# (WE-Camp-Broadcaster-<version>-light.zip: the files a new version changes - exe, DLL, core, agent,
# launch scripts, overlay pieces, BUILD.txt) and its manifest, broadcaster/broadcaster-light.json:
#   { "versao": "...", "url": "<the manifest's folder or archive.org's>/...-light.zip", "md5": "...", "bytes": N,
#     "arquivos": { "retroarch.exe": "<md5>", "agent/agent.ps1": "<md5>", ... } }
# Every $UpdateMinutes, with nothing on the air, the agent reads it. A version other than the one
# installed (state\pacote.json): downloads the light zip in the background, checks the md5s and,
# again with nothing on the air (no job, no RetroArch), swaps only the files that differ - the old
# ones go to backup\ (the last 3 updates are kept). If one cannot be swapped, the ones already
# swapped go back. A new agent.ps1: the agent exits and starts again (the main loop).
# Games, BIOS, config.json, retroarch.cfg and the YouTube tokens are never in it.
$UpdateStatePath = Join-Path $StateDir 'pacote.json'
$UpdateDir = Join-Path $RunDir 'atualizacao'
$BackupDir = Join-Path $Root 'backup'
# The only files an update may write (a manifest naming anything else is refused).
$UpdateFiles = '^(retroarch\.exe|SDL2\.dll|kailleraclient\.dll|cores/pcsx_rearmed_libretro\.dll|start-broadcast\.cmd|ffmpeg-jogo\.cmd|BUILD\.txt|agent/(agent\.ps1|instalar-agente\.ps1|autorizar-youtube\.cmd)|midia/(base[24]|rotulo-[1-4])\.png)$'
$script:Package = ''          # the version installed
$script:UpdateNote = ''       # the last thing worth showing on the site (error, waiting...)
$script:Update = $null        # @{ m; diff; zip; proc; started; staged }
$script:NextUpdateCheck = (Get-Date).AddMinutes(1)
if (Test-Path $UpdateStatePath) {
    try { $script:Package = [string](Get-Content $UpdateStatePath -Raw | ConvertFrom-Json).versao } catch { }
}

function Get-FileMd5([string]$path) { (Get-FileHash -LiteralPath $path -Algorithm MD5).Hash.ToLowerInvariant() }

function Test-Idle {
    if (@($script:Jobs.Values | Where-Object { $_.state -in @('preparing', 'running', 'closing') }).Count) { return $false }
    if (Get-Process retroarch -ErrorAction SilentlyContinue) { return $false }   # a test by hand, too
    return $true
}

function Stop-Update([string]$why) {
    $u = $script:Update
    $script:Update = $null
    if ($u -and $u.proc -and -not $u.proc.HasExited) { try { $u.proc.Kill() } catch { } }
    Remove-Item -LiteralPath $UpdateDir -Recurse -Force -ErrorAction SilentlyContinue
    if ($why) { $script:UpdateNote = $why; Write-Log "Atualizacao: $why" }
}

function Start-Update {
    $m = Invoke-Http 'GET' ($UpdateUrl + '?t=' + [DateTimeOffset]::UtcNow.ToUnixTimeSeconds())
    if (-not $m -or -not $m.versao -or -not $m.url -or -not $m.md5 -or -not $m.arquivos) { throw 'manifesto incompleto' }
    $versao = [string]$m.versao
    if ($versao -eq $script:Package) { $script:UpdateNote = ''; return }
    # The zip sits next to the manifest or, once archive.org confirmed it, in our folder there.
    $rest = ''
    foreach ($base in $UpdateUrl.Substring(0, $UpdateUrl.LastIndexOf('/') + 1), $UpdateArchive) {
        if (([string]$m.url).StartsWith($base)) { $rest = ([string]$m.url).Substring($base.Length); break }
    }
    if ($rest -notmatch '^[A-Za-z0-9][A-Za-z0-9._-]*\.zip$') { throw "endereco do pacote recusado: $($m.url)" }
    $files = [ordered]@{}
    foreach ($p in $m.arquivos.PSObject.Properties) {
        if ($p.Name -notmatch $UpdateFiles) { throw "o manifesto $versao tem um arquivo que nao pode ser trocado: $($p.Name)" }
        if ([string]$p.Value -notmatch '^[0-9a-fA-F]{32}$') { throw "md5 invalido no manifesto: $($p.Name)" }
        $files[$p.Name] = ([string]$p.Value).ToLowerInvariant()
    }
    $diff = @($files.Keys | Where-Object {
        $local = Join-Path $Root ($_ -replace '/', '\')
        -not (Test-Path -LiteralPath $local) -or (Get-FileMd5 $local) -ne $files[$_] })
    if (-not $diff.Count) {
        Save-Json ([pscustomobject]@{ versao = $versao; aplicado_em = (Get-Date).ToString('o'); arquivos = @() }) $UpdateStatePath
        $script:Package = $versao; $script:UpdateNote = ''
        Write-Log "Pacote ${versao}: os arquivos ja eram iguais."
        return
    }
    Remove-Item -LiteralPath $UpdateDir -Recurse -Force -ErrorAction SilentlyContinue
    New-Item -ItemType Directory -Force $UpdateDir | Out-Null
    $zip = Join-Path $UpdateDir 'light.zip'
    $curlArgs = @('-L', '--fail', '--silent', '--show-error', '--retry', '5', '--retry-delay', '15', '--retry-all-errors',
        '-o', "`"$zip`"", "`"$($m.url)`"")
    $proc = Start-Process -FilePath 'curl.exe' -ArgumentList $curlArgs -PassThru -WindowStyle Hidden
    $null = $proc.Handle  # keeps the handle, or ExitCode stays empty
    $script:Update = @{ m = $m; files = $files; diff = $diff; zip = $zip; proc = $proc; started = Get-Date; staged = $false }
    $script:UpdateNote = "baixando $versao"
    Write-Log ("Versao nova do broadcaster: {0} (instalada: {1}). Baixando {2} - muda {3}." -f $versao,
        $(if ($script:Package) { $script:Package } else { 'desconhecida' }), $m.url, ($diff -join ', '))
}

function Expand-Update($u) {
    if ((Get-FileMd5 $u.zip) -ne ([string]$u.m.md5).ToLowerInvariant()) { throw 'o zip baixado nao tem o md5 do manifesto' }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $new = Join-Path $UpdateDir 'novo'
    $z = [IO.Compression.ZipFile]::OpenRead($u.zip)
    try {
        foreach ($name in $u.diff) {
            $e = $z.GetEntry($name)
            if (-not $e) { throw "o zip nao tem $name" }
            $out = Join-Path $new ($name -replace '/', '\')
            New-Item -ItemType Directory -Force (Split-Path $out -Parent) | Out-Null
            [IO.Compression.ZipFileExtensions]::ExtractToFile($e, $out, $true)
            if ((Get-FileMd5 $out) -ne $u.files[$name]) { throw "$name no zip nao tem o md5 do manifesto" }
        }
    } finally { $z.Dispose() }
    $u.new = $new
}

function Install-Update($u) {
    $versao = [string]$u.m.versao
    $old = if ($script:Package) { $script:Package } else { 'anterior' }
    $bk = Join-Path $BackupDir ('{0}-{1}' -f (Get-Date -Format 'yyyyMMdd-HHmmss'), ($old -replace '[^0-9A-Za-z._-]', '_'))
    $done = @()
    try {
        foreach ($name in $u.diff) {
            $rel = $name -replace '/', '\'
            $target = Join-Path $Root $rel
            if (Test-Path -LiteralPath $target) {
                $save = Join-Path $bk $rel
                New-Item -ItemType Directory -Force (Split-Path $save -Parent) | Out-Null
                Copy-Item -LiteralPath $target -Destination $save -Force
            } else { New-Item -ItemType Directory -Force (Split-Path $target -Parent) | Out-Null }
            Copy-Item -LiteralPath (Join-Path $u.new $rel) -Destination $target -Force
            $done += $name
        }
    } catch {
        $err = $_.Exception.Message
        foreach ($name in $done) {
            $rel = $name -replace '/', '\'
            $save = Join-Path $bk $rel
            try {
                if (Test-Path -LiteralPath $save) { Copy-Item -LiteralPath $save -Destination (Join-Path $Root $rel) -Force }
                else { Remove-Item -LiteralPath (Join-Path $Root $rel) -Force }
            } catch { Write-Log "Atualizacao: nao consegui voltar $name - $($_.Exception.Message)" }
        }
        throw "nao consegui trocar os arquivos ($err); os ja trocados voltaram"
    }
    Save-Json ([pscustomobject]@{ versao = $versao; anterior = $script:Package; aplicado_em = (Get-Date).ToString('o'); arquivos = $done;
        backup = $bk }) $UpdateStatePath
    $script:Package = $versao; $script:UpdateNote = ''
    Write-Log "Broadcaster atualizado para $versao ($($done -join ', ')); os anteriores ficaram em $bk."
    # The last 3 backups are kept.
    Get-ChildItem -LiteralPath $BackupDir -Directory -ErrorAction SilentlyContinue | Sort-Object Name -Descending |
        Select-Object -Skip 3 | ForEach-Object { Remove-Item -LiteralPath $_.FullName -Recurse -Force -ErrorAction SilentlyContinue }
}

function Step-Update {
    if (-not $AutoUpdate) { return }
    $u = $script:Update
    if ($u -and $u.proc) {
        if (-not $u.proc.HasExited) {
            if (((Get-Date) - $u.started).TotalMinutes -gt 30) { Stop-Update 'falhou: o download do pacote passou de 30 min' }
            return
        }
        $code = $u.proc.ExitCode
        $u.proc = $null
        if ($code -ne 0 -or -not (Test-Path -LiteralPath $u.zip)) { Stop-Update "falhou: download do pacote $($u.m.versao) (curl $code)"; return }
        try { Expand-Update $u; $u.staged = $true }
        catch { Stop-Update "falhou: pacote $($u.m.versao) - $($_.Exception.Message)"; return }
    }
    if ($u -and $u.staged) {
        # Only with nothing on the air: until then it waits here, ready.
        if (-not (Test-Idle)) { $script:UpdateNote = "$($u.m.versao) pronta, esperando a transmissao acabar"; return }
        try { Install-Update $u; Stop-Update '' }
        catch { Stop-Update "falhou: $($u.m.versao) - $($_.Exception.Message)" }
        return
    }
    if ((Get-Date) -lt $script:NextUpdateCheck) { return }
    if (-not (Test-Idle)) { $script:NextUpdateCheck = (Get-Date).AddMinutes(5); return }
    $script:NextUpdateCheck = (Get-Date).AddMinutes($UpdateMinutes)
    try { Start-Update }
    catch { Stop-Update "falhou: $($_.Exception.Message)" }
}

# --- main -------------------------------------------------------------------------
# Dot-sourced (test-videos.ps1): just the functions above.
if ($MyInvocation.InvocationName -eq '.') { return }

if ($Authorize) { Start-Authorization; exit 0 }
if ($Highlights) { Build-Highlights $Highlights; exit 0 }
if ($Market) { Sync-Market; exit 0 }

Load-Index
Update-Index

if ($Check) {
    try {
        $r = Invoke-Site 'POST' '/api/broadcaster/poll' @{ version = $AgentVersion; slots = 0; status = (Get-Status); jobs = @() }
        Write-Host "Site OK: $Server (consulta a cada $($r.poll_seconds) s)."
    } catch { Write-Host "Site: ERRO - $($_.Exception.Message)" }
    try {
        $ch = Invoke-YouTube 'GET' '/channels?part=snippet&mine=true'
        Write-Host ("YouTube OK: canal {0}" -f $ch.items[0].snippet.title)
        $s = Get-FreeStream
        Write-Host "Stream do YouTube livre deste broadcaster: $($s.id) (um por live simultanea; $Slots vaga(s))"
    } catch { Write-Host "YouTube: ERRO - $($_.Exception.Message)" }
    Write-Host ("ISOs em games: {0}; {1} GB livres" -f $script:Index.Count, (Get-FreeGB))
    exit 0
}

try { $mutex = New-Object Threading.Mutex($false, 'Global\WECampBroadcasterAgent') }
catch { $mutex = New-Object Threading.Mutex($false, 'Local\WECampBroadcasterAgent') }  # sem permissao para o Global
if (-not $mutex.WaitOne(0)) { Write-Log 'Outro agente ja esta rodando.'; exit 1 }
Write-Log "Agente $AgentVersion iniciado ($Server, $Slots vaga(s))."
# An "Aguarde" video left on the air by an agent that died (it would keep the YouTube stream busy).
foreach ($f in Get-ChildItem -LiteralPath $RunDir -Filter 'job-*.intro' -ErrorAction SilentlyContinue) {
    $introId = [int]((Get-Content -LiteralPath $f.FullName -Raw) -replace '\D', '')
    Get-Process -Id $introId -ErrorAction SilentlyContinue | Where-Object { $_.ProcessName -eq 'ffmpeg' } | Stop-Process -Force
    Remove-Item -LiteralPath $f.FullName -Force -ErrorAction SilentlyContinue
}
# The videos ready now (re-encoded once, a few seconds each), not when a live starts.
foreach ($name in 'aguarde', 'fim', 'interrompida') {
    try { $null = Get-Clip $name } catch { Write-Log "Aviso: video $name - $($_.Exception.Message)" }
}
$lastSync = [DateTime]::MinValue
$lastHighlights = [DateTime]::MinValue
$pollSeconds = 5
# Updated agent.ps1 or config.json: exit when idle - the scheduled task starts it again
# (every 5 min), with the new code/config.
$selfStamp = (Get-Item -LiteralPath $PSCommandPath).LastWriteTimeUtc
$cfgStamp = (Get-Item -LiteralPath $ConfigPath).LastWriteTimeUtc
$restart = $false
while ($true) {
    $busy = @($script:Jobs.Values | Where-Object { $_.state -in @('preparing', 'running', 'closing') }).Count
    if (-not $busy -and -not $script:Download -and (((Get-Item -LiteralPath $PSCommandPath).LastWriteTimeUtc -ne $selfStamp) -or
            ((Get-Item -LiteralPath $ConfigPath).LastWriteTimeUtc -ne $cfgStamp))) {
        Write-Log 'agent.ps1 ou config.json mudou: saindo para a tarefa agendada abrir de novo.'
        $restart = $true
        break
    }
    try {
        foreach ($job in @($script:Jobs.Values)) { Step-Job $job }
        Step-Downloads
        Step-Update
        $r = Invoke-Site 'POST' '/api/broadcaster/poll' @{ version = $AgentVersion; slots = $Slots; status = (Get-Status); jobs = (Get-Reports) }
        if ($r.poll_seconds) { $pollSeconds = [int]$r.poll_seconds }
        # Final states reported: forget them (twice, in case a reply got lost).
        foreach ($job in @($script:Jobs.Values)) {
            if ($job.state -in 'ended', 'failed') { $job.reported_final++; if ($job.reported_final -ge 2) { $script:Jobs.Remove($job.id) } }
        }
        foreach ($a in $r.jobs) {
            if ($a.action -eq 'start') { Start-Job2 $a } elseif ($a.action -eq 'stop') { Stop-Job2 $a }
        }
        foreach ($job in @($script:Jobs.Values)) { if ($job.state -eq 'preparing') { Step-Job $job } }
        if ($r.market) { Start-Market $r.market }
        if ($r.power -eq 'shutdown' -and (Stop-Machine)) {
            # Stays here, quiet, until Windows ends it: leaving would let the scheduled task open another
            # agent, which could take a match right before the PC goes off. Still on after 5 min
            # ("shutdown /a"): back to work.
            Start-Sleep -Seconds 300
            Write-Log 'O PC continua ligado (desligamento cancelado?): voltando a consultar o site.'
        }
        if ($HighlightsOn -and ((Get-Date) - $lastHighlights).TotalMinutes -ge 5) {
            $lastHighlights = Get-Date
            Resume-Highlights
        }
        if (((Get-Date) - $lastSync).TotalMinutes -ge 60) {
            $lastSync = Get-Date
            Update-Index
            Sync-Registry
        }
    } catch {
        Write-Log "Erro: $($_.Exception.Message)"
    }
    if ($Once) { break }
    # Between polls, react fast when a RetroArch quits or an end video is over: the end
    # video should follow the game with no gap on YouTube.
    $nextPoll = (Get-Date).AddSeconds($pollSeconds)
    while ((Get-Date) -lt $nextPoll) {
        Start-Sleep -Milliseconds 250
        foreach ($job in @($script:Jobs.Values)) {
            if (($job.state -eq 'running' -and $job.proc.HasExited) -or $job.state -eq 'closing') {
                try { Step-Job $job } catch { Write-Log "Erro: $($_.Exception.Message)" }
            }
        }
    }
}
if ($restart) {
    # The new agent.ps1 / config.json at once, not at the task's next 5 min: a detached cmd runs the
    # scheduled task again a few seconds after this process is gone (while it runs, /Run is ignored).
    $mutex.ReleaseMutex()
    try {
        Start-Process -FilePath 'cmd.exe' -WindowStyle Hidden -ArgumentList '/d', '/c',
            'ping -n 8 127.0.0.1 >nul & schtasks.exe /Run /TN "WE Camp Broadcaster" >nul 2>&1' | Out-Null
    } catch { Write-Log "Aviso: nao consegui pedir o reinicio pela tarefa agendada: $($_.Exception.Message)" }
}
