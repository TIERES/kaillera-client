/******************************************************************************
Live spectator streaming.

While a game is being recorded locally to a .krec file, the host can also
enable this to push a copy of the same records (frame/chat/drop) to an HTTP
endpoint in small periodic batches, so a separate web service can relay the
match to spectators. This module owns the outbound batching/POSTing and never
blocks the caller - all network I/O happens on its own background thread.

Wire contract (for the receiving web endpoint):
  - POST {host:port/path} roughly every N02_STREAM_BATCH_MS while there is
    data to send, plus one final POST when the session ends.
  - Headers: X-Session-Id: <id>, X-Sequence: <uint, 0-based per session>,
    X-Session-End: true (only on the last POST of a session), and
    X-Api-Key: <key> when an API key has been configured.
  - The first POST of a session is prefixed with a 400-byte header, byte
    identical to the local .krec KRC1 header (magic + appName + gameName +
    timestamp + playerno + numplayers + 4x32-byte player names).
  - The body (after the optional header) is a straight concatenation of
    records in the same format written to .krec: 0x12+short len+len bytes
    (frame), 0x08+nick\0+msg\0 (chat), 0x14+nick\0+4-byte player number
    (drop). Concatenating all batches of a session in X-Sequence order
    reproduces a valid .krec record stream.
******************************************************************************/
#pragma once

// Built-in default spectate endpoint (the community server), used whenever
// the user leaves the corresponding part of the "Endpoint" field blank - so
// enabling "Stream live" works with zero configuration. The API key here is
// only a mild abuse deterrent, not a real secret: it ships inside a DLL
// handed out to every player, so anyone can extract it from the binary.
#ifdef N02_STREAM_LOCAL_TEST
// Test builds only (tools/watch_folga_test): everything against a fake
// server on this PC.
#define N02_STREAM_DEFAULT_HOST "127.0.0.1"
#define N02_STREAM_DEFAULT_PORT 5071
#else
#define N02_STREAM_DEFAULT_HOST "we2002.wgs.dev.br"
#define N02_STREAM_DEFAULT_PORT 8080
#endif
#define N02_STREAM_DEFAULT_PATH "/spectate/ingest"
#define N02_STREAM_DEFAULT_API_KEY "25dc982372ced3c0f18a53e18d9224a8ebbec36974e9f6520ea8fb3e88b0aa22"

// Sets the destination for the next session(s). apiKey may be NULL/empty if
// the endpoint doesn't require one. Safe to call any time; takes effect on
// the next n02_stream_start_session().
void n02_stream_configure(const char* host, int port, const char* path, const char* apiKey);

// Parses a user-typed "[apikey@]host[:port][/path]" endpoint string (any
// part may be omitted - e.g. "", "/ingest", ":9090", "secret@host:9090/ingest")
// and configures the stream, falling back to defaultHost/defaultPort/
// defaultPath/defaultApiKey for whichever parts were omitted (an omitted
// "key@" prefix falls back to defaultApiKey, which may itself be "" for no
// X-Api-Key header).
void n02_stream_configure_from_text(const char* rawEndpoint, const char* defaultHost, int defaultPort, const char* defaultPath, const char* defaultApiKey);

// Starts a new streaming session and (lazily) the background sender thread.
// playerNames must point to 4 buffers of 32 bytes each (may be NULL).
// ownerName is the hosting user's own name (may be NULL/empty) - sent as the
// X-Owner-Name header on every batch, so a spectator's /spectate/lookup can
// disambiguate rooms that share the same name by also matching the host,
// same as the room list already shows both a game name and an owner.
void n02_stream_start_session(const char* appName, const char* gameName, int playerno, int numplayers, char playerNames[4][32], const char* ownerName);

// A Reconectar's game: the replay's session id it continues (NULL: none) -
// sent as X-Resume-Of by the next n02_stream_start_session()'s batches.
void n02_stream_set_resume_of(const char* sessionId);

// Enqueues one record, mirroring exactly what's written to the local .krec
// file for the same event. No-op if no session is active. Never blocks.
void n02_stream_push_frame(const void* values, int len);
void n02_stream_push_chat(const char* nick, const char* text);
void n02_stream_push_drop(const char* nick, int playernb);

// Marks the current session finished; the next batch sent will carry
// X-Session-End: true. Safe to call even if no session is active.
void n02_stream_end_session();

// Called from kailleraShutdown(): ends any active session and stops the
// background thread.
void n02_stream_shutdown();

// "Ir direto para o Ao Vivo!" (kaillera-client's Watch Live toolbar) -
// host-side half. Call n02_stream_check_state_requested() from the
// frontend's per-frame tick while hosting (no-op/false if no session is
// active - safe to call unconditionally). It never blocks: a background
// thread polls the server and this just reports what it found. Returns true
// once per pending request when a spectator wants a fresh sync point - the
// frontend should then take a retro_serialize() (no need to pause - this
// doesn't touch local gameplay) and hand it to n02_stream_upload_state()
// below.
bool n02_stream_check_state_requested();

// Uploads a state a spectator asked for (see above), in the background -
// returns right after copying `data`. Must be called on the same thread that
// drives kailleraModifyPlayValues(), after the frame whose end state `data`
// is and before the next frame's input goes through (the frontend's
// per-frame tick, right before kailleraSyncData()): that's what lets it pair
// the state with the exact stream offset of the next input the state hasn't
// applied yet. `frameIndex` need only be locally meaningful (echoed back to
// whoever downloads it - not interpreted by the server); `data`/`size` is
// the raw retro_serialize() bytes. No-op if no session is active.
void n02_stream_upload_state(int frameIndex, const void* data, int size);

// WE Camp broadcaster: the savestate of a WE Camp card's start (the match's
// settings screen, a Repeat or the kickoff - `card` is its frame, the card's
// key at WE Camp), taken and paired with the stream offset exactly like
// n02_stream_upload_state() above (same thread, same moment of the frame).
// Uploaded in the background to /spectate/<session>/checkpoint?card=<card>,
// kept there (not replaced by "Ir ao vivo!" states) and retried a few times -
// the broadcaster starts the card's YouTube live from it. No-op if no session
// is active (only the PC sending the Stream ao vivo has one).
void n02_stream_upload_checkpoint(int card, int frameIndex, const void* data, int size);
