# Instala a Jenkins WE Camp no notebook do broadcaster.
# Java 21 (Temurin JRE) + Git for Windows + Jenkins LTS como servico (WinSW),
# rodando como o usuario local "jenkins", prioridade BelowNormal, porta 8080 so na rede local.
# Pode rodar de novo: o que ja estiver instalado e pulado.
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

$root   = 'C:\Jenkins'
$dl     = "$root\download"
$jhome  = "$root\home"
$casc   = "$root\casc"
$secret = "$root\secrets"
$jreDir = 'C:\Program Files\Eclipse Adoptium\jre-21'
$java   = "$jreDir\bin\java.exe"
$git    = 'C:\Program Files\Git\cmd\git.exe'

New-Item -ItemType Directory -Force $root, $dl | Out-Null
Start-Transcript -Path "$root\instalar.log" -Append | Out-Null
"== $(Get-Date -Format s) instalar-jenkins =="

if (Get-Process retroarch, ffmpeg -ErrorAction SilentlyContinue) {
    throw 'Transmissao em andamento (retroarch/ffmpeg rodando). Tente depois.'
}

function Get-Arquivo([string]$url, [string]$dest, [string]$sha) {
    $sha = $sha.ToUpper()
    if (-not (Test-Path $dest) -or (Get-FileHash $dest -Algorithm SHA256).Hash -ne $sha) {
        & curl.exe -fsSL --retry 3 -o $dest $url
        if ($LASTEXITCODE -ne 0) { throw "download falhou ($LASTEXITCODE): $url" }
    }
    $h = (Get-FileHash $dest -Algorithm SHA256).Hash
    if ($h -ne $sha) { throw "sha256 diferente em $dest : $h" }
    "ok   $(Split-Path $dest -Leaf)"
}

# PS 5.1: 2>&1 num programa nativo vira erro fatal com ErrorActionPreference=Stop
function Invoke-Nativo([scriptblock]$sb) {
    $old = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try { & $sb 2>&1 | ForEach-Object { "$_" } } finally { $ErrorActionPreference = $old }
}

$chars = [char[]]'abcdefghijkmnopqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789'
$rng = [Security.Cryptography.RandomNumberGenerator]::Create()
function New-Senha([int]$n) {
    $b = New-Object byte[] $n
    $rng.GetBytes($b)
    -join ($b | ForEach-Object { $chars[$_ % $chars.Length] })
}

# ---------- downloads (sha256 conferido) ----------
Get-Arquivo 'https://github.com/adoptium/temurin21-binaries/releases/download/jdk-21.0.13.1%2B2/OpenJDK21U-jre_x64_windows_hotspot_21.0.13.1_2.msi' "$dl\temurin-jre21.msi" 'edd761b200d7896fc40382bc14c3e077c3d4d3011682157d4db6f487e2bce081'
Get-Arquivo 'https://github.com/git-for-windows/git/releases/download/v2.56.1.windows.2/Git-2.56.1.2-64-bit.exe' "$dl\git-setup.exe" '4666c08263a3d9e2b2631cc27a4b4b4fac67ce9815470b8fe10219dc09bd8b1f'
Get-Arquivo 'https://github.com/winsw/winsw/releases/download/v2.14.2/WinSW-x64.exe' "$dl\WinSW-x64.exe" '77bc980a0ad882ada588d7682ad4281fcdf4a540e6dd599e35d3a28d1f622448'
Get-Arquivo 'https://get.jenkins.io/war-stable/2.580.3/jenkins.war' "$dl\jenkins-2.580.3.war" '39f69dbd41d78b050183684f81e2eb581bf032ed1c529e5d8fa8884b5fd062e2'
Get-Arquivo 'https://github.com/jenkinsci/plugin-installation-manager-tool/releases/download/2.17.0/jenkins-plugin-manager-2.17.0.jar' "$dl\jenkins-plugin-manager.jar" '791f4b82363b6ee5686c180cb203237b4452d25154102caa3c960d662714f497'

# ---------- Java 21 ----------
if (-not (Test-Path $java)) {
    "instalando Temurin JRE 21..."
    $p = Start-Process msiexec.exe -Wait -PassThru -ArgumentList "/i `"$dl\temurin-jre21.msi`" /qn /norestart ADDLOCAL=FeatureMain INSTALLDIR=`"$jreDir`""
    if ($p.ExitCode -notin 0, 3010) { throw "msiexec Temurin saiu com $($p.ExitCode)" }
}
Invoke-Nativo { & $java -version } | Select-Object -First 1 | ForEach-Object { "java: $_" }

# ---------- Git ----------
if (-not (Test-Path $git)) {
    "instalando Git for Windows..."
    $p = Start-Process "$dl\git-setup.exe" -Wait -PassThru -ArgumentList '/VERYSILENT /NORESTART /NOCANCEL /SP- /SUPPRESSMSGBOXES'
    if ($p.ExitCode -ne 0) { throw "instalador do Git saiu com $($p.ExitCode)" }
}
& $git config --system core.longpaths true
"git: $(& $git --version)  autocrlf=$(& $git config --system core.autocrlf)"

# ---------- usuario do servico ----------
$svcPw = (New-Senha 28) + 'Aa9'
$sec = ConvertTo-SecureString $svcPw -AsPlainText -Force
if (-not (Get-LocalUser jenkins -ErrorAction SilentlyContinue)) {
    New-LocalUser -Name jenkins -Password $sec -PasswordNeverExpires -UserMayNotChangePassword -AccountNeverExpires -Description 'Servico Jenkins (builds WE Camp)' | Out-Null
    "usuario jenkins criado"
} else {
    Set-LocalUser -Name jenkins -Password $sec
    "usuario jenkins: senha renovada"
}
$ul = 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Winlogon\SpecialAccounts\UserList'
New-Item $ul -Force | Out-Null
Set-ItemProperty $ul -Name jenkins -Value 0 -Type DWord   # nao aparece na tela de login

# ---------- pastas + permissoes ----------
New-Item -ItemType Directory -Force $jhome, $casc, $secret, "$root\war", "$root\logs", 'C:\w' | Out-Null
foreach ($d in $root, 'C:\w') {
    # so a raiz recebe as permissoes; o conteudo volta a herdar dela
    # (com /T, os arquivos perdiam a heranca e ficavam sem permissao nenhuma)
    & icacls $d /inheritance:r /grant:r '*S-1-5-32-544:(OI)(CI)F' '*S-1-5-18:(OI)(CI)F' 'jenkins:(OI)(CI)M' /C /Q | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "icacls $d saiu com $LASTEXITCODE" }
    if (Get-ChildItem $d -Force) {
        & icacls "$d\*" /reset /T /C /Q | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "icacls /reset $d saiu com $LASTEXITCODE" }
    }
}

if (-not (Test-Path "$secret\adminPassword")) {
    [IO.File]::WriteAllText("$secret\adminPassword", (New-Senha 16))
}

# ---------- plugins ----------
@'
configuration-as-code
git
workflow-aggregator
pipeline-stage-view
credentials-binding
timestamper
ws-cleanup
pipeline-utility-steps
'@ | Set-Content -Encoding ascii "$root\plugins.txt"

Copy-Item "$dl\jenkins-2.580.3.war" "$jhome\jenkins.war" -Force
"baixando plugins..."
Invoke-Nativo { & $java -jar "$dl\jenkins-plugin-manager.jar" --war "$jhome\jenkins.war" --plugin-download-directory "$jhome\plugins" --plugin-file "$root\plugins.txt" } |
    Select-String -Pattern 'Done|rror|xception' | ForEach-Object { "  $_" }
if ($LASTEXITCODE -ne 0) { throw "plugin manager saiu com $LASTEXITCODE" }
# o plugin manager baixa no TEMP do tieres e move: o arquivo movido leva a permissao de la
& icacls "$jhome\plugins\*" /reset /T /C /Q | Out-Null
"plugins: $((Get-ChildItem "$jhome\plugins" -Filter *.jpi).Count) arquivos"

# ---------- configuracao (JCasC) ----------
@'
jenkins:
  systemMessage: "Jenkins WE Camp: builds do retroarch.exe, do kailleraclient.dll e dos pacotes TIERES"
  numExecutors: 1
  mode: NORMAL
  slaveAgentPort: -1
  securityRealm:
    local:
      allowsSignup: false
      users:
        - id: "tieres"
          name: "Walter"
          password: "${adminPassword}"
  authorizationStrategy:
    loggedInUsersCanDoAnything:
      allowAnonymousRead: false
unclassified:
  location:
    url: "https://jenkins.wgs.dev.br/"   # publico: Caddy no kaillera-vin + tunel reverso (servico jenkins-tunel)
  timestamper:
    allPipelines: true
'@ | Set-Content -Encoding ascii "$casc\jenkins.yaml"

# ---------- servico (WinSW) ----------
Copy-Item "$dl\WinSW-x64.exe" "$jhome\jenkins.exe" -Force
$xml = @"
<service>
  <id>jenkins</id>
  <name>Jenkins</name>
  <description>Jenkins WE Camp: builds do retroarch.exe, kailleraclient.dll e pacotes TIERES</description>
  <env name="JENKINS_HOME" value="$jhome"/>
  <env name="CASC_JENKINS_CONFIG" value="$casc"/>
  <env name="SECRETS" value="$secret"/>
  <executable>$java</executable>
  <arguments>-Xms256m -Xmx768m -XX:+UseSerialGC -Duser.timezone=America/Sao_Paulo -Dfile.encoding=UTF-8 -Djenkins.install.runSetupWizard=false -Djenkins.model.Jenkins.workspacesDir=C:/w/`${ITEM_FULL_NAME} -jar "$jhome\jenkins.war" --httpPort=8080 --webroot="$root\war"</arguments>
  <priority>belownormal</priority>
  <startmode>Automatic</startmode>
  <delayedAutoStart>true</delayedAutoStart>
  <stoptimeout>60 sec</stoptimeout>
  <onfailure action="restart" delay="30 sec"/>
  <logpath>$root\logs</logpath>
  <log mode="roll-by-size"><sizeThreshold>10240</sizeThreshold><keepFiles>5</keepFiles></log>
  <!--SA--><serviceaccount><domain>$env:COMPUTERNAME</domain><user>jenkins</user><password>$svcPw</password><allowservicelogon>true</allowservicelogon></serviceaccount><!--/SA-->
</service>
"@
[IO.File]::WriteAllText("$jhome\jenkins.xml", $xml)

if (Get-Service jenkins -ErrorAction SilentlyContinue) {
    Stop-Service jenkins -ErrorAction SilentlyContinue
    & "$jhome\jenkins.exe" uninstall | Out-Null
    Start-Sleep 3
}
& "$jhome\jenkins.exe" install
if ($LASTEXITCODE -ne 0) { throw "WinSW install saiu com $LASTEXITCODE" }
# a senha do usuario so e necessaria na instalacao: tira do xml
$xml = $xml -replace '<!--SA-->.*<!--/SA-->', '<!-- roda como .\jenkins (definido na instalacao; senha fora deste arquivo) -->'
[IO.File]::WriteAllText("$jhome\jenkins.xml", $xml)
$svcPw = $null

# ---------- firewall: 8080 so da rede local ----------
& netsh advfirewall firewall show rule name="Jenkins 8080 (rede local)" | Out-Null
if ($LASTEXITCODE -ne 0) {
    & netsh advfirewall firewall add rule name="Jenkins 8080 (rede local)" dir=in action=allow protocol=TCP localport=8080 remoteip=localsubnet profile=any | Out-Null
}

# ---------- sobe e espera ----------
Start-Service jenkins
$t0 = Get-Date
do {
    Start-Sleep 5
    $code = & curl.exe -s -o NUL -w '%{http_code}' http://localhost:8080/login
} while ($code -ne '200' -and ((Get-Date) - $t0).TotalSeconds -lt 480)
"http /login: $code apos $([int]((Get-Date) - $t0).TotalSeconds) s"
Get-Service jenkins | Format-Table Name, Status, StartType -AutoSize | Out-String
$log = Get-ChildItem "$root\logs" -Filter 'jenkins.err*.log' | Sort-Object LastWriteTime | Select-Object -Last 1
if ($log) { Select-String -Path $log.FullName -Pattern 'SEVERE|ConfiguratorException|Jenkins is fully up' | Select-Object -Last 15 | ForEach-Object { "  $($_.Line)" } }
"senha inicial do tieres: $(Get-Content "$secret\adminPassword")"
Stop-Transcript | Out-Null
