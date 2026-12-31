# broadcaster

O broadcaster assiste uma partida do WE Camp pelo Watch Live e manda o jogo, com
imagem e som, para o YouTube. Fora isso, ele também pode gravar num arquivo.

Ele é feito de duas peças:

- o `retroarch.exe` do branch `feature/wecamp-broadcaster` do `retroarch-k3-ffw`;
- a `kailleraclient.dll` deste branch, compilada com `build.bat`.

Roda sem janela, sem placa de som e sem controle. Funciona até por SSH, sem
ninguém logado na máquina.

## Como funciona

1. O `start-broadcast.cmd` define as variáveis `WECAMP_*` e abre o RetroArch já
   com a ISO da partida.
2. No primeiro frame, o fork carrega a DLL.
3. A DLL roda em modo headless: sem janela, ela entra no Watch Live da sessão,
   pelo módulo de Playback.
4. Quando o jogo do Watch Live começa, o driver de gravação `wecamp` do fork
   (`record/drivers/record_wecamp.c`) abre o `ffmpeg.exe`. O ffmpeg recebe as
   imagens do core e o áudio por dois named pipes e envia H.264/AAC em FLV para
   a URL, que pode ser RTMP ou um arquivo.
5. O ffmpeg é alimentado no ritmo do relógio. Se o input ao vivo atrasar, a
   transmissão segue com a última imagem e silêncio, em vez de travar.
   - **Folga (desde 2026-12-09):** quando o broadcaster alcança o ao vivo (a
     partida teve lag e comeu o atraso dele), a DLL não volta a andar a cada lote
     de ~0,3 s que chega. Isso dava imagem congelada e silêncio várias vezes por
     segundo, até o fim da live, mesmo depois de a conexão dos jogadores
     normalizar. Ela faz uma pausa só, até juntar `WECAMP_WATCH_BUFFER_S`
     segundos de comandos (padrão 5; 0 desliga), e segue com essa folga, que
     absorve os lags curtos seguintes.
   - Cada pausa vai para `logs\folga.log`, com a sessão, o quadro e a duração.
     No fim vai o total.
   - Linhas de chat (os `[SYNC]`) também não seguram mais a reprodução: antes, a
     DLL esperava 700 bytes à frente de cada uma, ou seja, dezenas de quadros.
     Colado no ao vivo, isso parava a cada chat. Agora ela espera só o registro
     inteiro.
   - Teste: `tools\watch_folga_test`.
6. Quando a sessão termina, o fork fecha o ffmpeg com calma, para a live
   terminar direito, e o RetroArch sai.
7. Se a sessão não começar em 120 s (`WECAMP_BROADCASTER_START_TIMEOUT`), o
   RetroArch também sai.

## Agente (`agent\`): o que transmitir, YouTube e ISOs

Quem decide o que vai para o YouTube é o wg-camp (`app/broadcaster.py`):

- **Jogos de campeonato:** entram sozinhos (ajuste em `/admin/transmissoes`).
- **Outras partidas:** entram pelo botão **Transmitir** do card no `/ao-vivo`, só para admin.

O `agent\agent.ps1` roda como tarefa agendada (SYSTEM, na inicialização). A cada
5 s ele faz `POST /api/broadcaster/poll` com o token deste broadcaster.

**Para começar uma partida**, o agente:

1. **Garante a ISO:**
   - procura a ISO do cadastro (campeonato ou amistosos) em `games\`, pelo MD5;
   - se faltar, baixa do archive.org com `curl.exe`;
   - liga ao nome de arquivo da sala com um hard link.
2. **Cria a live no YouTube** com a API v3:
   - título e descrição vêm do site;
   - a miniatura é a `midia\miniatura.jpg`;
   - é ligada a um stream próprio deste broadcaster, um por live simultânea,
     guardados em `agent\state\youtube-streams.json` (as chaves não saem da máquina).
3. **Põe no ar o vídeo de espera** (`midia\aguarde.mp4`, em loop) nesse stream.
4. **Abre o `start-broadcast.cmd`** com:
   - `WECAMP_BROADCAST_CHECKPOINT`: o card do Ao vivo (o quadro do começo dele - a tela de
     configuração da partida, o "Repeat" ou o pontapé) cujo state save o PC do host mandou ao
     site: o RetroArch o carrega e transmite dali na hora, sem avançar a sessão (0 = sem ele);
   - `WECAMP_BROADCAST_FROM_FRAME`: sem o state save, avança rápido, sem transmitir, até o começo
     do card (fork antigo: 10 s antes do pontapé);
   - `WECAMP_CONTROL_FILE`: o arquivo de controle da parada;
   - `WECAMP_FFMPEG`: o `ffmpeg-jogo.cmd`, que tira o vídeo de espera do ar logo
     antes de o jogo entrar (veja **Vídeos e miniatura**).

**Para parar:**

- O site manda o quadro final (fim da partida + 10 s) e o vídeo de encerramento,
  e o agente escreve o quadro no arquivo de controle.
- O RetroArch encerra a transmissão nesse quadro e sai.
- O agente põe no ar o vídeo de encerramento, espera 15 s depois dele, encerra a
  live no YouTube e informa ao site.

**Reprise:** num card **Encerrado**, o admin também pode clicar em **Transmitir**.

- O broadcaster manda o replay inteiro da sala (o `.krec` do Stream ao vivo), do quadro 0 até o fim, sem avanço rápido.
- Só funciona enquanto o replay estiver no servidor.
- Com todas as vagas ocupadas, um jogo ao vivo de campeonato interrompe uma reprise.

**Vagas:** `slots` no `config.json`. No i5 M 460 recomendo 2: aguenta 3 em 480p, mas o avanço rápido até o pontapé
ocupa um núcleo inteiro por ~1 min e poderia engasgar as outras.

**Atualização do agente:** a tarefa agendada roda o agente na inicialização e, se ele não estiver rodando, a cada 5 min.
Quando o `agent.ps1` ou o `config.json` mudam, o agente sai sozinho assim que estiver ocioso e pede à tarefa que o abra
de novo, já com a versão nova (em ~10 s).

**Atualização automática do broadcaster** (2026-12-15): a cada `update_minutes` (padrão 30), sem nada no ar, o agente
lê `https://we2002.wgs.dev.br/updates/broadcaster/broadcaster-light.json` (`update_url`). O job `broadcaster`
da Jenkins publica esse manifesto no servidor junto com o `WE-Camp-Broadcaster-<versão>-light.zip`. O servidor
leva a versão ao archive.org e, depois da confirmação, exclui a cópia dele: o manifesto passa a apontar para o zip
de lá (até 2026-12-29 o agente lia o manifesto do próprio archive.org). O light traz só os arquivos que
uma versão nova troca:
- `retroarch.exe`, `SDL2.dll`, `kailleraclient.dll` e `cores\pcsx_rearmed_libretro.dll`;
- `start-broadcast.cmd`, `ffmpeg-jogo.cmd` e os scripts do agente;
- as peças do overlay e o `BUILD.txt`.

Como funciona:
- **Versão nova** (outra que a de `agent\state\pacote.json`): o agente baixa o zip em segundo plano e confere os
  MD5 do zip e de cada arquivo.
- **Troca:** sem trabalho no ar e sem `retroarch.exe` rodando, troca só os arquivos diferentes.
  - Os antigos vão para `backup\<data>-<versão anterior>`, e as 3 últimas atualizações ficam guardadas.
  - Se um arquivo não puder ser trocado, os que já foram voltam.
- **Agente novo:** se o `agent.ps1` mudou, o agente reinicia.
- **No site:** `/admin/transmissoes` mostra a versão instalada e o andamento.
- **Nunca troca:** jogos, BIOS, `config.json`, `retroarch.cfg` e os tokens do YouTube.
- **Desligar:** `"auto_update": false` no `config.json`.
- **Troca feita à mão:** só é desfeita pela próxima versão publicada.
- **Tarefa agendada:** o `instalar-agente.ps1` novo não roda sozinho. Se a tarefa mudar, rode-o de novo.

**Desligar e ligar sozinho** (2026-12-17): cada broadcaster tem o cadastro dele em `/admin/transmissoes`, em **Energia**.

- **Desliga:** depois do tempo sem partidas (padrão 60 min), o site responde ao agente `"power": "shutdown"` e ele roda
  `shutdown /s /t 60`. Aparece um aviso na tela, e `shutdown /a` cancela.
- **Não desliga** durante transmissão, download de ISO, atualização, job da Jenkins (`jenkins_home` no `config.json`,
  padrão `C:\Jenkins\home`), com RetroArch/ffmpeg abertos ou alguém conectado por SSH. O tempo só conta com nada disso.
- **Liga:** quando entra uma partida na fila, o site manda o pacote mágico (Wake on LAN) à porta UDP do roteador, a cada
  30 s por até 5 min, até o agente consultar o site. **Ligar agora**, na mesma página, faz o mesmo à mão.
- **Precisa:** Wake on LAN ligado na BIOS e na placa de rede (com o PC desligado), cabo de rede e o redirecionamento UDP
  no roteador.
- **Desligado, a Jenkins deste PC também fica fora do ar.**

**Atualização das ISOs:** a cada hora o agente consulta `GET /api/broadcaster/isos`.

- ISO atualizada no cadastro (mesma referência, outro MD5): baixa a nova.
- Com `sync_all`, baixa também as que faltam, mantendo `min_free_gb` livres.

**ISOs de mercado:** as ISOs que um organizador envia ao site para a Temporada dele ficam guardadas
aqui, em `mercado\` (`market_dir` no `config.json`). O site diz no poll o que guardar ou apagar, e um
processo separado (`agent.ps1 -Market`) baixa em partes, confere o MD5 e avisa o site, que então apaga a
cópia dele. O RetroArch não usa essa pasta.

**Arquivos do agente:**

- `config.json`: copiado do `config.example.json`, com o token gerado em `/admin/transmissoes`.
- `autorizar-youtube.cmd`: autoriza o canal uma vez. Rode nesta máquina, com um
  navegador logado na conta Google do canal. Usa a credencial do Google em
  `assets\client_secret_*.json`.
- `instalar-agente.ps1`: instala a tarefa agendada e os ajustes de energia. Rode como Administrador.
- `agent.ps1 -Check`: testa o site, o YouTube e as ISOs.
- `logs\agent.log`: o log do agente.

## Vídeos e miniatura (`midia\`)

| Arquivo | Quando vai ao ar |
|---|---|
| `miniatura.jpg` (ou `.png`) | miniatura da live: aparece antes de ela começar, na lista do canal e nos links compartilhados |
| `aguarde.mp4` | em loop, desde a criação da live até o jogo entrar (o avanço rápido até o pontapé) |
| `fim.mp4` | depois do jogo, quando a partida terminou no apito final |
| `interrompida.mp4` | depois do jogo, em qualquer outro fim: alguém saiu antes do apito, o Stream ao vivo acabou antes (o anfitrião saiu), a transmissão foi cancelada ou o RetroArch falhou |

- **Quem decide entre `fim` e `interrompida`:** o site, junto com a parada
  (`ending`). Sem essa informação, vale `fim` só quando o RetroArch chegou ao
  quadro de parada (ou a reprise chegou ao fim do replay).
- **Formato:** qualquer vídeo serve. O agente converte cada um uma vez para
  `midia\cache\<nome>.flv`, no mesmo formato do jogo (640x480, 30 fps, H.264 com
  GOP de 2 s, AAC 44,1 kHz), e envia com `-c copy`. Trocou o vídeo, mesmo com
  data mais antiga: ele converte de novo. Os de encerramento ganham 5 s do último
  quadro, para o fim da live não cortá-los.
- **Troca sem dois envios ao mesmo tempo:** cada chave de stream do YouTube
  aceita um envio por vez.
  - O agente grava o PID do ffmpeg do vídeo de espera em `run\job-<id>.intro`.
  - O fork abre o `ffmpeg-jogo.cmd` no lugar do ffmpeg (`WECAMP_FFMPEG`). O
    script para esse PID (só se for um ffmpeg, com `Stop-Process`), apaga o
    arquivo e roda o ffmpeg de verdade (`WECAMP_FFMPEG_REAL`) com os mesmos
    argumentos. Se o ffmpeg do jogo reiniciar, o arquivo já não existe e nada
    mais é parado.
  - O fork não muda nada para isso.
- **O vídeo de encerramento entra logo:** entre uma consulta e outra ao site, o
  agente confere a cada 250 ms se o RetroArch saiu.
- **Ajustes no `config.json`:**
  - `media_dir` (padrão `midia`);
  - `intro_max_minutes` (30): o vídeo de espera para sozinho depois disso, caso
    o agente morra;
  - `end_delay_seconds` (15);
  - `ffmpeg` (o do PATH).

Para trocar um vídeo, substitua o arquivo em `midia\` com o mesmo nome.

### Overlay dos nicks (desde 2026-12-09; lados do jogo desde 2026-12-09)

Por cima do jogo, no alto e no centro, vai a faixa do WE Camp com os nicks.

- **Quem fica em cada caixa:** as caixas acompanham os lados escolhidos na tela de
  controles do jogo (pedido do Walter, 2026-12-09).
  - Esquerda: quem escolheu o lado esquerdo (o time da esquerda no placar); direita: o
    lado direito. Cada nick com o número do jogador (P1 a P4), o mesmo dos marcadores em
    cima dos jogadores no jogo.
  - Antes da escolha (menus), e nos jogos que não são os 5 jogos base: a ordem da sala,
    P1/P3 à esquerda e P2/P4 à direita.
  - A tabela de controles, conferida no krec_harness com o controle 1 escolhendo a direita
    (2026-12-09), em cada jogo base:

    | Jogo | Onde | Valores |
    |---|---|---|
    | Winning Eleven 2002 (e os patches nele) | RAM `0x758D9` (controles 1 a 4) | 0 esquerda, 1 direita, FF nenhum |
    | Winning Eleven 4 | RAM `0x75469` | igual |
    | Winning Eleven 2000 U-23 | RAM `0x7541D` | igual |
    | J.League Winning Eleven 2001 | RAM `0x71325` | igual |
    | Winning Eleven 3 Final Version | não tem tabela: o modo da Exhibition, no scratchpad `0x2E2` (com o MODE SELECT `0x2E1` = 0) | 1P vs 2P: P1 esq., P2 dir.; 1·2P vs CPU: os dois na esquerda; 1P vs CPU e 1P·CPU vs CPU: só o P1; CPU vs CPU: nada |

    O WE3 só vale dentro da partida (o 1P fica sempre na esquerda; antes, a ordem da sala).
  - Quem não escolheu lado fica de fora. Um por lado: a faixa de uma barra; dois: a de
    duas barras (caixa sem jogador fica vazia, sem número).
- **Peças (`midia\`, também em `tools\broadcaster\midia\` neste branch):**
  - `youtubeP1P2.png`: o modelo do Walter (a fonte das outras);
  - `base2.png`: ele sem os números; `base4.png`: duas barras centralizadas no escudo;
  - `rotulo-1..4.png`: os números (P1 e P2 recortados do modelo, P3 e P4 escritos igual).
  - Se o modelo mudar: `python gerar_modelos.py youtubeP1P2.png .` (as posições das
    barras, caixas e números estão repetidas no `agent.ps1`).
- **Os nicks** vêm do site (`players` no trabalho), na ordem da sala.
- **O agente** (`New-OverlayKit`) monta `run\job-<id>-overlay\`: as duas faixas e, de
  cada jogador, a etiqueta (número + nick) para cada caixa, já no tamanho final (420 px
  de largura em 960x720). Nick comprido diminui e, se ainda não couber, termina em "...".
- **O fork** (`WECAMP_STREAM_OVERLAY` = essa pasta) lê a tabela de controles na memória
  do jogo a cada quadro (`kailleraSyncPadSides`) e monta o overlay ele mesmo; o log do
  RetroArch mostra cada troca (`[WE Camp]: overlay: esquerda P2, direita P1`). Os vídeos
  de espera e de encerramento ficam sem ele.
- **Sem overlay, o jogo vai normalmente:** mais de 4 jogadores, site sem `players`,
  peça faltando.

### Melhores momentos (desde 2026-12-21)

Os gols de cada partida transmitida viram um vídeo vertical (1080x1920) para o TikTok e o
Instagram. O site guarda o vídeo por 48 h e mostra ao administrador, no card do Ao vivo,
**Melhores momentos** (assistir) e **Baixar vídeo**.

- **Gravação:** com `WECAMP_STREAM_RECORD`, o ffmpeg do fork grava, além da live, uma cópia local
  dos mesmos pacotes (muxer `tee`, sem codificar duas vezes): `run\job-<chave>-gravacao-<run>.ts`,
  um arquivo por execução do ffmpeg. Uma falha na cópia não derruba a live (`onfail=ignore`).
  Sem a variável, a linha de comando do ffmpeg fica como era.
- **Marcas:** com `WECAMP_HIGHLIGHT_MARKS`, o fork lê o placar e o estado da partida na memória do
  jogo a cada quadro (`kailleraSyncMatchScore`, os 5 jogos base) e escreve uma linha por evento,
  com o tempo dentro do `.ts`:
  - `gol <run> <t> <LOCAL> <VISITA> <fase>`: a soma do placar subiu (os pênaltis da disputa não
    mexem no placar);
  - `penaltis <run> <t> <LOCAL> <VISITA>`: começou a disputa de pênaltis (fase 4), com o placar da
    partida; o fim dela é um `fim` (o juiz encerra: estado 10, depois de ter sido outro na disputa);
  - `pen <run> <t> <LOCAL> <VISITA>`: um gol na disputa, com o placar dela (a legenda vai somando);
  - `reinicio <run> <t>`: a bola voltou a rolar (estado 1) depois de parar: a saída de bola;
  - `fim <run> <t>`: o período acabou (estado 10), ou 1 s sem partida na memória, antes da saída.
  Conferido no harness com a função C de verdade, numa partida real do BR 2012: 5 gols e 5
  reinícios, 2 a 5 s depois do gol (os jogadores pularam o replay).
- **Corte:** quando o RetroArch sai, o agente abre `agent.ps1 -Highlights <chave>`, um processo
  separado com prioridade ociosa (nunca atrapalha uma live). Cada gol vai de `highlight_before`
  (20 s) antes até a saída de bola + `highlight_after` (2 s). Sem saída de bola, vai até
  `highlight_max` (60 s) depois do gol. Gols próximos viram um corte só. A disputa de pênaltis
  (desde 2026-12-22) é um corte só, do começo ao fim dela + `highlight_after`: no máximo os
  últimos `highlight_pk_max` (300 s).
- **Montagem:** o jogo em 1080x810 no meio, sobre uma cópia desfocada dele mesmo. Em cima:
  "MELHORES MOMENTOS", os jogadores, o contexto e o placar. Embaixo: "GOL!", o time, quem fez o
  gol (ou o gol contra, ou o pênalti) e a assistência - do site (`GET
  /api/broadcaster/destaques/<id>/gols`, os gols da RAM como o card mostra) - e o site; na disputa,
  "PÊNALTIS" e o placar dela, que muda a cada gol da disputa (uma legenda por placar, com o
  `enable` do overlay; sem as marcas `pen`, só "PÊNALTIS").
  As legendas são PNGs do System.Drawing (qualquer nick sai certo). Saída: H.264 CRF 23, AAC,
  MP4 com `faststart`.
- **Abertura** (desde 2026-12-22): o vídeo começa numa imagem parada (`abertura.png`, sem som),
  que se funde (`xfade` de 0,6 s) com o primeiro gol, para o primeiro quadro (a capa no Instagram)
  não ser preto. Mostra a logo do WE Camp (`/static/images/logo/weCamp.png` do site, baixada
  uma vez para `midia\logo-wecamp.png`; sem ela, o texto "WE CAMP"), "MELHORES MOMENTOS", os
  jogadores, o contexto e o "PLACAR FINAL" com os times. Com pênaltis, também "PÊNALTIS a x b"
  e quem venceu. O placar final vem do site (`score` na resposta dos gols); sem ele, do último
  corte. `highlight_intro` (2.5 s; 1 ou menos desliga a abertura).
- **Envio:** `POST /api/broadcaster/destaques/<id>` (o token do agente), com o MP4 e o JSON
  `{goals, duration, cuts}`. Se falhar, o agente tenta de novo 10 min depois (3 tentativas no
  total); na última, manda o erro, que aparece no card ("Melhores momentos: falhou").
- **A chave** é `<trabalho>-<início>`: um Reconectar traz o mesmo trabalho de volta enquanto a
  primeira parte ainda é cortada. No site, o vídeo mais novo da partida substitui o anterior.
- **Não desliga** enquanto corta, envia ou espera outra tentativa (`Get-Busy`: "melhores momentos").
- **Ajustes no `config.json`:** `highlights` (true), `highlight_before`, `highlight_after`, `highlight_intro`,
  `highlight_max`. Precisa de 3 GB livres além do `min_free_gb` (~30 MB por minuto de partida).

## Pasta na máquina (`C:\broadcaster`)

| Arquivo | Origem |
|---|---|
| `retroarch.exe` | `retroarch-k3-ffw`: `make OUTDIR=out -j8`, depois `out\retroarch.exe` |
| `SDL2.dll`, `libwinpthread-1.dll`, `libstdc++-6.dll`, `libgcc_s_seh-1.dll` | `C:\msys64\mingw64\bin` (os do mesmo toolchain do build; sem o `SDL2.dll` o exe compilado com o SDL2 nem abre - saída `0xC0000135`) |
| `kailleraclient.dll` | este repositório: `build.bat`, depois `x64\Release\kailleraclient.dll` (define `WECAMP_BROADCASTER`) |
| `retroarch.cfg`, `start-broadcast.cmd`, `ffmpeg-jogo.cmd` | esta pasta |
| `midia\` | a miniatura e os três vídeos (veja **Vídeos e miniatura**); `midia\cache\` é do agente |
| `cores\pcsx_rearmed_libretro.dll` | o pacote do RetroArch TIERES |
| `info\pcsx_rearmed_libretro.info` | esta pasta (`info\`). Sem ele o RetroArch não sabe que o core é o "PCSX ReARMed", a DLL não acha `PCSX ReARMed: <ISO>` e o broadcaster sai em 120 s ("did not start in time"). O `atualizar-pacote.ps1` põe ele e o `retroarch.cfg` em todo pacote (o de 2026.12.22 veio sem) |
| `system\SCPH-1001.BIN` | BIOS |
| `config\PCSX-ReARMed\PCSX-ReARMed.opt` | opções do core. O fork força as de sincronia. |
| `games\<ISO>` | a ISO da sala, com o **mesmo nome de arquivo** que os jogadores usam (`PCSX ReARMed: <arquivo>` é o nome do jogo no Kaillera) |
| `logs\` | `retroarch-<sessao>.log`, `ffmpeg-<sessao>.log`, `broadcaster.log` |

O ffmpeg é o do winget, instalado com `winget install --id Gyan.FFmpeg.Shared
--exact --scope machine`, e fica no PATH. Depois de instalar com
`--scope machine`, rode `icacls "<pasta do pacote>" /reset /T` como admin. Sem
isso, só o usuário que instalou consegue executar o ffmpeg.

## Pacote no archive.org (máquina nova)

A pasta inteira, sem jogos nem segredos, fica no archive.org:

- a última versão: `https://archive.org/download/one-two-iso/broadcaster/broadcaster.zip`;
- uma cópia por versão: `broadcaster/WE-Camp-Broadcaster-<versão>.zip`.

Uma versão recém-publicada pela Jenkins fica no servidor até o archive.org confirmar: use o **Baixar a última
versão** de `/admin/transmissoes`, que aponta sempre para o lugar certo.

Instalar numa máquina nova: `INSTALAR.md` e `LEIA-ME-EXTRAS.md` dentro do zip.

O job `broadcaster` da Jenkins faz tudo. À mão, para cada versão nova do broadcaster:

1. Compile o `retroarch.exe` (`retroarch-k3`, branch `feature/wecamp-broadcaster`) e a
   `kailleraclient.dll` (`build.bat` **neste** branch).
2. Rode `tools\broadcaster\atualizar-pacote.ps1`. Ele baixa o `broadcaster.zip`, troca
   `retroarch.exe`, `SDL2.dll` e `kailleraclient.dll` e cria
   `dist\broadcaster\WE-Camp-Broadcaster-<versão>.zip`:
   - a versão padrão é a data (`aaaa.MM.dd`, depois `-2`, `-3`...) ou `-Versao`;
   - `-Core <dll>` troca o core;
   - `-Agente` troca `agent\` pelos scripts deste branch (confira antes se não são mais velhos que os do zip);
   - as peças do overlay (`tools\broadcaster\midia\base2/base4/rotulo-*.png`) vão sempre para `midia\`;
   - ele recusa um exe ou uma DLL que não sejam do build do broadcaster
     (procura `WECAMP_STREAM_URL` no exe e `WECAMP_BROADCASTER` na DLL).
3. Envie o zip em `/admin/transmissoes`, em **Pacote do broadcaster**.
   - O wg-camp (`app/broadcaster_package.py`) manda o zip para o archive.org com o nome da
     versão e também como `broadcaster.zip`.
   - Depois de conferir o MD5 lá, ele mostra a versão em **Baixar a última versão**.

## Uso

```
start-broadcast.cmd SESSAO "games\ARQUIVO DO JOGO" SAIDA [SALA]
```

- `SAIDA`: `rtmp://a.rtmp.youtube.com/live2/<chave>`, ou um arquivo para teste
  (`C:\broadcaster\out\teste.flv`).
- Opcionais, por variável de ambiente (padrões do `start-broadcast.cmd` desde
  2026-11-29): `WECAMP_STREAM_SIZE` (960x720), `WECAMP_STREAM_VBITRATE` (4000k),
  `WECAMP_STREAM_PRESET` (ultrafast), `WECAMP_STREAM_FPS` (30),
  `WECAMP_STREAM_ABITRATE` (128k), `WECAMP_FFMPEG`, `WECAMP_STREAM_OVERLAY`
  (PNG por cima do jogo, centralizado no alto - o overlay dos nicks que o agente
  monta; veja "Overlay dos nicks"), `WECAMP_WATCH_BUFFER_S` (5: a folga do
  item 5 de "Como funciona", em segundos; 0 desliga).
- O agente passa `WECAMP_STREAM_SIZE` = o seu `stream_size` (`config.json`,
  padrão 960x720), o mesmo tamanho em que ele prepara os vídeos de espera e de
  encerramento: eles vão na mesma conexão do YouTube que o jogo.

A chave do YouTube não aparece no log do RetroArch, porque o fork mostra só
`rtmp://host/...`. Mas ela vai na linha de comando do ffmpeg.

## Testes

- `test-broadcast.ps1`: roda uma sessão por N segundos (padrão 100) gravando em
  arquivo, mede a CPU e mostra os logs e o `ffprobe`.
- `test-full-session.ps1`: roda a sessão inteira e confere se o RetroArch sai
  sozinho no fim.
- `test-videos.ps1`: o vídeo de espera, o jogo e o de encerramento, sem o
  YouTube. Um `ffmpeg -listen` local faz o papel do YouTube (cada envio vira um
  `out\teste-videos\NN.flv`), e o código do próprio agente roda um trabalho. No
  fim, mostra quando cada envio entrou e saiu. Use `-Agent` para testar um
  `agent.ps1` fora de `agent\`, sem reiniciar o agente que está rodando.

Os dois primeiros aceitam `-Session`, `-Game` e `-Out`. O `test-videos.ps1`
aceita `-Session`, `-Game`, `-StartFrame`, `-StopFrame` e `-Ending`
(`fim`, `interrompida` ou `auto`, para o caso sem a informação do site). Sessões já encerradas também
servem, porque o wg-camp entrega o stream inteiro e o fork roda a 1×.

Resultados em 2026-11-18, no notebook i5 M 460, com a sessão
`36368-1794977438` (WE PW26):

- **Teste curto:** imagem e som corretos, cerca de 15% de CPU (ffmpeg ~11%,
  RetroArch ~4%).
- **Sessão inteira (28 min 16 s):**
  - o RetroArch saiu sozinho no fim, o ffmpeg terminou com exit 0 e não sobrou
    nenhum processo;
  - CPU média de 22%, máxima de 29%;
  - 1,54 Mbps a 1×;
  - 0 frames pulados, 22 microfaltas de áudio, 0 reinícios do ffmpeg.

**720p? (2026-11-22, i5 M 460, duas partidas reais ao mesmo tempo, gravando em arquivo):**

| Saída | CPU da máquina | ffmpeg |
|---|---|---|
| 640x480, 1500k, veryfast (o padrão) | 67% | 1,00x |
| 960x720, 2500k, superfast | 90% | 0,97x (perde quadros) |
| 960x720, 2500k, veryfast | 92% | 0,70x |

Duas transmissões em 720p não cabem neste notebook: o RetroArch gasta ~15%
por partida em 720p (a emulação, mais a ampliação para a tela de saída) e a
conversão de cores do ffmpeg cresce com a saída. Uma só em 720p cabe. 960x720
é o 720p certo: o PS1 é 4:3 (3× os 320x240 da partida); 1280x720 esticaria.

**2026-11-29: o padrão passou a 960x720, 4000k, ultrafast.** Medido no mesmo
notebook (já sem 18 serviços do Windows), duas partidas ao mesmo tempo com a
bola rolando (`teste-preset.ps1 -From` avança até 1 min depois do apito),
gravando em arquivo:

| Saída | CPU da máquina | ffmpeg | Velocidade |
|---|---|---|---|
| 640x480, 4000k, veryfast | 76% (pico 84%) | 49% | 1,00x |
| 640x480, 4000k, superfast | 50% (pico 54%) | 27% | 1,00x |
| 960x720, 4000k, superfast | 90% (pico 99%) | 60% | 1,00x sem folga |
| 960x720, 4000k, ultrafast | 60% (pico 61%) | 32% | 1,00x |

Nos menus a CPU é bem menor (veryfast 46%): teste sempre com o jogo rolando.
Em 720p, ultrafast e superfast ficam iguais a olho; num zoom 2x o ultrafast
mostra degraus um pouco maiores no gramado, que a recompressão do YouTube
suaviza. Subir a taxa não ajuda: o YouTube recomprime tudo (480p: ele
recomenda até 2000k), e o que muda o que o espectador vê é a resolução (a live
em 720p ganha a versão 720p do YouTube).

`teste-youtube-720.ps1`: duas lives de verdade no YouTube (privadas), com o
código do agente: aguarde, um trecho do jogo (`-Minutes`) e o vídeo de fim. Em
2026-11-29: CPU média 64% com os dois jogos no ar, 0 quadros pulados, 0
reinícios do ffmpeg, as duas lives encerradas sozinhas.

**Limitação do Watch Live (não é do broadcaster).** Quando a partida tem um
comando "carregar estado" sem um "salvar estado" antes, na mesma sessão, o
espectador não tem o arquivo. Ele continua sem carregar e pode divergir do
que os jogadores viram, porque eles carregam o estado da máquina deles.
