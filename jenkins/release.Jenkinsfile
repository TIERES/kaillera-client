// Release do RetroArch TIERES (job "release" da Jenkins WE Camp).
//   completo: exe do fork (tag) + DLL do GitHub Release (tag) -> pacotes light/completo/graficos
//             -> archive.org -> atualizador do site -> deploy do wg-camp (main, com o card novo)
//   so-dll:   DLL do GitHub Release -> atualizador -> deploy do wg-camp
// Antes de cada publicacao o job para e espera aprovacao (botao na tela do build).
// Os scripts ficam em jenkins/lib (veja jenkins/README.md).
pipeline {
    agent none
    options {
        disableConcurrentBuilds()
        skipDefaultCheckout()
        buildDiscarder(logRotator(numToKeepStr: '30', artifactNumToKeepStr: '3'))
    }
    parameters {
        choice(name: 'MODO', choices: ['completo', 'so-dll'],
               description: 'completo: exe + DLL + pacotes + archive.org + atualizador. so-dll: so o DLL no atualizador.')
        string(name: 'DLL_TAG', defaultValue: '', trim: true,
               description: 'Tag do kaillera-client que ja tem GitHub Release (o CI compila quando a tag e criada). Ex.: v.TIERES.0.41')
        string(name: 'FORK_REF', defaultValue: '', trim: true,
               description: 'Tag do fork retroarch-k3-ffw (so no modo completo). Ex.: v1.16.0.K.FFW.TIERES.0.19')
        booleanParam(name: 'DEPLOY_WECAMP', defaultValue: true,
                     description: 'No fim, deploy do wg-camp (main). Faca o merge do card da pagina de downloads no main antes.')
        booleanParam(name: 'ENSAIO', defaultValue: false,
                     description: 'Ensaio: compila, monta os pacotes e simula atualizador e wg-camp, mas nao publica nada (aceita versao ja publicada).')
    }
    stages {
        stage('Conferir') {
            agent any
            steps {
                checkout scm
                withCredentials([usernamePassword(credentialsId: 'github-tieres', usernameVariable: 'GH_USER', passwordVariable: 'GH_TOKEN')]) {
                    powershell '''
                        $e = if ($env:ENSAIO -eq 'true') { @{ Ensaio = $true } } else { @{} }
                        .\\jenkins\\lib\\release-verificar.ps1 -Modo $env:MODO -DllTag $env:DLL_TAG -ForkRef $env:FORK_REF @e
                    '''
                }
                script {
                    currentBuild.description = (params.MODO == 'completo' ? "${params.FORK_REF} + ${params.DLL_TAG}" : "${params.DLL_TAG} (so DLL)") +
                                               (params.ENSAIO ? ' - ENSAIO' : '')
                }
            }
        }
        stage('DLL do GitHub Release') {
            agent any
            steps {
                withCredentials([usernamePassword(credentialsId: 'github-tieres', usernameVariable: 'GH_USER', passwordVariable: 'GH_TOKEN')]) {
                    powershell '.\\jenkins\\lib\\baixar-dll-release.ps1 -Tag $env:DLL_TAG -Saida saida\\dll'
                }
            }
        }
        stage('retroarch.exe') {
            when {
                beforeAgent true
                expression { params.MODO == 'completo' }
            }
            agent any
            steps {
                powershell '.\\jenkins\\lib\\compilar-fork.ps1 -Pasta C:\\w\\_fork -Ref $env:FORK_REF -Copiar saida\\exe'
            }
        }
        stage('Pacotes') {
            when {
                beforeAgent true
                expression { params.MODO == 'completo' }
            }
            agent any
            steps {
                powershell '''
                    $e = if ($env:ENSAIO -eq 'true') { @{ Ensaio = $true } } else { @{} }
                    .\\jenkins\\lib\\montar-pacote.ps1 -Exe saida\\exe\\retroarch.exe -Dll saida\\dll\\kailleraclient-x64.dll -Fork C:\\w\\_fork -Trabalho pacote -Saida saida\\pacote @e
                '''
                archiveArtifacts artifacts: 'saida/pacote/*.light.zip, saida/pacote/pacote.json', fingerprint: true
                script {
                    def p = readJSON file: 'saida/pacote/pacote.json'
                    def g = p.graficos.findAll { it.enviar }.collect { it.nome }
                    env.MSG_ARCHIVE = "Enviar ao archive.org (one-two-iso): ${p.light.nome} (md5 ${p.light.md5}) e ${p.completo.nome} (md5 ${p.completo.md5})" +
                                      (g ? " + graficos que mudaram: ${g.join(', ')}" : '') + '. Base: ' + p.base + '. Detalhes no log da etapa Pacotes.'
                    env.LIGHT = p.light.arquivo
                    env.PACOTE = p.novo
                }
            }
        }
        stage('Aprovar: archive.org') {
            when {
                beforeAgent true
                expression { params.MODO == 'completo' && !params.ENSAIO }
            }
            steps {
                timeout(time: 3, unit: 'DAYS') { input message: env.MSG_ARCHIVE, ok: 'Enviar ao archive.org' }
            }
        }
        stage('archive.org') {
            when {
                beforeAgent true
                expression { params.MODO == 'completo' && !params.ENSAIO }
            }
            agent any
            steps {
                withCredentials([usernamePassword(credentialsId: 'archive-org', usernameVariable: 'IA_ACCESS', passwordVariable: 'IA_SECRET')]) {
                    powershell '.\\jenkins\\lib\\publicar-archive.ps1 -Pacote saida\\pacote\\pacote.json'
                }
            }
        }
        stage('Atualizador (simulacao)') {
            agent any
            steps {
                powershell '''
                    $light = if ($env:MODO -eq 'completo') { $env:LIGHT } else { '' }
                    .\\jenkins\\lib\\publicar-atualizador.ps1 -Versao $env:DLL_TAG -Dlls saida\\dll -Light $light -Simular
                '''
            }
        }
        stage('Aprovar: atualizador') {
            when {
                beforeAgent true
                expression { !params.ENSAIO }
            }
            steps {
                timeout(time: 3, unit: 'DAYS') {
                    input message: "Publicar ${params.DLL_TAG}" + (params.MODO == 'completo' ? " + pacote ${env.PACOTE}" : ' (so o DLL)') +
                                   ' no atualizador? Os jogadores recebem na proxima vez que abrirem o Kaillera. Plano no log da etapa anterior.',
                          ok: 'Publicar no atualizador'
                }
            }
        }
        stage('Atualizador') {
            when {
                beforeAgent true
                expression { !params.ENSAIO }
            }
            agent any
            steps {
                withCredentials([sshUserPrivateKey(credentialsId: 'ssh-kaillera-deploy', keyFileVariable: 'CHAVE', usernameVariable: 'USUARIO')]) {
                    powershell '''
                        $light = if ($env:MODO -eq 'completo') { $env:LIGHT } else { '' }
                        .\\jenkins\\lib\\publicar-atualizador.ps1 -Versao $env:DLL_TAG -Dlls saida\\dll -Light $light
                    '''
                }
            }
        }
        stage('wg-camp (simulacao)') {
            when {
                beforeAgent true
                expression { params.DEPLOY_WECAMP }
            }
            agent any
            steps {
                withCredentials([usernamePassword(credentialsId: 'github-tieres', usernameVariable: 'GH_USER', passwordVariable: 'GH_TOKEN'),
                                 sshUserPrivateKey(credentialsId: 'ssh-kaillera-deploy', keyFileVariable: 'CHAVE', usernameVariable: 'USUARIO')]) {
                    powershell '.\\jenkins\\lib\\deploy-wecamp.ps1 -Ref main -Modo simular -Arquivo saida\\wecamp-commit.txt'
                }
                script { env.WECAMP_COMMIT = readFile('saida/wecamp-commit.txt').trim() }
            }
        }
        stage('Aprovar: wg-camp') {
            when {
                beforeAgent true
                expression { params.DEPLOY_WECAMP && !params.ENSAIO }
            }
            steps {
                timeout(time: 3, unit: 'DAYS') {
                    input message: "Deploy do wg-camp main (${env.WECAMP_COMMIT.substring(0, 7)}) no site? O que muda esta no log da etapa anterior.",
                          ok: 'Fazer o deploy'
                }
            }
        }
        stage('wg-camp') {
            when {
                beforeAgent true
                expression { params.DEPLOY_WECAMP && !params.ENSAIO }
            }
            agent any
            steps {
                withCredentials([sshUserPrivateKey(credentialsId: 'ssh-kaillera-deploy', keyFileVariable: 'CHAVE', usernameVariable: 'USUARIO')]) {
                    powershell '.\\jenkins\\lib\\deploy-wecamp.ps1 -Commit $env:WECAMP_COMMIT -Modo aplicar'
                }
            }
        }
    }
}
