# stream_test

Testa o envio do "Stream ao vivo!" (`common/n02_stream.cpp`) contra um wg-camp
de verdade, com um proxy no meio que estraga parte dos POSTs do
`/spectate/ingest`, e confere se o stream que ficou no servidor é exatamente o
que o host enviou.

Foi feito para a correção de 2026-10-20. Em produção, o Caddy às vezes
respondia 502 ao ingest, e o DLL contava o lote como enviado assim que o
`send()` terminava, sem ler a resposta. Um lote de ~0,3 s sumia, e quem
acompanhava a partida ao vivo (ou via o replay online) dessincronizava dali em
diante. Agora o lote só conta com um 2xx: senão vai de novo, com o mesmo
`X-Sequence`, e o wg-camp ignora o que já tem.

- `fault_proxy.py` sobe o wg-camp (banco temporário, a mesma chave de
  espectador do DLL) e, na frente dele, um proxy que a cada 12 POSTs:
  - responde 502 sem repassar (o caso de produção);
  - repassa e fecha sem responder (o servidor gravou, a resposta se perdeu);
  - repassa e só responde depois de 6,5 s (o DLL desiste antes e reenvia);
  - fecha logo depois dos cabeçalhos (o corpo nem chega).

  Quando a sessão termina, ele compara o `.krec` do servidor com o
  `esperado.bin`.
- `stream_test.cpp` é um host com o `n02_stream.cpp` de verdade: uns 40 s de
  partida a 60 fps (2 jogadores, conteúdo diferente em cada frame) e uma linha
  de chat a cada 300 frames. Grava em `esperado.bin` os registros na ordem em
  que foram enviados ao stream.

## Como rodar

```
build.cmd
<wg-camp>\.venv\Scripts\python.exe fault_proxy.py <wg-camp> esperado.bin --port 5070
stream_test.exe 5070 2400
```

O proxy fica em primeiro plano. Rode o `stream_test.exe` em outro terminal, na
mesma pasta do `esperado.bin`.

Contra o servidor de verdade (sem falhas injetadas, só confere que o DLL lê a
resposta do Caddy): `stream_test.exe 8080 600 we2002.wgs.dev.br`. Uma sessão
de 10 s não aparece nos Replays Online, que só listam partidas de 5 min ou mais.

## Resultado (2026-10-21)

| DLL | POSTs | falhas injetadas | reenvios ignorados pelo servidor | lotes perdidos | stream no servidor |
|---|---|---|---|---|---|
| master (antes) | 141 | 47 | 0 | 23 | diferente a partir do byte 597 |
| corrigido | 94 | 31 | 16 | 0 | idêntico (65 024 bytes) |

Em produção (2026-10-21, logo depois do deploy do ingest novo), 600 frames
foram em 43 lotes, todos com 204 e sem reenvio. No servidor: `last_sequence`
42, `lost_batches` 0, e os registros idênticos aos enviados.

O wg-camp com o ingest novo registra no log cada sequência pulada ("N lote(s)
perdido(s) antes da sequência X") e conta em `live_sessions.lost_batches`. É
assim que dá para ver, em produção, as partidas de DLLs antigos que ainda
perdem lote.

## Queda longa do servidor (2026-12-09)

Na partida ProfOneTwo x TIERES de 2026-12-09 (sessão 11552-1796863508), o WE
Camp ficou sem responder por uns 8 min (~22:53 a 23:01) e de novo por uns
3 min (~23:14). O jogo dos dois seguiu normal, mas o host guardava só 8192
registros (~2,3 min de partida) enquanto o servidor não respondia. Ao encher,
a fila jogava fora os mais antigos. O replay online ficou sem 19 302 frames
(~5,4 min) perto dos 30 min do 1º tempo do 1º jogo e sem mais 2 490 frames
(~40 s) no 2º jogo. O replay, o broadcaster e quem assistia ao vivo
dessincronizavam ali. O servidor não acusou nada (`lost_batches` 0), porque as
sequências chegaram todas: o buraco estava dentro dos lotes.

Agora a fila cresce conforme a necessidade, até 64 MB (horas de partida). Se
passar disso, ainda descarta os mais antigos e avisa no /stats ("queue full").
Depois de uma queda, o atraso acumulado sai em lotes seguidos, sem esperar os
300 ms entre eles.

- `fault_proxy.py --queda INICIO:DURACAO`: nesse intervalo (segundos desde o
  1º POST), o servidor recebe e não responde, como em 2026-12-09.
  `--sem-falhas` desliga as 4 falhas a cada 12 POSTs.
- `stream_test.exe <porta> <frames> 127.0.0.1 <velocidade>`: a velocidade é o
  número de frames por passo de 16 ms. Com 10 são ~600 frames/s, e 40 s de
  queda equivalem a uns 6-7 min de partida de verdade.

```
<wg-camp>\.venv\Scripts\python.exe fault_proxy.py <wg-camp> esperado.bin --port 5070 --queda 15:40 --sem-falhas
stream_test.exe 5070 60000 127.0.0.1 10
```

| DLL | queda | outras falhas | stream no servidor |
|---|---|---|---|
| master (fila de 8192) | 40 s a ~600 fps | não | diferente: faltam 171 114 bytes (~6 300 frames), `lost_batches` 0 |
| fila que cresce | 40 s a ~600 fps | não | idêntico (1 625 890 bytes) |
| fila que cresce | 40 s a ~600 fps | sim (68 POSTs falhos) | idêntico (1 625 890 bytes) |
| fila que cresce, limite de teste de 64 KB | 40 s a ~600 fps | não | sem 13 554 registros inteiros, num bloco só; o /stats contou 13 554 |

O último caso compila com `/DN02_STREAM_QUEUE_INITIAL_BYTES=4096
/DN02_STREAM_QUEUE_MAX_BYTES=65536` só para passar pelo descarte.
