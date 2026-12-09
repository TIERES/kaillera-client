// Deploy do site wg-camp (job "deploy-wecamp" da Jenkins WE Camp).
// Simula (mostra o que muda), espera aprovacao e aplica. O servidor baixa o codigo do GitHub,
// faz backup dos arquivos trocados + banco, copia, recarrega (HUP) e testa as paginas; se falhar, desfaz.
pipeline {
    agent none
    options {
        disableConcurrentBuilds()
        skipDefaultCheckout()
        buildDiscarder(logRotator(numToKeepStr: '50'))
    }
    parameters {
        string(name: 'REF', defaultValue: 'main', trim: true, description: 'Branch, tag ou commit do TIERES/wg-camp')
        booleanParam(name: 'FORCAR', defaultValue: false,
                     description: 'Sobrescreve arquivos que alguem alterou direto no servidor (fora do git). Use so se tiver certeza.')
    }
    stages {
        stage('Simular') {
            agent any
            steps {
                checkout scm
                withCredentials([usernamePassword(credentialsId: 'github-tieres', usernameVariable: 'GH_USER', passwordVariable: 'GH_TOKEN'),
                                 sshUserPrivateKey(credentialsId: 'ssh-kaillera-deploy', keyFileVariable: 'CHAVE', usernameVariable: 'USUARIO')]) {
                    powershell '''
                        $f = if ($env:FORCAR -eq 'true') { @{ Forcar = $true } } else { @{} }
                        .\\jenkins\\lib\\deploy-wecamp.ps1 -Ref $env:REF -Modo simular -Arquivo saida\\wecamp-commit.txt @f
                    '''
                }
                script {
                    env.WECAMP_COMMIT = readFile('saida/wecamp-commit.txt').trim()
                    currentBuild.description = "${params.REF} ${env.WECAMP_COMMIT.substring(0, 7)}"
                }
            }
        }
        stage('Aprovar') {
            steps {
                timeout(time: 3, unit: 'DAYS') {
                    input message: "Deploy do wg-camp ${params.REF} (${env.WECAMP_COMMIT.substring(0, 7)}) no site? O que muda esta no log da etapa Simular.",
                          ok: 'Fazer o deploy'
                }
            }
        }
        stage('Aplicar') {
            agent any
            steps {
                withCredentials([sshUserPrivateKey(credentialsId: 'ssh-kaillera-deploy', keyFileVariable: 'CHAVE', usernameVariable: 'USUARIO')]) {
                    powershell '''
                        $f = if ($env:FORCAR -eq 'true') { @{ Forcar = $true } } else { @{} }
                        .\\jenkins\\lib\\deploy-wecamp.ps1 -Commit $env:WECAMP_COMMIT -Modo aplicar @f
                    '''
                }
            }
        }
    }
}
