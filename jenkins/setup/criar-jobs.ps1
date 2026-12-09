<#
Cria ou atualiza na Jenkins (rodando NESTE notebook) os jobs que leem o Jenkinsfile do GitHub:
release, broadcaster, deploy-wecamp, exe-fork e dll-teste.

  powershell -ExecutionPolicy Bypass -File criar-jobs.ps1 [-Branch master]

Login: C:\Jenkins\secrets\apiToken (se existir) ou adminPassword, usuario tieres - a senha nao sai daqui.
Os parametros ficam aqui e no Jenkinsfile (a Jenkins atualiza pelos do Jenkinsfile a cada build).
#>
param([string]$Branch = 'master', [string]$Repo = 'https://github.com/TIERES/kaillera-client.git')
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

function P-Texto($n, $padrao, $desc) { @{ T = 'hudson.model.StringParameterDefinition'; N = $n; V = $padrao; D = $desc } }
function P-Bool($n, $padrao, $desc) { @{ T = 'hudson.model.BooleanParameterDefinition'; N = $n; V = $padrao; D = $desc } }
function P-Escolha($n, $opcoes, $desc) { @{ T = 'hudson.model.ChoiceParameterDefinition'; N = $n; O = $opcoes; D = $desc } }
function P-TextoLongo($n, $desc) { @{ T = 'hudson.model.TextParameterDefinition'; N = $n; V = ''; D = $desc } }

$jobs = [ordered]@{
    'release' = @{ D = 'Release do RetroArch TIERES: exe + DLL -> pacotes -> archive.org -> atualizador -> wg-camp, do inicio ao fim sem parar (ENSAIO so confere, sem publicar).'
        P = @((P-Escolha 'MODO' @('completo', 'so-dll') 'completo: exe + DLL + pacotes + archive.org + atualizador. so-dll: so o DLL no atualizador.'),
              (P-Texto 'DLL_TAG' '' 'Tag do kaillera-client. Em branco: a Jenkins usa a ultima se o master nao mudou, senao cria a seguinte (ex.: v.TIERES.0.42). Tag que ainda nao existe: a Jenkins cria no master e espera o CI publicar o Release.'),
              (P-Texto 'FORK_REF' '' 'Tag do fork retroarch-k3-ffw (so no modo completo). Em branco: a Jenkins usa a ultima se o master nao mudou, senao cria a seguinte. Tag que ainda nao existe: a Jenkins faz o commit do version.all no master e cria a tag. Ex.: v1.16.0.K.FFW.TIERES.0.20'),
              (P-TextoLongo 'NOVIDADES' 'Novidades desta versao para o card do RetroArch na pagina inicial do WE Camp (so no modo completo). O card mostra: Baixe o RetroArch FFW TIERES 0.N completo, novidades: + este texto (a versao entra sozinha). Uma linha = um paragrafo, texto puro (sem HTML), ate 20 paragrafos de 2000 caracteres. Em branco: o card mantem as novidades da versao anterior.'),
              (P-Bool 'DEPLOY_WECAMP' 'true' 'No fim, deploy do wg-camp (main). A versao e o link do card ja seguem o pacote publicado; o texto fixo do card so muda por commit no main.'),
              (P-Bool 'ENSAIO' 'false' 'Ensaio: compila, monta os pacotes e simula atualizador e wg-camp, mas nao publica nada.')) }
    'broadcaster' = @{ D = 'Versao nova do WE Camp Broadcaster: DLL + exe dos branches do broadcaster -> zip -> archive.org -> site.'
        P = @((P-Texto 'VERSAO' '' 'Em branco: a data de hoje (aaaa.MM.dd, depois -2, -3...)'),
              (P-Bool 'AGENTE' 'false' 'Troca tambem os scripts do agente e o start-broadcast.cmd pelos do branch'),
              (P-Texto 'KC_REF' 'feature/wecamp-broadcaster' 'Branch do kaillera-client (DLL)'),
              (P-Texto 'FORK_REF' 'feature/wecamp-broadcaster' 'Branch do retroarch-k3-ffw (exe)'),
              (P-Bool 'SO_MONTAR' 'false' 'So monta o zip (fica nos artefatos do build), sem publicar: nao vai ao archive.org nem muda o site. Para testar.')) }
    'deploy-wecamp' = @{ D = 'Deploy do site wg-camp: simula e aplica, sem parar (backup + HUP + teste; desfaz se falhar).'
        P = @((P-Texto 'REF' 'main' 'Branch, tag ou commit do TIERES/wg-camp'),
              (P-Bool 'FORCAR' 'false' 'Sobrescreve arquivos alterados direto no servidor (fora do git)')) }
    'exe-fork' = @{ D = 'Build de teste do retroarch.exe do fork (nao publica nada).'
        P = @((P-Texto 'BRANCH' 'master' 'Branch ou tag do TIERES/retroarch-k3-ffw'),
              (P-Bool 'LIMPO' 'false' 'Build do zero (~25 min)')) }
    'dll-teste' = @{ D = 'Build de teste do kailleraclient.dll x64 + x86 como o CI (nao publica nada).'
        P = @((P-Texto 'BRANCH' 'master' 'Branch ou tag do TIERES/kaillera-client')) }
}

function Esc([string]$s) { [Security.SecurityElement]::Escape($s) }

function New-JobXml([string]$nome, $j) {
    $ps = foreach ($p in $j.P) {
        switch ($p.T) {
            'hudson.model.ChoiceParameterDefinition' {
                "<$($p.T)><name>$($p.N)</name><description>$(Esc $p.D)</description><choices class=`"java.util.Arrays`$ArrayList`"><a class=`"string-array`">" +
                (($p.O | ForEach-Object { "<string>$(Esc $_)</string>" }) -join '') + "</a></choices></$($p.T)>"
            }
            'hudson.model.BooleanParameterDefinition' {
                "<$($p.T)><name>$($p.N)</name><description>$(Esc $p.D)</description><defaultValue>$($p.V)</defaultValue></$($p.T)>"
            }
            default {
                "<$($p.T)><name>$($p.N)</name><description>$(Esc $p.D)</description><defaultValue>$(Esc $p.V)</defaultValue><trim>true</trim></$($p.T)>"
            }
        }
    }
    @"
<?xml version='1.1' encoding='UTF-8'?>
<flow-definition plugin="workflow-job">
  <description>$(Esc $j.D) (Jenkinsfile: jenkins/$nome.Jenkinsfile no kaillera-client, branch $(Esc $Branch))</description>
  <keepDependencies>false</keepDependencies>
  <properties>
    <org.jenkinsci.plugins.workflow.job.properties.DisableConcurrentBuildsJobProperty><abortPrevious>false</abortPrevious></org.jenkinsci.plugins.workflow.job.properties.DisableConcurrentBuildsJobProperty>
    <hudson.model.ParametersDefinitionProperty><parameterDefinitions>$($ps -join '')</parameterDefinitions></hudson.model.ParametersDefinitionProperty>
  </properties>
  <definition class="org.jenkinsci.plugins.workflow.cps.CpsScmFlowDefinition" plugin="workflow-cps">
    <scm class="hudson.plugins.git.GitSCM" plugin="git">
      <configVersion>2</configVersion>
      <userRemoteConfigs><hudson.plugins.git.UserRemoteConfig><url>$(Esc $Repo)</url><credentialsId>github-tieres</credentialsId></hudson.plugins.git.UserRemoteConfig></userRemoteConfigs>
      <branches><hudson.plugins.git.BranchSpec><name>*/$(Esc $Branch)</name></hudson.plugins.git.BranchSpec></branches>
      <doGenerateSubmoduleConfigurations>false</doGenerateSubmoduleConfigurations>
      <submoduleCfg class="empty-list"/>
      <extensions/>
    </scm>
    <scriptPath>jenkins/$nome.Jenkinsfile</scriptPath>
    <lightweight>true</lightweight>
  </definition>
  <disabled>false</disabled>
</flow-definition>
"@
}

$tok = 'C:\Jenkins\secrets\apiToken'
$pw = if (Test-Path $tok) { (Get-Content $tok -Raw).Trim() } else { (Get-Content C:\Jenkins\secrets\adminPassword -Raw).Trim() }
$auth = "tieres:$pw"
$b = 'http://localhost:8080'
$cj = "$env:TEMP\cj-$PID.txt"
$cr = & curl.exe -s -c $cj -u $auth "$b/crumbIssuer/api/json" | ConvertFrom-Json
if (-not $cr) { throw 'nao consegui entrar na Jenkins (senha/token?)' }
$h = "$($cr.crumbRequestField): $($cr.crumb)"
foreach ($nome in $jobs.Keys) {
    $xml = "$env:TEMP\job-$nome-$PID.xml"
    [IO.File]::WriteAllText($xml, (New-JobXml $nome $jobs[$nome]), (New-Object Text.UTF8Encoding $false))
    $existe = & curl.exe -s -o NUL -w '%{http_code}' -u $auth "$b/job/$nome/api/json"
    $url = if ($existe -eq '200') { "$b/job/$nome/config.xml" } else { "$b/createItem?name=$nome" }
    $code = & curl.exe -s -o NUL -w '%{http_code}' -b $cj -u $auth -H $h -H 'Content-Type: application/xml' --data-binary "@$xml" $url
    "{0,-14} {1} ({2})" -f $nome, $(if ($existe -eq '200') { 'atualizado' } else { 'criado' }), $code
    Remove-Item $xml
}
Remove-Item $cj -ErrorAction SilentlyContinue
