// Build de teste do retroarch.exe do fork (job "exe-fork"). Nao publica nada.
// Usa a mesma pasta do release (C:\w\_fork): os builds seguintes so recompilam o que mudou.
pipeline {
    agent any
    options {
        disableConcurrentBuilds()
        buildDiscarder(logRotator(numToKeepStr: '20', artifactNumToKeepStr: '3'))
        timeout(time: 4, unit: 'HOURS')
    }
    parameters {
        string(name: 'BRANCH', defaultValue: 'master', trim: true, description: 'Branch ou tag do TIERES/retroarch-k3-ffw')
        booleanParam(name: 'LIMPO', defaultValue: false, description: 'Apaga o que ja foi compilado (build do zero, ~25 min)')
    }
    stages {
        stage('Compilar') {
            steps {
                powershell '''
                    $l = if ($env:LIMPO -eq 'true') { @{ Limpo = $true } } else { @{} }
                    .\\jenkins\\lib\\compilar-fork.ps1 -Pasta C:\\w\\_fork -Ref $env:BRANCH -Copiar saida @l
                '''
                script { currentBuild.description = params.BRANCH }
            }
        }
    }
    post {
        success { archiveArtifacts artifacts: 'saida/retroarch.exe, saida/retroarch.txt', fingerprint: true }
    }
}
