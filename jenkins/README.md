# Jenkins WE Camp

A Jenkins roda no notebook do broadcaster (Windows, serviço `jenkins`, usuário local `.\jenkins`,
prioridade abaixo do normal). Ela compila o `retroarch.exe` do fork e o `kailleraclient.dll`, monta os
pacotes do RetroArch TIERES e do broadcaster e publica no archive.org, no atualizador e no site.
Acesso: túnel SSH até o notebook e `http://localhost:8080`.

Toda etapa que compila espera acabar qualquer transmissão (`retroarch`/`ffmpeg` rodando no notebook),
e o envio ao archive.org também (usa o mesmo upload da internet das lives).

## Jobs

| Job | O que faz | Publica? |
|---|---|---|
| `release` | Release completo ou só do DLL (veja abaixo) | sim, com aprovação antes de cada passo |
| `broadcaster` | DLL + exe dos branches `feature/wecamp-broadcaster` → zip do broadcaster → archive.org → site | sim, com aprovação |
| `deploy-wecamp` | Deploy do wg-camp: simula, espera aprovação, aplica | sim, com aprovação |
| `exe-fork` | Build de teste do `retroarch.exe` (branch/tag) | não |
| `dll-teste` | Build de teste do DLL x64 + x86 como o CI | não |

Os Jenkinsfiles e os scripts ficam aqui (`jenkins/*.Jenkinsfile`, `jenkins/lib/*.ps1`); a Jenkins lê
do GitHub a cada build. Para mudar um passo, mude o script e faça o push.

## Release

Antes:

1. **DLL**: crie a tag `v.TIERES.0.N` no kaillera-client. O CI do GitHub compila e publica o Release.
2. **Fork** (modo completo): commit "Versão 1.16.0.K.FFW.TIERES.0.N" (version.all etc.) e tag
   `v1.16.0.K.FFW.TIERES.0.N` no retroarch-k3-ffw.
3. **Card**: o texto da página de downloads do wg-camp é escrito à mão; faça o merge no `main`.

Depois rode o job `release` com `MODO`, `DLL_TAG` e `FORK_REF`:

| Etapa | |
|---|---|
| Conferir | tags existem no GitHub; a versão ainda não está no archive.org |
| DLL do GitHub Release | baixa x64/x86 e confere `N02 <tag>` |
| retroarch.exe | compila a tag em `C:\w\_fork` (incremental) e confere a versão |
| Pacotes | base = pacote que o site serve hoje (archive.org, cache em `C:\Jenkins\cache`), troca exe + DLL, roda o `empacotar.ps1` do fork, confere o light, compara os gráficos, Defender |
| **Aprovar** → archive.org | envia light + completo (+ gráficos que mudaram) e espera o md5 |
| Atualizador (simulação) → **Aprovar** → Atualizador | mesmo cálculo do `deploy/publish_release.sh`; envia só o que o site não tem |
| wg-camp (simulação) → **Aprovar** → wg-camp | deploy do `main` (o card novo) |

O post no Telegram continua com o Walter.

## Servidor (kaillera)

A Jenkins entra como `deploy`, um usuário sem shell. A chave dele só roda `/usr/local/bin/wecamp-deploy-gate`
(`ajuda` lista os comandos), e o sudo só permite três programas root:

- `wecamp-publicar`: atualizador. Usa cópias root dos `publish_update.sh`/`publish_pacote.sh` e confere
  a versão dentro das DLLs.
- `wecamp-deploy-site`: deploy do wg-camp. Baixa o commit do próprio GitHub (a Jenkins só escolhe o
  commit), copia só `app/`, `deploy/` e os arquivos da raiz, faz backup em
  `backup-<data>-jenkins-<commit>` (arquivos + banco), HUP e testa `/`, `/ao-vivo`, `/torneios/`.
  Se falhar, desfaz. Recusa se alguém alterou o servidor fora do git, se o `requirements.txt` mudou
  ou se houver erro de sintaxe; espera se houver envio ao archive.org em andamento.
- `wecamp-broadcaster-pacote`: aponta o "Baixar a última versão" de `/admin/transmissoes`
  depois de conferir o md5 no archive.org.

Instalação/atualização (como root no kaillera, com os arquivos de `servidor/` numa pasta):
`bash criar-usuario-deploy.sh ["<chave pública>"]`. Rode de novo quando mudar algum arquivo de
`servidor/` ou os `publish_*.sh` do wg-camp. Auditoria: `journalctl -t wecamp-deploy`.

## Notebook

- `setup/instalar-jenkins.ps1`: Java 21, Git e Jenkins (serviço WinSW, configuração em
  `C:\Jenkins\casc\jenkins.yaml`, senha do `tieres` em `C:\Jenkins\secrets\adminPassword`).
- `setup/instalar-ferramentas.ps1`: MSYS2 (cópia do `C:\msys64` do PC do Walter, mesmo gcc/SDL2 das
  versões publicadas) e Visual Studio 2022 Build Tools (v142 do CI + v143 + SDK 26100).
- `setup/criar-jobs.ps1 -Branch master`: cria/atualiza os jobs acima.
- `setup/jenkins-api.ps1`: chamadas à Jenkins de dentro do notebook (a senha não sai de lá).

Credenciais da Jenkins (Gerenciar Jenkins → Credentials): `github-tieres`, `archive-org`,
`ssh-kaillera-deploy`. Ficam no cofre da Jenkins, não no `jenkins.yaml`: um bloco `credentials:`
lá substituiria as criadas pela tela a cada reinício.
