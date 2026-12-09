#pragma once

// retry-connect - resume a dropped Kaillera-mode match from a recorded
// .krec, as a synchronized group replay the host navigates using
// RetroArch's own native Pause key (repeatable) and commits to live play
// with Enter (only valid while paused).
//
// kaillera_core.cpp/.h own the wire transport (RETRYCON_SELECT/CONTROL/NAK,
// see k_instruction.h) and just forward parsed messages to the
// kaillera_retryconnect_*_callback() functions this file implements. This
// file owns the actual behavior:
//  - downloading the host's chosen replay from the community server so
//    every player in the room ends up with byte-identical bytes;
//  - feeding kailleraModifyPlayValues() from that local recording instead of
//    the real controller while a session is active (kaillera_core.cpp's
//    kaillera_modify_play_values() calls kaillera_retryconnect_pump()/
//    kaillera_retryconnect_modify_play_values() - see kaillera_core.cpp);
//  - relaying RetroArch's native pause/resume/go-live to every other player,
//    and telling RetroArch what a remote player just did.
//
// The RetroArch-side half of this (retroarch-k3-ffw: detecting the local
// Pause/Enter presses, keeping the connection alive while natively paused,
// and calling the exported kailleraRetryConnect* functions below) is a
// separate, not-yet-implemented piece - see the project's retry-connect
// design notes. Everything in this file is ready for that side to call into.

// Called by the UI (the "Reconectar" button's filtered replay list) once the
// host has picked a replay - `when` is that entry's own N02ReplayEntry::when
// ("DD-MM-YYYY HH:MM", already formatted server-side), used only to word the
// deferred "CONTINUANDO PARTIDA: ..." room-chat announcement below (a single
// real GAMECHAT broadcast - the server relays it back to the host too, so
// everyone including the host sees the exact same wording; no separate wire
// field needed). Downloads the replay into .\records\, loads it, starts the
// normal GAMEBEGN/GAMRSRDY handshake (kaillera_start_game()) and, on success,
// broadcasts RETRYCON_SELECT so every other player in the room fetches the
// exact same file. Returns false on failure (caller should show an error -
// this function already raises one via kaillera_error_callback, so the caller
// only needs to avoid proceeding, not show its own).
bool kaillera_retryconnect_host_select(const char* session_id, const char* when);

// A player who isn't the room's owner picked the replay (any player may press
// Reconectar - Walter, 2026-12-03): asks the owner (RETRYCON_REQUEST), whose
// DLL then runs kaillera_retryconnect_host_select() as if it had picked it -
// the owner keeps the controls (fast-forward/Enter when there's no saved
// point), only the choice is the other player's. True if the request went out.
bool kaillera_retryconnect_request(const char* session_id, const char* when);

// The replay being resumed (its WE Camp session id) - "" when none.
const char* kaillera_retryconnect_session_id();

// True from a successful select (host or peer) until a RETRYCON_CONTROL
// GO_LIVE or RETRYCON_NAK ends the attempt. Gates
// kaillera_modify_play_values()'s retry-connect fast path, and also makes
// kailleraIsPlaybackMode() report true (see kailleraclient.cpp) so RetroArch
// allows fast-forward during the replay, same as it already does for actual
// Playback mode.
bool kaillera_retryconnect_active();

// True only for the room's host while a session is active - gates whether
// RetroArch should let the local Pause/Enter keys do anything at all during
// retry-connect (a peer's local presses must not affect anyone; only the
// host navigates). RetroArch should call this (via a new export) before
// acting on either key.
bool kaillera_retryconnect_can_control();

// Called (via a new export) when RetroArch detects the LOCAL user (already
// confirmed to be the host - see kaillera_retryconnect_can_control() above)
// pressed native Pause/Resume, or Enter to go live. `frame_index` is
// RetroArch's own authoritative frame counter (current_core_frame in
// kaillera.c) at the moment of the action - relayed to every other player
// unchanged via RETRYCON_CONTROL. No-op if kaillera_retryconnect_can_control()
// is false (defense in depth - RetroArch is expected to have already gated
// this itself).
void kaillera_retryconnect_notify_local_control(int action, int frame_index);

// Called (via a new export) once per RetroArch tick - including while
// natively paused, which is why this needs its own poll rather than reusing
// kailleraModifyPlayValues() (RetroArch stops calling that while paused).
// Returns true and fills *out_action/*out_frame_index exactly once per
// remote RETRYCON_CONTROL received (PAUSE/RESUME/GO_LIVE - RetroArch should
// mirror it: call the matching command_event(), and for GO_LIVE also stop
// expecting replay-sourced input - kaillera_retryconnect_active() already
// flips to false for that case). Returns false when there's nothing new.
bool kaillera_retryconnect_poll(int* out_action, int* out_frame_index);

// Called once per kaillera_retryconnect_pump() (kaillera_core.cpp) - fires
// the host's deferred "CONTINUANDO PARTIDA: ..." game-chat announcement
// (queued by kaillera_retryconnect_host_select()) once its few-second delay
// has elapsed. No-op with nothing pending (the overwhelmingly common case,
// since this only ever has something queued for a few seconds right after
// "Reconectar").
void kaillera_retryconnect_check_pending_announce();

// Called from kaillera_core.cpp's kaillera_modify_play_values() once it's
// confirmed we're still active after draining pending instructions - serves
// the next input frame from the local recording. Same return convention as
// the emulator's normal MPV (byte length served).
int kaillera_retryconnect_modify_play_values(void* values, int size);

// Host-only fast-forward handoff. Fast-forwarding a group replay is host-only
// and purely local (RetroArch's own hotkey handling, not this file) precisely
// because different machines/cores aren't guaranteed to reach the same frame
// at the same real-world time - so the moment the host stops, it calls this
// (via a new export) with a full core savestate (RetroArch's core_serialize()
// output) instead of trying to get everyone to reproduce the same frame by
// replaying it themselves. Uploads `data`/`size` to the community server and,
// on success, broadcasts RC_ACTION_STATE_READY(frame_index) - frame_index is
// this reader's own current position, meaningful across machines because
// kaillera_retryconnect_host_select()/select_callback() already guarantee
// every client is reading the exact same file. Falls back to a plain
// RC_ACTION_PAUSE broadcast if the upload itself fails, so peers at least
// stop (even though no longer frame-accurate with the host). No-op if not
// host (defense in depth - RetroArch is expected to have already gated this
// via kaillera_retryconnect_can_control()).
void kaillera_retryconnect_upload_state(const void* data, int size);

// Companion to kaillera_retryconnect_upload_state() above, called (via a new
// export) once RetroArch sees a remote RC_ACTION_STATE_READY (from
// kaillera_retryconnect_poll()). Downloads the state into outBuffer (capacity
// bufferCap - the caller must size this from its own core_serialize_size(),
// which has to match the host's since every client runs the same
// core/content) and, on success, re-anchors this reader's position to the
// exact frame the state was taken at (see krec_reader::seek_to_frame()) so
// future reads/pauses/go-lives from this same session stay aligned -
// regardless of whether this reader was already ahead of or behind that
// frame. Fills *out_frame_index (may be NULL) for the caller's own
// informational use; the repositioning above happens either way. Returns the
// number of bytes written to outBuffer (hand straight to core_unserialize()),
// or -1 on any failure (network, no state uploaded yet, buffer too small).
int kaillera_retryconnect_download_state(void* outBuffer, int bufferCap, int* out_frame_index);

// Host-only local rewind support (toolbar "Rebobinar" button, retroarch-k3).
// Unlike kaillera_retryconnect_download_state() above, these three never
// touch the network by themselves - the frontend is expected to (1) restore
// its own core state from a locally-kept checkpoint (a core_serialize() blob
// it captured earlier at some prior frame - this file has no opinion on how
// those are kept, that's the frontend's own checkpoint ring, mirroring the
// one already built for solo "Reproducao de Replay"), (2) call
// kaillera_retryconnect_seek_local() to re-anchor this reader to that exact
// frame, then (3) call the existing kaillera_retryconnect_upload_state() with
// that same checkpoint's bytes - which reads g_reader's now-updated position
// as its frame_index and broadcasts RC_ACTION_STATE_READY exactly as a normal
// Pause would, so every peer converges via the SAME already-working
// ApplyRetryConnectStateReady() path with no peer-side changes needed.

// "Sem M. Card" of the replay being resumed (1 = no memory card, 0 = with -
// also for replays without the marker, see krec_reader.h): every player
// resumes it the way it was played, whatever the room's checkbox says.
int kaillera_retryconnect_no_memcard();
// Same for "MultiTap" (1 = allowed, 0 = off / no marker).
int kaillera_retryconnect_multitap();
// Same for "M. Card online": the cards (SHA-256s) the replay started with.
// The resumed match reuses them read-only - its saves aren't sent back.
bool kaillera_retryconnect_mconline(char sha[2][65]);

// Resume points ("ponto salvo" - see kaillera_retryconnect.cpp). Every live
// game tracks its input: kaillera_resume_game_start() when it starts,
// kaillera_resume_track() with each kailleraModifyPlayValues() result (the
// same bytes the Stream ao vivo records), kaillera_resume_game_end() when it
// ends. RetroArch takes kaillera_resume_mark() (input frames so far) right
// after serializing a restore point and, when the game ends (the player
// leaves), hands the newest one every PC confirmed to kaillera_resume_save()
// with that mark - saved under records\reconectar, with the mark and the
// input hash at it. Every PC saves its own: in a Reconectar the host's is
// used, or, if its PC has none (it lost power...), another player's PC sends
// its own (RC_ACTION_NEED_POINT).
void kaillera_resume_game_start(const char* game);
void kaillera_resume_game_end();
void kaillera_resume_track(const void* values, int len);
int kaillera_resume_mark();
bool kaillera_resume_save(int frame, const void* state, int state_size, const void* image, int image_size);
// kaillera_resume_save() writes from a thread of its own: waits for it
// (kailleraShutdown(), before the DLL is unloaded).
void kaillera_resume_wait();

// Three saved points per match (Walter, 2026-12-08): a freeze left the only
// one - the newest every PC confirmed - frozen too. RetroArch now hands over
// the newest one (slot 0) and two older ones about a minute apart (slots 1
// and 2), each with the match's clock and score then, read from the game's
// RAM by the Placar ao vivo (retroarch-k3's rc_point_clock_t - the same 12
// bytes). The Reconectar lists them to pick from. Read whether or not the
// player is logged into WE Camp (2026-12-08: two test accounts got "momento
// do jogo desconhecido").
#pragma pack(push, 1)
struct ResumeClock {
	unsigned char kind;     // RESUME_CLOCK_*
	unsigned char period;   // 0/1 the halves, 2/3 extra time, 4 the penalty shootout
	unsigned char flags;    // RESUME_CLOCK_OVER, RESUME_CLOCK_SWAPPED
	unsigned char reserved;
	unsigned char score[2];
	unsigned char pens[2];  // the shootout's score (period 4)
	unsigned short clock;   // frames left in the period
	unsigned short half;    // the period's length in frames
};
#pragma pack(pop)
#define RESUME_CLOCK_NONE  0 // not a game the Placar ao vivo reads (or not logged in)
#define RESUME_CLOCK_MATCH 1 // a match being played
#define RESUME_CLOCK_MENU  2 // out of a match (menus, the result screen...)
#define RESUME_CLOCK_OVER  1 // the referee ended the period
#define RESUME_CLOCK_SWAPPED 2 // the game's scoreboard shows VISITA first then (WE2002's 2nd half)

#define RESUME_SLOTS 3
bool kaillera_resume_save_slot(int frame, const void* state, int state_size, const void* image, int image_size,
	const ResumeClock* clock, int slot);

// The choice of the point (Walter, 2026-12-08). Whoever picked the replay
// (the "chooser") gets a list of every saved point of that replay - this
// PC's, with their pictures, and the others' (RETRYCON_POINTS, as text) - and
// picks one, or the replay's start; "Reconectar por timeline" opens the
// replay paused there instead of going live by itself, for the host to
// fast-forward/pause to the moment and press Enter (the first version's
// toolbar). The pick (RETRYCON_CHOICE) goes to everyone: the room's owner
// starts the game, and the PC that has the point sends it like a pause.
#define RC_POINTS_MAX 8 // points listed per PC
struct RcPointRow {
	int frame;          // the replay's frame; 0 = its start (timeline only)
	ResumeClock clock;
	bool local;         // this PC has it - its picture can be shown
	char where[100];    // "PC de TUTORIAL, PC de TESTE"
};
// The rows for the list (newest first, the replay's start last) and a
// status line (whose lists came). Any thread.
int kaillera_retryconnect_point_rows(RcPointRow* rows, int cap, char* status, int status_cap);
// A point of this PC's: its picture as 32-bit top-down BGRA pixels
// (malloc()'d - the caller frees them). false if there's none.
bool kaillera_retryconnect_point_image(int frame, unsigned char** bgra, int* width, int* height);
// The match's clock as a label: "32' do 2o tempo (77')" (with the ordinal
// sign); the score as "1 x 0".
void kaillera_retryconnect_clock_label(const ResumeClock* c, wchar_t* out, int cap);
void kaillera_retryconnect_score_label(const ResumeClock* c, wchar_t* out, int cap);
// A pick is waiting on this PC (the dialog should be up): its serial, else 0.
int kaillera_retryconnect_choosing_here();
// Another PC's list came (`nick`'s).
bool kaillera_retryconnect_list_from(const char* nick);
// This PC picks (the dialog, UI thread): frame 0 = the replay's start.
// serial: kaillera_retryconnect_choosing_here()'s when the dialog opened.
void kaillera_retryconnect_choose(int serial, int frame, bool timeline);
// This PC gave up picking: the Reconectar is cancelled on every PC.
void kaillera_retryconnect_choose_cancel(int serial);
// Some player (`chooser`) is picking the point now - the room's owner's
// Start would make it a normal game.
bool kaillera_retryconnect_pick_waiting(char* chooser, int cap);
// The room's owner starts a new game instead: the pick is cancelled on every PC.
void kaillera_retryconnect_abort_pick();
// The pick made: "Reconectar por timeline" - RetroArch neither goes live by
// itself nor hides the messages; the host steers (kailleraRetryConnectTimeline()).
bool kaillera_retryconnect_timeline();
// A player left the room - `nick`, or this PC (NULL: Leave, Kaillera closed,
// the room closed) - before the Reconectar's game started: it's cancelled,
// and the list and its picture close on every PC (Walter, 2026-12-08).
void kaillera_retryconnect_room_left(const char* nick);

// The host plays the replay (Walter, 2026-12-08: a player's screen stayed on
// the host's last pause while the host fast-forwarded the timeline). While it
// isn't paused, the host's RetroArch says where it is (RC_ACTION_HOST_AT, a
// few times a second); the other PCs play the same state with the same input,
// fast-forwarding to keep up - so they see what the host sees.
// The host's replay position, or -1 (none since its last pause/state); its
// age in ms in *age_ms.
int kaillera_retryconnect_host_at(int* age_ms);

// Host, once, early in a Reconectar replay: the saved point that matches the
// chosen replay (found when it was opened), state + picture bytes into buf -
// returns the byte count and its frame (-1: none, already taken, or a state
// that isn't `state_size` bytes, this core's). The caller loads it, seeks to
// the frame and hands it to everyone like a pause.
int kaillera_retryconnect_take_resume_point(void* buf, int cap, int state_size, int* out_frame);
// (The chosen one, when the replay's chooser picked one of this PC's.)

// Going live by itself (Walter, 2026-12-03): when the replay opens at the
// match's saved point, every PC loads that same state and nobody has to look
// for the moment to resume - so there's no Enter, the countdown starts once
// they all have it.
// - kaillera_retryconnect_game_start(): the game's player count (_gameCallback).
// - kaillera_retryconnect_state_loaded(): a player's PC (not the host) just
//   loaded the state of frame_index - sends RC_ACTION_STATE_LOADED.
// - kaillera_retryconnect_all_loaded(): host - every other player's PC said
//   it loaded frame_index.
void kaillera_retryconnect_game_start(int numplayers);
void kaillera_retryconnect_state_loaded(int frame_index);
bool kaillera_retryconnect_all_loaded(int frame_index);

// A player dropped (GAMRDROP, kaillera_core.cpp): true when, on a peer, it was
// the host while the replay was still being served - nobody is left to steer
// it or go live, so the caller ends this player's game too (TIERES test,
// 2026-11-30: the peer stayed paused on the replay after the host's Drop).
bool kaillera_retryconnect_host_dropped(const char* nick);

// The game ended (kailleraEndGame()/kailleraShutdown()): the resumed match
// stops sending "resume" to WE Camp, and an attempt that never went live
// (the host didn't release the controls) is cancelled there - the match goes
// back to being the interrupted one (common/n02_live.h). With `reset` (the
// game's own thread, kailleraEndGame()) the session is closed too, so the
// next game of this Kaillera session doesn't start as a replay.
void kaillera_retryconnect_game_ended(bool reset);

// Current position in the replay - for a caller-side progress bar and to
// compute rewind targets relative to "right now". -1 if no session active.
int kaillera_retryconnect_get_frame_index();

// Total input-frame count of the replay being resumed - for a caller-side
// progress bar. Cached once when the file is opened (kaillera_retryconnect_
// host_select()/select_callback()), not recomputed per call. -1 if no
// session active.
int kaillera_retryconnect_get_total_frames();

// Repositions g_reader to `frame_index` with no network I/O - see the big
// comment above. Host-only (kaillera_retryconnect_can_control()); a peer's
// own view is always authoritatively overwritten by the host's next
// broadcast anyway, so peers have no legitimate reason to call this.
void kaillera_retryconnect_seek_local(int frame_index);
