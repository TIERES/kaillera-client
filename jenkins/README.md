# Jenkins WE Camp

A Jenkins roda no notebook do broadcaster (Windows, serviço `jenkins`, usuário local `.\jenkins`,
prioridade abaixo do normal). Ela compila o `retroarch.exe` do fork e o `kailleraclient.dll`, monta os
pacotes do RetroArch TIERES e do broadcaster e publica no archive.org, no atualizador e no site.
Acesso: https://jenkins.wgs.dev.br (senha extra do Caddy e depois o login da Jenkins; veja
"Acesso pela internet"). Na rede de casa também funciona o túnel SSH até o notebook e
`http://localhost:8080`.

Nenhum job espera acabar as transmissões (Walter, 2026-12-30): a prioridade baixa deixa a CPU para as lives, e cada
broadcaster só troca os arquivos dele quando não tem nada no ar.

## Jobs

| Job | O que faz | Publica? |
|---|---|---|
| `release` | Release completo ou só do DLL (veja abaixo) | sim (`ENSAIO` só confere) |
| `broadcaster` | DLL + exe dos branches `feature/wecamp-broadcaster` → zips do broadcaster → servidor kaillera, e o job termina. Os broadcasters se atualizam de lá em até 30 min; o servidor leva a versão ao archive.org | sim (`SO_MONTAR` só monta os zips, para testar) |
| `deploy-wecamp` | Deploy do wg-camp: simula e aplica | sim |
| `exe-fork` | Build de teste do `retroarch.exe` (branch/tag) | não |
| `dll-teste` | Build de teste do DLL x64 + x86 como o CI | não |

Nenhum job para no meio esperando alguém clicar: cada um vai do início ao fim sozinho. Antes de
publicar, cada passo é simulado e, se algo estiver errado, o job para com erro (nada é publicado).

Os Jenkinsfiles e os scripts ficam aqui (`jenkins/*.Jenkinsfile`, `jenkins/lib/*.ps1`); a Jenkins lê
do GitHub a cada build. Para mudar um passo, mude o script e faça o push.

## Release

Antes: só o merge do que vai sair no `master` do kaillera-client e do fork. A Jenkins cria as tags.

- **Tags**: `DLL_TAG` e `FORK_REF` podem ficar em branco.
  - Em branco: a Jenkins usa a última tag se o `master` não mudou desde ela. Se mudou, cria a seguinte
    (0.41 → 0.42).
  - Tag informada que ainda não existe: a Jenkins cria. No DLL, a tag anotada vai no `master` e o job espera o
    CI publicar o GitHub Release. No fork, a Jenkins faz o commit "Versão 1.16.0.K.FFW.TIERES.0.N" no
    `version.all` do `master` e cria a tag nele.
  - Tag que já existe: a Jenkins usa.
  - Tudo pela API do GitHub, com a credencial `github-tieres`, que precisa de "Contents: write" nos dois repos.
- **Card**: não precisa mexer. A versão, os links dos zips e o plugin dos cards da página inicial
  seguem o pacote que o atualizador serve (`public.published_package` no wg-camp). As novidades vão no
  parâmetro `NOVIDADES`.

Rode o job `release` com `MODO` e, se quiser, `NOVIDADES`: uma linha por parágrafo, texto puro, até 20
parágrafos de 2000 caracteres. A descrição do card completo fica "Baixe o RetroArch FFW TIERES 0.N completo,
novidades: " + o texto, com a versão publicada. Com `NOVIDADES` em branco, o card mantém as novidades da
versão anterior. Enquanto nenhuma tiver sido gravada, vale a descrição padrão do template, que muda por commit no `main`.

| Etapa | |
|---|---|
| Tags | cria as que faltam (veja acima); com `ENSAIO` só mostra o que criaria e usa as últimas que existem |
| Conferir | tags existem no GitHub; a versão ainda não está no archive.org |
| DLL do GitHub Release | baixa x64/x86 e confere `N02 <tag>` |
| retroarch.exe | compila a tag em `C:\w\_fork` (incremental) e confere a versão |
| Pacotes | base = pacote que o site serve hoje (archive.org, cache em `C:\Jenkins\cache`), troca exe + DLL, roda o `empacotar.ps1` do fork, confere o light, compara os gráficos, Defender |
| Atualizador (simulação) | confere tudo o que o Atualizador vai publicar, sem enviar |
| Zips no servidor | manda light + completo (+ gráficos que mudaram) ao kaillera, que os serve e leva ao archive.org depois (veja "Zips do release") |
| Atualizador | mesmo cálculo do `deploy/publish_release.sh`; envia só o que o site não tem |
| Novidades no site | só com `NOVIDADES` no modo completo: grava a descrição do card da versão nova (o Conferir já mostra os parágrafos) |
| wg-camp (simulação) → wg-camp | deploy do `main` (o card novo) |

Com `ENSAIO`, o job compila, monta os pacotes e simula o atualizador e o wg-camp, sem publicar nada.

O post no Telegram continua com o Walter.

## Servidor (kaillera)

A Jenkins entra como `deploy`, um usuário sem shell. A chave dele só roda `/usr/local/bin/wecamp-deploy-gate`
(`ajuda` lista os comandos), e o sudo só permite cinco programas root:

- `wecamp-publicar`: atualizador. Usa cópias root dos `publish_update.sh`/`publish_pacote.sh` e confere
  a versão dentro das DLLs.
- `wecamp-deploy-site`: deploy do wg-camp. Baixa o commit do próprio GitHub (a Jenkins só escolhe o
  commit), copia só `app/`, `deploy/` e os arquivos da raiz, faz backup em
  `backup-<data>-jenkins-<commit>` (arquivos + banco), HUP e testa `/`, `/ao-vivo`, `/torneios/`.
  Se falhar, desfaz. Recusa se alguém alterou o servidor fora do git, se o `requirements.txt` mudou
  ou se houver erro de sintaxe; espera se houver envio ao archive.org em andamento.
- `wecamp-broadcaster-pacote`: publica o pacote do broadcaster (veja abaixo).
- `wecamp-release-zips`: recebe os zips do release (veja abaixo).
- `wecamp-novidades <versao>`: grava as novidades (stdin) em `site_settings.novidades_pacote`.
  Só aceita a versão do pacote que o atualizador serve. Com o texto vazio, apaga as novidades.

### Zips do release

O `release` também não espera o archive.org:

1. A Jenkins manda os zips e um `zips.json` ao staging e chama `zips <pacote>`. O servidor confere e guarda em
   `/var/www/arena17/release/<pacote>/`.
2. O atualizador passa a servir a versão. O card da página inicial aponta para
   `https://we2002.wgs.dev.br/updates/release/<pacote>/<zip>` enquanto o pacote estiver em `instance/release-envio.json`.
3. O `wecamp-release-envio.timer` (a cada 2 min) envia ao archive.org, só pacotes que o atualizador já serviu: um
   release que para no meio não deixa nada lá, e o build seguinte troca os zips dele no servidor.
4. Com o md5 de tudo confirmado, os links voltam para o archive.org e a cópia do servidor é excluída. Quem ainda
   abrir o link antigo é redirecionado.

Os downloads passam pelo `wecamp-release-servidor` (`127.0.0.1:8011`, atrás do Caddy), que limita a soma deles a
3 MB/s para não atrapalhar as partidas (`LIMITE`, no arquivo). O envio ao archive.org fica em até 2 MB/s.
Andamento: `journalctl -u wecamp-release-envio`. Teste: `servidor/testes/testar-release-zips.py`.

### Pacote do broadcaster

O archive.org chega a levar horas para confirmar um arquivo, então a Jenkins não espera por ele:

1. O job `broadcaster` manda o zip completo, o light e o `broadcaster-light.json` para o staging e chama
   `publicar-broadcaster <versao>`.
2. O servidor confere os três e os põe em `/var/www/arena17/broadcaster`, que o Caddy serve em
   `https://we2002.wgs.dev.br/updates/broadcaster/`. O "Baixar a última versão" passa a apontar para lá. O job termina.
3. Os broadcasters leem o manifesto de lá e se atualizam.
4. O `wecamp-broadcaster-envio.timer` (a cada 2 min, usuário `arena17`) envia ao archive.org o light, o completo e o
   `broadcaster.zip`; com o light confirmado, também o manifesto (os agentes anteriores a esta mudança leem de lá).
   O estado fica em `instance/broadcaster-envio.json`: queda, reinício ou deploy no meio não perdem nada. O que não
   for confirmado em 12 h é enviado de novo.
5. Com o md5 de tudo confirmado, os links passam para o archive.org e os zips do servidor são excluídos. O manifesto fica.

Uma versão nova publicada antes da confirmação da anterior toma o lugar dela (a anterior pode não chegar ao archive.org).
Andamento: `/admin/transmissoes` ou `journalctl -u wecamp-broadcaster-envio`.

Instalação/atualização (como root no kaillera, com os arquivos de `servidor/` numa pasta):
`bash criar-usuario-deploy.sh ["<chave pública>"]`. Rode de novo quando mudar algum arquivo de
`servidor/` ou os `publish_*.sh` do wg-camp. Auditoria: `journalctl -t wecamp-deploy`.

## Acesso pela internet (jenkins.wgs.dev.br)

O notebook fica atrás do roteador, então é ele que abre a conexão: o serviço `jenkins-tunel`
(WinSW, roda como LOCAL SERVICE) mantém um `ssh -R` até o kaillera-vin, que expõe a Jenkins em
`127.0.0.1:18080` de lá. O Caddy do kaillera-vin responde `https://jenkins.wgs.dev.br`
(certificado Let's Encrypt automático), pede a senha extra e repassa para essa porta.

```
navegador --https--> Caddy (kaillera-vin) --> 127.0.0.1:18080 ==ssh -R==> notebook 127.0.0.1:8080 (Jenkins)
```

- Senha extra: usuário `tieres`; o texto fica em `/root/jenkins-senha-extra.txt` no kaillera-vin.
  Trocar: `ssh kaillera-vin sudo jenkins-senha-extra.sh` (aleatória) ou
  `ssh -t kaillera-vin sudo jenkins-senha-extra.sh --escolher`. O Caddy apaga o cabeçalho
  `Authorization` antes de repassar (senão a Jenkins tentaria usar essa senha como login dela),
  então a API da Jenkins com usuário/token não funciona por esse endereço; use `setup/jenkins-api.ps1`
  no notebook.
- Usuário `jenkins-tunel` no kaillera-vin: sem shell, sem terminal, só pode abrir `-R` na porta
  18080 (`/etc/ssh/sshd_config.d/90-jenkins-tunel.conf` + opções na chave).
- Se o notebook desligar ou o túnel cair, a página mostra "Jenkins fora do ar". O serviço reconecta
  sozinho (15 s, 30 s, depois a cada 60 s). Logs: `C:\Jenkins\tunel\logs`.
- A URL da Jenkins (`unclassified.location.url` no `jenkins.yaml`) é `https://jenkins.wgs.dev.br/`;
  mude no `jenkins.yaml`, não na tela (o JCasC sobrescreve).

Instalação:
1. kaillera-vin (root): copiar o binário do Caddy para `/tmp/caddy` (o mesmo da produção) e rodar
   `servidor/kaillera-vin/instalar-caddy.sh`. Ele cria o serviço `caddy`, libera http/https no
   firewalld e gera a senha extra se ainda não existir. Na Oracle Cloud, liberar TCP 80 e 443 na
   Security List. DNS: registro A `jenkins` apontando para o IP do kaillera-vin.
2. Notebook (administrador): `setup/instalar-tunel-jenkins.ps1`. Cria a chave em
   `C:\Jenkins\tunel` e o serviço (parado) e mostra a chave pública.
3. kaillera-vin (root): `criar-usuario-tunel.sh "<chave pública>"` (de `servidor/kaillera-vin/`).
4. Notebook: `setup/instalar-tunel-jenkins.ps1 -Iniciar`.

## Notebook

- `setup/instalar-jenkins.ps1`: Java 25, Git e Jenkins (serviço WinSW, configuração em
  `C:\Jenkins\casc\jenkins.yaml`, senha do `tieres` em `C:\Jenkins\secrets\adminPassword`).
- `setup/instalar-ferramentas.ps1`: MSYS2 (cópia do `C:\msys64` do PC do Walter, mesmo gcc/SDL2 das
  versões publicadas) e Visual Studio 2022 Build Tools (v142 do CI + v143 + SDK 26100).
- `setup/criar-jobs.ps1 -Branch master`: cria/atualiza os jobs acima.
- `setup/jenkins-api.ps1`: chamadas à Jenkins de dentro do notebook (a senha não sai de lá).

Credenciais da Jenkins (Gerenciar Jenkins → Credentials): `github-tieres`, `archive-org`,
`ssh-kaillera-deploy`. Ficam no cofre da Jenkins, não no `jenkins.yaml`: um bloco `credentials:`
lá substituiria as criadas pela tela a cada reinício.
