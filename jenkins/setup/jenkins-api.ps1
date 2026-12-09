# Chamadas a Jenkins feitas no proprio notebook (localhost), com a senha lida de
# C:\Jenkins\secrets\adminPassword: a senha nunca sai da maquina nem aparece na saida.
#   jenkins-api.ps1 estado   -Job x [-Numero n]     -> "N|building|result|duracao_s|etapa"
#   jenkins-api.ps1 console  -Job x -Numero n [-Linhas 40]
#   jenkins-api.ps1 disparar -Job x [-Params 'BRANCH=master&LIMPO=false']
param([Parameter(Mandatory)][string]$Acao, [Parameter(Mandatory)][string]$Job, [int]$Numero = 0, [int]$Linhas = 40, [string]$Params = '', [string]$Xml = '')
$ProgressPreference = 'SilentlyContinue'
# token de API do tieres (se o Walter criou) tem preferencia: nao muda quando a senha muda
$tok = 'C:\Jenkins\secrets\apiToken'
$pw = if (Test-Path $tok) { (Get-Content $tok -Raw).Trim() } else { (Get-Content C:\Jenkins\secrets\adminPassword -Raw).Trim() }
$auth = "tieres:$pw"
$b = 'http://localhost:8080'
$alvo = if ($Numero -gt 0) { "$Numero" } else { 'lastBuild' }
switch ($Acao) {
    'estado' {
        $code = & curl.exe -s -o NUL -w '%{http_code}' -u $auth "$b/whoAmI/api/json"
        if ($code -ne '200') { "ERRO|auth $code"; exit 1 }
        $j = & curl.exe -s -f -g -u $auth "$b/job/$Job/$alvo/api/json?tree=number,result,building,duration"
        if (-not $j) { "SEM_BUILD"; exit 0 }
        $o = $j | ConvertFrom-Json
        $etapa = ''
        if ($o.building) {
            $t = & curl.exe -s -u $auth "$b/job/$Job/$($o.number)/consoleText"
            $m = [regex]::Matches(($t -join "`n"), '\{ \(([^)]+)\)')
            if ($m.Count) { $etapa = $m[$m.Count - 1].Groups[1].Value }
        }
        "{0}|{1}|{2}|{3}|{4}" -f $o.number, $o.building, $o.result, [int]($o.duration / 1000), $etapa
    }
    'credenciais' {
        # so id, tipo e descricao - nunca o valor
        $j = & curl.exe -s -f -g -u $auth "$b/credentials/store/system/domain/_/api/json?tree=credentials[id,typeName,description]" | ConvertFrom-Json
        $j.credentials | ForEach-Object { "{0} | {1} | {2}" -f $_.id, $_.typeName, $_.description }
    }
    'criar' {
        # cria ou atualiza o job a partir de um config.xml que esta no notebook
        if (-not (Test-Path $Xml)) { "sem arquivo $Xml"; exit 1 }
        $cj = "$env:TEMP\cj-$PID.txt"
        $cr = & curl.exe -s -c $cj -u $auth "$b/crumbIssuer/api/json" | ConvertFrom-Json
        $hc = "$($cr.crumbRequestField): $($cr.crumb)"
        $existe = & curl.exe -s -o NUL -w '%{http_code}' -u $auth "$b/job/$Job/api/json"
        $url = if ($existe -eq '200') { "$b/job/$Job/config.xml" } else { "$b/createItem?name=$Job" }
        "criar/atualizar ${Job}: " + (& curl.exe -s -o NUL -w '%{http_code}' -b $cj -u $auth -H $hc -H 'Content-Type: application/xml' --data-binary "@$Xml" $url)
        Remove-Item $cj -ErrorAction SilentlyContinue
    }
    'console' {
        $t = & curl.exe -s -u $auth "$b/job/$Job/$alvo/consoleText"
        ($t -split "`n") | Select-Object -Last $Linhas
    }
    'disparar' {
        $cj = "$env:TEMP\cj-$PID.txt"
        $cr = & curl.exe -s -c $cj -u $auth "$b/crumbIssuer/api/json" | ConvertFrom-Json
        $url = if ($Params) { "$b/job/$Job/buildWithParameters?$Params" } else { "$b/job/$Job/build" }
        "disparar: " + (& curl.exe -s -o NUL -w '%{http_code}' -b $cj -u $auth -H "$($cr.crumbRequestField): $($cr.crumb)" -X POST $url)
        Remove-Item $cj -ErrorAction SilentlyContinue
    }
}
