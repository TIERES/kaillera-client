#pragma once

#include "n02_wecamp.h" // N02_LIVE_NOTICE_LINES, N02_LIVE_NOTICE_LEN

// Placar ao vivo (2026-11-07): the match the frontend reads from the game's
// RAM goes to WE Camp (wg-camp's POST /api/live/match), which shows it as a
// "Ao vivo" card and links it to the players' championship game or friendly.
//
// RetroArch TIERES (retroarch-k3, kaillera/kaillera_sync.c) watches the
// Winning Eleven 2002 engine's match - teams, which pad controls each side,
// score, clock, scorers - and calls the kailleraLiveMatch() export with a
// JSON state at every goal, period change, end of match and every ~15 s.
// Every PC of the match sends it (the game runs in lockstep, so they all see
// the same); WE Camp merges them and checks the final scores agree.
//
// A worker thread sends: each state carries the whole match, so only the
// newest one waiting matters - one that arrives while the previous is still
// going replaces the one waiting, except that a final state is never
// replaced by a later non-final one.

// Queues a state for WE Camp. stateJson: the frontend's JSON; players: the
// game's nicks in 1P,2P,... order, comma separated; reporter: our nick;
// room: the room's game name. final: the end of the match (sent with retries).
void n02_live_submit(const char* stateJson, const char* players, const char* reporter, const char* room, bool final);

// The player left the match (Leave, Drop, the Kaillera window closed - the
// game ended without its final): the last state goes again with "left=1",
// and WE Camp marks the match being played as interrupted right away
// (2026-11-08). Nothing after the match's final. The worker keeps the DLL
// loaded until it's sent (n02_thread.h), even if Kaillera is closing.
void n02_live_left();

// WE Camp's notices for the players' screen (2026-11-30), in its answer to a
// state: once the match is linked to a championship game or a friendly
// (from the match settings screen on), what it counts for - "Partida valida
// pelo campeonato X - mata-mata, jogo de volta", "... amistoso cadastrado no
// portal (jogo 2 de 3)"; and a match's end that leaves a knockout tie (or an
// aggregate friendly) tied, what the players must do now by the rule - "go
// back to the menu and start a new match with Prorrogacao ON, Gol de ouro
// OFF, Penaltis ON". Called on the emulator's thread: the lines waiting to be
// shown (copied to out, at most N02_LIVE_NOTICE_LINES), each only once; 0 = none.
// final (optional): true when they answer the match's final state (the end's).
int n02_live_take_notice(char out[N02_LIVE_NOTICE_LINES][N02_LIVE_NOTICE_LEN], bool* final = NULL);

// A new game started: a notice of the previous one that never got shown is dropped.
void n02_live_clear_notice();

// Reconectar (2026-11-16, kcore/kaillera_retryconnect.cpp): the match being
// resumed from a Stream ao vivo replay. sessionId = that replay's session id
// (NULL = none - the game ended): every state sent while it's set carries
// "resume=<id>", and WE Camp continues the interrupted match of that replay
// on the same card (the resumed match's frames restart at 1, its kickoff is
// 0 - it can't be found by the usual key).
void n02_live_set_resume(const char* sessionId);

// Tells WE Camp about the Reconectar, from a worker thread (a few tries):
// phase "start" right after the host picked the replay - the interrupted
// match goes back to the top of "Ao vivo" as "Reconectando" until the
// resumed match's first state; "cancel" when the game ended before the host
// released the controls (it goes back to being the interrupted match).
void n02_live_reconnect(const char* sessionId, const char* phase);
