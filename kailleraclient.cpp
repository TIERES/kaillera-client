#include "kailleraclient.h"
#include <windows.h>
#include <time.h>
#include <cstdio>
#include <stdarg.h>
#include <signal.h>
#include <stdlib.h>
#include "string.h"


#include "p2p_ui.h"
#include "kaillera_ui.h"
#include "kcore/kaillera_retryconnect.h"
#include "kcore/k_instruction.h" // RC_ACTION_*
#include "player.h"
#include "common/krec_reader.h"

#include "common/nThread.h"
#include "common/k_socket.h"
#include "common/nSettings.h"
#include "common/n02_stream.h"
#include "common/n02_update.h"
#include "common/n02_watch.h"
#include "common/n02_wecamp.h"
#include "common/n02_mcchoice.h"
#include "common/n02_thread.h"
#include "common/n02_live.h"
#include "common/n02_isocheck.h"

void __cdecl kaillera_ui_gdebug(char* arg_0, ...); // kaillera_ui.cpp - room chat line
void __cdecl outpf(char * arg_0, ...); // p2p_ui.cpp - P2P connection window line

#include "errr.h"
#include <limits.h>
#include <stddef.h>


#define KAILLERA_DLLEXP __declspec(dllexport) __stdcall

#define KAILLERA

#define RECORDER


HINSTANCE hx;

//void __cdecl kprintf(char * arg_0, ...) {
//	char V8[1024];
//	time_t V4 = time(0);
//	tm * ecx = localtime(&V4);
//	sprintf(V8, "%02d/%02d/%02d-%02d:%02d:%02d> %s\r\n",ecx->tm_mday,ecx->tm_mon,ecx->tm_year % 0x64,ecx->tm_hour,ecx->tm_min,ecx->tm_sec, arg_0);
//	va_list args;
//	va_start (args, arg_0);
//	vprintf (V8, args);
//	va_end (args);
//}

//void OutputHexx(const void * inb, int len, bool usespace){
//	char outbb[2000];
//	char * outb = outbb;
//	char HEXDIGITS [] = {
//		'0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'A', 'B', 'C', 'D', 'E', 'F'
//	};
//	char * xx = (char*)inb;
//	for (int x = 0; x <	len; x++) {
//		int dx = *xx++;
//		int hib = (dx & 0xF0)>>4;
//		int lob = (dx & 0x0F);
//		*outb++ = HEXDIGITS[hib];
//		*outb++ = HEXDIGITS[lob];
//		if (usespace)
//			*outb++ = ' ';
//	}
//	*outb = 0;
//	printf(outbb);
//}

///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////

kailleraInfos infos_copy;

///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
#ifdef KAILLERA
typedef struct {
	void (*GUI)();
	bool (*SSDSTEP)();
	int  (*MPV)(void*,int);
	void (*ChatSend)(char*);
	void (*EndGame)();
	bool (*RecordingEnabled)();
	bool (*IsHost)();
	bool (*StreamingEnabled)();
	void (*ConfigureStream)();
	void (*GetOwnerName)(char*, int);
}n02_MODULE;

static bool mod_never_host() { return false; }
static bool mod_never_stream() { return false; }
static void mod_no_stream_config() {}
static void mod_no_owner_name(char* out, int cap) { if (cap > 0) out[0] = 0; }

n02_MODULE active_mod;

n02_MODULE mod_kaillera;
n02_MODULE mod_p2p;
n02_MODULE mod_playback;
int mod_active_no = -1;
int active_mod_index;
bool mod_rerun;

///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
#ifdef RECORDER
char convert[256];
HANDLE out = INVALID_HANDLE_VALUE;
char recording_player_names[4][32];

class RecordingBufferC {
public:
	char buffer[500];

	char* position;

	void reset(){
		position = buffer;
	}

	int len(){
		ptrdiff_t diff = position - buffer;
		if (diff < 0)
			return 0;
		if (diff > INT_MAX)
			return INT_MAX;
		return (int)diff;
	}
	void put_char(char x){
		*position++ = x;
	}

	void put_short(short x){
		*(short*)position = x;
		position += 2;
	}

	void put_bytes(char* x, int len){
		for (int t=0;t<len;t++){
			*position++ = *x++;
		}
	}
	void write(){
		DWORD written;
		WriteFile(out, buffer, len(), &written, NULL);
		reset();
	}
}RecordingBuffer;

static void close_recording() {
	if (out != INVALID_HANDLE_VALUE) {
		if (RecordingBuffer.len() > 0)
			RecordingBuffer.write();
		CloseHandle(out);
		out = INVALID_HANDLE_VALUE;
	}
	n02_stream_end_session();
}

// The live room's / P2P connection's memory card of each slot for the game
// starting now (N02_MEMCARD_CHOICE_*, common/n02_mcchoice.h) - each player
// picks their own slot's in that dialog (kaillera_ui.cpp / p2p_ui.cpp).
// Taken once per game, at the top of _gameCallback().
static int g_game_mc_slots[2] = { N02_MEMCARD_CHOICE_NONE, N02_MEMCARD_CHOICE_NONE };
// A game of 2+ players (Servidor or P2P), a few seconds in, on this PC's
// screen - and in the room / P2P window at the start: whether WE Camp will
// show it live (Walter, 2026-11-18). Every player with a confirmed WE Camp
// account: "Contas verificadas"; otherwise each one who isn't, with their
// player number, and that the match won't count. WE Camp only shows a match
// whose players all sent it logged in (kailleraLiveEnabled()), so only then
// the "play to the end" notice follows: live scores, championship and
// friendly results come from it, and whoever leaves mid-game loses triple XP
// there (Walter, 2026-11-07). Frames since the game started, -1 = no notice.
//
// Only for a Winning Eleven game - WE3, WE4, WE2000, WE2001, WE2002 or a
// patch of one (Walter, 2026-12-13): the only ones WE Camp's Ao vivo shows.
// RetroArch TIERES tells which engine is running (kailleraGameEngine()) as
// soon as the game's RAM shows it, a few seconds in; until then the notice
// waits - in the room / P2P window too. Nothing from it by
// N02_ENGINE_WAIT_FRAMES (another game, another emulator, an older
// RetroArch): no notice at all.
static volatile LONG g_game_notice_frame = -1;
static volatile LONG g_game_is_we = 0;           // kailleraGameEngine() came for this game
static volatile LONG g_account_notice_chat = 0;  // the room / P2P window lines still to show
static LONG g_account_notice_shown = 0;          // frame the screen got the notice, 0 = not yet
static int g_account_notice_mode = -1;           // get_active_mode_index() at the game's start
#define N02_ENGINE_WAIT_FRAMES 3600 // 60 s
// The game starting now is a Reconectar (kaillera_retryconnect_active() only
// lasts until it goes live): no notices on its screen after the countdown.
static bool g_game_reconnect = false;
#define N02_ACCOUNT_NOTICE_FRAME 300
#define N02_FINISH_NOTICE_FRAME 480
#define N02_FINISH_NOTICE "joguem ate o fim! Quem sai no meio de um jogo perde o triplo de XP."
#define N02_ACCOUNT_NOTICE_MAX 9 // 8 players + the last line
static char g_account_notice[N02_ACCOUNT_NOTICE_MAX][96];
static int g_account_notice_lines = 0;
static bool g_account_notice_all = false; // every player confirmed
static void CurrentGameMcSlots(int slot[2]) {
	slot[0] = g_game_mc_slots[0];
	slot[1] = g_game_mc_slots[1];
}
static bool CurrentGameHasMcSlot() {
	return g_game_mc_slots[0] != N02_MEMCARD_CHOICE_NONE || g_game_mc_slots[1] != N02_MEMCARD_CHOICE_NONE;
}

// "Sem M. Card" for the game starting now (1 = no memory card, 0 = each
// player's own) - shared by the recording below and kailleraGetNoMemoryCard(),
// so what RetroArch plays with and what the replay says always agree:
//  - retry-connect: whatever the replay being resumed was played with;
//  - Server-mode room / P2P connection: no WE Camp card in either slot
//    (CurrentGameMcSlots());
//  - Playback / Watch Live: what the replay/stream says (player.cpp).
static int CurrentGameNoMemcard() {
	if (kaillera_retryconnect_active())
		return kaillera_retryconnect_no_memcard();
	if (get_active_mode_index() == 2 || player_is_watching())
		return player_get_no_memcard();
	return CurrentGameHasMcSlot() ? 0 : 1;
}

// Memory card setup for the game starting now: 2 = WE Camp cards ("M. Card
// online" / "M. Card da ISO" in at least one slot - the fork only needs to
// know they come from kailleraMemcardPrepare()), 1 = each player's own, 0 =
// none. Same sources as CurrentGameNoMemcard(); a replay/stream/retry-connect
// is "online" when it carries the online marker (krec_reader.h). "Each
// player's own" is only what an old replay may still say.
#define N02_MEMCARD_NONE   0
#define N02_MEMCARD_OWN    1
#define N02_MEMCARD_ONLINE 2
static int CurrentGameMemcardMode() {
	char sha[2][65];
	if (kaillera_retryconnect_active()) {
		if (kaillera_retryconnect_mconline(sha))
			return N02_MEMCARD_ONLINE;
		return kaillera_retryconnect_no_memcard() ? N02_MEMCARD_NONE : N02_MEMCARD_OWN;
	}
	if (get_active_mode_index() == 2 || player_is_watching()) {
		if (player_get_mconline(sha))
			return N02_MEMCARD_ONLINE;
		return player_get_no_memcard() ? N02_MEMCARD_NONE : N02_MEMCARD_OWN;
	}
	return CurrentGameHasMcSlot() ? N02_MEMCARD_ONLINE : N02_MEMCARD_NONE;
}

// "MultiTap" for the game starting now (1 = RetroArch may plug a PSX Multitap
// into PCSX ReARMed when the room has 3+ players, 0 = never) - same sources
// as CurrentGameNoMemcard() above. P2P is always 2 players, so 0 there.
static int CurrentGameMultiTap() {
	if (kaillera_retryconnect_active())
		return kaillera_retryconnect_multitap();
	if (get_active_mode_index() == 2 || player_is_watching())
		return player_get_multitap();
	if (get_active_mode_index() == 1)
		return kaillera_MultiTapEnabled() ? 1 : 0;
	return 0;
}

/* Discord voice channel of the match (wg-camp's /api/voice/join, see
   common/n02_wecamp.h). At the start of a live game (Server room or P2P,
   2+ players) a logged-in player's DLL asks wg-camp for the room's voice
   channel in the WE Camp Discord: wg-camp moves the player into it when
   they're already in one of the server's voice channels; otherwise the
   channel is opened in the Discord app (once per channel - "Entrar" is one
   click). Each player's own DLL asks for itself - nobody can pull anybody
   else into a call. Only with "Participar da chamada de voz" checked in the
   Conta WE Camp dialog (n02_wecamp_voice_enabled()); unchecked, the room
   is told in the chat that this player stays out of the call.
   The channel only exists once 2 players of the room asked for it: until
   then wg-camp answers "waiting" and this DLL asks again every few seconds
   (the second request moves both). */
static void VoiceLog(const char* fmt, ...) {
	char msg[512];
	va_list args;
	va_start(args, fmt);
	vsnprintf_s(msg, sizeof(msg), _TRUNCATE, fmt, args);
	va_end(args);
	if (get_active_mode_index() == 0)
		outpf((char*)"%s", msg);
	else
		kaillera_ui_gdebug((char*)"%s", msg);
}

static char g_voice_opened[160];      // channel link already opened this session
static volatile LONG g_voice_game = 0; // bumped at every game start - stops an older wait

#define N02_VOICE_RETRY_MS 10000
#define N02_VOICE_RETRIES 12       // ~2 minutes waiting for a second player

struct VoiceJoinJob {
	char players[8 * 32 + 8];
	LONG game;
};

static DWORD WINAPI VoiceJoinThread(LPVOID param) {
	VoiceJoinJob* job = (VoiceJoinJob*)param;
	char status[32], url[160], appUrl[160], code[64], err[300];
	bool ok;
	for (int attempt = 0; ; attempt++) {
		ok = n02_wecamp_voice_join(job->players, status, sizeof(status), url, sizeof(url),
			appUrl, sizeof(appUrl), code, sizeof(code), err, sizeof(err));
		if (!ok || strcmp(status, "waiting") != 0)
			break;
		if (attempt >= N02_VOICE_RETRIES) {
			VoiceLog("* Discord: ninguem mais da sala esta na chamada de voz.");
			delete job;
			return 0;
		}
		Sleep(N02_VOICE_RETRY_MS);
		if (g_voice_game != job->game) {
			delete job; // another game started - its own request takes over
			return 0;
		}
	}
	delete job;
	if (!ok) {
		if (strcmp(code, "not_linked") == 0) {
			// Unlinked on the site since the last check - the dialog's box
			// follows (greyed out) after this.
			n02_wecamp_refresh_discord();
			VoiceLog("* Discord: sua conta WE Camp nao tem mais Discord vinculado - vincule em %s/conta.", "https://" N02_WECAMP_HOST);
		} else if (strcmp(code, "disabled") != 0) {
			VoiceLog("* Discord: canal de voz indisponivel (%s).", err[0] ? err : code);
		}
		return 0;
	}
	if (strcmp(status, "moved") == 0) {
		VoiceLog("* Discord: voce esta no canal de voz da partida.");
	} else if (strcmp(g_voice_opened, url) != 0) {
		strncpy(g_voice_opened, url, sizeof(g_voice_opened) - 1);
		if ((INT_PTR)ShellExecuteA(NULL, "open", appUrl, NULL, NULL, SW_SHOWNOACTIVATE) <= 32)
			ShellExecuteA(NULL, "open", url, NULL, NULL, SW_SHOWNOACTIVATE);
		VoiceLog("* Discord: canal de voz da partida aberto no Discord - clique em \"Entrar\". "
			"Fique no canal \"Aguardando partida\" do Discord da WE Camp para entrar sozinho nas proximas.");
	}
	return 0;
}

static void VoiceJoinStart(int numplayers) {
	if (numplayers < 2 || !n02_wecamp_logged_in())
		return;
	if (kaillera_retryconnect_active() || player_is_watching())
		return;
	int mode = get_active_mode_index();
	if (mode != 0 && mode != 1)
		return;
	char nick[32];
	active_mod.GetOwnerName(nick, sizeof(nick));
	if (_stricmp(nick, n02_wecamp_username()) != 0)
		return; // playing under another nick - not this account's match
	if (!n02_wecamp_voice_enabled()) {
		char line[160];
		_snprintf(line, sizeof(line) - 1, "* %s nao vai participar da chamada de voz do Discord (desativada em Conta WE Camp).", nick);
		line[sizeof(line) - 1] = 0;
		active_mod.ChatSend(line);
		return;
	}

	char names[8][32];
	int count = mode == 0 ? p2p_GetGamePlayers(names, 8) : kaillera_GetGamePlayers(names, 8);
	if (numplayers < count)
		count = numplayers;
	VoiceJoinJob* job = new VoiceJoinJob;
	job->players[0] = 0;
	for (int i = 0; i < count; i++) {
		if (i) strcat(job->players, ",");
		strncat(job->players, names[i], 31);
	}
	job->game = InterlockedIncrement(&g_voice_game);
	HANDLE t = n02_create_thread(VoiceJoinThread, job);
	if (t)
		CloseHandle(t);
	else
		delete job;
}

// The WE Camp accounts notice of the game starting now (g_game_notice_frame):
// worked out here, shown once the game is known to be a Winning Eleven
// (kailleraGameEngine()) - in the room / P2P window then, on the emulator's
// screen from a few seconds in. Servidor and P2P, 2+ players.
static void PrepareAccountNotice(int players) {
	InterlockedExchange(&g_game_notice_frame, -1);
	InterlockedExchange(&g_account_notice_chat, 0);
	InterlockedExchange(&g_game_is_we, 0);
	g_account_notice_shown = 0;
	g_account_notice_lines = 0;
	g_account_notice_all = false;
	int mode = get_active_mode_index();
	g_account_notice_mode = mode;
	if ((mode != 0 && mode != 1) || player_is_watching())
		return;
	char names[8][32];
	int count = mode == 0 ? p2p_GetGamePlayers(names, 8) : kaillera_GetGamePlayers(names, 8);
	if (players < count)
		count = players;
	if (count < 2)
		return;
	char accounts[16 * 32 + 16];
	bool known = mode == 0 ? p2p_GetGameAccounts(accounts, sizeof(accounts))
		: kaillera_GetGameAccounts(accounts, sizeof(accounts));
	bool all = true;
	for (int i = 0; i < count; i++) {
		if (known && n02_mcchoice_account_listed(accounts, names[i]))
			continue;
		all = false;
		char* line = g_account_notice[g_account_notice_lines++];
		_snprintf(line, sizeof(g_account_notice[0]) - 1, "%s (Player %d) Conta NAO logada em WE Camp", names[i], i + 1);
		line[sizeof(g_account_notice[0]) - 1] = 0;
	}
	strcpy(g_account_notice[g_account_notice_lines++], all
		? "Contas verificadas, os lances dessa partida serao exibidos Ao vivo no portal WE Camp!"
		: "Os lances dessa partida NAO serao registrados no portal WE Camp!");
	g_account_notice_all = all;
	// The room / P2P window's lines wait for kailleraGameEngine().
	InterlockedExchange(&g_account_notice_chat, 1);
	// Not on a Reconectar's screen: the match's own start showed it already,
	// and here it came a few seconds after the countdown, over the game coming
	// back (Walter, 2026-12-08: "remova os avisos apos a contagem").
	if (!g_game_reconnect)
		InterlockedExchange(&g_game_notice_frame, 0);
}

// The room / P2P window's lines of the notice, from a worker thread: the
// window's chat is another thread's, and the emulator's thread (where
// kailleraGameEngine() comes) mustn't wait for it.
struct AccountNoticeChatJob {
	int mode;
	int lines;
	char line[N02_ACCOUNT_NOTICE_MAX][96];
};

static DWORD WINAPI AccountNoticeChatThread(LPVOID param) {
	AccountNoticeChatJob* job = (AccountNoticeChatJob*)param;
	for (int i = 0; i < job->lines; i++) {
		if (job->mode == 0)
			outpf((char*)"* %s", job->line[i]);
		else
			kaillera_ui_gdebug((char*)"* %s", job->line[i]);
	}
	delete job;
	return 0;
}

static void ShowAccountNoticeChat() {
	if (!InterlockedExchange(&g_account_notice_chat, 0))
		return;
	AccountNoticeChatJob* job = new AccountNoticeChatJob;
	job->mode = g_account_notice_mode;
	job->lines = g_account_notice_lines;
	memcpy(job->line, g_account_notice, sizeof(job->line));
	HANDLE t = n02_create_thread(AccountNoticeChatThread, job);
	if (t)
		CloseHandle(t);
	else
		delete job;
}

int WINAPI _gameCallback(char *game, int player, int numplayers){

	close_recording();

	char GameName[128];
	strncpy(GameName, (game != NULL) ? game : "", sizeof(GameName) - 1);
	GameName[sizeof(GameName) - 1] = 0;

	// Reconectar's saved points: this game's input from its first frame, the
	// same records the stream below starts with.
	kaillera_resume_game_start(GameName);
	kaillera_retryconnect_game_start(numplayers);
	g_game_reconnect = kaillera_retryconnect_active();

	// The live game's memory card slots, before anything below asks
	// (CurrentGameMcSlots()). P2P works them out now - the chat that came in
	// with the other end's "Ready" was delivered after it (p2p_core).
	g_game_mc_slots[0] = g_game_mc_slots[1] = N02_MEMCARD_CHOICE_NONE;
	if (get_active_mode_index() == 1)
		kaillera_GetGameMcSlots(g_game_mc_slots);
	else if (get_active_mode_index() == 0)
		p2p_GetGameMcSlots(g_game_mc_slots);
	PrepareAccountNotice(numplayers);
	n02_live_clear_notice();

	const int noMemcard = CurrentGameNoMemcard();
	const char* memcardMarker = noMemcard ? N02_MEMCARD_MARKER_ON : N02_MEMCARD_MARKER_OFF;
	const char* multitapMarker = CurrentGameMultiTap() ? N02_MULTITAP_MARKER_ON : N02_MULTITAP_MARKER_OFF;

	if (active_mod.RecordingEnabled()) {
		n02_TRACE();
		RecordingBuffer.reset();

		char FileName[2000];
		CreateDirectory("records", 0);

		// Build filename: YYMMDDHHMMSS_<SemMCard|ComMCard>.krec - player/game
		// info is in the KRC1 header; the tag says how to play it back (see
		// N02_MEMCARD_TAG_* in krec_reader.h)
		time_t t = time(0);
		tm * lt = localtime(&t);
		char datePart[16];
		strftime(datePart, sizeof(datePart), "%y%m%d%H%M%S", lt);

		wsprintf(FileName,".\\records\\%s_%s.krec", datePart,
			noMemcard ? N02_MEMCARD_TAG_ON : N02_MEMCARD_TAG_OFF);


		for(unsigned int x=0; x < strlen(FileName); x++){
			FileName[x] = convert[FileName[x]];
		}

		//open file
		out = CreateFile(FileName, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

		if(out==INVALID_HANDLE_VALUE){
			wsprintf(FileName+1000, "recording %s failed error = %i", FileName, GetLastError());
			MessageBox(0,FileName+1000, "recording - error",0);
		}

		DWORD written;

		WriteFile(out, "KRC1", 4, &written, NULL);
		WriteFile(out, infos_copy.appName, 128, &written, NULL);
		WriteFile(out, GameName, 128, &written, NULL);
		time_t mytime = time(NULL);
		WriteFile(out, (char*)&mytime, 4, &written, NULL);
		WriteFile(out, (char*)&player, 4, &written, NULL);
		WriteFile(out, (char*)&numplayers, 4, &written, NULL);
		WriteFile(out, (char*)recording_player_names, 128, &written, NULL);

		// First record: the "Sem M. Card" marker - see krec_reader.h.
		RecordingBuffer.put_char(8);
		RecordingBuffer.put_bytes((char*)N02_MEMCARD_MARKER_NICK, (int)strlen(N02_MEMCARD_MARKER_NICK) + 1);
		RecordingBuffer.put_bytes((char*)memcardMarker, (int)strlen(memcardMarker) + 1);
		RecordingBuffer.write();
		// Second record: the "MultiTap" marker.
		RecordingBuffer.put_char(8);
		RecordingBuffer.put_bytes((char*)N02_MEMCARD_MARKER_NICK, (int)strlen(N02_MEMCARD_MARKER_NICK) + 1);
		RecordingBuffer.put_bytes((char*)multitapMarker, (int)strlen(multitapMarker) + 1);
		RecordingBuffer.write();
		n02_TRACE();
	}

	// A solo game (the host alone) streams too.
	if (active_mod.StreamingEnabled() && active_mod.IsHost()) {
		active_mod.ConfigureStream();
		char ownerName[64];
		active_mod.GetOwnerName(ownerName, sizeof(ownerName));
		// A Reconectar's game says which replay it continues (WE Camp lists it for the next Reconectar).
		n02_stream_set_resume_of(kaillera_retryconnect_active() ? kaillera_retryconnect_session_id() : NULL);
		n02_stream_start_session(infos_copy.appName, GameName, player, numplayers, recording_player_names, ownerName);
		// Same first record for spectators and the online replay.
		n02_stream_push_chat(N02_MEMCARD_MARKER_NICK, memcardMarker);
		n02_stream_push_chat(N02_MEMCARD_MARKER_NICK, multitapMarker);
	}

	VoiceJoinStart(numplayers);

	if (infos_copy.gameCallback)
		return infos_copy.gameCallback(game, player, numplayers);
	return 0;

}

	// Text for the emulator's screen in plain ASCII (Walter, 2026-12-08: "algumas
	// possuem acento e nao sao exibidas"). The Kaillera server's own messages
	// ("Dessincronizacao detectada! Jogador largou um pacote") and the players'
	// chat come in the ANSI code page, which RetroArch's on-screen chat reads as
	// UTF-8 - "Dessincroniza??o"; WE Camp's notices are UTF-8. An accented letter
	// loses its accent; anything else outside ASCII becomes '?'.
	static void N02AsciiFold(const char* in, char* out, int cap) {
		bool ascii = true;
		for (const unsigned char* p = (const unsigned char*)in; *p && ascii; p++)
			ascii = *p < 0x80;
		if (ascii) {
			strncpy(out, in, cap - 1);
			out[cap - 1] = 0;
			return;
		}
		wchar_t w[1024];
		if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, in, -1, w, 1024) == 0
				&& MultiByteToWideChar(1252, 0, in, -1, w, 1024) == 0) {
			out[0] = 0;
			return;
		}
		w[1023] = 0;
		// U+00C0..U+00FF
		static const char latin[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
		int o = 0;
		for (int i = 0; w[i] != 0 && o < cap - 4; i++) {
			wchar_t c = w[i];
			if (c < 0x80) out[o++] = (char)c;
			else if (c >= 0xC0 && c <= 0xFF) out[o++] = latin[c - 0xC0];
			else if (c == 0x2026) { out[o++] = '.'; out[o++] = '.'; out[o++] = '.'; }
			else if (c == 0xBA || c == 0xB0) out[o++] = 'o';
			else if (c == 0xAA) out[o++] = 'a';
			else if (c == 0xA0) out[o++] = ' ';
			else if (c == 0x2018 || c == 0x2019 || c == 0xB4) out[o++] = '\'';
			else if (c == 0x201C || c == 0x201D || c == 0xAB || c == 0xBB) out[o++] = '"';
			else if (c == 0x2013 || c == 0x2014 || c == 0xB7) out[o++] = '-';
			else out[o++] = '?';
		}
		out[o] = 0;
	}

	void WINAPI _chatReceivedCallback(char *nick, char *text){
		if (out != INVALID_HANDLE_VALUE) {
			RecordingBuffer.put_char(8);
			{
				size_t nickLen = strlen(nick) + 1;
				size_t textLen = strlen(text) + 1;
				int nickLenI = (nickLen > (size_t)INT_MAX) ? INT_MAX : (int)nickLen;
				int textLenI = (textLen > (size_t)INT_MAX) ? INT_MAX : (int)textLen;
				RecordingBuffer.put_bytes(nick, nickLenI);
				RecordingBuffer.put_bytes(text, textLenI);
			}
		}
		n02_stream_push_chat(nick, text);
		// The replay and the stream keep the text as it came; the nick too (RetroArch
		// matches the [SYNC] lines' nick to the game's players).
		if (infos_copy.chatReceivedCallback) {
			char shown[1024];
			N02AsciiFold(text, shown, sizeof(shown));
			infos_copy.chatReceivedCallback(nick, shown);
		}
	}
	void WINAPI _clientDroppedCallback(char *nick, int playernb){
		if (out != INVALID_HANDLE_VALUE) {
			RecordingBuffer.put_char(20);
			{
				size_t nickLen = strlen(nick) + 1;
				int nickLenI = (nickLen > (size_t)INT_MAX) ? INT_MAX : (int)nickLen;
				RecordingBuffer.put_bytes(nick, nickLenI);
			}
			RecordingBuffer.put_bytes((char*)&playernb, 4);
		}
		n02_stream_push_drop(nick, playernb);
		if (infos_copy.clientDroppedCallback)
			infos_copy.clientDroppedCallback(nick, playernb);
	}




#endif
#endif

void initialize_mode_cb(HWND hDlg){
#ifdef KAILLERA
	SendMessage(hDlg, CB_ADDSTRING, 0, (WPARAM)"1. P2P");
	SendMessage(hDlg, CB_ADDSTRING, 0, (WPARAM)"2. Server");
	SendMessage(hDlg, CB_ADDSTRING, 0, (WPARAM)"3. Playback");
	SendMessage(hDlg, CB_SETCURSEL, mod_active_no, 0);
	active_mod_index = mod_active_no;
#else
	SendMessage(hDlg, CB_ADDSTRING, 0, (WPARAM)"P2P");
	SendMessage(hDlg, CB_SETCURSEL, 0, 0);
#endif
}

bool activate_mode(int mode){
#ifdef KAILLERA
	if (mode != mod_active_no) {
		mod_active_no = mode;
		active_mod_index = mode;
		mod_rerun = true;

		if (mode == 0)
			active_mod = mod_p2p;
		else if (mode == 1)
			active_mod = mod_kaillera;
		else
			active_mod = mod_playback;

		return true;
	}
#endif
	return false;
}

int get_active_mode_index(){
	return active_mod_index;
}

void loadSettings() {
	// Always start in Server mode - don't remember whatever mode (e.g.
	// Playback, entered via the lobby's "Watch" feature) was active when
	// the client last shut down.
	active_mod_index = 1;
}

///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////
char * gamelist = 0;




int KSSDFAST [16] = {
	0, 0, 1, 1,
		1, 0, 1, 0,
		2, 0, 2, 0,
		3, 3, 3, 3
};

KSSDFA_ KSSDFA;


class GuiThread : public nThread {
public:
	bool running;
	void run(void) {

		running = true;

#ifdef KAILLERA

		/*

		BYTE kst[256];
		GetKeyboardState(kst);

		if (kst[VK_CAPITAL]==0)
			active_mod = mod_p2p;
		else
			active_mod = mod_kaillera;

		*/

		__try {
			mod_rerun = true;
			do {
				mod_rerun = false;
				active_mod.GUI();
			} while (mod_rerun);
		}
		__except (n02ExceptionFilterFunction(GetExceptionInformation())) {
			MessageBox(GetActiveWindow(), "Please reopen kaillera", "GUI thread exception", 0);
		}

#else
		p2p_GUI();
#endif

		KSSDFA.state = 3;
		running = false;
		//*/
	}
	void st(void * parent) {
		KSSDFA.state = create()!=0? 0:3;
	}
} gui_thread;



extern "C" {

	static void McFlushChat(); // M. Card online: chat lines queued by the send threads
	kailleraInfos infos;

	void KAILLERA_DLLEXP kailleraGetVersion(char *version){
		memcpy(version, "0.9", 4);
	}
	int KAILLERA_DLLEXP kailleraInit(){
		k_socket::Initialize();
		loadSettings();

#ifdef KAILLERA

		mod_playback.MPV = player_MPV;
		mod_playback.GUI = player_GUI;
		mod_playback.EndGame = player_EndGame;
		mod_playback.SSDSTEP = player_SSDSTEP;
		mod_playback.ChatSend = player_ChatSend;
		mod_playback.RecordingEnabled = player_RecordingEnabled;
		mod_playback.IsHost = mod_never_host;
		mod_playback.StreamingEnabled = mod_never_stream;
		mod_playback.ConfigureStream = mod_no_stream_config;
		mod_playback.GetOwnerName = mod_no_owner_name;

		mod_kaillera.GUI = kaillera_GUI;
		mod_kaillera.SSDSTEP = kaillera_SelectServerDlgStep;
		mod_kaillera.MPV = kaillera_modify_play_values;
		mod_kaillera.ChatSend = kaillera_game_chat_send;
		mod_kaillera.EndGame = kaillera_end_game;
		mod_kaillera.RecordingEnabled = kaillera_RecordingEnabled;
		mod_kaillera.IsHost = kaillera_IsHost;
		mod_kaillera.StreamingEnabled = kaillera_StreamingEnabled;
		mod_kaillera.ConfigureStream = kaillera_ConfigureStream;
		mod_kaillera.GetOwnerName = kaillera_GetOwnerName;

		mod_p2p.GUI = p2p_GUI;
		mod_p2p.SSDSTEP = p2p_SelectServerDlgStep;
		mod_p2p.MPV = p2p_modify_play_values;
		mod_p2p.ChatSend = p2p_send_chat;
		mod_p2p.EndGame = p2p_EndGame;
		mod_p2p.RecordingEnabled = p2p_RecordingEnabled;
		mod_p2p.IsHost = p2p_IsHost;
		mod_p2p.StreamingEnabled = p2p_StreamingEnabled;
		mod_p2p.ConfigureStream = p2p_ConfigureStream;
		mod_p2p.GetOwnerName = p2p_GetOwnerName;

		activate_mode(active_mod_index);

#ifdef RECORDER


		{
			for(int x = 0 ; x < 256; x++){
				convert[x] = '_';
			}
		}
		{
			for(char x = 'A' ; x <= 'Z'; x++){
				convert[x] = x;
			}
		}
		{
			for(char x = '0' ; x <= '9'; x++){
				convert[x] = x;
			}
		}
		{
			for(char x = 'a' ; x <= 'z'; x++){
				convert[x] = x;
			}
		}
			convert['['] = '[';
			convert[0] = 0;
			convert[']'] = ']';
			convert['.'] = '.';
			convert['\\'] = '\\';
			convert['-'] = '-';



#endif



#endif

		n02_update_check_and_prompt();

		return 0;
	}
	void KAILLERA_DLLEXP kailleraMemcardFinish();

	void KAILLERA_DLLEXP kailleraShutdown(){
		// Placar ao vivo: the match being played (no final yet) is interrupted.
		n02_live_left();
		kaillera_retryconnect_game_ended(false);
		// A saved point still being written: its thread runs this DLL's code,
		// which goes away right after this returns.
		kaillera_resume_wait();
		// Kaillera closed during a match (its window shut, so the game never
		// ended through kailleraEndGame): stop watching the cards and send
		// what they have now, instead of a watcher running on forever.
		kailleraMemcardFinish();
		k_socket::Cleanup();
		if (gamelist != 0)
			free(gamelist);
		gamelist = 0;
#ifdef KAILLERA
#ifdef RECORDER
		close_recording();
		n02_stream_shutdown();
#endif
#endif
	}
			void KAILLERA_DLLEXP kailleraSetInfos(kailleraInfos *infos_){
				infos = *infos_;
				strncpy(APP, (infos.appName != NULL) ? infos.appName : "", 127);
				APP[127] = 0;

				if (gamelist != 0)
					free(gamelist);
			gamelist = 0;

			char * xx = infos.gameList;
			size_t l = 0;
			if (xx != 0) {
				size_t p;
				while ((p=strlen(xx))!= 0){
					l += p + 1;
					xx += p + 1;
				}
				l++;
				gamelist = (char*)malloc(l);
			memcpy(gamelist, infos.gameList, l);
		}
		infos.gameList = gamelist;
		infos_copy = infos;
#ifdef KAILLERA
#ifdef RECORDER
		infos.chatReceivedCallback = _chatReceivedCallback;
		infos.clientDroppedCallback = _clientDroppedCallback;
		infos.gameCallback = _gameCallback;
#endif
#endif
	}
	void KAILLERA_DLLEXP kailleraSelectServerDialog(void* parent){
		// kailleraInit() just installed an update: RetroArch is closing to
		// reopen with it, or Kaillera will open again with the new DLL once
		// this one is unloaded - no Kaillera window this time.
		if (n02_update_restart_pending())
			return;

		KSSDFA.state = 0;
		KSSDFA.input = 0;

		gui_thread.st(parent);

		nThread game_thread;
		game_thread.capture();
		game_thread.sleep(1);

		if (gui_thread.running) {
			do {
				__try {
					while (KSSDFA.state != 3) {
						int prev_state = KSSDFA.state;
						KSSDFA.state = KSSDFAST[((KSSDFA.state) << 2) | KSSDFA.input];
						KSSDFA.input = 0;
#ifdef RECORDER
						if (prev_state == 2 && KSSDFA.state != 2) {
							close_recording();
						}
#endif
						if (KSSDFA.state == 2) {
							MSG message;
							while (PeekMessage(&message, 0, 0, 0, PM_REMOVE)) {
								TranslateMessage(&message);
								DispatchMessage(&message);
							}
						}
						else if (KSSDFA.state == 1) {
							//kprintf("call gamecallback");
							KSSDFA.state = 2;
							if (infos.gameCallback)
								infos.gameCallback(GAME, playerno, numplayers);
						}
						else if (KSSDFA.state == 0) {
#ifdef RECORDER
							close_recording();
#endif
							MSG message;
							while (PeekMessage(&message, 0, 0, 0, PM_REMOVE)) {
								TranslateMessage(&message);
								DispatchMessage(&message);
							}
							McFlushChat();
#ifndef KAILLERA
							if (p2p_SelectServerDlgStep()) {
#else
							if (active_mod.SSDSTEP()) {
#endif
								continue;
							}
						}

						// Use MsgWaitForMultipleObjects instead of sleep to avoid
						// sluggish window dragging while still yielding CPU
						MsgWaitForMultipleObjects(0, NULL, FALSE, 1, QS_ALLINPUT);
					}
				}
				__except (n02ExceptionFilterFunction(GetExceptionInformation())) {
					KSSDFA.state = 0;
				}
			} while (KSSDFA.state != 3);
		}
	}

	int  KAILLERA_DLLEXP kailleraModifyPlayValues(void *values, int size){
		//kaillera_core_debug("x");
		if (KSSDFA.state==2) {
			McFlushChat();
			// Only on this PC's screen - not in the chat, replay or stream.
			// Only for a Winning Eleven (kailleraGameEngine()): a few seconds
			// in or as soon as RetroArch knows it, the "play to the end" after.
			if (g_game_notice_frame >= 0) {
				LONG frame = ++g_game_notice_frame;
				if (!g_game_is_we) {
					if (frame >= N02_ENGINE_WAIT_FRAMES)
						g_game_notice_frame = -1; // not a Winning Eleven: no notice
				} else if (g_account_notice_shown == 0) {
					if (frame >= N02_ACCOUNT_NOTICE_FRAME) {
						g_account_notice_shown = frame;
						for (int i = 0; i < g_account_notice_lines && infos_copy.chatReceivedCallback; i++) {
							char shown[256]; // the nicks in it may have accents
							N02AsciiFold(g_account_notice[i], shown, sizeof(shown));
							infos_copy.chatReceivedCallback((char*)"WE Camp", shown);
						}
					}
				} else if (frame - g_account_notice_shown >= N02_FINISH_NOTICE_FRAME - N02_ACCOUNT_NOTICE_FRAME) {
					g_game_notice_frame = -1;
					if (g_account_notice_all && infos_copy.chatReceivedCallback)
						infos_copy.chatReceivedCallback((char*)"WE Camp", (char*)N02_FINISH_NOTICE);
				}
			}
			// WE Camp's notices (its answer to a state - n02_live.h): what the
			// match counts for, and the end that left the tie tied (what to play now).
			char notice[N02_LIVE_NOTICE_LINES][N02_LIVE_NOTICE_LEN];
			bool noticeFinal = false;
			int noticeLines = n02_live_take_notice(notice, &noticeFinal);
			// A Reconectar: what the match counts for showed at its own start,
			// and here it lands right after the countdown - only the end's.
			if (g_game_reconnect && !noticeFinal)
				noticeLines = 0;
			for (int i = 0; i < noticeLines && infos_copy.chatReceivedCallback; i++) {
				char shown[N02_LIVE_NOTICE_LEN * 3]; // UTF-8 from WE Camp ("A prorrogacao e os penaltis...")
				N02AsciiFold(notice[i], shown, sizeof(shown));
				infos_copy.chatReceivedCallback((char*)"WE Camp", shown);
			}
#ifdef KAILLERA

#ifdef RECORDER

			short siz = active_mod.MPV(values, size);

			if (out != INVALID_HANDLE_VALUE) {
				RecordingBuffer.put_char(0x12);
				RecordingBuffer.put_short(siz);
				RecordingBuffer.put_bytes((char*)values, siz);
				RecordingBuffer.write();
			}
			n02_stream_push_frame(values, siz);
			kaillera_resume_track(values, siz); // the same record, for Reconectar's saved points
			return siz;

#else
			return active_mod.MPV(values, size);
#endif

#else
			return p2p_modify_play_values(values, size);
#endif
		} else return -1;
	}
	void KAILLERA_DLLEXP kailleraChatSend(char *text){
#ifdef KAILLERA
		active_mod.ChatSend(text);
#else
		p2p_ui_chat_send(text);
#endif
	}
	void KAILLERA_DLLEXP kailleraEndGame(){
		// Placar ao vivo: the game ended (Leave, Drop...) - a match still being
		// played (no final yet) is interrupted on WE Camp right away.
		n02_live_left();
		// Reconectar: the resumed match is over - or, if the host never
		// released the controls, the attempt is cancelled on WE Camp.
		kaillera_retryconnect_game_ended(true);
		kaillera_resume_game_end();
#ifdef KAILLERA
#ifdef RECORDER
		close_recording();
#endif
		// "Acompanhar ao vivo!" never switches active_mod (see
		// kaillera_modify_play_values()) - active_mod.EndGame() would run
		// mod_kaillera's own EndGame (sends GAMRDROP for a "game" the server
		// was never told about) instead of the watch-mode cleanup that
		// actually applies here.
		if (player_is_watching())
			player_EndGame();
		else
			active_mod.EndGame();
#else
		p2p_EndGame();
#endif

	}

	/* Custom extension, not part of the standard Kaillera client API - frontends
	   should GetProcAddress() this optionally (a real/older kailleraclient.dll
	   won't export it) and treat a missing symbol as "not in playback mode".
	   Lets the frontend tell Playback mode (static .krec file, "Replays Online",
	   or Watch Live) apart from P2P/Server: unlike those two, Playback has no
	   live peer to stay in lockstep with, so it's safe to allow fast-forward/
	   frame-advance hotkeys the frontend would otherwise disable while any
	   Kaillera session is active. Returns 1 in Playback mode, 0 otherwise -
	   also 1 during a retry-connect group replay (kcore/kaillera_retryconnect.h)
	   and while "Acompanhar ao vivo!" is spectating without leaving the room
	   (player_is_watching(), player.cpp) - both stay on active_mod ==
	   mod_kaillera (get_active_mode_index() == 1) now, but have exactly the
	   same "no live peer to stay in lockstep with" property Playback mode
	   does, so fast-forward needs to stay allowed for them too. */
	int KAILLERA_DLLEXP kailleraIsPlaybackMode(){
		return get_active_mode_index() == 2 || kaillera_retryconnect_active() || player_is_watching();
	}

	/* "Sem M. Card" for the game starting now (see CurrentGameNoMemcard())
	   - optional export, same GetProcAddress()-if-present convention as
	   kailleraIsPlaybackMode above; the frontend reads it from its game
	   callback. 1 = start with no memory card in either slot, 0 = each
	   player keeps their own cards. */
	int KAILLERA_DLLEXP kailleraGetNoMemoryCard(){
		return CurrentGameNoMemcard();
	}

	/* "MultiTap" for the game starting now (see CurrentGameMultiTap()) - same
	   optional-export convention; the frontend reads it from its game
	   callback. 1 = a PSX Multitap may be plugged in when the game has 3+
	   players (the frontend picks the port(s) from the player count), 0 =
	   never. */
	int KAILLERA_DLLEXP kailleraGetMultiTap(){
		return CurrentGameMultiTap();
	}

	/* ------------------------------------------------------------------
	   "M. Card online" - optional exports, same GetProcAddress()-if-present
	   convention. The frontend (retroarch-k3-ffw's kaillera_sync.c):
	    1. reads kailleraGetMemcardMode() from its game callback;
	    2. for an online game, right before loading the core, hashes the
	       content ("CRC32:SIZE") and calls kailleraMemcardPrepare(), which
	       writes the match's two cards into `dir` (pcsx-card1.mcd = the 1P's
	       choice, pcsx-card2.mcd = the 2P's - CurrentGameMcSlots()) - from WE
	       Camp for a live room, or the exact versions named by the replay's
	       marker for playback/Watch Live/retry-connect;
	    3. after the core is unloaded, calls kailleraMemcardFinish(): in a
	       live room the cards that changed since the last send go back (on
	       a worker thread) - by the sender right away, by the others only
	       if the sender didn't (see McFinishThread); the first send becomes
	       the cards' new version. With a server that takes a list of bases
	       each save also goes out during the match (McWatchThread).
	   "Live room" = a Server-mode room or a P2P connection; the notices go to
	   that mode's chat (McLog).
	   A slot on "M. Card da ISO" goes the same way with the game's own card of
	   that slot, shared by everyone who plays it in that mode (e.g. a
	   championship's Master League, one match at a time) - slot 2's stays
	   empty with a server from before it existed. Only the player who picked
	   it needs a WE Camp login; the others fetch and send it with the DLL's
	   shared key. A card is sent back only when the match changed it. A replay
	   of it carries the same marker.
	   ------------------------------------------------------------------ */

	static void McLog(const char* fmt, ...) {
		char msg[1024];
		va_list args;
		va_start(args, fmt);
		vsnprintf_s(msg, sizeof(msg), _TRUNCATE, fmt, args);
		va_end(args);
		if (get_active_mode_index() == 0)
			outpf((char*)"%s", msg);
		else
			kaillera_ui_gdebug((char*)"%s", msg);
	}

	// The room's game name and where the room is - what the "M. Card da ISO"
	// lock tells another room that finds it taken (and looks the game up by
	// before its Start: the content id only exists once RetroArch opened it).
	static void McRoomInfo(char* game, int gameCap, char* server, int serverCap) {
		strncpy(game, GAME, gameCap - 1);
		game[gameCap - 1] = 0;
		if (get_active_mode_index() == 0) {
			strncpy(server, "P2P", serverCap - 1);
			server[serverCap - 1] = 0;
		} else {
			kaillera_GetServerName(server, serverCap);
		}
	}

	// One live match's online cards, from kailleraMemcardPrepare() until the
	// last one went to WE Camp - on the heap, because that last send (a
	// guest's comes 15 s after the match) can still be going when the next
	// match starts.
	//
	// The core writes a card file as the game saves (pcsx_rearmed's SaveMcd,
	// 128 bytes at a time), so each save can go out during the match: when
	// the server takes a list of bases (multi_base), McWatchThread checks the
	// cards every second and, once a changed card stayed the same for a few
	// seconds (the game finished writing), the PC that sends that slot first
	// (the slot's own player, who picked its card) sends it. The others only
	// note it as a version they saw, so their send at the end still goes in
	// if that player dropped after a save.
	//
	// "M. Card da ISO" is one match at a time per game: the checkout takes the
	// game's cards for this match (wg-camp's lock, keyed by the players list -
	// the same on every PC of the match), every PC renews it each
	// N02_MC_LOCK_RENEW_MS and lets it go at the end (McFinishThread). A PC
	// that closed without that leaves it to lapse on the server by itself.
	#define N02_MC_KNOWN_MAX 16        // card versions a send can name as its base
	#define N02_MC_WATCH_MS 1000       // how often the cards are checked during the match
	#define N02_MC_SAVE_SETTLE_MS 3000 // a save is over once its card stayed this long unchanged
	#define N02_MC_LOCK_RENEW_MS 60000 // the lock lapses after 5 min without a renewal

	struct McSession {
		bool iso[2];               // "M. Card da ISO": the game's card of that slot (else the slot player's own)
		bool sender[2];            // sends that slot first: the slot's own player
		bool track[2];             // this PC watches and sends that slot: it has a card this PC may send
		                           // (with a login, or the DLL's key for M. Card da ISO)
		bool midMatch;             // WE Camp takes a list of bases - saves go out during the match
		bool isoLock;              // this match holds the game's "M. Card da ISO" cards (renew, release)
		char roomGame[128];
		char server[128];
		char dir[MAX_PATH];
		char contentId[32];
		char players[8 * 32 + 8];
		char nick[32];
		int slots;
		bool hasCard[2];           // false: empty slot - nothing to send
		char owner[2][32];
		// The card versions this PC saw, oldest first: [0] the one the match
		// began with, then each finished save. A send names them all as its
		// base (see api_commit in wg-camp's memcards.py).
		char known[2][N02_MC_KNOWN_MAX][65];
		int knownCount[2];
		bool saved[2];                    // this PC got a save of it into WE Camp during the match
		char onServer[2][N02_MCD_SIZE];   // what WE Camp has, as far as this PC knows
		char final[2][N02_MCD_SIZE];      // the cards as the match ended
		bool finalOk[2];
		HANDLE stop;                      // signalled when the match ends
		HANDLE watcher;                   // McWatchThread (midMatch or isoLock)
	};
	static McSession* g_mcs; // the current match's - set by the thread that runs the game, taken by kailleraMemcardFinish()
	// The slots the match starts with no card inserted (bit 0 = slot 1, bit 1
	// = slot 2) - kailleraMemcardEmptySlots(), for the frontend.
	static int g_mc_empty_slots;

	static bool McWriteCard(const char* dir, int slot, const char* data) {
		char path[MAX_PATH];
		_snprintf(path, sizeof(path), "%s\\pcsx-card%d.mcd", dir, slot + 1);
		path[sizeof(path) - 1] = 0;
		HANDLE f = CreateFile(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
		if (f == INVALID_HANDLE_VALUE)
			return false;
		DWORD written = 0;
		BOOL ok = WriteFile(f, data, N02_MCD_SIZE, &written, NULL);
		CloseHandle(f);
		return ok && written == N02_MCD_SIZE;
	}

	static bool McReadCard(const char* dir, int slot, char* data) {
		char path[MAX_PATH];
		_snprintf(path, sizeof(path), "%s\\pcsx-card%d.mcd", dir, slot + 1);
		path[sizeof(path) - 1] = 0;
		HANDLE f = CreateFile(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
		if (f == INVALID_HANDLE_VALUE)
			return false;
		DWORD got = 0;
		BOOL ok = ReadFile(f, data, N02_MCD_SIZE, &got, NULL);
		CloseHandle(f);
		return ok && got == N02_MCD_SIZE;
	}

	// The marker every replay/stream of this match carries (krec_reader.h).
	static void McWriteMarker(const char* sha1, const char* sha2) {
		char marker[200];
		_snprintf(marker, sizeof(marker), "%s%s %s", N02_MCONLINE_MARKER_PREFIX,
			sha1 && sha1[0] ? sha1 : N02_MCONLINE_MARKER_NOCARD, sha2 && sha2[0] ? sha2 : N02_MCONLINE_MARKER_NOCARD);
		marker[sizeof(marker) - 1] = 0;
#ifdef RECORDER
		if (out != INVALID_HANDLE_VALUE) {
			RecordingBuffer.put_char(8);
			RecordingBuffer.put_bytes((char*)N02_MEMCARD_MARKER_NICK, (int)strlen(N02_MEMCARD_MARKER_NICK) + 1);
			RecordingBuffer.put_bytes(marker, (int)strlen(marker) + 1);
			RecordingBuffer.write();
		}
#endif
		if (active_mod.StreamingEnabled() && active_mod.IsHost())
			n02_stream_push_chat(N02_MEMCARD_MARKER_NICK, marker);
	}

	// Playback / Watch Live / retry-connect: the versions the match began with.
	static int McPrepareFromMarker(const char* dir, char sha[2][65]) {
		static char buf[N02_MCD_SIZE + 1];
		for (int s = 0; s < 2; s++) {
			if (strcmp(sha[s], N02_MCONLINE_MARKER_NOCARD) == 0) {
				g_mc_empty_slots |= 1 << s; // played with no card inserted
				continue;
			}
			if (strlen(sha[s]) != 64)
				continue; // "-": an older match's empty slot - the core creates a blank card, as it did then
			if (!n02_wecamp_get_card(sha[s], buf, true) || !McWriteCard(dir, s, buf))
				return -1;
		}
		return 1;
	}

	static void McKnownAdd(McSession* m, int s, const char* sha) {
		for (int i = 0; i < m->knownCount[s]; i++)
			if (strcmp(m->known[s][i], sha) == 0)
				return;
		if (m->knownCount[s] == N02_MC_KNOWN_MAX) {
			// Keep the version the match began with, drop the oldest save after it.
			memmove(m->known[s][1], m->known[s][2], (N02_MC_KNOWN_MAX - 2) * sizeof(m->known[s][0]));
			m->knownCount[s]--;
		}
		strcpy(m->known[s][m->knownCount[s]++], sha);
	}

	static void McCardName(const McSession* m, int s, char* buf, int cap) {
		if (m->iso[s])
			_snprintf(buf, cap, "M. Card da ISO (slot %d)", s + 1);
		else
			_snprintf(buf, cap, "Memory Card de %s", m->owner[s]);
		buf[cap - 1] = 0;
	}

	// Room chat lines from the send threads. The chat goes out on the thread
	// that already talks to the network - the emulator's during the game
	// (kailleraModifyPlayValues), the main loop's outside it (McFlushChat) -
	// as the Kaillera/P2P message queues aren't safe from any other thread.
	static SRWLOCK g_mcChatLock = SRWLOCK_INIT;
	static char g_mcChat[4][128];
	static volatile LONG g_mcChatCount;

	static void McQueueChat(const char* text) {
		AcquireSRWLockExclusive(&g_mcChatLock);
		if (g_mcChatCount < 4) {
			strncpy(g_mcChat[g_mcChatCount], text, sizeof(g_mcChat[0]) - 1);
			g_mcChat[g_mcChatCount][sizeof(g_mcChat[0]) - 1] = 0;
			g_mcChatCount++;
		}
		ReleaseSRWLockExclusive(&g_mcChatLock);
	}

	static void McFlushChat() {
		if (g_mcChatCount == 0)
			return;
		char lines[4][128];
		int n;
		AcquireSRWLockExclusive(&g_mcChatLock);
		n = g_mcChatCount;
		memcpy(lines, g_mcChat, sizeof(lines));
		g_mcChatCount = 0;
		ReleaseSRWLockExclusive(&g_mcChatLock);
		for (int i = 0; i < n; i++)
			kailleraChatSend(lines[i]);
	}

	// Sends card s and says how it went - true when WE Camp has `data`.
	static bool McSend(McSession* m, int s, const char* data) {
		char card[64];
		McCardName(m, s, card, sizeof(card));
		char bases[N02_MC_KNOWN_MAX * 65 + 1] = "";
		for (int i = 0; i < m->knownCount[s]; i++) {
			if (i)
				strcat(bases, ",");
			strcat(bases, m->known[s][i]);
		}
		char status[64];
		int version = 0;
		n02_wecamp_commit(m->contentId, m->owner[s], bases, m->players, m->iso[s], s + 1, m->nick,
			data, status, sizeof(status), &version);
		if (strcmp(status, "committed") == 0) {
			McLog("* %s salvo no WE Camp (versao %d).", card, version);
			char line[64];
			_snprintf(line, sizeof(line), "Memory Card Online Slot %d foi salvo.", s + 1);
			line[sizeof(line) - 1] = 0;
			McQueueChat(line);
			return true;
		}
		if (strcmp(status, "already") == 0)
			return true; // the host (or another player) already saved this exact card
		if (strcmp(status, "unchanged") == 0)
			return true;
		if (strcmp(status, "conflict") == 0)
			McLog(m->iso[s]
				? "* %s NAO foi salvo: ele mudou no WE Camp durante a partida "
				  "(outra partida com o mesmo cartao, envio pelo site ou cartao diferente do salvo por outro jogador)."
				: "* %s NAO foi salvo: ele mudou no WE Camp durante a partida "
				  "(envio pelo site ou cartao diferente do salvo por outro jogador).", card);
		else
			McLog("* %s NAO foi salvo (%s).", card, status);
		return false;
	}

	static DWORD WINAPI McWatchThread(LPVOID param) {
		McSession* m = (McSession*)param;
		char* now = (char*)malloc(5 * N02_MCD_SIZE);
		if (now == NULL)
			return 0;
		char* pending[2] = { now + N02_MCD_SIZE, now + 2 * N02_MCD_SIZE };   // last read
		char* settled[2] = { now + 3 * N02_MCD_SIZE, now + 4 * N02_MCD_SIZE }; // last finished save
		DWORD changedAt[2] = { 0, 0 };
		for (int s = 0; s < 2; s++) {
			memcpy(pending[s], m->onServer[s], N02_MCD_SIZE);
			memcpy(settled[s], m->onServer[s], N02_MCD_SIZE);
		}
		DWORD renewedAt = GetTickCount();
		bool lockLost = false;
		while (WaitForSingleObject(m->stop, N02_MC_WATCH_MS) == WAIT_TIMEOUT) {
			if (m->isoLock && !lockLost && GetTickCount() - renewedAt >= N02_MC_LOCK_RENEW_MS) {
				renewedAt = GetTickCount();
				char msg[300];
				if (n02_wecamp_iso_lock("renew", m->contentId, m->players, m->roomGame, m->server, msg, sizeof(msg)) == 0) {
					// Lapsed (WE Camp out of reach for 5 min) and another match took it.
					lockLost = true;
					McLog("* M. Card da ISO: esta partida perdeu a vez - %s Os saves daqui em diante podem ser recusados.", msg);
				}
			}
			for (int s = 0; s < m->slots && m->midMatch; s++) {
				if (!m->track[s] || !McReadCard(m->dir, s, now))
					continue;
				if (memcmp(now, pending[s], N02_MCD_SIZE) != 0) {
					memcpy(pending[s], now, N02_MCD_SIZE); // the game is (still) writing it
					changedAt[s] = GetTickCount();
					continue;
				}
				if (memcmp(pending[s], settled[s], N02_MCD_SIZE) == 0
					|| GetTickCount() - changedAt[s] < N02_MC_SAVE_SETTLE_MS)
					continue;
				// A finished save.
				memcpy(settled[s], pending[s], N02_MCD_SIZE);
				char sha[65];
				if (!n02_wecamp_sha256(settled[s], N02_MCD_SIZE, sha))
					continue;
				if (m->sender[s] && McSend(m, s, settled[s])) {
					memcpy(m->onServer[s], settled[s], N02_MCD_SIZE);
					m->saved[s] = true;
				}
				McKnownAdd(m, s, sha);
			}
		}
		free(now);
		return 0;
	}

	static int McPrepareLive(const char* contentId, const char* gameFile, const char* dir) {
		static char buf[N02_MCD_SIZE + 1];
		char err[300];
		// Each slot is what its player picked (CurrentGameMcSlots()): their own
		// card ("M. Card Online"), the game's card of that slot ("M. Card da
		// ISO") or none - a choice only counted there for a confirmed account.
		// A PC without a login asks with the DLL's key, so every PC loads the
		// same slots.
		int choice[2];
		CurrentGameMcSlots(choice);
		bool loggedIn = n02_wecamp_logged_in();

		char nick[32];
		active_mod.GetOwnerName(nick, sizeof(nick));
		if (loggedIn && _stricmp(nick, n02_wecamp_username()) != 0) {
			McLog("* Memory Card online: seu nick (%s) e diferente da sua conta WE Camp (%s).", nick, n02_wecamp_username());
			return -1;
		}

		// 1P, 2P, ... - the room list is in the server's join order (P2P: the
		// host, then the peer). Checked against our own player number, so a
		// list in a different order can never hand anybody the wrong card
		// silently.
		char names[8][32];
		int count = get_active_mode_index() == 0 ? p2p_GetGamePlayers(names, 8) : kaillera_GetGamePlayers(names, 8);
		if (numplayers < count)
			count = numplayers;
		if (playerno < 1 || playerno > count || _stricmp(names[playerno - 1], nick) != 0) {
			McLog("* Memory Card online: nao consegui confirmar a ordem dos jogadores.");
			return -1;
		}
		McSession* m = new McSession();
		for (int i = 0; i < count; i++) {
			if (i) strcat(m->players, ",");
			strcat(m->players, names[i]);
		}

		// One checkout per kind of card: "M. Card Online" for the players who
		// picked it (WE Camp hands the others' slots back empty), "M. Card da
		// ISO" for the game's cards.
		char online[2 * 32 + 2] = "";
		bool anyIso = false;
		for (int s = 0; s < 2; s++) {
			if (choice[s] == N02_MEMCARD_CHOICE_ONLINE && s < count) {
				if (online[0]) strcat(online, ",");
				strcat(online, names[s]);
			} else if (choice[s] == N02_MEMCARD_CHOICE_ISO) {
				anyIso = true;
			}
		}
		n02_wecamp_checkout_result co[2]; // [0] M. Card Online, [1] M. Card da ISO
		memset(co, 0, sizeof(co));
		if (online[0] && !n02_wecamp_checkout(contentId, gameFile, m->players, false, online, &co[0], err, sizeof(err))) {
			McLog("* Memory Card online indisponivel: %s", err);
			delete m;
			return -1;
		}
		McRoomInfo(m->roomGame, sizeof(m->roomGame), m->server, sizeof(m->server));
		if (anyIso && !n02_wecamp_checkout(contentId, gameFile, m->players, true, NULL, &co[1], err, sizeof(err),
				m->roomGame, m->server)) {
			if (co[1].busy) // two rooms pressed Start at the same time - the other one got it
				McLog("* M. Card da ISO indisponivel: %s So uma partida por vez usa o M. Card da ISO de um jogo.", err);
			else
				McLog("* M. Card da ISO indisponivel: %s", err);
			delete m;
			return -1;
		}
		m->isoLock = anyIso && co[1].locked;
		if (loggedIn && !n02_wecamp_logged_in()) {
			// The site refused our login (the checkout went again with the
			// DLL's key): from here on, a PC without one.
			loggedIn = false;
			McLog("* A sua conexao com a conta WE Camp caiu: entre de novo pelo botao \"Conta WE Camp\" da tela inicial do Kaillera.");
		}
		bool multiBase = true;
		char sha[2][65] = { "", "" };
		int version[2] = { 0, 0 };
		for (int s = 0; s < 2; s++) {
			if (choice[s] == N02_MEMCARD_CHOICE_NONE)
				continue;
			bool iso = choice[s] == N02_MEMCARD_CHOICE_ISO;
			const n02_wecamp_checkout_result* c = &co[iso ? 1 : 0];
			if (s >= c->slots || c->sha256[s][0] == 0)
				continue; // no card there (a server from before the ISO's slot 2): the core makes a blank one, nothing is saved
			if (!n02_wecamp_get_card(c->sha256[s], buf, !loggedIn) || !McWriteCard(dir, s, buf)) {
				if (iso)
					McLog("* M. Card da ISO: falha ao baixar o cartao do slot %d.", s + 1);
				else
					McLog("* Memory Card online: falha ao baixar o cartao de %s.", c->player[s]);
				if (m->isoLock) // this match plays without a card: the next one needn't wait for the lock to lapse
					n02_wecamp_iso_lock("release", contentId, m->players, NULL, NULL, NULL, 0);
				delete m;
				return -1;
			}
			multiBase = multiBase && c->multiBase;
			m->hasCard[s] = true;
			m->iso[s] = iso;
			memcpy(m->onServer[s], buf, N02_MCD_SIZE);
			McKnownAdd(m, s, c->sha256[s]);
			strncpy(m->owner[s], c->player[s], sizeof(m->owner[s]) - 1);
			strcpy(sha[s], c->sha256[s]);
			version[s] = c->version[s];
			// The slot's own player sends it first (a solo game's 1P its ISO
			// slot 2 too); sending an online card back takes a login, the
			// game's card goes with the DLL's key too.
			m->sender[s] = _stricmp(names[s < count ? s : 0], nick) == 0;
			m->track[s] = loggedIn || iso;
		}
		m->slots = 2;
		m->midMatch = multiBase;
		for (int s = 0; s < 2; s++)
			if (!m->hasCard[s])
				g_mc_empty_slots |= 1 << s; // "Sem M. Card" (or no card there): no card inserted, not a blank one
		strncpy(m->dir, dir, sizeof(m->dir) - 1);
		strncpy(m->contentId, contentId, sizeof(m->contentId) - 1);
		strncpy(m->nick, nick, sizeof(m->nick) - 1);

		McWriteMarker(sha[0], sha[1]);
		{
			char line[400] = "* Memory Card:";
			for (int s = 0; s < 2; s++) {
				size_t len = strlen(line);
				if (m->hasCard[s] && m->iso[s])
					_snprintf(line + len, sizeof(line) - len, "%s slot %d = cartao %d do jogo (M. Card da ISO, versao %d)",
						s ? "," : "", s + 1, s + 1, version[s]);
				else if (m->hasCard[s])
					_snprintf(line + len, sizeof(line) - len, "%s slot %d = cartao de %s (versao %d)", s ? "," : "", s + 1,
						m->owner[s], version[s]);
				else
					_snprintf(line + len, sizeof(line) - len, "%s slot %d = sem memory card", s ? "," : "", s + 1);
				line[sizeof(line) - 1] = 0;
			}
			McLog("%s.", line);
		}
		if (!loggedIn && online[0])
			McLog("* Voce nao esta logado no WE Camp: o dono de cada M. Card Online salva o seu.");

		// Without a card this PC may send, it has nothing more to do.
		if (!m->track[0] && !m->track[1]) {
			if (m->isoLock)
				n02_wecamp_iso_lock("release", m->contentId, m->players, NULL, NULL, NULL, 0);
			delete m;
			return 1;
		}
		McLog(m->midMatch ? "* Cada save no jogo vai para o WE Camp assim que o jogo termina de gravar."
			: "* Os saves vao para o WE Camp no fim da partida.");
		m->stop = CreateEvent(NULL, TRUE, FALSE, NULL);
		if ((m->midMatch || m->isoLock) && m->stop)
			m->watcher = n02_create_thread(McWatchThread, m);
		g_mcs = m;
		return 1;
	}

	int KAILLERA_DLLEXP kailleraGetMemcardMode(){
		return CurrentGameMemcardMode();
	}

	/* The room's ISO check (common/n02_isocheck.h): RetroArch TIERES hands
	   over, right after kailleraSetInfos(), how to get a game's "CRC32:SIZE".
	   Other emulators and older RetroArch never call this - no check then. */
	void KAILLERA_DLLEXP kailleraSetContentIdCallback(n02_content_id_fn callback){
		n02_content_id_cb = callback;
	}

	/* Placar ao vivo: 1 when the frontend should read the match from the
	   game's RAM and hand it to kailleraLiveMatch() - a match being played
	   (P2P or Servidor, not a replay or Watch Live) with this player logged
	   into the WE Camp account (button "Conta WE Camp"). WE Camp only shows a
	   match whose players all sent it logged in. */
	int KAILLERA_DLLEXP kailleraLiveEnabled(){
		int mode = get_active_mode_index();
		return (mode == 0 || mode == 1) && !player_is_watching() && n02_wecamp_logged_in() ? 1 : 0;
	}

	/* RetroArch TIERES: the game running is a Winning Eleven engine ("WE2002",
	   "WE4", "WE3", "JWE2001", "WE2000" - patches of them too), once per game
	   as soon as its RAM shows it, logged in or not. Only then the WE Camp
	   accounts notice is shown (PrepareAccountNotice()); without it, never. */
	void KAILLERA_DLLEXP kailleraGameEngine(const char* engine){
		if (engine == NULL || !engine[0])
			return;
		if (InterlockedExchange(&g_game_is_we, 1))
			return;
		ShowAccountNoticeChat();
	}

	/* Placar ao vivo (common/n02_live.h): the match state the frontend read
	   from the game's RAM (JSON) - goes to WE Camp with the game's players,
	   our nick and the room, from a worker thread, with the account's token
	   (nothing without login). */
	void KAILLERA_DLLEXP kailleraLiveMatch(const char* stateJson){
		if (stateJson == NULL || !kailleraLiveEnabled())
			return;
		int mode = get_active_mode_index();
		char names[8][32];
		int count = mode == 0 ? p2p_GetGamePlayers(names, 8) : kaillera_GetGamePlayers(names, 8);
		if (numplayers < count)
			count = numplayers;
		if (count < 1)
			return;
		char players[8 * 33] = "";
		for (int i = 0; i < count; i++) {
			if (i) strcat(players, ",");
			strncat(players, names[i], 31);
		}
		char nick[32], room[256], server[256];
		active_mod.GetOwnerName(nick, sizeof(nick));
		McRoomInfo(room, sizeof(room), server, sizeof(server));
		// The match's last state is tried like a final and never replaced:
		// its end, "quit" - a player left it from the game's pause menu
		// (EXIT MATCH; the fork says whose pad opened it) - or "cancel", a
		// card that waited too long for its kickoff (WE Camp discards it).
		n02_live_submit(stateJson, players, nick, room,
			strstr(stateJson, "\"final\":1") != NULL || strstr(stateJson, "\"quit\":") != NULL
			|| strstr(stateJson, "\"cancel\":1") != NULL);
	}

	/* After kailleraMemcardPrepare() returned 1: the slots the match starts
	   with no memory card inserted (bit 0 = slot 1, bit 1 = slot 2) - the
	   frontend runs them on "none" instead of a blank card. */
	int KAILLERA_DLLEXP kailleraMemcardEmptySlots(){
		return g_mc_empty_slots;
	}

	void KAILLERA_DLLEXP kailleraMemcardFinish();

	int KAILLERA_DLLEXP kailleraMemcardPrepare(const char* contentId, const char* gameFile, const char* dir){
		if (g_mcs)
			kailleraMemcardFinish(); // the last match's never ended - send what it has
		g_mc_empty_slots = 0;
		if (contentId == NULL || dir == NULL || CurrentGameMemcardMode() != N02_MEMCARD_ONLINE)
			return 0;

		char sha[2][65];
		if (kaillera_retryconnect_active()) {
			kaillera_retryconnect_mconline(sha);
			int prepared = McPrepareFromMarker(dir, sha);
			// The resumed match's own replay says the same, or its next
			// Reconectar went with each PC's own card - not the same on both
			// ("risco de DESYNC - diferente: memory card", TUTORIAL x TIERES,
			// 2026-12-03).
			if (prepared > 0)
				McWriteMarker(sha[0], sha[1]);
			return prepared;
		}
		if (get_active_mode_index() == 2 || player_is_watching()) {
			player_get_mconline(sha);
			return McPrepareFromMarker(dir, sha);
		}
		if (get_active_mode_index() == 1 || get_active_mode_index() == 0)
			return McPrepareLive(contentId, gameFile ? gameFile : "", dir);
		return 0;
	}

	// Every PC ends the match with the same cards, so one send is enough: a
	// slot's sender sends it right away, everybody else only after a while -
	// by then the sender's is normally in and theirs is an "already"; if the
	// sender dropped, theirs is the one that saves the card.
	#define N02_MC_GUEST_COMMIT_DELAY_MS 15000

	static DWORD WINAPI McFinishThread(LPVOID param) {
		McSession* m = (McSession*)param;
		if (m->watcher) {
			WaitForSingleObject(m->watcher, INFINITE); // a save it may still be sending
			CloseHandle(m->watcher);
		}
		// First the slots this PC sends first, then - after the wait - the others.
		for (int pass = 0; pass < 2; pass++) {
			bool waited = false;
			for (int s = 0; s < m->slots; s++) {
				if (!m->track[s] || m->sender[s] != (pass == 0))
					continue; // empty slot, or one this PC can't send - nothing to save
				if (pass == 1 && !waited) {
					Sleep(N02_MC_GUEST_COMMIT_DELAY_MS);
					waited = true;
				}
				char card[64];
				McCardName(m, s, card, sizeof(card));
				if (!m->finalOk[s]) {
					McLog("* %s: nao encontrei o cartao para salvar.", card);
					continue;
				}
				// Nothing new since the match began, or since this PC's last send.
				if (memcmp(m->final[s], m->onServer[s], N02_MCD_SIZE) == 0) {
					if (m->sender[s] && !m->saved[s])
						McLog("* %s sem alteracoes.", card);
					continue;
				}
				McSend(m, s, m->final[s]);
			}
		}
		// The game's cards are free for the next match (the first PC of this
		// one to get here lets them go; the others' release finds nothing).
		if (m->isoLock)
			n02_wecamp_iso_lock("release", m->contentId, m->players, NULL, NULL, NULL, 0);
		if (m->stop)
			CloseHandle(m->stop);
		delete m;
		return 0;
	}

	void KAILLERA_DLLEXP kailleraMemcardFinish(){
		// The game's thread and kailleraShutdown() (RetroArch's Kaillera
		// thread) may both get here for the same match - only one takes it.
		McSession* m = (McSession*)InterlockedExchangePointer((PVOID volatile*)&g_mcs, NULL);
		if (m == NULL)
			return;
		// The cards as the match ended - read now, the next match reuses the folder.
		for (int s = 0; s < m->slots; s++)
			if (m->track[s])
				m->finalOk[s] = McReadCard(m->dir, s, m->final[s]);
		if (m->stop)
			SetEvent(m->stop);
		HANDLE t = n02_create_thread(McFinishThread, m);
		if (t) {
			CloseHandle(t);
			return;
		}
		// No thread for the sends: stop watching and drop the cards' end.
		if (m->watcher) {
			WaitForSingleObject(m->watcher, INFINITE);
			CloseHandle(m->watcher);
		}
		if (m->stop)
			CloseHandle(m->stop);
		delete m;
	}

	/* retry-connect (kcore/kaillera_retryconnect.h) - optional exports, same
	   GetProcAddress()-if-present convention as kailleraIsPlaybackMode above.
	   A frontend (retroarch-k3-ffw) uses these to let the room's host drive a
	   group replay with RetroArch's own native Pause/Enter keys instead of a
	   custom UI, and to relay that to every other player. */

	/* True only for the room's host while a retry-connect session is active -
	   the frontend must check this before letting local Pause/Enter do
	   anything during a Kaillera session (a peer's local presses must not
	   affect anyone). */
	int KAILLERA_DLLEXP kailleraRetryConnectCanControl(){
		return kaillera_retryconnect_can_control() ? 1 : 0;
	}

	/* Call when the local user (already confirmed to be the host via
	   kailleraRetryConnectCanControl() above) presses native Pause/Resume, or
	   Enter to go live. action is one of RC_ACTION_PAUSE/RESUME/GO_LIVE
	   (kcore/k_instruction.h); frame_index is the frontend's own authoritative
	   frame counter at that moment - relayed to every other player unchanged. */
	void KAILLERA_DLLEXP kailleraRetryConnectNotifyLocalControl(int action, int frame_index){
		kaillera_retryconnect_notify_local_control(action, frame_index);
	}

	/* Call once per frontend tick, including while natively paused (this is
	   the only channel retry-connect has to reach a paused client -
	   kailleraModifyPlayValues() itself stops being called while paused, so
	   its own drain never runs then; this export drains the connection on
	   its own for exactly that reason). Returns 1 and fills
	   *outAction/*outFrameIndex exactly once per remote action received; 0
	   when there's nothing new. */
	int KAILLERA_DLLEXP kailleraRetryConnectPoll(int* outAction, int* outFrameIndex){
		// Whether this game's end already got its RESUME (see below).
		static bool end_resume_sent = false;
		kaillera_retryconnect_pump();
		if (kaillera_retryconnect_poll(outAction, outFrameIndex))
			return 1;
		if (KSSDFA.state == 2) {
			end_resume_sent = false;
			return 0;
		}
		// The game is over (Drop, Leave, the room closed): RetroArch only
		// notices in its next kailleraModifyPlayValues(), which it doesn't
		// call while paused - so a Reconectar player paused waiting for the
		// host stayed paused for good, the room already gone (2026-11-30).
		// RESUME brings it back to a frame, whose kailleraModifyPlayValues()
		// returns -1 and ends the game the usual way. RetroArch polls this
		// during a game only; running, the RESUME changes nothing.
		// ONCE per game: RetroArch drains this in a loop until it returns 0
		// (while (poll) dispatch) - answering every call froze it on the
		// spot, on both PCs (v3 test, 2026-11-30).
		if (end_resume_sent)
			return 0;
		end_resume_sent = true;
		if (outAction) *outAction = RC_ACTION_RESUME;
		if (outFrameIndex) *outFrameIndex = 0;
		return 1;
	}

	/* True for every client (host or peer) while a retry-connect session is
	   active - unlike kailleraRetryConnectCanControl() above, does not imply
	   "is host". Lets the frontend tell a retry-connect peer apart from
	   someone using n02's ordinary standalone Playback/Watch mode
	   (kailleraIsPlaybackMode() is true in both cases, but only the former
	   has a host to defer to) - needed so a peer's own fast-forward hotkey
	   can be suppressed during a group replay while solo playback keeps
	   fast-forwarding freely. */
	int KAILLERA_DLLEXP kailleraRetryConnectActive(){
		return kaillera_retryconnect_active() ? 1 : 0;
	}

	/* Host-only fast-forward handoff (kcore/kaillera_retryconnect.h). `data`/
	   `size` is a full core savestate the frontend just took the instant it
	   stopped fast-forwarding - uploaded to the community server and relayed
	   to every other player as RC_ACTION_STATE_READY so they can jump
	   straight there instead of trying to reach the same frame by
	   fast-forwarding themselves (not reliable across different
	   machines/cores). No-op if not host. */
	void KAILLERA_DLLEXP kailleraRetryConnectUploadState(const void* data, int size){
		kaillera_retryconnect_upload_state(data, size);
	}

	/* Downloads the state kailleraRetryConnectUploadState() above just
	   uploaded into outBuffer (capacity bufferCap - the frontend must size
	   this from its own core_serialize_size(), matching the host's since
	   everyone runs the same core/content). Returns the byte count written,
	   ready to hand to core_unserialize(), or -1 on any failure. */
	int KAILLERA_DLLEXP kailleraRetryConnectDownloadState(void* outBuffer, int bufferCap, int* outFrameIndex){
		return kaillera_retryconnect_download_state(outBuffer, bufferCap, outFrameIndex);
	}

	/* A Reconectar that opens at the match's saved point goes live by itself
	   (kcore/kaillera_retryconnect.h). A player's PC calls StateLoaded once
	   it loaded the state kailleraRetryConnectDownloadState() gave it (that
	   frame); the host, paused on that state, starts the go-live countdown
	   once AllLoaded(frame) is 1. */
	void KAILLERA_DLLEXP kailleraRetryConnectStateLoaded(int frame_index){
		kaillera_retryconnect_state_loaded(frame_index);
	}
	int KAILLERA_DLLEXP kailleraRetryConnectAllLoaded(int frame_index){
		return kaillera_retryconnect_all_loaded(frame_index) ? 1 : 0;
	}

	/* Host-only local rewind support (toolbar "Rebobinar" button) - see
	   kcore/kaillera_retryconnect.h's own doc comments for the exact 3-step
	   flow these are meant to be used in (restore a local checkpoint, seek,
	   then re-use kailleraRetryConnectUploadState() above to broadcast it). */
	int KAILLERA_DLLEXP kailleraRetryConnectGetFrameIndex(){
		return kaillera_retryconnect_get_frame_index();
	}
	int KAILLERA_DLLEXP kailleraRetryConnectGetTotalFrames(){
		return kaillera_retryconnect_get_total_frames();
	}

	/* Reconectar's saved points (kcore/kaillera_retryconnect.h). Mark: the
	   input frames of this game so far - taken right after RetroArch
	   serializes a restore point. Save: that point, once every PC confirmed
	   it (state, then the picture + trailer; returns 1 if written). */
	int KAILLERA_DLLEXP kailleraResumePointMark(){
		return kaillera_resume_mark();
	}
	int KAILLERA_DLLEXP kailleraResumePointSave(int frame, const void* state, int stateSize, const void* image, int imageSize){
		return kaillera_resume_save(frame, state, stateSize, image, imageSize) ? 1 : 0;
	}
	/* Three points per match (2026-12-08): slot 0 the newest, 1-2 older ones;
	   clock: retroarch-k3's rc_point_clock_t (the match's clock and score then,
	   clockSize bytes - fewer than ResumeClock are zero-filled). */
	int KAILLERA_DLLEXP kailleraResumePointSave2(int frame, const void* state, int stateSize, const void* image, int imageSize,
			const void* clock, int clockSize, int slot){
		ResumeClock c;
		memset(&c, 0, sizeof(c));
		if (clock != NULL && clockSize > 0)
			memcpy(&c, clock, clockSize < (int)sizeof(c) ? clockSize : (int)sizeof(c));
		return kaillera_resume_save_slot(frame, state, stateSize, image, imageSize, &c, slot) ? 1 : 0;
	}
	/* The Reconectar's pick was "por timeline": the replay opens paused (at the
	   chosen point or its start), no going live by itself - the host steers
	   and presses Enter. */
	int KAILLERA_DLLEXP kailleraRetryConnectTimeline(){
		return kaillera_retryconnect_timeline() ? 1 : 0;
	}
	/* A player's PC (not the host) in a Reconectar replay: where the host's
	   replay is while it plays (RC_ACTION_HOST_AT), and how old that news is
	   in ms - or -1 (the host paused / sent its state, or it isn't playing).
	   RetroArch plays along and fast-forwards to keep up. */
	int KAILLERA_DLLEXP kailleraRetryConnectHostAt(int* ageMs){
		return kaillera_retryconnect_host_at(ageMs);
	}
	/* Host, early in a Reconectar replay: the saved point matching the chosen
	   replay, into buf (state + picture), and its frame - or -1 (also when
	   its state isn't stateSize bytes, this core's). Once. */
	int KAILLERA_DLLEXP kailleraRetryConnectTakeResumePoint(void* buf, int cap, int stateSize, int* outFrame){
		return kaillera_retryconnect_take_resume_point(buf, cap, stateSize, outFrame);
	}
	void KAILLERA_DLLEXP kailleraRetryConnectSeekLocal(int frame_index){
		kaillera_retryconnect_seek_local(frame_index);
	}

	/* Checkpoint-based rewind (solo "Reproducao de Replay", not retry-connect
	   or Watch Live) - see player.h. -1 outside static local-file playback. */
	int KAILLERA_DLLEXP kailleraPlaybackGetFrameIndex(){
		return player_get_frame_index();
	}
	void KAILLERA_DLLEXP kailleraPlaybackSeekToFrame(int frame){
		player_seek_to_frame(frame);
	}
	int KAILLERA_DLLEXP kailleraPlaybackGetTotalFrames(){
		return player_get_total_frames();
	}
	/* Same action as the Player dialog's own "Stop" button
	   (player.cpp, BTN_STOP) - calls player_EndGame() directly. */
	void KAILLERA_DLLEXP kailleraPlaybackStop(){
		player_EndGame();
	}

	/* "Ir direto para o Ao Vivo!" (Watch Live toolbar) - spectator-side.
	   Marks/checks a pending request and downloads the state the host
	   uploads in response - see common/n02_watch.h's own doc comments for
	   the exact flow these three are meant to be called in. */
	int KAILLERA_DLLEXP kailleraWatchRequestState(){
		// The "Ir ao vivo!" lock is enforced here, before anything is asked
		// of the host - see player_watch_golive_locked(). An older frontend
		// that doesn't check kailleraWatchGoLiveLocked() just gets "couldn't
		// request" instead of a state it would load and then be refused.
		if (player_watch_golive_locked())
			return 0;
		return n02_watch_request_state() ? 1 : 0;
	}
	/* Nonzero while "Ir ao vivo!" is locked (right after a jump, until the
	   spectator pauses or rewinds) - lets the frontend grey the button out
	   and explain why, instead of calling kailleraWatchRequestState(). */
	int KAILLERA_DLLEXP kailleraWatchGoLiveLocked(){
		return player_watch_golive_locked() ? 1 : 0;
	}
	int KAILLERA_DLLEXP kailleraWatchStateReady(){
		return n02_watch_state_ready() ? 1 : 0;
	}
	int KAILLERA_DLLEXP kailleraWatchDownloadState(void* outBuffer, int bufferCap, int* outFrameIndex, int* outByteOffset){
		return n02_watch_download_state(outBuffer, bufferCap, outFrameIndex, outByteOffset);
	}
	/* Call right after core_unserialize()ing the state kailleraWatchDownloadState()
	   above just returned, passing the same outFrameIndex/outByteOffset it
	   gave back - see player_watch_jump_to_live()'s own comment (player.cpp)
	   for why this needs to be a distinct call from the rewind-style seek
	   kailleraPlaybackSeekToFrame() above does. Never refused: the state is
	   already loaded, so skipping the jump would leave it reading whatever
	   input this spectator had reached - a guaranteed desync. */
	void KAILLERA_DLLEXP kailleraWatchJumpToLive(int frameIndex, int byteOffset){
		player_watch_jump_to_live(frameIndex, byteOffset);
	}

	/* "Ir direto para o Ao Vivo!" - host-side. See common/n02_stream.h's own
	   doc comments; call kailleraStreamCheckStateRequested() every frame
	   while hosting with streaming enabled (never blocks - the network poll
	   runs on a background thread - so this is cheap to call
	   unconditionally) and, when it returns nonzero, take a retro_serialize()
	   and hand it to kailleraStreamUploadState() right away, before that
	   frame's kailleraModifyPlayValues() (the upload itself also happens in
	   the background). */
	int KAILLERA_DLLEXP kailleraStreamCheckStateRequested(){
		return n02_stream_check_state_requested() ? 1 : 0;
	}
	void KAILLERA_DLLEXP kailleraStreamUploadState(int frameIndex, const void* data, int size){
		n02_stream_upload_state(frameIndex, data, size);
	}

	/* WE Camp broadcaster. Host side: the savestate of a WE Camp card's start
	   (card = its frame: the match's settings screen, a Repeat or the kickoff),
	   taken exactly where kailleraStreamUploadState()'s are - uploaded in the
	   background, only from the PC sending the Stream ao vivo. Broadcaster
	   side: that card's savestate from the session being watched (-1 while
	   the server doesn't have it), applied like kailleraWatchDownloadState()'s
	   (core_unserialize(), then kailleraWatchJumpToLive()). */
	void KAILLERA_DLLEXP kailleraStreamUploadCheckpoint(int card, int frameIndex, const void* data, int size){
		n02_stream_upload_checkpoint(card, frameIndex, data, size);
	}
	int KAILLERA_DLLEXP kailleraWatchDownloadCheckpoint(int card, void* outBuffer, int bufferCap, int* outFrameIndex, int* outByteOffset){
		return n02_watch_download_checkpoint(card, outBuffer, bufferCap, outFrameIndex, outByteOffset);
	}
};


BOOL APIENTRY DllMain (HINSTANCE hInst,
	DWORD reason,
	LPVOID){
	if(reason==DLL_PROCESS_ATTACH)
		hx = hInst;
	return TRUE;
}


extern "C" {
	__declspec(dllexport) int z00_With = 0;
	__declspec(dllexport) int z01_stupidity = 0;
	__declspec(dllexport) int z02_even = 0;
	__declspec(dllexport) int z03_the = 0;
	__declspec(dllexport) int z04_gods = 0;
	__declspec(dllexport) int z05_contend = 0;
	__declspec(dllexport) int z06_in = 0;
	__declspec(dllexport) int z07_vain = 0;
}
