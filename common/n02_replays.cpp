#include "n02_replays.h"
#include "n02_stream.h" // N02_STREAM_DEFAULT_HOST/PORT/API_KEY - same community server, different paths
#include "n02_pack.h"   // the Reconectar's states go packed

#include <windows.h>
#include "k_socket.h"

#include <stdio.h>
#include <string.h>

///////////////////////////////////////////////////////////////////////////////
// Shared connect + request-send helper. Returns a connected, request-sent
// socket, or INVALID_SOCKET on any failure. Style mirrors HttpPostBytes() in
// n02_stream.cpp and HttpGetBody() in n02_watch.cpp.
///////////////////////////////////////////////////////////////////////////////

// extraHeaders: more request header lines, each ending in \r\n (or NULL).
static SOCKET ConnectAndGetEx(const char* host, int port, const char* path, const char* apiKey,
		const char* extraHeaders, int timeoutMs) {
	if (host == NULL || host[0] == 0 || port <= 0)
		return INVALID_SOCKET;

	SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
	if (s == INVALID_SOCKET)
		return INVALID_SOCKET;

	sockaddr_in server;
	memset(&server, 0, sizeof(server));
	server.sin_family = AF_INET;
	server.sin_port = htons((u_short)port);

	if (host[0] >= '0' && host[0] <= '9') {
		server.sin_addr.s_addr = inet_addr(host);
	} else {
		struct hostent* he = gethostbyname(host);
		if (he == NULL || he->h_addr_list == NULL || he->h_addr_list[0] == NULL) {
			closesocket(s);
			return INVALID_SOCKET;
		}
		server.sin_addr = *(struct in_addr*)he->h_addr_list[0];
	}

	setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&timeoutMs, sizeof(timeoutMs));
	setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeoutMs, sizeof(timeoutMs));

	if (connect(s, (struct sockaddr*)&server, sizeof(server)) != 0) {
		closesocket(s);
		return INVALID_SOCKET;
	}

	char apiKeyHeader[192];
	apiKeyHeader[0] = 0;
	if (apiKey != NULL && apiKey[0] != 0)
		_snprintf(apiKeyHeader, sizeof(apiKeyHeader), "X-Api-Key: %s\r\n", apiKey);

	char header[3072]; // the Reconectar list path carries the room's nicks and game (n02_replays_fetch_list_between)
	int headerLen = _snprintf(header, sizeof(header),
		"GET %s HTTP/1.1\r\n"
		"Host: %s\r\n"
		"%s"
		"%s"
		"Connection: close\r\n"
		"\r\n",
		path, host, apiKeyHeader, extraHeaders ? extraHeaders : "");
	if (headerLen < 0 || headerLen >= (int)sizeof(header) || send(s, header, headerLen, 0) != headerLen) {
		closesocket(s);
		return INVALID_SOCKET;
	}

	return s;
}

static SOCKET ConnectAndGet(const char* host, int port, const char* path, const char* apiKey, int timeoutMs) {
	return ConnectAndGetEx(host, port, path, apiKey, NULL, timeoutMs);
}

// Reads from s until the blank line ending the response headers. On success,
// returns true with any body bytes that arrived in the same recv() copied
// into leftoverBody (up to leftoverCap, actual length in *leftoverLen) and
// the status code's first digit's class checked (2xx required).
static bool ReadHttpHeaders(SOCKET s, char* leftoverBody, int leftoverCap, int* leftoverLen) {
	*leftoverLen = 0;

	char buf[8192];
	int total = 0;
	int headerEnd = -1;
	while (total < (int)sizeof(buf)) {
		int r = recv(s, buf + total, sizeof(buf) - total, 0);
		if (r <= 0) return false;
		total += r;
		for (int i = 0; i + 3 < total; i++) {
			if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') {
				headerEnd = i + 4;
				break;
			}
		}
		if (headerEnd >= 0) break;
	}
	if (headerEnd < 0) return false;
	if (total < 12 || strncmp(buf, "HTTP/1.", 7) != 0 || buf[9] != '2') return false;

	int bodyLen = total - headerEnd;
	if (bodyLen > 0) {
		if (bodyLen > leftoverCap) bodyLen = leftoverCap;
		memcpy(leftoverBody, buf + headerEnd, bodyLen);
	}
	*leftoverLen = bodyLen;
	return true;
}

///////////////////////////////////////////////////////////////////////////////
// GET /replays/list.txt - small tab-separated response, buffered in memory.
///////////////////////////////////////////////////////////////////////////////

#define N02_REPLAYS_LIST_RECV_CAP (64 * 1024)

static void SplitTsvLine(char* line, N02ReplayEntry* out) {
	memset(out, 0, sizeof(*out));
	char* fields[7] = { NULL, NULL, NULL, NULL, NULL, NULL, NULL };
	int n = 0;
	char* p = line;
	fields[n++] = p;
	while (*p != 0 && n < 7) {
		if (*p == '\t') {
			*p = 0;
			fields[n++] = p + 1;
		}
		p++;
	}
	if (n < 7) return; // malformed line, leave the entry zeroed (caller skips empty session_id)

	strncpy(out->session_id, fields[0], sizeof(out->session_id) - 1);
	strncpy(out->when, fields[1], sizeof(out->when) - 1);
	strncpy(out->game_name, fields[2], sizeof(out->game_name) - 1);
	strncpy(out->player_names, fields[3], sizeof(out->player_names) - 1);
	out->duration_seconds = atoi(fields[4]);
	strncpy(out->download_name, fields[5], sizeof(out->download_name) - 1);
	out->size_bytes = atoi(fields[6]);
}

// GETs `path` and parses its lines into out (at most maxEntries). Returns how
// many were parsed, or -1 on any network/HTTP failure - so the caller can tell
// "the server answered with no replays" from "couldn't reach the server".
static int FetchListPath(const char* path, N02ReplayEntry* out, int maxEntries) {
	SOCKET s = ConnectAndGet(N02_STREAM_DEFAULT_HOST, N02_STREAM_DEFAULT_PORT, path, N02_STREAM_DEFAULT_API_KEY, 3000);
	if (s == INVALID_SOCKET) return -1;

	char* body = (char*)malloc(N02_REPLAYS_LIST_RECV_CAP + 1);
	if (body == NULL) {
		closesocket(s);
		return -1;
	}

	int bodyLen = 0;
	if (!ReadHttpHeaders(s, body, N02_REPLAYS_LIST_RECV_CAP, &bodyLen)) {
		free(body);
		closesocket(s);
		return -1;
	}
	while (bodyLen < N02_REPLAYS_LIST_RECV_CAP) {
		int r = recv(s, body + bodyLen, N02_REPLAYS_LIST_RECV_CAP - bodyLen, 0);
		if (r <= 0) break;
		bodyLen += r;
	}
	closesocket(s);
	body[bodyLen] = 0;

	int count = 0;
	char* line = body;
	while (*line != 0 && count < maxEntries) {
		char* eol = strchr(line, '\n');
		if (eol != NULL) *eol = 0;
		int lineLen = (int)strlen(line);
		if (lineLen > 0 && line[lineLen - 1] == '\r') line[lineLen - 1] = 0;

		if (line[0] != 0) {
			SplitTsvLine(line, &out[count]);
			if (out[count].session_id[0] != 0) count++;
		}

		if (eol == NULL) break;
		line = eol + 1;
	}

	free(body);
	return count;
}

int n02_replays_fetch_list(N02ReplayEntry* out, int maxEntries) {
	if (maxEntries > N02_REPLAYS_MAX_ENTRIES) maxEntries = N02_REPLAYS_MAX_ENTRIES;
	if (maxEntries <= 0) return 0;

	char path[64];
	_snprintf(path, sizeof(path), "/replays/list.txt?limit=%d", maxEntries);

	int count = FetchListPath(path, out, maxEntries);
	return count < 0 ? 0 : count;
}

// Percent-encodes every byte but the unreserved ones - the room's nicks and
// game go out as their raw Windows bytes ("é" -> %E9), which wg-camp reads
// back as latin-1, the same decoding the .krec header's names get there.
static void AppendUrlEncoded(char* out, int cap, int* o, const char* in) {
	for (int i = 0; in[i] != 0 && *o < cap - 4; i++) {
		unsigned char c = (unsigned char)in[i];
		if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
			out[(*o)++] = (char)c;
		} else {
			out[(*o)++] = '%';
			out[(*o)++] = "0123456789ABCDEF"[c >> 4];
			out[(*o)++] = "0123456789ABCDEF"[c & 0xF];
		}
	}
	out[*o] = 0;
}

int n02_replays_fetch_list_between(N02ReplayEntry* out, int maxEntries, const char* playersCsv, const char* game) {
	if (maxEntries > N02_REPLAYS_MAX_ENTRIES) maxEntries = N02_REPLAYS_MAX_ENTRIES;
	if (maxEntries <= 0) return 0;

	char path[2048];
	int o = _snprintf(path, sizeof(path), "/replays/list.txt?limit=%d&players=", maxEntries);
	AppendUrlEncoded(path, sizeof(path), &o, playersCsv ? playersCsv : "");
	if (game != NULL && game[0] != 0 && o < (int)sizeof(path) - 8) {
		strcpy(path + o, "&game=");
		o += 6;
		AppendUrlEncoded(path, sizeof(path), &o, game);
	}

	return FetchListPath(path, out, maxEntries);
}

///////////////////////////////////////////////////////////////////////////////
// GET /replays/<session_id>/download - streamed straight to disk, no size cap.
///////////////////////////////////////////////////////////////////////////////

bool n02_replays_download(const char* sessionId, const char* destPath) {
	char path[128];
	_snprintf(path, sizeof(path), "/replays/%s/download", sessionId);

	SOCKET s = ConnectAndGet(N02_STREAM_DEFAULT_HOST, N02_STREAM_DEFAULT_PORT, path, N02_STREAM_DEFAULT_API_KEY, 5000);
	if (s == INVALID_SOCKET) return false;

	char leftover[8192];
	int leftoverLen = 0;
	if (!ReadHttpHeaders(s, leftover, sizeof(leftover), &leftoverLen)) {
		closesocket(s);
		return false;
	}

	HANDLE out = CreateFile(destPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (out == INVALID_HANDLE_VALUE) {
		closesocket(s);
		return false;
	}

	DWORD written;
	bool ok = true;
	if (leftoverLen > 0)
		ok = WriteFile(out, leftover, leftoverLen, &written, NULL) != 0;

	char chunk[64 * 1024];
	while (ok) {
		int r = recv(s, chunk, sizeof(chunk), 0);
		if (r <= 0) break;
		ok = WriteFile(out, chunk, r, &written, NULL) != 0;
	}

	CloseHandle(out);
	closesocket(s);
	return ok;
}

///////////////////////////////////////////////////////////////////////////////
// POST /replays/<session_id>/state and GET it back - retry-connect's
// fast-forward handoff. Body on both ends is [frame_index: int32 LE][raw
// savestate bytes], matching wg-camp's app/replays.py.
//
// Compressed since 2026-12-03 (common/n02_pack.h): the savestate bytes go up
// packed, and the GET asks for them packed with N02_STATE_ACCEPT - WE Camp
// unpacks them for an older DLL, which doesn't ask. Either way the download
// is unpacked here, so callers only ever see raw savestates.
///////////////////////////////////////////////////////////////////////////////

#define N02_STATE_ACCEPT "X-N02-State-Accept: lzma\r\n"

// dataSize is capped well under what any real N64 core's retro_serialize()
// produces - just a sanity bound so a corrupt caller can't wedge the socket
// trying to send a bogus multi-GB body.
#define N02_REPLAYS_STATE_MAX_BYTES (32 * 1024 * 1024)

// A downloaded state's bytes (after the body's header), as the raw savestate:
// unpacked if they came packed (a damaged one fails, like a cut download),
// copied otherwise. malloc()'d, or NULL.
static char* StateFromBody(const char* payload, int size, int* outSize) {
	*outSize = 0;
	if (n02_pack_is_packed(payload, size)) {
		int rawSize = 0;
		char* raw = (char*)n02_unpack(payload, size, N02_REPLAYS_STATE_MAX_BYTES, &rawSize);
		if (raw != NULL)
			*outSize = rawSize;
		return raw;
	}
	char* state = (char*)malloc(size > 0 ? size : 1);
	if (state != NULL) {
		memcpy(state, payload, size);
		*outSize = size;
	}
	return state;
}

static SOCKET ConnectAndPost(const char* host, int port, const char* path, const char* apiKey, int bodyLen, int timeoutMs) {
	if (host == NULL || host[0] == 0 || port <= 0)
		return INVALID_SOCKET;

	SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
	if (s == INVALID_SOCKET)
		return INVALID_SOCKET;

	sockaddr_in server;
	memset(&server, 0, sizeof(server));
	server.sin_family = AF_INET;
	server.sin_port = htons((u_short)port);

	if (host[0] >= '0' && host[0] <= '9') {
		server.sin_addr.s_addr = inet_addr(host);
	} else {
		struct hostent* he = gethostbyname(host);
		if (he == NULL || he->h_addr_list == NULL || he->h_addr_list[0] == NULL) {
			closesocket(s);
			return INVALID_SOCKET;
		}
		server.sin_addr = *(struct in_addr*)he->h_addr_list[0];
	}

	setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&timeoutMs, sizeof(timeoutMs));
	setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeoutMs, sizeof(timeoutMs));

	if (connect(s, (struct sockaddr*)&server, sizeof(server)) != 0) {
		closesocket(s);
		return INVALID_SOCKET;
	}

	char apiKeyHeader[192];
	apiKeyHeader[0] = 0;
	if (apiKey != NULL && apiKey[0] != 0)
		_snprintf(apiKeyHeader, sizeof(apiKeyHeader), "X-Api-Key: %s\r\n", apiKey);

	char header[1024];
	int headerLen = _snprintf(header, sizeof(header),
		"POST %s HTTP/1.1\r\n"
		"Host: %s\r\n"
		"%s"
		"Content-Type: application/octet-stream\r\n"
		"Content-Length: %d\r\n"
		"Connection: close\r\n"
		"\r\n",
		path, host, apiKeyHeader, bodyLen);
	if (headerLen < 0 || headerLen >= (int)sizeof(header) || send(s, header, headerLen, 0) != headerLen) {
		closesocket(s);
		return INVALID_SOCKET;
	}

	return s;
}


bool n02_replays_upload_state(const char* sessionId, int frameIndex, const void* data, int dataSize) {
	if (data == NULL || dataSize <= 0 || dataSize > N02_REPLAYS_STATE_MAX_BYTES)
		return false;

	char path[128];
	_snprintf(path, sizeof(path), "/replays/%s/state", sessionId);

	// Packed on the way - unless it already is (a saved point from disk).
	void* packed = NULL;
	if (!n02_pack_is_packed(data, dataSize)) {
		int packedSize = 0;
		packed = n02_pack(data, dataSize, N02_PACK_LEVEL_SEND, &packedSize);
		if (packed != NULL) {
			data = packed;
			dataSize = packedSize;
		}
	}

	int bodyLen = (int)sizeof(int) + dataSize;
	SOCKET s = ConnectAndPost(N02_STREAM_DEFAULT_HOST, N02_STREAM_DEFAULT_PORT, path, N02_STREAM_DEFAULT_API_KEY, bodyLen, 5000);
	if (s == INVALID_SOCKET) {
		free(packed);
		return false;
	}

	bool ok = send(s, (const char*)&frameIndex, sizeof(frameIndex), 0) == sizeof(frameIndex);
	if (ok) {
		const char* p = (const char*)data;
		int remaining = dataSize;
		while (ok && remaining > 0) {
			int chunk = min(remaining, 64 * 1024);
			int sent = send(s, p, chunk, 0);
			if (sent <= 0) { ok = false; break; }
			p += sent;
			remaining -= sent;
		}
	}

	if (ok) {
		char leftover[256];
		int leftoverLen = 0;
		ok = ReadHttpHeaders(s, leftover, sizeof(leftover), &leftoverLen);
	}

	closesocket(s);
	free(packed);
	return ok;
}

void* n02_replays_download_state(const char* sessionId, int* outFrameIndex, int* outSize) {
	if (outFrameIndex) *outFrameIndex = 0;
	if (outSize) *outSize = 0;

	char path[128];
	_snprintf(path, sizeof(path), "/replays/%s/state", sessionId);

	SOCKET s = ConnectAndGetEx(N02_STREAM_DEFAULT_HOST, N02_STREAM_DEFAULT_PORT, path, N02_STREAM_DEFAULT_API_KEY,
		N02_STATE_ACCEPT, 5000);
	if (s == INVALID_SOCKET) return NULL;

	char leftover[8192];
	int leftoverLen = 0;
	if (!ReadHttpHeaders(s, leftover, sizeof(leftover), &leftoverLen)) {
		closesocket(s);
		return NULL;
	}

	int cap = 256 * 1024;
	int len = 0;
	char* buf = (char*)malloc(cap);
	if (buf == NULL) {
		closesocket(s);
		return NULL;
	}

	if (leftoverLen > 0) {
		memcpy(buf, leftover, leftoverLen);
		len = leftoverLen;
	}

	char chunk[64 * 1024];
	for (;;) {
		int r = recv(s, chunk, sizeof(chunk), 0);
		if (r <= 0) break;
		if (len + r > cap) {
			int newCap = cap * 2;
			while (newCap < len + r) newCap *= 2;
			if (newCap > N02_REPLAYS_STATE_MAX_BYTES + (int)sizeof(int)) {
				closesocket(s);
				free(buf);
				return NULL;
			}
			char* grown = (char*)realloc(buf, newCap);
			if (grown == NULL) {
				closesocket(s);
				free(buf);
				return NULL;
			}
			buf = grown;
			cap = newCap;
		}
		memcpy(buf + len, chunk, r);
		len += r;
	}
	closesocket(s);

	if (len < (int)sizeof(int)) {
		free(buf);
		return NULL;
	}

	int frameIndex;
	memcpy(&frameIndex, buf, sizeof(frameIndex));
	int stateSize = len - (int)sizeof(int);

	char* state = StateFromBody(buf + sizeof(int), stateSize, &stateSize);
	free(buf);
	if (state == NULL)
		return NULL;

	if (outFrameIndex) *outFrameIndex = frameIndex;
	if (outSize) *outSize = stateSize;
	return state;
}

///////////////////////////////////////////////////////////////////////////////
// /spectate/<sessionId>/state-request, /spectate/<sessionId>/state - "Ir
// direto para o Ao Vivo!" (Watch Live toolbar). See n02_replays.h's own doc
// comments; n02_watch.cpp wraps these three for its callers.
///////////////////////////////////////////////////////////////////////////////

bool n02_replays_request_live_state(const char* sessionId) {
	char path[128];
	_snprintf(path, sizeof(path), "/spectate/%s/state-request", sessionId);

	SOCKET s = ConnectAndPost(N02_STREAM_DEFAULT_HOST, N02_STREAM_DEFAULT_PORT, path, N02_STREAM_DEFAULT_API_KEY, 0, 3000);
	if (s == INVALID_SOCKET) return false;

	char leftover[256];
	int leftoverLen = 0;
	bool ok = ReadHttpHeaders(s, leftover, sizeof(leftover), &leftoverLen);
	closesocket(s);
	return ok;
}

bool n02_replays_live_state_ready(const char* sessionId) {
	char path[128];
	_snprintf(path, sizeof(path), "/spectate/%s/state-request", sessionId);

	SOCKET s = ConnectAndGet(N02_STREAM_DEFAULT_HOST, N02_STREAM_DEFAULT_PORT, path, N02_STREAM_DEFAULT_API_KEY, 3000);
	if (s == INVALID_SOCKET) return false;

	char body[256];
	int bodyLen = 0;
	if (!ReadHttpHeaders(s, body, sizeof(body) - 1, &bodyLen)) {
		closesocket(s);
		return false;
	}
	while (bodyLen < (int)sizeof(body) - 1) {
		int r = recv(s, body + bodyLen, sizeof(body) - 1 - bodyLen, 0);
		if (r <= 0) break;
		bodyLen += r;
	}
	closesocket(s);
	body[bodyLen] = 0;

	// {"pending": false} means the host already serviced the request (or none
	// was ever pending) - either way, whatever's at /state right now is fresh.
	return strstr(body, "\"pending\": false") != NULL || strstr(body, "\"pending\":false") != NULL;
}

static void* DownloadLiveStateAt(const char* path, int* outFrameIndex, int* outByteOffset, int* outSize);

void* n02_replays_download_live_state(const char* sessionId, int* outFrameIndex, int* outByteOffset, int* outSize) {
	char path[128];
	_snprintf(path, sizeof(path), "/spectate/%s/state", sessionId);
	return DownloadLiveStateAt(path, outFrameIndex, outByteOffset, outSize);
}

void* n02_replays_download_checkpoint(const char* sessionId, int card, int* outFrameIndex, int* outByteOffset, int* outSize) {
	char path[160];
	_snprintf(path, sizeof(path), "/spectate/%s/checkpoint?card=%d", sessionId, card);
	return DownloadLiveStateAt(path, outFrameIndex, outByteOffset, outSize);
}

// GET of a [frame_index:int32][byte_offset:int32][state] body (the state
// a host uploaded) - the state, malloc'ed, or NULL. Packed like the
// Reconectar's (see N02_STATE_ACCEPT above), unpacked here.
static void* DownloadLiveStateAt(const char* path, int* outFrameIndex, int* outByteOffset, int* outSize) {
	if (outFrameIndex) *outFrameIndex = 0;
	if (outByteOffset) *outByteOffset = 0;
	if (outSize) *outSize = 0;

	SOCKET s = ConnectAndGetEx(N02_STREAM_DEFAULT_HOST, N02_STREAM_DEFAULT_PORT, path, N02_STREAM_DEFAULT_API_KEY,
		N02_STATE_ACCEPT, 5000);
	if (s == INVALID_SOCKET) return NULL;

	char leftover[8192];
	int leftoverLen = 0;
	if (!ReadHttpHeaders(s, leftover, sizeof(leftover), &leftoverLen)) {
		closesocket(s);
		return NULL;
	}

	int cap = 256 * 1024;
	int len = 0;
	char* buf = (char*)malloc(cap);
	if (buf == NULL) {
		closesocket(s);
		return NULL;
	}

	if (leftoverLen > 0) {
		memcpy(buf, leftover, leftoverLen);
		len = leftoverLen;
	}

	char chunk[64 * 1024];
	for (;;) {
		int r = recv(s, chunk, sizeof(chunk), 0);
		if (r <= 0) break;
		if (len + r > cap) {
			int newCap = cap * 2;
			while (newCap < len + r) newCap *= 2;
			if (newCap > N02_REPLAYS_STATE_MAX_BYTES + 2 * (int)sizeof(int)) {
				closesocket(s);
				free(buf);
				return NULL;
			}
			char* grown = (char*)realloc(buf, newCap);
			if (grown == NULL) {
				closesocket(s);
				free(buf);
				return NULL;
			}
			buf = grown;
			cap = newCap;
		}
		memcpy(buf + len, chunk, r);
		len += r;
	}
	closesocket(s);

	if (len < 2 * (int)sizeof(int)) {
		free(buf);
		return NULL;
	}

	int frameIndex, byteOffset;
	memcpy(&frameIndex, buf, sizeof(frameIndex));
	memcpy(&byteOffset, buf + sizeof(int), sizeof(byteOffset));
	int stateSize = len - 2 * (int)sizeof(int);

	char* state = StateFromBody(buf + 2 * sizeof(int), stateSize, &stateSize);
	free(buf);
	if (state == NULL)
		return NULL;

	if (outFrameIndex) *outFrameIndex = frameIndex;
	if (outByteOffset) *outByteOffset = byteOffset;
	if (outSize) *outSize = stateSize;
	return state;
}
