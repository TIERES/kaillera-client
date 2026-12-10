# watch_folga_test

Testa a folga do broadcaster (`WatchCushionWait()` em `player.cpp`, só com
`WECAMP_BROADCASTER`).

Em 2026-12-09, a partida KuriingAO x JohBorba (job 191) teve lag nos primeiros
minutos e perdeu uns 2,5 min. O broadcaster, que andava uns 20-30 s atrás do ao
vivo, foi alcançado e ficou colado nele até o fim. Dali em diante, ele andava a
cada lote de ~0,3 s que chegava. No YouTube, isso dava imagem congelada e
silêncio várias vezes por segundo, mesmo depois de a conexão dos jogadores
normalizar: 10.691 underruns de áudio, uns 2 min parados em 16 min.

Com a folga, quando os comandos acabam, a DLL faz uma pausa só, até ter
`WECAMP_WATCH_BUFFER_S` segundos de comandos (padrão 5), e segue com essa folga.
As linhas de chat também passaram a esperar só o registro inteiro, e não mais
700 bytes à frente (`WatchEnsureChatRecord()`).

## Peças

- `fake_live.py`: servidor falso do Watch Live (`/spectate/stream`, como o
  wg-camp) com um host simulado.
  - O host anda a 59,7 quadros/s (as partidas de 08/12 deram 59,1-59,6).
  - Ele manda lotes de 0,3 s, que chegam 40-250 ms depois; 1 em 40 chega 1,5-3 s
    depois.
  - Roteiro: normal até 80 s; lag de 80 a 200 s (cerca de 60% da velocidade, com
    travadas de 0,2-1 s); normal até 320 s; fim.
- `fake_emu.cpp`: "emulador" que carrega a DLL de teste e entra no Watch Live sem
  janela, como o RetroArch do broadcaster.
  - Pede um quadro por vez a 60 fps, como o limitador do RetroArch: se atrasou,
    segue dali, sem correr atrás.
  - Grava cada chamada ao `kailleraModifyPlayValues` que levou mais de 50 ms
    (uma travada).
- `build.cmd`: compila a DLL de teste em `out\dll` e o `out\fake_emu.exe`.
  - Defines `WECAMP_BROADCASTER` e `N02_STREAM_LOCAL_TEST`. O segundo faz a DLL
    ler de `127.0.0.1:5071` (`common/n02_stream.h`).
  - O `x64\Release` da DLL de verdade não é tocado.
- `rodar.ps1`: sobe o servidor e, `-Atraso` segundos depois (20, como o
  broadcaster), dois `fake_emu` lendo a mesma sessão ao mesmo tempo: um sem folga
  e um com `-Folga`. No fim, mostra o `logs\folga.log` de cada um e o
  `analisar.py`, com as travadas por fase do roteiro.

## Como rodar

```
build.cmd
powershell -ExecutionPolicy Bypass -File rodar.ps1 -Folga 10
```

`-Escala 0.3` encurta o roteiro, para um teste rápido. Cada rodada fica em
`out\rodada-<data>`.

## Resultado (2026-12-09)

Três espectadores na mesma sessão (folga 0, 5 e 10 s), todos com a mesma DLL e
as duas correções; o "sem folga" é `WECAMP_WATCH_BUFFER_S=0`. Travada = uma
chamada de mais de 20 ms.

| Cenário | Fase | Sem folga | Folga 5 s | Folga 10 s |
|---|---|---|---|---|
| normal | lag (80-200 s) | 70 travadas, 59 s com engasgo | 4 pausas de 7-9 s | 2 pausas de 15-16 s |
| normal | depois do lag (200-320 s) | 8 travadas, 10 s com engasgo | 0 | 0 |
| rede ruim | lag (80-200 s) | 60 travadas, 60 s com engasgo | 4 pausas de 7-9 s | 2 pausas de 16-18 s |
| rede ruim | depois do lag (200-320 s) | 5 travadas, 7 s com engasgo | 0 | 0 |

O tempo parado no total é o mesmo (~31-33 s): é o que o host perdeu além do
atraso inicial. A folga só junta esse tempo em poucas pausas, e depois do lag
não sobra nenhuma.

Por que o padrão é 5 s e não 10: com a partida ainda em lag, cada pausa dura
mais ou menos folga / velocidade do host. As pausas de 15-18 s parecem uma live
caída, e depois do lag as duas folgas ficaram sem travada.

Duas falhas apareceram nas rodadas e foram corrigidas:
- **A 1ª versão pausava longe do ao vivo.** O buffer de reprodução só é
  reabastecido quando esvazia. Por isso ela pausava sempre que a folga tinha
  diminuído um pouco: o host anda a 59,x fps e o broadcaster a 60. Agora, antes
  de pausar, ela pega o que a thread de rede já tem.
- **A espera de 700 bytes depois de cada chat** fazia a de 5 s, que terminava o
  lag com pouca folga, travar como a sem folga.
