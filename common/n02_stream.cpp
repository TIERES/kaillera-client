#include "n02_stream.h"

#include <windows.h>
#include "k_socket.h"
#include "nThread.h"
#include "n02_pack.h" // states go up packed
#include "../stats.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

///////////////////////////////////////////////////////////////////////////////
// Endpoint configuration
///////////////////////////////////////////////////////////////////////////////

static char g_stream_host[256] = { 0 };
static int  g_stream_port = 0;
static char g_stream_path[256] = { 0 };
static char g_stream_api_key[128] = { 0 };

void n02_stream_configure(const char* host, int port, const char* path, const char* apiKey) {
	strncpy(g_stream_host, (host != NULL) ? host : "", sizeof(g_stream_host) - 1);
	g_stream_host[sizeof(g_stream_host) - 1] = 0;
	g_stream_port = port;
	strncpy(g_stream_path, (path != NULL && *path != 0) ? path : "/", sizeof(g_stream_path) - 1);
	g_stream_path[sizeof(g_stream_path) - 1] = 0;
	strncpy(g_stream_api_key, (apiKey != NULL) ? apiKey : "", sizeof(g_stream_api_key) - 1);
	g_stream_api_key[sizeof(g_stream_api_key) - 1] = 0;
}

void n02_stream_configure_from_text(const char* rawEndpoint, const char* defaultHost, int defaultPort, const char* defaultPath, const char* defaultApiKey) {
	char buf[256];
	strncpy(buf, (rawEndpoint != NULL) ? rawEndpoint : "", sizeof(buf) - 1);
	buf[sizeof(buf) - 1] = 0;

	char apiKey[128];
	apiKey[0] = 0;
	char* atPos = strchr(buf, '@');
	if (atPos != NULL) {
		int keyLen = (int)(atPos - buf);
		if (keyLen >= (int)sizeof(apiKey)) keyLen = sizeof(apiKey) - 1;
		memcpy(apiKey, buf, keyLen);
		apiKey[keyLen] = 0;
		memmove(buf, atPos + 1, strlen(atPos + 1) + 1);
	} else {
		strncpy(apiKey, (defaultApiKey != NULL) ? defaultApiKey : "", sizeof(apiKey) - 1);
		apiKey[sizeof(apiKey) - 1] = 0;
	}

	char path[256];
	char* slashPos = strchr(buf, '/');
	if (slashPos != NULL) {
		strncpy(path, slashPos, sizeof(path) - 1);
		path[sizeof(path) - 1] = 0;
		*slashPos = 0;
	} else {
		strncpy(path, (defaultPath != NULL) ? defaultPath : "/", sizeof(path) - 1);
		path[sizeof(path) - 1] = 0;
	}

	int port = defaultPort;
	char* colonPos = strchr(buf, ':');
	if (colonPos != NULL) {
		if (colonPos[1] != 0)
			port = atoi(colonPos + 1);
		*colonPos = 0;
	}

	char host[256];
	strncpy(host, buf, sizeof(host) - 1);
	host[sizeof(host) - 1] = 0;
	if (host[0] == 0)
		strncpy(host, (defaultHost != NULL) ? defaultHost : "", sizeof(host) - 1);
	host[sizeof(host) - 1] = 0;

	n02_stream_configure(host, port, path, apiKey);
}

///////////////////////////////////////////////////////////////////////////////
// Record queue - single producer (the thread driving kailleraModifyPlayValues
// and the chat/drop callbacks), single consumer (StreamThread below).
///////////////////////////////////////////////////////////////////////////////

#define N02_STREAM_RECORD_MAX 512

// The records waiting for StreamThread, oldest first, each one stored as
// [u16 length][the record's bytes] in one growable buffer. It used to be a
// fixed ring of 8192 records (~2.3 minutes of frames): on 2026-12-09 the
// WE Camp server stopped answering for ~8 minutes mid-match, the ring
// overwrote its oldest frames, and the stream on the server lost ~5.4
// minutes of the match (and later ~40 s more) - every spectator, the
// broadcaster and the online replay desynced from there on, while the
// players' own game went on fine. A frame is 27 bytes for 2 players
// (~1.6 KB/s), so the cap below holds hours of a server outage; only past
// it does the oldest record go (drop-oldest), as before.
#ifndef N02_STREAM_QUEUE_INITIAL_BYTES // tools/stream_test builds a tiny queue to test the cap
#define N02_STREAM_QUEUE_INITIAL_BYTES (256 * 1024)
#endif
#ifndef N02_STREAM_QUEUE_MAX_BYTES
#define N02_STREAM_QUEUE_MAX_BYTES     (64 * 1024 * 1024)
#endif

static CRITICAL_SECTION g_stream_lock;
static bool g_stream_lock_init = false;
static char* g_stream_q = NULL;    // the buffer (NULL until the first record)
static int g_stream_q_cap = 0;     // bytes allocated
static int g_stream_q_start = 0;   // first byte still queued
static int g_stream_q_end = 0;     // one past the last byte queued
static unsigned int g_stream_q_dropped = 0; // records lost to the cap, this session

// Stream offset, in the server's own <session_id>.krec.part coordinates
// (KRC1 header included - StreamThread always sends it first), right past
// the last record handed to StreamEnqueue() - i.e. exactly where the *next*
// record pushed will land once StreamThread gets it there. Advanced
// synchronously by whoever pushes, which for frames is the emulator's own
// thread (kailleraModifyPlayValues()) - so when that same thread reads it
// right after a core_serialize(), every frame the state has already applied
// is before this offset and every frame it hasn't is after it. That's what
// makes "Ir direto para o Ao Vivo!" frame-exact - see n02_stream_upload_state().
// Counting bytes already POSTed instead (what this used to do) lagged a
// whole batch plus the POST itself behind, so a spectator re-applied a few
// dozen inputs the state had already consumed and stayed shifted by that
// many frames for good - a permanent desync, not a self-correcting one.
// Protected by g_stream_lock.
static int g_stream_bytes_enqueued = 0;

static void StreamEnsureLock() {
	if (!g_stream_lock_init) {
		InitializeCriticalSection(&g_stream_lock);
		g_stream_lock_init = true;
	}
}

// Moves the queued bytes to the front of the buffer. Callers hold the lock.
static void StreamQueueCompact() {
	if (g_stream_q_start == 0)
		return;
	int used = g_stream_q_end - g_stream_q_start;
	if (used > 0)
		memmove(g_stream_q, g_stream_q + g_stream_q_start, used);
	g_stream_q_start = 0;
	g_stream_q_end = used;
}

// Makes room for `need` more bytes at the end: compacts, then grows the
// buffer (doubling, up to N02_STREAM_QUEUE_MAX_BYTES), and only when that
// is not enough (or the allocation fails) drops the oldest records.
// Callers hold the lock.
static void StreamQueueReserve(int need) {
	if (g_stream_q_end + need <= g_stream_q_cap)
		return;
	StreamQueueCompact();
	int used = g_stream_q_end;
	if (used + need > g_stream_q_cap && g_stream_q_cap < N02_STREAM_QUEUE_MAX_BYTES) {
		int cap = g_stream_q_cap > 0 ? g_stream_q_cap : N02_STREAM_QUEUE_INITIAL_BYTES;
		while (cap < used + need && cap < N02_STREAM_QUEUE_MAX_BYTES)
			cap *= 2;
		if (cap > N02_STREAM_QUEUE_MAX_BYTES)
			cap = N02_STREAM_QUEUE_MAX_BYTES;
		char* grown = (char*)realloc(g_stream_q, cap);
		if (grown != NULL) {
			g_stream_q = grown;
			g_stream_q_cap = cap;
		}
	}
	// Still no room: drop-oldest. g_stream_bytes_enqueued drops with each
	// record, so the offsets handed to the server stay those of the stream
	// it will actually get.
	while (g_stream_q_end + need > g_stream_q_cap && g_stream_q_start < g_stream_q_end) {
		unsigned short oldLen;
		memcpy(&oldLen, g_stream_q + g_stream_q_start, 2);
		g_stream_q_start += 2 + oldLen;
		g_stream_bytes_enqueued -= oldLen;
		g_stream_q_dropped++;
	}
	StreamQueueCompact();
}

static void StreamEnqueue(const char* bytes, int len) {
	if (len <= 0)
		return;
	if (len > N02_STREAM_RECORD_MAX)
		len = N02_STREAM_RECORD_MAX;
	StreamEnsureLock();
	EnterCriticalSection(&g_stream_lock);
	StreamQueueReserve(2 + len);
	if (g_stream_q_end + 2 + len <= g_stream_q_cap) {
		unsigned short recLen = (unsigned short)len;
		memcpy(g_stream_q + g_stream_q_end, &recLen, 2);
		memcpy(g_stream_q + g_stream_q_end + 2, bytes, len);
		g_stream_q_end += 2 + len;
		g_stream_bytes_enqueued += len;
	} else {
		g_stream_q_dropped++; // no buffer at all (the first allocation failed)
	}
	LeaveCriticalSection(&g_stream_lock);
}

// Drains as much as fits from the queue (oldest first) into outBuf
// (caller-provided, outCap bytes). Returns the number of bytes written; any
// records that didn't fit stay queued for the next call.
static int StreamDrain(char* outBuf, int outCap) {
	StreamEnsureLock();
	EnterCriticalSection(&g_stream_lock);
	int written = 0;
	while (g_stream_q_start < g_stream_q_end) {
		unsigned short recLen;
		memcpy(&recLen, g_stream_q + g_stream_q_start, 2);
		if (written + recLen > outCap)
			break;
		memcpy(outBuf + written, g_stream_q + g_stream_q_start + 2, recLen);
		written += recLen;
		g_stream_q_start += 2 + recLen;
	}
	if (g_stream_q_start == g_stream_q_end)
		g_stream_q_start = g_stream_q_end = 0; // empty - next record goes at the front
	LeaveCriticalSection(&g_stream_lock);
	return written;
}

static int CopyCStringBounded(char* dst, const char* src, int cap) {
	if (src == NULL) src = "";
	int len = (int)strlen(src) + 1;
	if (len > cap) len = cap;
	if (len <= 0) return 0;
	memcpy(dst, src, len - 1);
	dst[len - 1] = 0;
	return len;
}

///////////////////////////////////////////////////////////////////////////////
// Session state
///////////////////////////////////////////////////////////////////////////////

static bool g_session_active = false;   // a session has been started
static bool g_session_ended = false;    // End() was called, final POST pending
static char g_session_id[64] = { 0 };
static char g_session_owner[64] = { 0 }; // hosting user's name - see X-Owner-Name below
// A Reconectar's game: the session id of the replay it continues, sent as
// X-Resume-Of on every batch (n02_stream_set_resume_of()). WE Camp lists such
// a replay for Reconectar even under its 5-minute minimum - a resumed match
// starts mid-game, so a short one is still a real match (Walter, 2026-12-03).
static char g_session_resume_of[64] = { 0 };
static char g_next_resume_of[64] = { 0 }; // for the next n02_stream_start_session()
static unsigned int g_session_sequence = 0;
static char g_session_header[400];      // KRC1-style header, sent with sequence 0

static void BuildSessionHeader(const char* appName, const char* gameName, int playerno, int numplayers, char playerNames[4][32]) {
	memset(g_session_header, 0, sizeof(g_session_header));
	char* p = g_session_header;
	memcpy(p, "KRC1", 4); p += 4;

	char appBuf[128]; memset(appBuf, 0, sizeof(appBuf));
	strncpy(appBuf, (appName != NULL) ? appName : "", sizeof(appBuf) - 1);
	memcpy(p, appBuf, 128); p += 128;

	char gameBuf[128]; memset(gameBuf, 0, sizeof(gameBuf));
	strncpy(gameBuf, (gameName != NULL) ? gameName : "", sizeof(gameBuf) - 1);
	memcpy(p, gameBuf, 128); p += 128;

	time_t now = time(NULL);
	memcpy(p, &now, 4); p += 4;
	memcpy(p, &playerno, 4); p += 4;
	memcpy(p, &numplayers, 4); p += 4;

	if (playerNames != NULL) {
		memcpy(p, playerNames, 128);
	}
	p += 128;
}

///////////////////////////////////////////////////////////////////////////////
// HTTP POST helper - blocking, raw sockets, no TLS. Only ever called from
// StreamThread's own worker thread, so blocking here is fine. Style mirrors
// DownloadListToBuffer() in kaillera_ui_mslist.cpp.
///////////////////////////////////////////////////////////////////////////////

// Cached DNS result for the (essentially static, community-server) stream
// host - gethostbyname() used to run on *every* POST, and a slow/flaky
// resolver stalling that blocking call was enough by itself to stall the
// whole StreamThread for seconds at a time (see the comment on g_stream_q
// above).
static char g_resolved_host[256] = { 0 };
static struct in_addr g_resolved_addr;
static bool g_resolved_valid = false;

// Reads the reply's status line ("HTTP/1.x NNN ...") and drains the rest so
// the server can close cleanly. Returns NNN, or 0 when no status line came
// back within timeoutMs - the connection dropped, or the server is still busy.
static int ReadHttpStatus(SOCKET s, int timeoutMs) {
	setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeoutMs, sizeof(timeoutMs));
	char head[64];
	int have = 0;
	char discard[512];
	DWORD start = GetTickCount();
	while (GetTickCount() - start < (DWORD)timeoutMs) {
		int r;
		if (have < (int)sizeof(head) - 1) {
			r = recv(s, head + have, sizeof(head) - 1 - have, 0);
			if (r > 0)
				have += r;
		} else {
			r = recv(s, discard, sizeof(discard), 0);
		}
		if (r <= 0)
			break;
	}
	head[have] = 0;
	if (have < 12 || strncmp(head, "HTTP/1.", 7) != 0)
		return 0;
	return atoi(head + 9);
}

// HttpPostBytes() results: the server has the batch, the server will never
// take it (bad key, malformed - sending it again changes nothing), or no
// telling - it must go again with the same X-Sequence.
#define N02_STREAM_POST_DELIVERED 0
#define N02_STREAM_POST_REFUSED   1
#define N02_STREAM_POST_RETRY     2

// How long to wait for the reply. A batch counts as delivered only on a 2xx,
// and one that times out here is sent again - the server drops the repeat by
// its X-Sequence, but a little patience saves the round trip.
#define N02_STREAM_REPLY_TIMEOUT_MS 5000

static int HttpPostBytes(const char* host, int port, const char* path, const char* apiKey, const char* sessionId, const char* ownerName, unsigned int sequence, bool sessionEnd, const char* body, int bodyLen, int* httpStatus) {
	*httpStatus = 0;
	if (host == NULL || host[0] == 0 || port <= 0)
		return N02_STREAM_POST_RETRY;

	SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
	if (s == INVALID_SOCKET)
		return N02_STREAM_POST_RETRY;

	sockaddr_in server;
	memset(&server, 0, sizeof(server));
	server.sin_family = AF_INET;
	server.sin_port = htons((u_short)port);

	if (host[0] >= '0' && host[0] <= '9') {
		server.sin_addr.s_addr = inet_addr(host);
	} else {
		if (!g_resolved_valid || strcmp(g_resolved_host, host) != 0) {
			struct hostent* he = gethostbyname(host);
			if (he == NULL || he->h_addr_list == NULL || he->h_addr_list[0] == NULL) {
				closesocket(s);
				return N02_STREAM_POST_RETRY;
			}
			g_resolved_addr = *(struct in_addr*)he->h_addr_list[0];
			strncpy(g_resolved_host, host, sizeof(g_resolved_host) - 1);
			g_resolved_host[sizeof(g_resolved_host) - 1] = 0;
			g_resolved_valid = true;
		}
		server.sin_addr = g_resolved_addr;
	}

	int timeoutMs = 2000;
	setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&timeoutMs, sizeof(timeoutMs));
	setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeoutMs, sizeof(timeoutMs));

	// connect() itself ignores SO_SNDTIMEO/SO_RCVTIMEO on a blocking socket
	// and can otherwise stall for many seconds (Windows' default TCP connect
	// retry/timeout) on a network blip - during which nothing drains the
	// frame queue below. Bound it explicitly via a non-blocking connect.
	u_long nonBlocking = 1;
	ioctlsocket(s, FIONBIO, &nonBlocking);

	bool connected = (connect(s, (struct sockaddr*)&server, sizeof(server)) == 0);
	if (!connected && WSAGetLastError() == WSAEWOULDBLOCK) {
		fd_set wfds, efds;
		FD_ZERO(&wfds); FD_SET(s, &wfds);
		FD_ZERO(&efds); FD_SET(s, &efds);
		struct timeval tv;
		tv.tv_sec = timeoutMs / 1000;
		tv.tv_usec = (timeoutMs % 1000) * 1000;
		connected = (select(0, NULL, &wfds, &efds, &tv) > 0) && !FD_ISSET(s, &efds);
	}

	u_long blocking = 0;
	ioctlsocket(s, FIONBIO, &blocking);

	if (!connected) {
		closesocket(s);
		return N02_STREAM_POST_RETRY;
	}

	char apiKeyHeader[192];
	apiKeyHeader[0] = 0;
	if (apiKey != NULL && apiKey[0] != 0)
		_snprintf(apiKeyHeader, sizeof(apiKeyHeader), "X-Api-Key: %s\r\n", apiKey);

	char ownerHeader[192];
	ownerHeader[0] = 0;
	if (ownerName != NULL && ownerName[0] != 0)
		_snprintf(ownerHeader, sizeof(ownerHeader), "X-Owner-Name: %s\r\n", ownerName);
	// (this file's only POSTing thread, so it reads the session's global directly)
	char resumeHeader[96];
	resumeHeader[0] = 0;
	if (g_session_resume_of[0] != 0)
		_snprintf(resumeHeader, sizeof(resumeHeader), "X-Resume-Of: %s\r\n", g_session_resume_of);
	resumeHeader[sizeof(resumeHeader) - 1] = 0;

	char header[1024];
	int headerLen = _snprintf(header, sizeof(header),
		"POST %s HTTP/1.1\r\n"
		"Host: %s\r\n"
		"Content-Type: application/octet-stream\r\n"
		"Content-Length: %d\r\n"
		"X-Session-Id: %s\r\n"
		"X-Sequence: %u\r\n"
		"%s"
		"%s"
		"%s"
		"%s"
		"Connection: close\r\n"
		"\r\n",
		path, host, bodyLen, sessionId, sequence,
		sessionEnd ? "X-Session-End: true\r\n" : "",
		ownerHeader,
		resumeHeader,
		apiKeyHeader);
	if (headerLen < 0 || headerLen >= (int)sizeof(header)) {
		closesocket(s);
		return N02_STREAM_POST_REFUSED; // would never fit - nothing to retry
	}

	if (send(s, header, headerLen, 0) != headerLen) {
		closesocket(s);
		return N02_STREAM_POST_RETRY;
	}
	if (bodyLen > 0) {
		int sent = 0;
		while (sent < bodyLen) {
			int r = send(s, body + sent, bodyLen - sent, 0);
			if (r <= 0) {
				closesocket(s);
				return N02_STREAM_POST_RETRY;
			}
			sent += r;
		}
	}

	// A finished send() only means the bytes left this PC: the batch counts
	// as delivered on the server's own 2xx. Taking the send as enough lost
	// whole batches for good whenever the proxy in front of the app answered
	// 502 (seen in production, 2026-10) - every spectator and online replay
	// of that match desynced from there on.
	int status = ReadHttpStatus(s, N02_STREAM_REPLY_TIMEOUT_MS);
	closesocket(s);
	*httpStatus = status;
	if (status >= 200 && status < 300)
		return N02_STREAM_POST_DELIVERED;
	if (status >= 400 && status < 500 && status != 408 && status != 429)
		return N02_STREAM_POST_REFUSED;
	return N02_STREAM_POST_RETRY;
}

///////////////////////////////////////////////////////////////////////////////
// Background sender thread
///////////////////////////////////////////////////////////////////////////////

#define N02_STREAM_BATCH_MS 300

class StreamThread : public nThread {
public:
	volatile bool running;
	volatile bool stop_requested;

	void run() {
		running = true;
		char sendBuf[64 * 1024 + sizeof(g_session_header)];

		// A batch the server didn't confirm with a 2xx stays here (same
		// bytes, same X-Sequence) and is retried next tick instead of being
		// dropped - a lost batch shifts every frame after it for anyone
		// replaying the stream, and the server drops a repeat of one it
		// already has by its X-Sequence (see spectate.py's
		// /spectate/ingest). New frames keep queuing (bounded, drop-oldest -
		// see StreamEnqueue) while a batch is stuck retrying.
		bool havePending = false;
		char* pendingPayload = NULL;
		int pendingLen = 0;
		bool pendingEnded = false;
		// A full batch went out: more is probably queued (the backlog of a
		// server outage), so the next one goes right away instead of after
		// N02_STREAM_BATCH_MS - spectators get back in step sooner.
		bool backlog = false;
		unsigned int dropsLogged = 0;

		while (!stop_requested) {
			if (!backlog)
				Sleep(N02_STREAM_BATCH_MS);
			backlog = false;

			if (!havePending) {
				bool ended = g_session_ended;
				int n = StreamDrain(sendBuf + sizeof(g_session_header), sizeof(sendBuf) - sizeof(g_session_header));
				unsigned int drops = g_stream_q_dropped;
				if (drops != dropsLogged) {
					StatsAppendLine("stream: queue full - %u record(s) dropped unsent this session", drops);
					dropsLogged = drops;
				}
				// Within a record of the buffer's room: the drain stopped
				// because the buffer was full, not because the queue ran out.
				if (n > (int)(sizeof(sendBuf) - sizeof(g_session_header)) - N02_STREAM_RECORD_MAX - 2)
					backlog = true;

				bool isFirst = (g_session_sequence == 0);
				char* payload = sendBuf + sizeof(g_session_header);
				int payloadLen = n;
				if (isFirst) {
					memcpy(sendBuf, g_session_header, sizeof(g_session_header));
					payload = sendBuf;
					payloadLen = n + (int)sizeof(g_session_header);
				}

				if (payloadLen <= 0 && !ended)
					continue; // nothing to send yet

				pendingPayload = payload;
				pendingLen = payloadLen;
				pendingEnded = ended;
				havePending = true;
			}

			int httpStatus;
			int result = HttpPostBytes(g_stream_host, g_stream_port, g_stream_path, g_stream_api_key, g_session_id, g_session_owner, g_session_sequence, pendingEnded, pendingPayload, pendingLen, &httpStatus);
			if (result == N02_STREAM_POST_RETRY) {
				StatsAppendLine("stream: POST failed (seq %u, %d bytes, HTTP %d) - will retry", g_session_sequence, pendingLen, httpStatus);
				backlog = false; // retry at the normal pace
				continue;
			}
			if (result == N02_STREAM_POST_REFUSED)
				StatsAppendLine("stream: server refused seq %u (HTTP %d) - batch dropped", g_session_sequence, httpStatus);
			g_session_sequence++;
			havePending = false;
			if (pendingEnded) {
				g_session_active = false;
				break;
			}
		}
		running = false;
	}
} g_stream_thread;

static void StreamThreadStop() {
	if (g_stream_thread.running) {
		g_stream_thread.stop_requested = true;
		for (int i = 0; i < 20 && g_stream_thread.running; i++)
			Sleep(50);
		if (g_stream_thread.running)
			g_stream_thread.destroy();
	}
}

///////////////////////////////////////////////////////////////////////////////
// "Ir direto para o Ao Vivo!" - host-side half (poll for a pending request,
// capture+upload a state). See common/n02_watch.cpp for the spectator-side
// half (request + download) and spectate.py's /spectate/<id>/state-request
// and /state routes for the wire contract both sides agree on.
///////////////////////////////////////////////////////////////////////////////

// Simple blocking GET, reusing g_resolved_host/g_resolved_addr above (same
// endpoint as the ingest POSTs). Returns the body length copied into outBuf
// (up to outCap), or -1 on any network/non-2xx error.
static int HttpGetSimple(const char* host, int port, const char* path, const char* apiKey, char* outBuf, int outCap) {
	if (host == NULL || host[0] == 0 || port <= 0)
		return -1;

	SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
	if (s == INVALID_SOCKET)
		return -1;

	sockaddr_in server;
	memset(&server, 0, sizeof(server));
	server.sin_family = AF_INET;
	server.sin_port = htons((u_short)port);

	if (host[0] >= '0' && host[0] <= '9') {
		server.sin_addr.s_addr = inet_addr(host);
	} else {
		if (!g_resolved_valid || strcmp(g_resolved_host, host) != 0) {
			struct hostent* he = gethostbyname(host);
			if (he == NULL || he->h_addr_list == NULL || he->h_addr_list[0] == NULL) {
				closesocket(s);
				return -1;
			}
			g_resolved_addr = *(struct in_addr*)he->h_addr_list[0];
			strncpy(g_resolved_host, host, sizeof(g_resolved_host) - 1);
			g_resolved_host[sizeof(g_resolved_host) - 1] = 0;
			g_resolved_valid = true;
		}
		server.sin_addr = g_resolved_addr;
	}

	int timeoutMs = 2000;
	setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&timeoutMs, sizeof(timeoutMs));
	setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeoutMs, sizeof(timeoutMs));

	u_long nonBlocking = 1;
	ioctlsocket(s, FIONBIO, &nonBlocking);
	bool connected = (connect(s, (struct sockaddr*)&server, sizeof(server)) == 0);
	if (!connected && WSAGetLastError() == WSAEWOULDBLOCK) {
		fd_set wfds, efds;
		FD_ZERO(&wfds); FD_SET(s, &wfds);
		FD_ZERO(&efds); FD_SET(s, &efds);
		struct timeval tv;
		tv.tv_sec = timeoutMs / 1000;
		tv.tv_usec = (timeoutMs % 1000) * 1000;
		connected = (select(0, NULL, &wfds, &efds, &tv) > 0) && !FD_ISSET(s, &efds);
	}
	u_long blocking = 0;
	ioctlsocket(s, FIONBIO, &blocking);
	if (!connected) {
		closesocket(s);
		return -1;
	}

	char apiKeyHeader[192];
	apiKeyHeader[0] = 0;
	if (apiKey != NULL && apiKey[0] != 0)
		_snprintf(apiKeyHeader, sizeof(apiKeyHeader), "X-Api-Key: %s\r\n", apiKey);

	char header[1024];
	int headerLen = _snprintf(header, sizeof(header),
		"GET %s HTTP/1.1\r\nHost: %s\r\n%sConnection: close\r\n\r\n",
		path, host, apiKeyHeader);
	if (headerLen < 0 || headerLen >= (int)sizeof(header) || send(s, header, headerLen, 0) != headerLen) {
		closesocket(s);
		return -1;
	}

	char recvBuf[8192];
	int total = 0;
	while (total < (int)sizeof(recvBuf) - 1) {
		int r = recv(s, recvBuf + total, sizeof(recvBuf) - 1 - total, 0);
		if (r <= 0) break;
		total += r;
	}
	closesocket(s);
	recvBuf[total] = 0;

	if (total < 12 || strncmp(recvBuf, "HTTP/1.", 7) != 0 || recvBuf[9] != '2')
		return -1;

	char* bodyStart = strstr(recvBuf, "\r\n\r\n");
	if (bodyStart == NULL)
		return -1;
	bodyStart += 4;

	int bodyLen = total - (int)(bodyStart - recvBuf);
	if (bodyLen < 0) bodyLen = 0;
	if (bodyLen > outCap) bodyLen = outCap;
	if (bodyLen > 0)
		memcpy(outBuf, bodyStart, bodyLen);
	return bodyLen;
}

// Simple blocking POST with a raw body (no multipart/form encoding) - used
// for the state-upload POST.
static bool HttpPostSimple(const char* host, int port, const char* path, const char* apiKey, const void* body, int bodyLen, int timeoutMs) {
	if (host == NULL || host[0] == 0 || port <= 0)
		return false;

	SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
	if (s == INVALID_SOCKET)
		return false;

	sockaddr_in server;
	memset(&server, 0, sizeof(server));
	server.sin_family = AF_INET;
	server.sin_port = htons((u_short)port);

	if (host[0] >= '0' && host[0] <= '9') {
		server.sin_addr.s_addr = inet_addr(host);
	} else {
		if (!g_resolved_valid || strcmp(g_resolved_host, host) != 0) {
			struct hostent* he = gethostbyname(host);
			if (he == NULL || he->h_addr_list == NULL || he->h_addr_list[0] == NULL) {
				closesocket(s);
				return false;
			}
			g_resolved_addr = *(struct in_addr*)he->h_addr_list[0];
			strncpy(g_resolved_host, host, sizeof(g_resolved_host) - 1);
			g_resolved_host[sizeof(g_resolved_host) - 1] = 0;
			g_resolved_valid = true;
		}
		server.sin_addr = g_resolved_addr;
	}

	setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&timeoutMs, sizeof(timeoutMs));
	setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeoutMs, sizeof(timeoutMs));

	u_long nonBlocking = 1;
	ioctlsocket(s, FIONBIO, &nonBlocking);
	bool connected = (connect(s, (struct sockaddr*)&server, sizeof(server)) == 0);
	if (!connected && WSAGetLastError() == WSAEWOULDBLOCK) {
		fd_set wfds, efds;
		FD_ZERO(&wfds); FD_SET(s, &wfds);
		FD_ZERO(&efds); FD_SET(s, &efds);
		struct timeval tv;
		tv.tv_sec = timeoutMs / 1000;
		tv.tv_usec = (timeoutMs % 1000) * 1000;
		connected = (select(0, NULL, &wfds, &efds, &tv) > 0) && !FD_ISSET(s, &efds);
	}
	u_long blocking = 0;
	ioctlsocket(s, FIONBIO, &blocking);
	if (!connected) {
		closesocket(s);
		return false;
	}

	char apiKeyHeader[192];
	apiKeyHeader[0] = 0;
	if (apiKey != NULL && apiKey[0] != 0)
		_snprintf(apiKeyHeader, sizeof(apiKeyHeader), "X-Api-Key: %s\r\n", apiKey);

	char header[512];
	int headerLen = _snprintf(header, sizeof(header),
		"POST %s HTTP/1.1\r\nHost: %s\r\nContent-Type: application/octet-stream\r\nContent-Length: %d\r\n%sConnection: close\r\n\r\n",
		path, host, bodyLen, apiKeyHeader);
	if (headerLen < 0 || headerLen >= (int)sizeof(header) || send(s, header, headerLen, 0) != headerLen) {
		closesocket(s);
		return false;
	}
	if (bodyLen > 0) {
		int sent = 0;
		while (sent < bodyLen) {
			int r = send(s, (const char*)body + sent, bodyLen - sent, 0);
			if (r <= 0) {
				closesocket(s);
				return false;
			}
			sent += r;
		}
	}

	// Only the server's 2xx means it has the state - on anything else the
	// pending flag stays set there, and the next poll captures a fresh one.
	int status = ReadHttpStatus(s, timeoutMs);
	closesocket(s);
	return status >= 200 && status < 300;
}

// Background thread doing all of this feature's host-side network I/O. Both
// the pending-request poll and the (multi-MB) state upload used to run
// synchronously inside the frontend's per-frame tick - a GET every few
// seconds for the whole match, plus a full upload whenever a spectator
// asked - each one freezing the emulator for the entire round trip, and in
// Kaillera's lockstep every other player's game along with it. The
// frontend-facing calls (n02_stream_check_state_requested()/
// n02_stream_upload_state() below) now only ever flip these flags/hand off
// this buffer, all under g_stream_lock.

// Rate-limits the poll - hitting the server any faster would be pointless
// spam, and a spectator's request just waits up to this long to be noticed.
#define N02_STREAM_STATE_POLL_INTERVAL_MS 3000
// Generous on purpose: a PCSX ReARMed state is several MB, and this no
// longer holds up anyone's game while it waits.
#define N02_STREAM_STATE_UPLOAD_TIMEOUT_MS 20000

// Set by the first n02_stream_check_state_requested() call of a session -
// StateThread doesn't poll at all for a frontend that never asks (any
// emulator other than retroarch-k3), same as before this ran on its own
// thread.
static volatile bool g_state_frontend_polling = false;
// StateThread saw the server's pending flag; the frontend hasn't picked it up yet.
static volatile bool g_state_request_pending = false;
// [frame_index:int32 LE][byte_offset:int32 LE][state bytes], handed off by
// n02_stream_upload_state() for StateThread to POST. A newer one replaces
// one not picked up yet - only the latest ever matters to a spectator.
static char* g_state_upload_buf = NULL;
static int g_state_upload_len = 0;
// n02_stream_upload_checkpoint(): the same layout, for StateThread to POST
// to /checkpoint?card=g_checkpoint_card - each card's own, kept by the
// server. A newer card's replaces one not uploaded yet (that match already
// gave way to another).
static char* g_checkpoint_buf = NULL;
static int g_checkpoint_len = 0;
static int g_checkpoint_card = 0;
// The broadcaster waits for it - a failed upload is tried again this many
// times (a few MB from a home connection), N02_STREAM_CHECKPOINT_RETRY_MS apart.
#define N02_STREAM_CHECKPOINT_TRIES 3
#define N02_STREAM_CHECKPOINT_RETRY_MS 5000
#define N02_STREAM_CHECKPOINT_TIMEOUT_MS 60000

// [frame_index][byte_offset][state] -> the same with the state packed
// (n02_pack.h, ~5 MB -> ~1.7 MB): these go up from a player's home connection
// in the middle of a live match, so a third of the upload competes with the
// game for a third of the time (Walter, 2026-12-03). Done here, on the upload
// thread - the game's thread only copied the state - at a lower priority, so
// the ~0.2-1 s of compression doesn't take CPU from the emulator. Left as it
// is if it doesn't shrink, or already packed (a retried checkpoint).
static void PackStateBody(char** body, int* len) {
	const int header = 8;
	if (*len <= header || n02_pack_is_packed(*body + header, *len - header))
		return;
	HANDLE self = GetCurrentThread();
	int priority = GetThreadPriority(self);
	SetThreadPriority(self, THREAD_PRIORITY_BELOW_NORMAL);
	int packedSize = 0;
	void* packed = n02_pack(*body + header, *len - header, N02_PACK_LEVEL_SEND, &packedSize);
	SetThreadPriority(self, priority);
	if (packed == NULL)
		return;
	char* out = (char*)malloc(header + packedSize);
	if (out != NULL) {
		memcpy(out, *body, header);
		memcpy(out + header, packed, packedSize);
		free(*body);
		*body = out;
		*len = header + packedSize;
	}
	free(packed);
}

class StateThread : public nThread {
public:
	volatile bool running;
	volatile bool stop_requested;

	void run() {
		DWORD lastPoll = 0;
		int checkpointTries = 0;
		DWORD checkpointRetryAt = 0;

		while (!stop_requested && g_session_active && !g_session_ended) {
			Sleep(100);

			// A WE Camp card's start (n02_stream_upload_checkpoint()).
			EnterCriticalSection(&g_stream_lock);
			char* checkpoint = g_checkpoint_buf;
			int checkpointLen = g_checkpoint_len;
			int checkpointCard = g_checkpoint_card;
			if (checkpoint != NULL && (checkpointRetryAt == 0 || (int)(GetTickCount() - checkpointRetryAt) >= 0)) {
				g_checkpoint_buf = NULL;
				g_checkpoint_len = 0;
			} else {
				checkpoint = NULL;
			}
			LeaveCriticalSection(&g_stream_lock);
			if (checkpoint != NULL) {
				PackStateBody(&checkpoint, &checkpointLen);
				char path[160];
				_snprintf(path, sizeof(path), "/spectate/%s/checkpoint?card=%d", g_session_id, checkpointCard);
				bool sent = HttpPostSimple(g_stream_host, g_stream_port, path, g_stream_api_key, checkpoint, checkpointLen, N02_STREAM_CHECKPOINT_TIMEOUT_MS);
				EnterCriticalSection(&g_stream_lock);
				if (!sent && ++checkpointTries < N02_STREAM_CHECKPOINT_TRIES && g_checkpoint_buf == NULL) {
					// Back in line for another try - unless a newer card's took its place.
					g_checkpoint_buf = checkpoint;
					g_checkpoint_len = checkpointLen;
					g_checkpoint_card = checkpointCard;
					checkpoint = NULL;
					checkpointRetryAt = GetTickCount() + N02_STREAM_CHECKPOINT_RETRY_MS;
				} else {
					checkpointTries = 0;
					checkpointRetryAt = 0;
				}
				LeaveCriticalSection(&g_stream_lock);
				if (!sent)
					StatsAppendLine("stream: checkpoint upload failed (card %d, %d bytes)", checkpointCard, checkpointLen);
				free(checkpoint);
				continue;
			}

			EnterCriticalSection(&g_stream_lock);
			char* upload = g_state_upload_buf;
			int uploadLen = g_state_upload_len;
			g_state_upload_buf = NULL;
			g_state_upload_len = 0;
			LeaveCriticalSection(&g_stream_lock);

			if (upload != NULL) {
				PackStateBody(&upload, &uploadLen);
				char path[128];
				_snprintf(path, sizeof(path), "/spectate/%s/state", g_session_id);
				if (!HttpPostSimple(g_stream_host, g_stream_port, path, g_stream_api_key, upload, uploadLen, N02_STREAM_STATE_UPLOAD_TIMEOUT_MS))
					StatsAppendLine("stream: state upload failed (%d bytes)", uploadLen);
				free(upload);
				// The upload clears the server's pending flag - wait a full
				// interval before asking again, or we'd re-see the request
				// this one just serviced if the server hasn't committed yet.
				// A failed upload leaves the flag set, so the next poll just
				// triggers a fresh capture.
				lastPoll = GetTickCount();
				continue;
			}

			if (!g_state_frontend_polling || g_state_request_pending)
				continue; // nobody to hand a request to, or the last one still hasn't been picked up

			DWORD now = GetTickCount();
			if (lastPoll != 0 && now - lastPoll < N02_STREAM_STATE_POLL_INTERVAL_MS)
				continue;
			lastPoll = now;

			char path[128];
			_snprintf(path, sizeof(path), "/spectate/%s/state-request", g_session_id);
			char body[128];
			int n = HttpGetSimple(g_stream_host, g_stream_port, path, g_stream_api_key, body, sizeof(body) - 1);
			if (n <= 0)
				continue;
			body[n] = 0;
			if (strstr(body, "\"pending\": true") != NULL || strstr(body, "\"pending\":true") != NULL) {
				EnterCriticalSection(&g_stream_lock);
				g_state_request_pending = true;
				LeaveCriticalSection(&g_stream_lock);
			}
		}
		running = false;
	}
} g_state_thread;

static void StateThreadStop() {
	if (g_state_thread.running) {
		g_state_thread.stop_requested = true;
		for (int i = 0; i < 20 && g_state_thread.running; i++)
			Sleep(50);
		if (g_state_thread.running) {
			g_state_thread.destroy();
			g_state_thread.running = false;
		}
	}
}

///////////////////////////////////////////////////////////////////////////////
// Public API
///////////////////////////////////////////////////////////////////////////////

void n02_stream_set_resume_of(const char* sessionId) {
	g_next_resume_of[0] = 0;
	if (sessionId != NULL) {
		strncpy(g_next_resume_of, sessionId, sizeof(g_next_resume_of) - 1);
		g_next_resume_of[sizeof(g_next_resume_of) - 1] = 0;
	}
}

void n02_stream_start_session(const char* appName, const char* gameName, int playerno, int numplayers, char playerNames[4][32], const char* ownerName) {
	if (g_stream_host[0] == 0) {
		StatsAppendLine("stream: enabled but no endpoint host configured, not streaming");
		return;
	}

	// Make sure a previous session's threads (if any) have fully stopped
	// before we reset shared state for the new one.
	StreamThreadStop();
	StateThreadStop();

	StreamEnsureLock();
	EnterCriticalSection(&g_stream_lock);
	g_stream_q_start = 0;
	g_stream_q_end = 0;
	g_stream_q_dropped = 0;
	if (g_stream_q_cap > N02_STREAM_QUEUE_INITIAL_BYTES) { // a past outage grew it - give that back
		free(g_stream_q);
		g_stream_q = NULL;
		g_stream_q_cap = 0;
	}
	g_stream_bytes_enqueued = sizeof(g_session_header); // StreamThread's first POST always leads with it
	g_state_frontend_polling = false;
	g_state_request_pending = false;
	free(g_state_upload_buf);
	g_state_upload_buf = NULL;
	g_state_upload_len = 0;
	free(g_checkpoint_buf);
	g_checkpoint_buf = NULL;
	g_checkpoint_len = 0;
	g_checkpoint_card = 0;
	LeaveCriticalSection(&g_stream_lock);

	_snprintf(g_session_id, sizeof(g_session_id), "%lu-%lu", (unsigned long)GetCurrentProcessId(), (unsigned long)time(NULL));
	g_session_id[sizeof(g_session_id) - 1] = 0;
	strncpy(g_session_owner, (ownerName != NULL) ? ownerName : "", sizeof(g_session_owner) - 1);
	g_session_owner[sizeof(g_session_owner) - 1] = 0;
	strcpy(g_session_resume_of, g_next_resume_of); // this session's (one shot)
	g_next_resume_of[0] = 0;
	g_session_sequence = 0;
	g_session_ended = false;
	BuildSessionHeader(appName, gameName, playerno, numplayers, playerNames);
	g_session_active = true;

	g_stream_thread.stop_requested = false;
	if (g_stream_thread.create() == 0) {
		StatsAppendLine("stream: failed to start sender thread");
		g_session_active = false;
		return;
	}

	// running is set here rather than at the top of run() so a
	// StateThreadStop() racing the thread's own startup can't miss it.
	g_state_thread.stop_requested = false;
	g_state_thread.running = true;
	if (g_state_thread.create() == 0) {
		g_state_thread.running = false;
		StatsAppendLine("stream: failed to start state thread - \"Ir direto para o Ao Vivo!\" won't be serviced this session");
	}
}

void n02_stream_push_frame(const void* values, int len) {
	if (!g_session_active || g_session_ended)
		return;
	if (len < 0) len = 0;
	if (len > N02_STREAM_RECORD_MAX - 3) len = N02_STREAM_RECORD_MAX - 3;
	char rec[N02_STREAM_RECORD_MAX];
	rec[0] = 0x12;
	short slen = (short)len;
	memcpy(rec + 1, &slen, 2);
	if (len > 0)
		memcpy(rec + 3, values, len);
	StreamEnqueue(rec, 3 + len);
}

void n02_stream_push_chat(const char* nick, const char* text) {
	if (!g_session_active || g_session_ended)
		return;
	char rec[N02_STREAM_RECORD_MAX];
	rec[0] = 0x08;
	int p = 1;
	p += CopyCStringBounded(rec + p, nick, sizeof(rec) - p);
	p += CopyCStringBounded(rec + p, text, sizeof(rec) - p);
	StreamEnqueue(rec, p);
}

void n02_stream_push_drop(const char* nick, int playernb) {
	if (!g_session_active || g_session_ended)
		return;
	char rec[N02_STREAM_RECORD_MAX];
	rec[0] = 0x14;
	int p = 1;
	p += CopyCStringBounded(rec + p, nick, sizeof(rec) - p);
	if (p + 4 <= (int)sizeof(rec)) {
		memcpy(rec + p, &playernb, 4);
		p += 4;
	}
	StreamEnqueue(rec, p);
}

// Called every frame by the frontend - never touches the network itself
// (see StateThread above), so it's just a flag check.
bool n02_stream_check_state_requested() {
	if (!g_session_active || g_session_ended)
		return false;

	g_state_frontend_polling = true;
	if (!g_state_request_pending)
		return false;

	EnterCriticalSection(&g_stream_lock);
	bool requested = g_state_request_pending;
	g_state_request_pending = false;
	LeaveCriticalSection(&g_stream_lock);
	return requested;
}

void n02_stream_upload_state(int frameIndex, const void* data, int size) {
	if (!g_session_active || g_session_ended || data == NULL || size <= 0)
		return;

	// Read right away - must be called on the thread pushing frames, right
	// after the core_serialize() that produced `data` and before the next
	// frame's input is pushed; see g_stream_bytes_enqueued's own comment.
	EnterCriticalSection(&g_stream_lock);
	int byteOffset = g_stream_bytes_enqueued;
	LeaveCriticalSection(&g_stream_lock);

	int headerLen = 8; // [frame_index:int32 LE][byte_offset:int32 LE]
	char* buf = (char*)malloc(headerLen + size);
	if (buf == NULL)
		return;
	memcpy(buf, &frameIndex, 4);
	memcpy(buf + 4, &byteOffset, 4);
	memcpy(buf + headerLen, data, size);

	// Hand off to StateThread - the actual upload happens off this thread.
	EnterCriticalSection(&g_stream_lock);
	char* superseded = g_state_upload_buf;
	g_state_upload_buf = buf;
	g_state_upload_len = headerLen + size;
	LeaveCriticalSection(&g_stream_lock);
	free(superseded);
}

void n02_stream_upload_checkpoint(int card, int frameIndex, const void* data, int size) {
	if (!g_session_active || g_session_ended || data == NULL || size <= 0 || card <= 0)
		return;

	// The offset right now - see n02_stream_upload_state() above.
	EnterCriticalSection(&g_stream_lock);
	int byteOffset = g_stream_bytes_enqueued;
	LeaveCriticalSection(&g_stream_lock);

	int headerLen = 8; // [frame_index:int32 LE][byte_offset:int32 LE]
	char* buf = (char*)malloc(headerLen + size);
	if (buf == NULL)
		return;
	memcpy(buf, &frameIndex, 4);
	memcpy(buf + 4, &byteOffset, 4);
	memcpy(buf + headerLen, data, size);

	EnterCriticalSection(&g_stream_lock);
	char* superseded = g_checkpoint_buf;
	g_checkpoint_buf = buf;
	g_checkpoint_len = headerLen + size;
	g_checkpoint_card = card;
	LeaveCriticalSection(&g_stream_lock);
	free(superseded);
	StatsAppendLine("stream: checkpoint for card %d at frame %d (offset %d, %d bytes)", card, frameIndex, byteOffset, size);
}

void n02_stream_end_session() {
	if (g_session_active)
		g_session_ended = true;
}

void n02_stream_shutdown() {
	n02_stream_end_session();
	StreamThreadStop();
	StateThreadStop();
}
