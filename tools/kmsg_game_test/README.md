# kmsg_game_test

Testa o que o `kcore/k_message.h` faz quando se perde uma rajada de pacotes no meio de uma
partida, contra um EmuLinker-K de verdade: pacotes do servidor para o cliente (`down`) ou do
cliente para o servidor (`up`).

`kmsg_game_client.cpp` joga uma partida de 1 jogador. Para isso usa o `k_message.h` e o
`k_instruction` do próprio DLL, e o laço de jogo copia o `kaillera_modify_play_values()`:

- manda o input do frame, repetindo as últimas `KMSG_GAME_IPM` mensagens;
- espera os dados do servidor e, enquanto espera, chama `resend_message(KMSG_GAME_IPM)` a cada
  10 ms;
- segue as mesmas regras de saída do jogo.

Cada input leva o número do frame. Numa partida de 1 jogador o servidor devolve exatamente o
nosso input, então os números recebidos têm de vir em sequência: 0, 1, 2... Um número pulado
é uma mensagem de jogo perdida (GAMEDATA/GAMCDATA). Numa partida de verdade, isso seria um
desync.

A perda é simulada dentro do próprio cliente, a partir de um frame:

- `down`: os próximos N datagramas do servidor são descartados antes de chegar ao `k_message`;
- `up`: os próximos N datagramas que o cliente manda são descartados antes de chegar ao
  socket. O `winsock.h` declara o `sendto()` sem dllimport, então o `sendto()` definido no
  cliente é o que o `k_socket.cpp` chama, no lugar do da `ws2_32.lib`.

## Perda do cliente para o servidor (`up`)

O EmuLinker-K confere os números das mensagens de cada bundle que o cliente manda
(`V086ClientHandler`). Se a mensagem nova mais antiga do bundle não é a seguinte à última que
ele recebeu, ele registra `dropped a packet! (X to Y)` e marca o jogador como dessincronizado
até o fim da partida: o input dele vira zeros e o chat mostra "Desynch Detected! / Player
dropped a packet: <nick>". Com menos de 2 jogadores sincronizados, a partida inteira para.

Então uma rajada perdida só passa se o primeiro pacote depois dela ainda traz todas as
mensagens que a rajada levou. O cliente manda no máximo um GAMEDATA por frame em trânsito
(frame delay + 1) e depois fica esperando o servidor, mandando um reenvio a cada 10 ms:

- rajada menor que os frames em trânsito: o pacote seguinte é um GAMEDATA, que precisa repetir
  mais mensagens do que a rajada levou;
- rajada maior: o pacote seguinte é um reenvio, que precisa trazer todos os frames em trânsito.

Até a 0.42 o GAMEDATA repetia 3 mensagens (`default_ipm`) e o reenvio, 5. Agora os dois repetem
`KMSG_GAME_IPM` = 15, o máximo que o `out_cache` guarda (`ICACHESIZE - 1`). Isso cobre rajadas
de qualquer tamanho até delay 14.

Numa partida de 1 jogador, o jogador dessincronizado deixa a partida toda dessincronizada e o
servidor para de mandar dados. O teste percebe pelo chat "Desynch Detected!" ("Dessincronizacao
detectada!" no servidor em português) ou por 6 s sem dados (`STALL_MS`), e sai com código 2.

## Como rodar

Primeiro suba um EmuLinker-K local. Pode ser o jar do fork
(`E:\Projetos\EmuLinker-K-RaM\emulinker\build\libs`) com `conf\` copiado de `release\` e
`controllers.connect.port` trocado. Precisa de Java 17.

Depois, no "x64 Native Tools Command Prompt", a partir desta pasta:

```
cl /nologo /EHsc kmsg_game_client.cpp ..\..\common\k_socket.cpp ws2_32.lib
kmsg_game_client 27950 hold 150 1800 300:6,500:8,700:10,900:12,1100:15,1300:25,1500:40
kmsg_game_client 27950 hold 70 480 300:10 up
kmsg_game_client 27950 hold 70 480 300:10 up 3/5
```

Argumentos: `<porta> <hold|skip> <atraso do pong em ms> <frames> <frame:pacotes,...> [down|up] [ipm[/reenvio]]`.

- `hold`: o comportamento novo (`k_message::hold_holes` ligado durante o jogo).
- `skip`: o antigo, que pula o buraco depois de 250 ms.
- O atraso do pong aumenta o ping medido no login e, com ele, o frame delay. Aqui, 0 ms deu
  delay 1, 70 ms deu delay 5 (80 ms já deu 6) e 150 ms deu delay 10. Na perda `down`, com delay
  1 a 4 a redundância dos bundles do servidor (5 mensagens) já cobre a perda; o buraco só
  aparece com mais frames em trânsito.
- `down|up`: a direção da perda. O padrão é `down`.
- `ipm/reenvio`: quantas mensagens vão em cada pacote de jogo e em cada reenvio. O padrão é
  `KMSG_GAME_IPM` nos dois; só `ipm` usa o mesmo valor nos dois; `3/5` é o DLL de antes.
- Os primeiros 2 s não são conferidos. O EmuLinker manda frames zerados no começo e descarta
  alguns dos primeiros inputs sozinho. Isso acontece sem perda nenhuma e com qualquer
  cliente: foi conferido também com um cliente Python independente.
- O usuário se chama `gt_<hold|skip>_<up|dn><ipm>_<pid>`. Dá para rodar vários ao mesmo tempo
  (nomes iguais o servidor derruba) e procurar no log do servidor por
  `name=<usuário>] dropped a packet`.

Códigos de saída:

- 0 = todos os frames chegaram em ordem;
- 1 = input pulado ou errado;
- 2 = saiu da partida (perda que o servidor não reenviou) ou o servidor largou o jogador (chat
  "Desynch Detected!" ou 6 s sem dados);
- 3 = falha no login ou na sala.

## Resultado `up` (2026-12-11)

EmuLinker-K local com o jar de produção (RA.0.3, md5 1e208f66) em Java 17. 480 frames, rajada
no frame 300, 4 clientes ao mesmo tempo, cada um na sua sala.

- `ok` = 0 inputs errados e nada no log do servidor;
- `caiu` = chat "Desynch Detected!" e `dropped a packet` no log. As duas coisas sempre bateram.

`dN` = delay N (pong 0, 70, 150, 212 e 225 ms). `antes` = `3/5` (GAMEDATA com 3 mensagens,
reenvio com 5); `15/5` = só o GAMEDATA com 15.

| rajada | d1 antes | d1 15 | d5 antes | d5 8 | d5 10 | d5 15/5 | d5 15 | d10 antes | d10 8 | d10 10 | d10 15 | d14 15 | d15 15 |
|--------|----------|-------|----------|------|-------|---------|-------|-----------|-------|--------|--------|--------|--------|
| 2      | ok       | ok    | ok       | ok   | ok    | ok      | ok    | ok        | ok    | ok     | ok     | ok     | ok     |
| 3      | ok       | ok    | caiu     | ok   | ok    | ok      | ok    | caiu      | ok    | ok     | ok     | ok     | ok     |
| 4      | ok       | ok    | caiu     | ok   | ok    | ok      | ok    | caiu      | ok    | ok     | ok     | ok     | ok     |
| 6      | ok       | ok    | caiu     | ok   | ok    | caiu    | ok    | caiu      | ok    | ok     | ok     | ok     | ok     |
| 8      | ok       | ok    | caiu     | ok   | ok    | caiu    | ok    | caiu      | caiu  | ok     | ok     | ok     | ok     |
| 10     | ok       | ok    | caiu     | ok   | ok    | caiu    | ok    | caiu      | caiu  | caiu   | ok     | ok     | ok     |
| 12     | ok       | ok    | caiu     | ok   | ok    | caiu    | ok    | caiu      | caiu  | caiu   | ok     | ok     | ok     |
| 14     | ok       | ok    | caiu     | ok   | ok    | caiu    | ok    | caiu      | caiu  | caiu   | ok     | ok     | ok     |
| 16     | ok       | ok    | caiu     | ok   | ok    | caiu    | ok    | caiu      | caiu  | caiu   | ok     | ok     | caiu   |
| 20     | ok       | ok    | caiu     | ok   | ok    | caiu    | ok    | caiu      | caiu  | caiu   | ok     | ok     | caiu   |

- Delay 1: só 2 frames em trânsito. O DLL de antes já cobria: 2 mensagens cabem tanto no
  GAMEDATA (3) quanto no reenvio (5).
- Delay 5 (6 em trânsito): antes, 3 pacotes perdidos já derrubavam o jogador. A coluna `15/5`
  mostra que aumentar só o GAMEDATA não basta: a partir de 6 pacotes o primeiro que chega é um
  reenvio com 5 mensagens, e 6 se perderam.
- Delay 10 (11 em trânsito): 8 cai a partir de 8 pacotes, 10 a partir de 10, 15 aguenta tudo.
- Delay 14 (15 em trânsito): 15 aguenta tudo. Delay 15 (16 em trânsito): cai a partir de 16. Com
  pong 240 (delay 15 e 16) deu o mesmo. Na coluna `d15`, a rajada de 12 pegou delay 14.

A regra que sai daí, com o mesmo ipm no GAMEDATA e no reenvio: uma rajada menor que os frames em
trânsito passa se for menor que o ipm; uma maior passa se os frames em trânsito (delay + 1)
couberem no ipm. Com 15, qualquer rajada passa até delay 14 (ping de ~230 ms). O
`server.maxPing` de produção é 250 ms (delay 16); para cobrir isso também, o `ICACHESIZE` teria
de crescer.

## Custo

Cada mensagem de jogo do cliente tem 20 bytes: 4 de cabeçalho (serial e tamanho), o tipo, o
nome vazio, o tamanho do input e o input (12 bytes no RetroArch, o `netjoy_ex`). O pacote tem
1 + 20 × ipm bytes. O IPv4 e o UDP somam mais 28 bytes.

| ipm        | bytes por pacote | a 60 pacotes/s | com IP/UDP                    | input de 4 bytes |
|------------|------------------|----------------|-------------------------------|------------------|
| 3 (antes)  | 61               | 3,7 KB/s       | 89 bytes, 5,3 KB/s (43 kbit/s)   | 37 bytes   |
| 8          | 161              | 9,7 KB/s       | 189 bytes, 11,3 KB/s (91 kbit/s) | 97 bytes   |
| 10         | 201              | 12,1 KB/s      | 229 bytes, 13,7 KB/s (110 kbit/s) | 121 bytes |
| 15 (agora) | 301              | 18,1 KB/s      | 329 bytes, 19,7 KB/s (158 kbit/s) | 181 bytes |

O teste mediu a mesma coisa: 60, 160, 200 e 300 bytes por pacote em média. Os reenvios só
saem enquanto o cliente espera o servidor, um a cada 10 ms ou mais.

O cliente só manda o próprio input, então numa partida de 4 jogadores o pacote dele é o mesmo.
Fica longe do MTU (1472 bytes de UDP num MTU de 1500; 1464 com PPPoE) e dos limites do
EmuLinker-K: até 32 mensagens por bundle (`V086Bundle.parse`) e 2048 bytes por datagrama (o
buffer de recepção padrão do Netty, `FixedRecvByteBufAllocator(2048)`, conferido no jar). Um
datagrama maior chega cortado e o servidor não lê nenhuma mensagem dele. Só linhas de chat
compridas entre as últimas 15 mensagens chegariam perto disso. Por isso o pacote agora deixa de
fora as mensagens repetidas mais antigas que passariam de `KMSG_MAX_DATAGRAM` = 1400 bytes; a
mensagem nova vai sempre. Com 6 linhas de chat de 300 caracteres na janela, o pacote ficou com
1249 bytes; sem o limite seriam 2023.

## Resultado `down` (2026-11-23, delay 10, rajadas de 6 a 40 pacotes)

| servidor                               | DLL            | resultado                                                             |
|----------------------------------------|----------------|-----------------------------------------------------------------------|
| fork ELK1.0.2.RA.0.3 (reenvio por serial) | `hold` (novo)  | 1790 inputs em ordem, 0 errados, 7 buracos recuperados                |
| EmuLinker sem o patch (RA.0.1)         | `hold` (novo)  | sai da partida na 1ª rajada, depois de 5 s                            |
| fork RA.0.3                            | `skip` (antigo) | 2 inputs errados (o desync silencioso de antes)                      |

Com delay 1 e 4, o modo novo também deu 0 errados, sem nenhum buraco.

- O servidor sem o patch registra um aviso "invalid message bundle" por pedido de reenvio:
  75 linhas em 5 s.
- O teste do login (`../kmsg_burst_test`) continua igual nos 4 cenários.

Refeito em 2026-12-11, com `KMSG_GAME_IPM` = 15, no mesmo RA.0.3: `hold` deu 1790 inputs em
ordem, 0 errados, 7 buracos segurados e recuperados; `skip` deu os mesmos 2 inputs errados. O
teste do login continua igual nos 4 cenários.
