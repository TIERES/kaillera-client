#include "n02_wecamp.h"
#include "n02_stream.h" // N02_STREAM_DEFAULT_API_KEY - the DLL's shared key
#include "nSettings.h"
#include "n02_thread.h"

#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>   // SHA-256 of a card (n02_wecamp_sha256)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#pragma comment(lib, "bcrypt.lib")

static char g_token[128];
static char g_username[32];
static char g_email[128];
// Discord linked to the account on the site (cached from login / whoami)
// and the player's "Chamada de voz no Discord" choice (DISCORD_VOICE).
static bool g_discord_linked = false;
static char g_discord_name[128];
static bool g_voice = false;
// Server - always the production site, except when n02.ini overrides it for
// testing against a local wg-camp (WECAMP_HOST / WECAMP_PORT, WECAMP_HTTP=1
// for plain HTTP; see tools/wecamp_test).
static wchar_t g_host[128] = L"" N02_WECAMP_HOST;
static int g_port = N02_WECAMP_PORT;
static bool g_secure = true;

// The account lives in the Server mode's section of n02.ini ("SC", where it
// always was) whichever mode reads it - P2P uses the same login.
#define N02_WECAMP_SECTION ((char*)"SC")

void n02_wecamp_load() {
	char host[128];
	nSettings::get_str_in(N02_WECAMP_SECTION, (char*)"WECAMP_HOST", host, (char*)N02_WECAMP_HOST);
	host[sizeof(host) - 1] = 0;
	MultiByteToWideChar(CP_UTF8, 0, host, -1, g_host, 128);
	g_port = nSettings::get_int_in(N02_WECAMP_SECTION, (char*)"WECAMP_PORT", N02_WECAMP_PORT);
	g_secure = nSettings::get_int_in(N02_WECAMP_SECTION, (char*)"WECAMP_HTTP", 0) == 0;

	nSettings::get_str_in(N02_WECAMP_SECTION, (char*)"WECAMP_TOKEN", g_token, (char*)"");
	nSettings::get_str_in(N02_WECAMP_SECTION, (char*)"WECAMP_USER", g_username, (char*)"");
	nSettings::get_str_in(N02_WECAMP_SECTION, (char*)"WECAMP_EMAIL", g_email, (char*)"");
	g_token[sizeof(g_token) - 1] = 0;
	g_username[sizeof(g_username) - 1] = 0;
	g_email[sizeof(g_email) - 1] = 0;
	if (g_token[0] == 0) {
		g_username[0] = 0;
		g_email[0] = 0;
	}
	g_discord_linked = g_token[0] && nSettings::get_int_in(N02_WECAMP_SECTION, (char*)"DISCORD_LINKED", 0) != 0;
	nSettings::get_str_in(N02_WECAMP_SECTION, (char*)"DISCORD_NAME", g_discord_name, (char*)"");
	g_discord_name[sizeof(g_discord_name) - 1] = 0;
	g_voice = nSettings::get_int_in(N02_WECAMP_SECTION, (char*)"DISCORD_VOICE", 0) != 0;
}

const char* n02_wecamp_username() {
	return g_username;
}

const char* n02_wecamp_email() {
	return g_email;
}

bool n02_wecamp_logged_in() {
	return g_token[0] != 0 && g_username[0] != 0;
}

///////////////////////////////////////////////////////////////////////////////
// HTTPS request through WinHTTP. body may be NULL. Response body (up to
// respCap-1 bytes, NUL-terminated when it's text) goes to resp; returns the
// HTTP status, or 0 when the server couldn't be reached.
///////////////////////////////////////////////////////////////////////////////

static int HttpsRequest(const char* method, const char* path, const char* extraHeaders,
	const char* body, int bodyLen, char* resp, int respCap, int* respLen) {
	if (respLen) *respLen = 0;
	if (resp && respCap > 0) resp[0] = 0;

	wchar_t wMethod[16], wPath[1024], wHeaders[512];
	MultiByteToWideChar(CP_UTF8, 0, method, -1, wMethod, 16);
	MultiByteToWideChar(CP_UTF8, 0, path, -1, wPath, 1024);
	MultiByteToWideChar(CP_UTF8, 0, extraHeaders ? extraHeaders : "", -1, wHeaders, 512);

	int status = 0;
	HINTERNET session = WinHttpOpen(L"n02-kailleraclient", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
		WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
	if (!session)
		return 0;
	WinHttpSetTimeouts(session, 5000, 5000, 8000, 10000);
	HINTERNET connect = WinHttpConnect(session, g_host, (INTERNET_PORT)g_port, 0);
	HINTERNET request = connect ? WinHttpOpenRequest(connect, wMethod, wPath, NULL,
		WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, g_secure ? WINHTTP_FLAG_SECURE : 0) : NULL;
	if (request
		&& WinHttpSendRequest(request, wHeaders[0] ? wHeaders : WINHTTP_NO_ADDITIONAL_HEADERS,
			wHeaders[0] ? (DWORD)-1L : 0, (LPVOID)body, (DWORD)bodyLen, (DWORD)bodyLen, 0)
		&& WinHttpReceiveResponse(request, NULL)) {
		DWORD code = 0, size = sizeof(code);
		if (WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
				WINHTTP_HEADER_NAME_BY_INDEX, &code, &size, WINHTTP_NO_HEADER_INDEX))
			status = (int)code;
		int total = 0;
		for (;;) {
			DWORD avail = 0, got = 0;
			if (!WinHttpQueryDataAvailable(request, &avail) || avail == 0)
				break;
			char chunk[8192];
			if (avail > sizeof(chunk)) avail = sizeof(chunk);
			if (!WinHttpReadData(request, chunk, avail, &got) || got == 0)
				break;
			if (resp && total < respCap - 1) {
				int n = (int)got;
				if (n > respCap - 1 - total) n = respCap - 1 - total;
				memcpy(resp + total, chunk, n);
				total += n;
			}
		}
		if (resp && respCap > 0) resp[total] = 0;
		if (respLen) *respLen = total;
	}
	if (request) WinHttpCloseHandle(request);
	if (connect) WinHttpCloseHandle(connect);
	WinHttpCloseHandle(session);
	return status;
}

// Value of "key=..." in a key=value response (copied into out), or false.
static bool KvGet(const char* text, const char* key, char* out, int cap) {
	size_t keyLen = strlen(key);
	const char* line = text;
	while (line && *line) {
		const char* end = strchr(line, '\n');
		size_t len = end ? (size_t)(end - line) : strlen(line);
		if (len > keyLen && strncmp(line, key, keyLen) == 0 && line[keyLen] == '=') {
			size_t n = len - keyLen - 1;
			if ((int)n >= cap) n = cap - 1;
			memcpy(out, line + keyLen + 1, n);
			out[n] = 0;
			if (n > 0 && out[n - 1] == '\r') out[n - 1] = 0;
			return true;
		}
		line = end ? end + 1 : NULL;
	}
	if (cap > 0) out[0] = 0;
	return false;
}

// application/x-www-form-urlencoded / query-string escaping of one value.
static void UrlEncode(const char* in, char* out, int cap) {
	static const char hex[] = "0123456789ABCDEF";
	int o = 0;
	for (const unsigned char* p = (const unsigned char*)in; *p && o < cap - 4; p++) {
		if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9')
			|| *p == '-' || *p == '_' || *p == '.' || *p == '~') {
			out[o++] = (char)*p;
		} else {
			out[o++] = '%';
			out[o++] = hex[*p >> 4];
			out[o++] = hex[*p & 15];
		}
	}
	out[o] = 0;
}

static void TokenHeader(char* out, int cap, const char* token, const char* more) {
	_snprintf(out, cap, "Authorization: Bearer %s\r\n%s", token, more ? more : "");
	out[cap - 1] = 0;
}

static void AuthHeader(char* out, int cap, const char* more) {
	TokenHeader(out, cap, g_token, more);
}

static void KeyHeader(char* out, int cap, const char* more) {
	_snprintf(out, cap, "X-Api-Key: %s\r\n%s", N02_STREAM_DEFAULT_API_KEY, more ? more : "");
	out[cap - 1] = 0;
}

// The site no longer knows the token (HTTP 401 invalid_token): "Desconectar"
// in another RetroArch or PC that had this same n02.ini, the password changed,
// the connection removed on the site.
static bool TokenRefused(int status, const char* resp) {
	if (status != 401)
		return false;
	char code[32];
	KvGet(resp, "error", code, sizeof(code));
	return strcmp(code, "invalid_token") == 0;
}

#define N02_WECAMP_REFUSED_TEXT "sua conexao com a conta WE Camp caiu (foi desconectada em outro RetroArch ou PC?). " \
	"Entre de novo pelo botao \"Conta WE Camp\" da tela inicial do Kaillera."

static void ClearSavedLogin() {
	nSettings::set_int_in(N02_WECAMP_SECTION, (char*)"DISCORD_LINKED", 0);
	nSettings::set_str_in(N02_WECAMP_SECTION, (char*)"DISCORD_NAME", (char*)"");
	nSettings::set_str_in(N02_WECAMP_SECTION, (char*)"WECAMP_TOKEN", (char*)"");
	nSettings::set_str_in(N02_WECAMP_SECTION, (char*)"WECAMP_USER", (char*)"");
	nSettings::set_str_in(N02_WECAMP_SECTION, (char*)"WECAMP_EMAIL", (char*)"");
}

// A refused token is forgotten: kept, it made every call fail - "M. Card da
// ISO" cards included, which need no login - while the DLL went on showing
// the account as logged in. n02.ini is cleared only while it still holds
// that token (not another window's newer login).
static void ForgetRefusedLogin(const char* refused) {
	if (strcmp(g_token, refused) != 0)
		return; // logged in again meanwhile
	g_token[0] = 0;
	g_username[0] = 0;
	g_email[0] = 0;
	g_discord_linked = false;
	g_discord_name[0] = 0;
	char saved[128];
	nSettings::get_str_in(N02_WECAMP_SECTION, (char*)"WECAMP_TOKEN", saved, (char*)"");
	saved[sizeof(saved) - 1] = 0;
	if (strcmp(saved, refused) == 0)
		ClearSavedLogin();
}

// A request that identifies us: our token - or the DLL's key when allowKey
// and we have no login. A refused token is forgotten and, with allowKey, the
// request goes again with the key. refused (optional) tells the caller.
static int AuthRequest(bool allowKey, const char* method, const char* path, const char* more,
	const char* body, int bodyLen, char* resp, int respCap, int* respLen, bool* refused = NULL) {
	if (refused) *refused = false;
	char token[sizeof(g_token)], headers[512];
	strncpy(token, g_token, sizeof(token) - 1); // another thread may forget it meanwhile
	token[sizeof(token) - 1] = 0;
	bool key = allowKey && !n02_wecamp_logged_in();
	if (key)
		KeyHeader(headers, sizeof(headers), more);
	else
		TokenHeader(headers, sizeof(headers), token, more);
	int status = HttpsRequest(method, path, headers, body, bodyLen, resp, respCap, respLen);
	if (key || token[0] == 0 || !TokenRefused(status, resp))
		return status;
	ForgetRefusedLogin(token);
	if (refused) *refused = true;
	if (!allowKey)
		return status;
	KeyHeader(headers, sizeof(headers), more);
	return HttpsRequest(method, path, headers, body, bodyLen, resp, respCap, respLen);
}

static void ErrorFrom(int status, const char* resp, char* err, int errCap) {
	if (err == NULL || errCap <= 0)
		return;
	if (TokenRefused(status, resp)) {
		_snprintf(err, errCap, "%s", N02_WECAMP_REFUSED_TEXT);
	} else if (status == 0) {
		_snprintf(err, errCap, "Sem conexao com o WE Camp (%s).", N02_WECAMP_HOST);
	} else {
		char message[256];
		KvGet(resp, "message", message, sizeof(message));
		if (message[0])
			_snprintf(err, errCap, "%s", message);
		else
			_snprintf(err, errCap, "Erro %d do WE Camp.", status);
	}
	err[errCap - 1] = 0;
}

// The site's discord_linked / discord_name (login and whoami replies; an
// older server sends neither - nothing changes then). The voice call is off
// by default and switched on by itself once per account, the first time its
// Discord shows up linked - after that it's the player's choice.
// DISCORD_VOICE_AUTO = the account that choice belongs to.
static void ApplyDiscord(const char* resp) {
	char value[16], name[256];
	if (!KvGet(resp, "discord_linked", value, sizeof(value)))
		return;
	g_discord_linked = atoi(value) != 0;
	KvGet(resp, "discord_name", name, sizeof(name));
	wchar_t wide[128];
	if (MultiByteToWideChar(CP_UTF8, 0, name, -1, wide, 128) == 0)
		wide[0] = 0;
	if (WideCharToMultiByte(CP_ACP, 0, wide, -1, g_discord_name, sizeof(g_discord_name), "?", NULL) == 0)
		g_discord_name[0] = 0;
	nSettings::set_int_in(N02_WECAMP_SECTION, (char*)"DISCORD_LINKED", g_discord_linked ? 1 : 0);
	nSettings::set_str_in(N02_WECAMP_SECTION, (char*)"DISCORD_NAME", g_discord_name);

	char owner[128];
	nSettings::get_str_in(N02_WECAMP_SECTION, (char*)"DISCORD_VOICE_AUTO", owner, (char*)"");
	owner[sizeof(owner) - 1] = 0;
	if (_stricmp(owner, g_username) != 0) {
		// Another account's choice (or none yet): start from this one's link.
		n02_wecamp_set_voice_enabled(g_discord_linked);
		if (g_discord_linked)
			nSettings::set_str_in(N02_WECAMP_SECTION, (char*)"DISCORD_VOICE_AUTO", g_username);
	}
}

bool n02_wecamp_discord_linked() {
	return n02_wecamp_logged_in() && g_discord_linked;
}

const char* n02_wecamp_discord_name() {
	return g_discord_name;
}

bool n02_wecamp_voice_enabled() {
	return n02_wecamp_discord_linked() && g_voice;
}

void n02_wecamp_set_voice_enabled(bool on) {
	g_voice = on;
	nSettings::set_int_in(N02_WECAMP_SECTION, (char*)"DISCORD_VOICE", on ? 1 : 0);
}

// 1 = refreshed, 0 = no answer (or not logged in), -1 = the token was
// refused - the login is gone.
static int RefreshDiscord() {
	if (!n02_wecamp_logged_in())
		return 0;
	char resp[1024];
	bool refused;
	if (AuthRequest(false, "GET", "/api/mc/whoami", NULL, NULL, 0, resp, sizeof(resp), NULL, &refused) != 200)
		return refused ? -1 : 0;
	ApplyDiscord(resp);
	return 1;
}

bool n02_wecamp_refresh_discord() {
	return RefreshDiscord() > 0;
}

bool n02_wecamp_login(const char* email, const char* password, char* err, int errCap) {
	char u[256], p[512], body[900], resp[1024];
	if (strchr(email, '@') == NULL) {
		_snprintf(err, errCap, "Informe o e-mail cadastrado no WE Camp.");
		err[errCap - 1] = 0;
		return false;
	}
	UrlEncode(email, u, sizeof(u));
	UrlEncode(password, p, sizeof(p));
	int len = _snprintf(body, sizeof(body), "username=%s&password=%s", u, p);
	int status = HttpsRequest("POST", "/api/mc/login",
		"Content-Type: application/x-www-form-urlencoded\r\n", body, len, resp, sizeof(resp), NULL);
	SecureZeroMemory(p, sizeof(p));
	SecureZeroMemory(body, sizeof(body));
	char token[128], username[64];
	if (status != 200 || !KvGet(resp, "token", token, sizeof(token)) || !KvGet(resp, "username", username, sizeof(username))) {
		ErrorFrom(status, resp, err, errCap);
		return false;
	}
	strncpy(g_token, token, sizeof(g_token) - 1);
	g_token[sizeof(g_token) - 1] = 0;
	strncpy(g_username, username, sizeof(g_username) - 1);
	g_username[sizeof(g_username) - 1] = 0;
	// As registered (older servers don't send it back: keep what was typed).
	if (!KvGet(resp, "email", g_email, sizeof(g_email)) || g_email[0] == 0)
		strncpy(g_email, email, sizeof(g_email) - 1);
	g_email[sizeof(g_email) - 1] = 0;
	nSettings::set_str_in(N02_WECAMP_SECTION, (char*)"WECAMP_TOKEN", g_token);
	nSettings::set_str_in(N02_WECAMP_SECTION, (char*)"WECAMP_USER", g_username);
	nSettings::set_str_in(N02_WECAMP_SECTION, (char*)"WECAMP_EMAIL", g_email);
	ApplyDiscord(resp);
	return true;
}

void n02_wecamp_logout() {
	if (g_token[0]) {
		char headers[256], resp[256];
		AuthHeader(headers, sizeof(headers), NULL);
		HttpsRequest("POST", "/api/mc/logout", headers, NULL, 0, resp, sizeof(resp), NULL);
	}
	g_token[0] = 0;
	g_username[0] = 0;
	g_email[0] = 0;
	g_discord_linked = false;
	g_discord_name[0] = 0;
	ClearSavedLogin();
}

bool n02_wecamp_get_ticket(const char* room, char* ticket, int ticketCap, char* err, int errCap) {
	if (ticket && ticketCap > 0) ticket[0] = 0;
	if (!n02_wecamp_logged_in()) {
		_snprintf(err, errCap, "Voce nao esta conectado a sua conta WE Camp.");
		err[errCap - 1] = 0;
		return false;
	}
	char r[160], body[200], resp[512];
	UrlEncode(room, r, sizeof(r));
	int len = _snprintf(body, sizeof(body), "room=%s", r);
	int status = AuthRequest(false, "POST", "/api/mc/ticket", "Content-Type: application/x-www-form-urlencoded\r\n",
		body, len, resp, sizeof(resp), NULL);
	if (status != 200 || !KvGet(resp, "ticket", ticket, ticketCap)) {
		ErrorFrom(status, resp, err, errCap);
		return false;
	}
	return true;
}

bool n02_wecamp_verify_ticket(const char* ticket, const char* room, char* username, int usernameCap, char* err, int errCap) {
	if (username && usernameCap > 0) username[0] = 0;
	char t[200], r[160], body[400], resp[512];
	UrlEncode(ticket, t, sizeof(t));
	UrlEncode(room, r, sizeof(r));
	int len = _snprintf(body, sizeof(body), "ticket=%s&room=%s", t, r);
	// A host without an account checks it too (with the DLL's key).
	int status = AuthRequest(true, "POST", "/api/mc/verify-ticket", "Content-Type: application/x-www-form-urlencoded\r\n",
		body, len, resp, sizeof(resp), NULL);
	if (status != 200 || !KvGet(resp, "username", username, usernameCap) || username[0] == 0) {
		ErrorFrom(status, resp, err, errCap);
		return false;
	}
	return true;
}

bool n02_wecamp_checkout(const char* contentId, const char* gameName, const char* players, bool iso,
	const char* accounts, n02_wecamp_checkout_result* out, char* err, int errCap,
	const char* lockRoomGame, const char* lockServer) {
	memset(out, 0, sizeof(*out));
	if (!iso && !accounts && !n02_wecamp_logged_in()) {
		_snprintf(err, errCap, "Voce nao esta conectado a sua conta WE Camp.");
		err[errCap - 1] = 0;
		return false;
	}
	bool lock = iso && lockRoomGame != NULL;
	char c[64], g[400], pl[600], ac[600], rg[400], sv[400], body[2800], resp[2048];
	UrlEncode(contentId, c, sizeof(c));
	UrlEncode(gameName ? gameName : "", g, sizeof(g));
	UrlEncode(players, pl, sizeof(pl));
	UrlEncode(accounts ? accounts : "", ac, sizeof(ac));
	UrlEncode(lock ? lockRoomGame : "", rg, sizeof(rg));
	UrlEncode(lock && lockServer ? lockServer : "", sv, sizeof(sv));
	// iso_slots=2: this DLL also plays (and sends back) the slot 2 card.
	int len = _snprintf(body, sizeof(body), "content_id=%s&game_name=%s&players=%s%s%s%s%s%s%s%s", c, g, pl,
		iso ? "&mode=iso&iso_slots=2" : "", accounts ? "&accounts=" : "", accounts ? ac : "",
		lock ? "&lock=1&room_game=" : "", lock ? rg : "", lock ? "&server=" : "", lock ? sv : "");
	int status = AuthRequest(iso || accounts, "POST", "/api/mc/checkout", "Content-Type: application/x-www-form-urlencoded\r\n",
		body, len, resp, sizeof(resp), NULL);
	char value[128];
	if (status != 200 || !KvGet(resp, "slots", value, sizeof(value))) {
		KvGet(resp, "error", value, sizeof(value));
		if (strcmp(value, "iso_in_use") == 0) {
			out->busy = true;
			ErrorFrom(status, resp, err, errCap); // the server's "...em uso na partida de X"
		} else if (strcmp(value, "missing_account") == 0) {
			char who[256];
			KvGet(resp, "message", who, sizeof(who));
			_snprintf(err, errCap, "Sem conta WE Camp confirmada: %s", who);
			err[errCap - 1] = 0;
		} else {
			ErrorFrom(status, resp, err, errCap);
		}
		return false;
	}
	out->slots = atoi(value);
	char mode[16];
	KvGet(resp, "mode", mode, sizeof(mode));
	if (iso && strcmp(mode, "iso") != 0) {
		// An older server ignores mode=iso and would hand out the players' own cards.
		_snprintf(err, errCap, "o WE Camp ainda nao tem o M. Card da ISO.");
		err[errCap - 1] = 0;
		return false;
	}
	char multi[8];
	out->multiBase = KvGet(resp, "multi_base", multi, sizeof(multi)) && strcmp(multi, "1") == 0;
	// An older server ignores lock=1: the match goes as before (no lock).
	out->locked = lock && KvGet(resp, "lock", multi, sizeof(multi)) && strcmp(multi, "1") == 0;
	char rule[16];
	KvGet(resp, "rule", rule, sizeof(rule));
	if (!iso && accounts && strcmp(rule, "accounts") != 0) {
		// An older server ignores `accounts` - what it hands out may differ per PC.
		_snprintf(err, errCap, "o WE Camp ainda nao aceita jogador sem conta no M. Card Online.");
		err[errCap - 1] = 0;
		return false;
	}
	if (out->slots < 1 || out->slots > 2) {
		_snprintf(err, errCap, "Resposta invalida do WE Camp.");
		err[errCap - 1] = 0;
		return false;
	}
	int cards = 0;
	for (int s = 0; s < out->slots; s++) {
		char key[32];
		_snprintf(key, sizeof(key), "slot%d_player", s + 1);
		KvGet(resp, key, out->player[s], sizeof(out->player[s]));
		_snprintf(key, sizeof(key), "slot%d_sha256", s + 1);
		KvGet(resp, key, out->sha256[s], sizeof(out->sha256[s]));
		_snprintf(key, sizeof(key), "slot%d_version", s + 1);
		KvGet(resp, key, value, sizeof(value));
		out->version[s] = atoi(value);
		if (out->sha256[s][0] == 0 && out->player[s][0] == 0 && accounts && !iso)
			continue; // a player without a confirmed account: empty slot
		if (strlen(out->sha256[s]) != 64 || out->player[s][0] == 0) {
			_snprintf(err, errCap, "Resposta invalida do WE Camp.");
			err[errCap - 1] = 0;
			return false;
		}
		cards++;
	}
	if (cards == 0) {
		_snprintf(err, errCap, "Resposta invalida do WE Camp.");
		err[errCap - 1] = 0;
		return false;
	}
	return true;
}

int n02_wecamp_iso_lock(const char* action, const char* contentId, const char* players,
	const char* roomGame, const char* server, char* msg, int msgCap) {
	if (msg && msgCap > 0) msg[0] = 0;
	char c[64], pl[600], rg[400], sv[400], body[1600], resp[1024];
	UrlEncode(contentId ? contentId : "", c, sizeof(c));
	UrlEncode(players, pl, sizeof(pl));
	UrlEncode(roomGame ? roomGame : "", rg, sizeof(rg));
	UrlEncode(server ? server : "", sv, sizeof(sv));
	int len = _snprintf(body, sizeof(body), "action=%s&content_id=%s&players=%s&room_game=%s&server=%s",
		action, c, pl, rg, sv);
	int status = AuthRequest(true, "POST", "/api/mc/iso-lock", "Content-Type: application/x-www-form-urlencoded\r\n",
		body, len, resp, sizeof(resp), NULL);
	char value[32];
	KvGet(resp, "error", value, sizeof(value));
	bool busy = strcmp(value, "iso_in_use") == 0;
	if (status == 200 && KvGet(resp, "busy", value, sizeof(value)))
		busy = strcmp(value, "1") == 0;
	if (busy) {
		if (msg && msgCap > 0) {
			KvGet(resp, "message", msg, msgCap);
			if (msg[0] == 0)
				_snprintf(msg, msgCap, "O M. Card da ISO deste jogo esta em uso em outra partida.");
			msg[msgCap - 1] = 0;
		}
		return 0;
	}
	return status == 200 ? 1 : -1;
}

bool n02_wecamp_get_card(const char* sha256, char* buf, bool useApiKey) {
	char path[128], headers[512];
	_snprintf(path, sizeof(path), "/api/mc/card/%s", sha256);
	path[sizeof(path) - 1] = 0;
	int len = 0, status;
	if (useApiKey) {
		KeyHeader(headers, sizeof(headers), NULL);
		status = HttpsRequest("GET", path, headers, NULL, 0, buf, N02_MCD_SIZE + 1, &len);
	} else {
		status = AuthRequest(true, "GET", path, NULL, NULL, 0, buf, N02_MCD_SIZE + 1, &len);
	}
	return status == 200 && len == N02_MCD_SIZE && buf[0] == 'M' && buf[1] == 'C';
}

bool n02_wecamp_sha256(const void* data, int len, char out[65]) {
	BCRYPT_ALG_HANDLE alg = NULL;
	BCRYPT_HASH_HANDLE hash = NULL;
	unsigned char digest[32];
	bool ok = false;
	out[0] = 0;
	if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0) >= 0) {
		if (BCryptCreateHash(alg, &hash, NULL, 0, NULL, 0, 0) >= 0) {
			ok = BCryptHashData(hash, (PUCHAR)data, (ULONG)len, 0) >= 0
				&& BCryptFinishHash(hash, digest, sizeof(digest), 0) >= 0;
			BCryptDestroyHash(hash);
		}
		BCryptCloseAlgorithmProvider(alg, 0);
	}
	if (!ok)
		return false;
	for (int i = 0; i < 32; i++)
		sprintf(out + 2 * i, "%02x", digest[i]);
	out[64] = 0;
	return true;
}

bool n02_wecamp_commit(const char* contentId, const char* slotPlayer, const char* baseSha256,
	const char* players, bool iso, int isoSlot, const char* reporter, const char* data, char* status, int statusCap,
	int* version) {
	if (status && statusCap > 0) status[0] = 0;
	if (version) *version = 0;
	char c[64], sp[128], pl[600], rp[128], isoq[32] = "", path[3000], resp[1024];
	UrlEncode(contentId, c, sizeof(c));
	UrlEncode(slotPlayer, sp, sizeof(sp));
	UrlEncode(players, pl, sizeof(pl));
	UrlEncode(reporter ? reporter : "", rp, sizeof(rp));
	if (iso)
		_snprintf(isoq, sizeof(isoq), "&mode=iso&slot=%d", isoSlot);
	_snprintf(path, sizeof(path), "/api/mc/commit?content_id=%s&slot_player=%s&base_sha256=%s&players=%s%s&reporter=%s",
		c, sp, baseSha256, pl, isoq, rp);
	path[sizeof(path) - 1] = 0;
	int http = AuthRequest(iso, "POST", path, "Content-Type: application/octet-stream\r\n",
		data, N02_MCD_SIZE, resp, sizeof(resp), NULL);
	char value[64];
	if (status) {
		if (!KvGet(resp, "status", status, statusCap)) {
			if (!KvGet(resp, "error", status, statusCap))
				_snprintf(status, statusCap, http ? "http_%d" : "offline", http);
		}
	}
	if (version && KvGet(resp, "version", value, sizeof(value)))
		*version = atoi(value);
	return http == 200;
}

bool n02_wecamp_voice_join(const char* players, char* status, int statusCap, char* url, int urlCap,
	char* appUrl, int appUrlCap, char* errCode, int errCodeCap, char* err, int errCap) {
	status[0] = url[0] = appUrl[0] = errCode[0] = err[0] = 0;
	if (!n02_wecamp_logged_in()) {
		_snprintf(errCode, errCodeCap, "not_logged_in");
		errCode[errCodeCap - 1] = 0;
		return false;
	}
	char pl[600], body[700], resp[1024];
	UrlEncode(players, pl, sizeof(pl));
	int len = _snprintf(body, sizeof(body), "players=%s", pl);
	int status_ = AuthRequest(false, "POST", "/api/voice/join", "Content-Type: application/x-www-form-urlencoded\r\n",
		body, len, resp, sizeof(resp), NULL);
	if (status_ != 200 || !KvGet(resp, "status", status, statusCap)) {
		KvGet(resp, "error", errCode, errCodeCap);
		ErrorFrom(status_, resp, err, errCap);
		return false;
	}
	KvGet(resp, "url", url, urlCap);
	KvGet(resp, "app_url", appUrl, appUrlCap);
	return true;
}

int n02_wecamp_live_post(const char* body, int bodyLen,
	char notice[N02_LIVE_NOTICE_LINES][N02_LIVE_NOTICE_LEN], int* noticeLines) {
	*noticeLines = 0;
	// Only with the account's token: WE Camp refuses the shared DLL key here
	// (only simulations use it) and shows a match whose players all sent it.
	if (!n02_wecamp_logged_in())
		return 0;
	char resp[1024];
	int status = AuthRequest(false, "POST", "/api/live/match", "Content-Type: application/x-www-form-urlencoded\r\n",
		body, bodyLen, resp, sizeof(resp), NULL);
	if (status != 200)
		return status;
	for (int i = 0; i < N02_LIVE_NOTICE_LINES; i++) {
		char key[16];
		_snprintf(key, sizeof(key), "notice%d", i + 1);
		key[sizeof(key) - 1] = 0;
		if (!KvGet(resp, key, notice[*noticeLines], N02_LIVE_NOTICE_LEN) || !notice[*noticeLines][0])
			break;
		(*noticeLines)++;
	}
	return status;
}

int n02_wecamp_live_reconnect_post(const char* body, int bodyLen) {
	if (!n02_wecamp_logged_in())
		return 0;
	char resp[256];
	return AuthRequest(false, "POST", "/api/live/reconnect", "Content-Type: application/x-www-form-urlencoded\r\n",
		body, bodyLen, resp, sizeof(resp), NULL);
}

struct RefreshJob {
	HWND notify;
	UINT msg;
};

static DWORD WINAPI RefreshDiscordThread(LPVOID param) {
	RefreshJob* job = (RefreshJob*)param;
	int r = RefreshDiscord();
	if (r != 0 && job->notify && IsWindow(job->notify))
		PostMessage(job->notify, job->msg, r < 0 ? 1 : 0, 0);
	delete job;
	return 0;
}

void n02_wecamp_refresh_discord_async(HWND notify, UINT msg) {
	if (!n02_wecamp_logged_in())
		return;
	RefreshJob* job = new RefreshJob;
	job->notify = notify;
	job->msg = msg;
	HANDLE t = n02_create_thread(RefreshDiscordThread, job);
	if (t)
		CloseHandle(t);
	else
		delete job;
}
