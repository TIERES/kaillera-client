# Tunel SSH reverso do Jenkins para o kaillera-vin (https://jenkins.wgs.dev.br).
#
# O notebook abre ssh -R 127.0.0.1:18080 -> 127.0.0.1:8080 como usuario
# jenkins-tunel no kaillera-vin; o Caddy de la publica em HTTPS com senha extra.
# O servico (WinSW, igual ao do Jenkins) roda como LOCAL SERVICE e reinicia
# sozinho se a conexao cair.
#
# Passo 1 (sem parametros): cria a pasta, a chave e o servico; mostra a chave
#   publica, que vai para o kaillera-vin:
#   sudo /usr/local/sbin/criar-usuario-tunel.sh "<chave publica>"
# Passo 2: -Iniciar  (inicia o servico e confere o log)
#
# Rodar como administrador. Pode rodar de novo: nao troca a chave existente.
param([switch]$Iniciar)
$ErrorActionPreference = 'Stop'

$pasta   = 'C:\Jenkins\tunel'
$logs    = Join-Path $pasta 'logs'
$chave   = Join-Path $pasta 'id_ed25519'
$known   = Join-Path $pasta 'known_hosts'
$winsw   = Join-Path $pasta 'jenkins-tunel.exe'
$xml     = Join-Path $pasta 'jenkins-tunel.xml'
$ssh     = 'C:\Windows\System32\OpenSSH\ssh.exe'
$keygen  = 'C:\Windows\System32\OpenSSH\ssh-keygen.exe'
$hostKey = 'kaillera-vin ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIMxpM+dZlCCW3ulh/FgwG/VBG2BkojXOn0hklFWjTysU'

$admin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $admin) { throw 'Rode como administrador.' }
foreach ($f in $ssh, $keygen, 'C:\Jenkins\home\jenkins.exe') { if (-not (Test-Path $f)) { throw "Nao achei $f" } }

if ($Iniciar) {
    & sc.exe start jenkins-tunel | Out-Null
    Start-Sleep -Seconds 10
    $s = Get-Service jenkins-tunel
    "Servico: $($s.Status)"
    Get-ChildItem $logs -Filter *.log | ForEach-Object { "--- $($_.Name)"; Get-Content $_.FullName -Tail 8 }
    $p = Get-CimInstance Win32_Process -Filter "Name='ssh.exe'" | Where-Object { $_.CommandLine -like '*jenkins-tunel@*' }
    if ($p) { "ssh do tunel rodando (PID $($p.ProcessId))" } else { 'ssh do tunel NAO esta rodando - veja os logs acima' }
    return
}

New-Item -ItemType Directory -Force $pasta, $logs | Out-Null

# Pasta: so admins/SYSTEM escrevem; LOCAL SERVICE le (e escreve so em logs).
& icacls $pasta /inheritance:r /grant:r '*S-1-5-18:(OI)(CI)F' '*S-1-5-32-544:(OI)(CI)F' '*S-1-5-19:(OI)(CI)RX' | Out-Null
& icacls $logs /grant '*S-1-5-19:(OI)(CI)M' | Out-Null

if (-not (Test-Path $chave)) {
    & $keygen -q -t ed25519 -N '""' -C 'jenkins-tunel@notebook-broadcaster' -f $chave
    if ($LASTEXITCODE -ne 0) { throw 'ssh-keygen falhou' }
}
# O ssh do Windows recusa chave privada que outros possam ler: dono Administradores,
# acesso so de SYSTEM, Administradores e LOCAL SERVICE (quem roda o servico).
# /reset antes: o ssh-keygen deixa uma entrada explicita para quem o rodou.
& icacls $chave /setowner '*S-1-5-32-544' | Out-Null
& icacls $chave /reset | Out-Null
& icacls $chave /inheritance:r /grant:r '*S-1-5-18:F' '*S-1-5-32-544:F' '*S-1-5-19:R' | Out-Null
$sobra = (& icacls $chave) -join "`n"
if ($sobra -match [regex]::Escape("\$($env:USERNAME):")) { throw "ACL da chave ainda tem $env:USERNAME" }

[IO.File]::WriteAllText($known, $hostKey + "`n", (New-Object Text.UTF8Encoding $false))

Copy-Item 'C:\Jenkins\home\jenkins.exe' $winsw -Force
$conf = @"
<service>
  <id>jenkins-tunel</id>
  <name>Jenkins - tunel para jenkins.wgs.dev.br</name>
  <description>Tunel SSH reverso: kaillera-vin 127.0.0.1:18080 para o Jenkins (127.0.0.1:8080). O Caddy do kaillera-vin publica em https://jenkins.wgs.dev.br. Instalado por C:\Jenkins\setup\instalar-tunel-jenkins.ps1</description>
  <executable>$ssh</executable>
  <arguments>-F none -N -T -i $chave -o IdentitiesOnly=yes -o BatchMode=yes -o StrictHostKeyChecking=yes -o UserKnownHostsFile=$known -o HostKeyAlias=kaillera-vin -o ExitOnForwardFailure=yes -o ServerAliveInterval=30 -o ServerAliveCountMax=3 -o ConnectTimeout=20 -R 127.0.0.1:18080:127.0.0.1:8080 jenkins-tunel@jenkins.wgs.dev.br</arguments>
  <startmode>Automatic</startmode>
  <delayedAutoStart>true</delayedAutoStart>
  <onfailure action="restart" delay="15 sec"/>
  <onfailure action="restart" delay="30 sec"/>
  <onfailure action="restart" delay="60 sec"/>
  <resetfailure>1 hour</resetfailure>
  <stoptimeout>5 sec</stoptimeout>
  <logpath>$logs</logpath>
  <log mode="roll-by-size">
    <sizeThreshold>1024</sizeThreshold>
    <keepFiles>3</keepFiles>
  </log>
</service>
"@
[IO.File]::WriteAllText($xml, $conf, (New-Object Text.UTF8Encoding $false))

if (-not (Get-Service jenkins-tunel -ErrorAction SilentlyContinue)) {
    & $winsw install
    if ($LASTEXITCODE -ne 0) { throw 'WinSW install falhou' }
}
# '""' e nao '': o PowerShell 5.1 descarta argumento vazio e o sc recusa.
& sc.exe config jenkins-tunel obj= 'NT AUTHORITY\LocalService' password= '""' | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'sc config (LocalService) falhou' }

''
'Servico jenkins-tunel instalado (parado). Chave publica para o kaillera-vin:'
Get-Content "$chave.pub"
