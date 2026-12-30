// Release do RetroArch TIERES (job "release" da Jenkins WE Camp).
//   tags:     a Jenkins cria no GitHub as que faltam (DLL: tag no master + espera o CI publicar o
//             Release; fork: commit do version.all + tag) - em branco, a seguinte se o master mudou
//   completo: exe do fork (tag) + DLL do GitHub Release (tag) -> pacotes light/completo/graficos
//             -> zips no servidor do WE Camp -> atualizador do site (o card da pagina inicial ja segue o pacote)
//             (o servidor leva os zips ao archive.org depois; o job nao espera)
//             -> o completo fica guardado na Jenkins (C:\Jenkins\cache\pacote-base, so o ultimo) como base do proximo
//             -> NOVIDADES no card (se preenchido; em branco ficam as anteriores) -> deploy do wg-camp (main)
//   so-dll:   DLL do GitHub Release -> atualizador -> deploy do wg-camp
// Vai do inicio ao fim sem parar para perguntar; cada publicacao e simulada antes (e para o job se algo
// estiver errado). Para conferir sem publicar nada, use ENSAIO.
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
               description: 'completo: exe + DLL + pacotes + atualizador (o servidor leva os zips ao archive.org depois). so-dll: so o DLL no atualizador.')
        string(name: 'DLL_TAG', defaultValue: '', trim: true,
               description: 'Tag do kaillera-client. Em branco: a Jenkins usa a ultima se o master nao mudou, senao cria a seguinte (ex.: v.TIERES.0.42). Tag que ainda nao existe: a Jenkins cria no master e espera o CI publicar o Release.')
        string(name: 'FORK_REF', defaultValue: '', trim: true,
               description: 'Tag do fork retroarch-k3-ffw (so no modo completo). Em branco: a Jenkins usa a ultima se o master nao mudou, senao cria a seguinte. Tag que ainda nao existe: a Jenkins faz o commit do version.all no master e cria a tag. Ex.: v1.16.0.K.FFW.TIERES.0.20')
        text(name: 'NOVIDADES', defaultValue: '',
             description: 'Novidades desta versao para o card do RetroArch na pagina inicial do WE Camp (so no modo completo). O card mostra: Baixe o RetroArch FFW TIERES 0.N completo, novidades: + este texto (a versao entra sozinha). Uma linha = um paragrafo, texto puro (sem HTML), ate 20 paragrafos de 2000 caracteres. Em branco: o card mantem as novidades da versao anterior.')
        booleanParam(name: 'DEPLOY_WECAMP', defaultValue: true,
                     description: 'No fim, deploy do wg-camp (main). A versao e o link do card ja seguem o pacote publicado; o texto fixo do card so muda por commit no main.')
        booleanParam(name: 'ENSAIO', defaultValue: false,
                     description: 'Ensaio: compila, monta os pacotes e simula atualizador e wg-camp, mas nao publica nada (aceita versao ja publicada).')
    }
    stages {
        stage('Tags') {
            agent any
            steps {
                checkout scm
                withCredentials([usernamePassword(credentialsId: 'github-tieres', usernameVariable: 'GH_USER', passwordVariable: 'GH_TOKEN')]) {
                    powershell '''
                        $e = if ($env:ENSAIO -eq 'true') { @{ Ensaio = $true } } else { @{} }
                        .\\jenkins\\lib\\criar-tags.ps1 -Modo $env:MODO -DllTag $env:DLL_TAG -ForkRef $env:FORK_REF -Saida saida\\tags.json @e
                    '''
                }
                script {
                    def t = readJSON file: 'saida/tags.json'
                    env.TAG_DLL = t.dll
                    env.TAG_FORK = t.fork ?: ''
                    currentBuild.description = (params.MODO == 'completo' ? "${env.TAG_FORK} + ${env.TAG_DLL}" : "${env.TAG_DLL} (so DLL)") +
                                               (params.ENSAIO ? ' - ENSAIO' : '')
                }
            }
        }
        stage('Conferir') {
            agent any
            steps {
                withCredentials([usernamePassword(credentialsId: 'github-tieres', usernameVariable: 'GH_USER', passwordVariable: 'GH_TOKEN')]) {
                    powershell '''
                        $e = if ($env:ENSAIO -eq 'true') { @{ Ensaio = $true } } else { @{} }
                        .\\jenkins\\lib\\release-verificar.ps1 -Modo $env:MODO -DllTag $env:TAG_DLL -ForkRef $env:TAG_FORK -Novidades $env:NOVIDADES @e
                    '''
                }
            }
        }
        stage('DLL do GitHub Release') {
            agent any
            steps {
                withCredentials([usernamePassword(credentialsId: 'github-tieres', usernameVariable: 'GH_USER', passwordVariable: 'GH_TOKEN')]) {
                    powershell '.\\jenkins\\lib\\baixar-dll-release.ps1 -Tag $env:TAG_DLL -Saida saida\\dll'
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
                powershell '.\\jenkins\\lib\\compilar-fork.ps1 -Pasta C:\\w\\_fork -Ref $env:TAG_FORK -Copiar saida\\exe'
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
                    echo "Para o servidor (e dele para o archive.org): ${p.light.nome} (md5 ${p.light.md5}) e ${p.completo.nome} (md5 ${p.completo.md5})" +
                         (g ? " + graficos que mudaram: ${g.join(', ')}" : '') + '. Base: ' + p.base + '.'
                    env.LIGHT = p.light.arquivo
                    env.PACOTE = p.novo
                }
            }
        }
        stage('Atualizador (simulacao)') {
            agent any
            steps {
                powershell '''
                    $light = if ($env:MODO -eq 'completo') { $env:LIGHT } else { '' }
                    .\\jenkins\\lib\\publicar-atualizador.ps1 -Versao $env:TAG_DLL -Dlls saida\\dll -Light $light -Simular
                '''
            }
        }
        stage('Zips no servidor') {
            when {
                beforeAgent true
                expression { params.MODO == 'completo' && !params.ENSAIO }
            }
            agent any
            steps {
                withCredentials([sshUserPrivateKey(credentialsId: 'ssh-kaillera-deploy', keyFileVariable: 'CHAVE', usernameVariable: 'USUARIO')]) {
                    powershell '.\\jenkins\\lib\\publicar-zips.ps1 -Pacote saida\\pacote\\pacote.json'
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
                        .\\jenkins\\lib\\publicar-atualizador.ps1 -Versao $env:TAG_DLL -Dlls saida\\dll -Light $light
                        if ($env:MODO -eq 'completo') { .\\jenkins\\lib\\guardar-pacote.ps1 -Pacote saida\\pacote\\pacote.json }
                    '''
                }
            }
        }
        stage('Novidades no site') {
            when {
                beforeAgent true
                expression { params.MODO == 'completo' && !params.ENSAIO && params.NOVIDADES?.trim() }
            }
            agent any
            steps {
                withCredentials([sshUserPrivateKey(credentialsId: 'ssh-kaillera-deploy', keyFileVariable: 'CHAVE', usernameVariable: 'USUARIO')]) {
                    powershell '.\\jenkins\\lib\\publicar-novidades.ps1 -Pacote $env:PACOTE -Texto $env:NOVIDADES'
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
