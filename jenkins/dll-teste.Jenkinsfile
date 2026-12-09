// Build de teste do kailleraclient.dll (job "dll-teste"): x64 e x86 como o CI (toolset v142,
// GIT_REVISION = git describe). Nao publica nada; a DLL oficial continua vindo do GitHub Release.
pipeline {
    agent any
    options {
        disableConcurrentBuilds()
        buildDiscarder(logRotator(numToKeepStr: '20', artifactNumToKeepStr: '5'))
    }
    parameters {
        string(name: 'BRANCH', defaultValue: 'master', trim: true, description: 'Branch ou tag do TIERES/kaillera-client')
    }
    stages {
        stage('Compilar') {
            steps {
                powershell '.\\jenkins\\lib\\compilar-dll.ps1 -Pasta C:\\w\\_kc -Ref $env:BRANCH -Copiar saida'
                script { currentBuild.description = params.BRANCH }
            }
        }
    }
    post {
        success { archiveArtifacts artifacts: 'saida/*.dll', fingerprint: true }
    }
}
