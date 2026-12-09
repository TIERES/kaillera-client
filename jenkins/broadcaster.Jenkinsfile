// Versao nova do WE Camp Broadcaster (job "broadcaster" da Jenkins WE Camp).
// Compila a DLL e o retroarch.exe dos branches feature/wecamp-broadcaster, gera o zip com o
// tools/broadcaster/atualizar-pacote.ps1 do branch e, depois da aprovacao, envia ao archive.org
// (versao + broadcaster.zip) e aponta o "Baixar a ultima versao" de /admin/transmissoes para ela.
pipeline {
    agent none
    options {
        disableConcurrentBuilds()
        skipDefaultCheckout()
        buildDiscarder(logRotator(numToKeepStr: '20', artifactNumToKeepStr: '2'))
    }
    parameters {
        string(name: 'VERSAO', defaultValue: '', trim: true,
               description: 'Em branco: a data de hoje (aaaa.MM.dd, depois -2, -3...). Letras, numeros, . _ -')
        booleanParam(name: 'AGENTE', defaultValue: false,
                     description: 'Troca tambem agent.ps1, instalar-agente.ps1, autorizar-youtube.cmd e start-broadcast.cmd pelos do branch')
        string(name: 'KC_REF', defaultValue: 'feature/wecamp-broadcaster', trim: true, description: 'Branch do kaillera-client (DLL)')
        string(name: 'FORK_REF', defaultValue: 'feature/wecamp-broadcaster', trim: true, description: 'Branch do retroarch-k3-ffw (exe)')
    }
    stages {
        stage('DLL do broadcaster') {
            agent any
            steps {
                checkout scm
                powershell '.\\jenkins\\lib\\compilar-dll.ps1 -Pasta C:\\w\\_kc-broadcaster -Ref $env:KC_REF -Broadcaster -Copiar saida\\dll'
            }
        }
        stage('retroarch.exe do broadcaster') {
            agent any
            steps {
                powershell '.\\jenkins\\lib\\compilar-fork.ps1 -Pasta C:\\w\\_fork-broadcaster -Ref $env:FORK_REF -Marcador WECAMP_STREAM_URL -Copiar saida\\exe'
            }
        }
        stage('Pacote') {
            agent any
            steps {
                powershell '''
                    $a = @{ Kc = 'C:\\w\\_kc-broadcaster'; Exe = 'saida\\exe\\retroarch.exe'; Dll = 'saida\\dll\\kailleraclient-x64.dll'; Saida = 'saida\\broadcaster' }
                    if ($env:VERSAO) { $a.Versao = $env:VERSAO }
                    if ($env:AGENTE -eq 'true') { $a.Agente = $true }
                    .\\jenkins\\lib\\montar-broadcaster.ps1 @a
                '''
                archiveArtifacts artifacts: 'saida/broadcaster/*.zip, saida/broadcaster/broadcaster.json', fingerprint: true
                script {
                    def b = readJSON file: 'saida/broadcaster/broadcaster.json'
                    env.BC_MSG = "Publicar ${b.nome} (md5 ${b.md5})? Vai para o archive.org como versao e como broadcaster/broadcaster.zip, e o site passa a oferecer essa versao em /admin/transmissoes."
                    currentBuild.description = "broadcaster ${b.versao}"
                }
            }
        }
        stage('Aprovar') {
            steps {
                timeout(time: 3, unit: 'DAYS') { input message: env.BC_MSG, ok: 'Publicar' }
            }
        }
        stage('Publicar') {
            agent any
            steps {
                withCredentials([usernamePassword(credentialsId: 'archive-org', usernameVariable: 'IA_ACCESS', passwordVariable: 'IA_SECRET'),
                                 sshUserPrivateKey(credentialsId: 'ssh-kaillera-deploy', keyFileVariable: 'CHAVE', usernameVariable: 'USUARIO')]) {
                    powershell '.\\jenkins\\lib\\publicar-broadcaster.ps1 -Info saida\\broadcaster\\broadcaster.json'
                }
            }
        }
    }
}
