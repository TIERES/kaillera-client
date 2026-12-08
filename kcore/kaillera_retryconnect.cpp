#include <windows.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "kaillera_retryconnect.h"
#include "kaillera_core.h"
#include "k_instruction.h"
#include "../common/n02_replays.h"
#include "../common/n02_pack.h"
#include "../common/n02_live.h"
#include "../common/krec_reader.h"
#include "../kaillera_ui.h"

// Not declared in any shared header - kaillera_core.cpp forward-declares it
// locally the same way (see its own "int p2p_GetTime();").
int p2p_GetTime();

static bool g_active = false;
static char g_session_id[64];
// Who chose the replay (on a peer; empty on the host) - see
// kaillera_retryconnect_host_dropped().
static char g_host_nick[32];
static krec_reader g_reader;
static int g_total_frames = -1; // cached once at open - see kaillera_retryconnect_get_total_frames()

// Last input frame actually served to the emulator - safety net for
// kaillera_retryconnect_modify_play_values() if the local recording runs dry
// before the host goes live (the host is expected to always pause/go live
// before that happens; this only guards the edge case where it doesn't).
static char g_last_frame[256];
static int g_last_frame_len = 0;

// One-shot mailbox for kaillera_retryconnect_poll() - the most recent
// not-yet-delivered remote RETRYCON_CONTROL. action==0 means empty.
static int g_pending_action = 0;
static int g_pending_frame = 0;

// The host's replay position while it plays (RC_ACTION_HOST_AT) - see
// kaillera_retryconnect_host_at(). -1: none since its last pause/state.
static volatile LONG g_host_at = -1;
static volatile DWORD g_host_at_tick = 0;

// Host: the newest state each other player's PC said it loaded
// (RC_ACTION_STATE_LOADED), by nick - see kaillera_retryconnect_all_loaded().
#define RC_LOADED_MAX 8
struct RcLoaded {
	char nick[32];
	int frame;
};
static RcLoaded g_loaded[RC_LOADED_MAX];
static int g_loaded_count = 0;
static int g_numplayers = 0; // this game's, from kaillera_retryconnect_game_start()

static void LoadedRecord(const char* nick, int frame) {
	if (nick == NULL)
		nick = "";
	for (int i = 0; i < g_loaded_count; i++) {
		if (strcmp(g_loaded[i].nick, nick) == 0) {
			g_loaded[i].frame = frame;
			return;
		}
	}
	if (g_loaded_count == RC_LOADED_MAX)
		return;
	strncpy(g_loaded[g_loaded_count].nick, nick, sizeof(g_loaded[0].nick) - 1);
	g_loaded[g_loaded_count].nick[sizeof(g_loaded[0].nick) - 1] = 0;
	g_loaded[g_loaded_count].frame = frame;
	g_loaded_count++;
}

// Deferred "CONTINUANDO PARTIDA: ..." announcement (see
// kaillera_retryconnect_host_select() below) - delayed rather than sent
// immediately so it doesn't get buried under the room-join/game-start
// chatter (GAMEBEGN's own "[CORE] ..." announcement, stream-toggle notices,
// etc.) that fires around the same moment. A real GAMECHAT broadcast (see
// kaillera_retryconnect_check_pending_announce()) - the server relays it
// back to the host too, so this is the one and only line everyone in the
// room ends up seeing about the replay just picked (the technical
// "baixado em ..."/"delay is ..."/"all players ready" lines that used to
// also show up around this same moment are local-only debug noise, kept out
// of the room chat - see kaillera_core.cpp's kaillera_retryconnect_active()
// guards around those). 0 means none pending.
static char g_pending_announce[200];
static int g_pending_announce_deadline = 0;

// "DD-MM-YYYY HH:MM" (N02ReplayEntry::when, already formatted server-side)
// -> "DD/MM/YYYY HH:MM" for the user-facing announcement below.
static void FormatReplayWhen(const char* when, char* out, size_t cap) {
	size_t n = strlen(when);
	if (n >= cap) n = cap - 1;
	for (size_t i = 0; i < n; i++)
		out[i] = (when[i] == '-') ? '/' : when[i];
	out[n] = 0;
}

///////////////////////////////////////////////////////////////////////////////
// Resume points ("ponto salvo"). During a live game RetroArch's desync
// detector serializes the core every ~10 s on every PC and checks that all
// of them got the same state. When the game ends (the player leaves) the
// newest confirmed one is saved here - every PC saves its own, nothing is
// written during the match - so a Reconectar of that match can open the
// replay right there instead of the host fast-forwarding the whole match
// (Walter, 2026-11-30). A host whose PC has none gets another player's
// (SupplyResumePoint()).
//
// A point is tied to the replay by the input itself, not by a session id
// (the PC that didn't stream doesn't know it): the frame count and a running
// hash of every input record up to the point. The replay WE Camp keeps is
// the Stream ao vivo, whose input records are exactly what
// kailleraModifyPlayValues() returned, one per call from the game's start
// (kailleraclient.cpp) - so the same count and hash over the downloaded
// .krec say that this point is this replay at this exact frame. Anything
// else (another match, a stream with a hole) just doesn't match, and the
// Reconectar works as before.
///////////////////////////////////////////////////////////////////////////////

#define RESUME_DIR   "records\\reconectar"
// Restore points marked: RetroArch takes one every 10 s and keeps the
// older ones it may save up to ~2.5 min (3 points about a minute apart).
#define RESUME_MARKS 64
#define RESUME_KEEP  10    // newest games kept (up to RESUME_SLOTS files each, ~1.5 MB packed)
#define RESUME_RECORD_MAX 509 // n02_stream_push_frame()'s length cap

// "KRP1": the header, then state + picture raw (~5 MB). "KRP2" (2026-12-03):
// the same header, then state + picture packed (common/n02_pack.h, ~25-30%)
// - and in a Reconectar that blob goes to WE Camp as it is. "KRP3"
// (2026-12-08): the same header, then ResumeHeaderExt (the match's clock and
// the slot), then the data as in KRP2 (raw if packing failed). An older DLL
// doesn't know the newer ones and skips the file, as with another game's point.
#pragma pack(push, 1)
struct ResumeHeader {
	char magic[4];           // "KRP1", "KRP2" or "KRP3"
	int frame;               // input records consumed when it was taken
	unsigned long long hash; // ResumeHash() of those records
	int state_size;          // core_serialize() bytes...
	int image_size;          // ...then the picture + trailer (retroarch-k3's rc_state_image_t), maybe 0
	char game[128];
	long long saved_at;      // time()
};
struct ResumeHeaderExt {
	ResumeClock clock;
	int slot;                // 0 the newest point, 1-2 older ones
	char reserved[16];
};
#pragma pack(pop)

// The input count and hash at each restore point RetroArch marked
// (kaillera_resume_mark()) - the one saved can be from well before the game
// ended (a desync stops the points).
struct ResumeMark {
	int frame;
	unsigned long long hash;
};
static ResumeMark g_marks[RESUME_MARKS];
static int g_marks_next = 0;
static int g_track_frames = -1; // -1: no game being tracked
static unsigned long long g_track_hash;
static char g_track_game[128];
static char g_track_base[48]; // the game's files: <base>.krp, <base>-2.krp, <base>-3.krp

// The point to open the replay at: the one chosen, if this PC has it (or,
// with an older chooser, the newest one found for the replay).
static char g_resume_path[MAX_PATH];
static int g_resume_frame = -1;
static bool g_resume_taken = false;

// This PC's saved points for the replay just opened (FindResumePoints()),
// newest first. Under g_points_lock: the dialog reads them.
struct LocalPoint {
	char path[MAX_PATH];
	int frame;
	ResumeClock clock;
};
static SRWLOCK g_points_lock = SRWLOCK_INIT;
static LocalPoint g_local_pts[RC_POINTS_MAX];
static int g_local_count = 0;

// The choice of the point (kaillera_retryconnect.h) - also under
// g_points_lock: the network thread writes it, the dialog reads it.
#define RC_CHOICE_NONE    0 // an older chooser, or no Reconectar
#define RC_CHOICE_WAITING 1 // the replay is open, its chooser hasn't picked
#define RC_CHOICE_MADE    2
static int g_choice_state = RC_CHOICE_NONE;
static int g_choice_serial = 0; // one per pick - a dialog only acts on its own
static char g_chooser[32];
static bool g_timeline = false; // the pick: "Reconectar por timeline"
// The other PCs' points (RETRYCON_POINTS), by nick.
#define RC_REMOTE_MAX 8
struct RemoteList {
	char nick[32];
	int count;
	int frame[RC_POINTS_MAX];
	ResumeClock clock[RC_POINTS_MAX];
};
static RemoteList g_remote[RC_REMOTE_MAX];
static int g_remote_count = 0;

static unsigned long long ResumeHash(unsigned long long h, const void* values, int len) {
	const unsigned char* p = (const unsigned char*)values;
	unsigned short l = (unsigned short)len;
	h = (h ^ (l & 0xFF)) * 0x100000001B3ULL;
	h = (h ^ (l >> 8)) * 0x100000001B3ULL;
	for (int i = 0; i < len; i++)
		h = (h ^ p[i]) * 0x100000001B3ULL;
	return h;
}

// qsort()'s comparator is __cdecl - this project defaults to __stdcall (/Gz),
// so strcmp itself can't be passed in the x86 build.
static int __cdecl ResumeNameCompare(const void* a, const void* b) {
	return strcmp((const char*)a, (const char*)b);
}

// A file's game: its name without ".krp" and a slot's "-2"/"-3" (the base is
// "YYYYMMDD-HHMMSS", whose '-' is never next to last).
static void ResumeGameKey(const char* name, char* key, size_t cap) {
	strncpy(key, name, cap - 1);
	key[cap - 1] = 0;
	size_t n = strlen(key);
	if (n > 4 && _stricmp(key + n - 4, ".krp") == 0)
		key[n -= 4] = 0;
	if (n > 2 && key[n - 2] == '-' && key[n - 1] >= '2' && key[n - 1] <= '9')
		key[n - 2] = 0;
}

// Keeps the newest RESUME_KEEP games' files (their names are the games' start times).
static void ResumePrune() {
	static char names[256][64];
	static char keys[256][64];
	int count = 0;
	WIN32_FIND_DATAA fd;
	HANDLE h = FindFirstFileA(RESUME_DIR "\\*.krp", &fd);
	if (h == INVALID_HANDLE_VALUE)
		return;
	do {
		if (count < 256 && strlen(fd.cFileName) < sizeof(names[0])) {
			strcpy(names[count], fd.cFileName);
			count++;
		}
	} while (FindNextFileA(h, &fd));
	FindClose(h);
	int games = 0;
	for (int i = 0; i < count; i++) {
		char key[64];
		ResumeGameKey(names[i], key, sizeof(key));
		bool seen = false;
		for (int k = 0; k < games && !seen; k++)
			seen = strcmp(keys[k], key) == 0;
		if (!seen)
			strcpy(keys[games++], key);
	}
	qsort(keys, games, sizeof(keys[0]), ResumeNameCompare);
	for (int i = 0; i < count; i++) {
		char key[64];
		ResumeGameKey(names[i], key, sizeof(key));
		bool keep = false;
		for (int k = games - RESUME_KEEP; k < games && !keep; k++)
			keep = k >= 0 && strcmp(keys[k], key) == 0;
		if (keep)
			continue;
		char path[MAX_PATH];
		_snprintf(path, sizeof(path), RESUME_DIR "\\%s", names[i]);
		path[sizeof(path) - 1] = 0;
		DeleteFileA(path);
	}
}

void kaillera_resume_game_start(const char* game) {
	for (int i = 0; i < RESUME_MARKS; i++)
		g_marks[i].frame = -1;
	g_marks_next = 0;
	g_track_frames = 0;
	g_track_hash = 0xCBF29CE484222325ULL;
	strncpy(g_track_game, game ? game : "", sizeof(g_track_game) - 1);
	g_track_game[sizeof(g_track_game) - 1] = 0;
	time_t t = time(0);
	tm* lt = localtime(&t);
	if (lt == NULL || strftime(g_track_base, sizeof(g_track_base), "%Y%m%d-%H%M%S", lt) == 0)
		_snprintf(g_track_base, sizeof(g_track_base), "%lld", (long long)t);
	g_track_base[sizeof(g_track_base) - 1] = 0;
}

void kaillera_resume_game_end() {
	g_track_frames = -1;
}

void kaillera_resume_track(const void* values, int len) {
	if (g_track_frames < 0)
		return;
	if (len < 0) len = 0;
	if (len > RESUME_RECORD_MAX) len = RESUME_RECORD_MAX;
	g_track_hash = ResumeHash(g_track_hash, values, len);
	g_track_frames++;
}

int kaillera_resume_mark() {
	if (g_track_frames < 0)
		return -1;
	ResumeMark* m = &g_marks[g_marks_next++ % RESUME_MARKS];
	m->frame = g_track_frames;
	m->hash = g_track_hash;
	return g_track_frames;
}

// A Reconectar's own match, reconnected again: its replay is the host's
// stream, which starts with the few replay frames the host ran before the
// saved point loaded - and each other PC ran its own number of them (~40
// against 3), so the very same state got another count and hash (2464 x 2403
// frames, 2026-12-03) and only the host's saved point matched that replay.
// Right before its GO_LIVE the host sends its count and hash
// (RETRYCON_TRACK); the others take them at the GO_LIVE, and the live records
// after it are the same on every PC.
static bool g_track_adopt = false;
static int g_track_adopt_frames = 0;
static unsigned long long g_track_adopt_hash = 0;

static void ResumeTrackAdopt() {
	if (!g_track_adopt)
		return;
	g_track_adopt = false;
	if (g_track_frames < 0)
		return;
	g_track_frames = g_track_adopt_frames;
	g_track_hash = g_track_adopt_hash;
	for (int i = 0; i < RESUME_MARKS; i++)
		g_marks[i].frame = -1; // one taken before this counted the other way
}

// The files are written by a thread of its own: ~5 MB written on the game's
// thread every ~10 s made the game stutter (Batocera, 2026-11-30). The
// game's thread only copies the points; the thread writes them in order
// (the game's end hands over up to RESUME_SLOTS at once).
struct ResumeSaveJob {
	ResumeSaveJob* next;
	char path[MAX_PATH];
	char tmp[MAX_PATH];
	char base[48];
	ResumeHeader hd;
	ResumeHeaderExt ext;
	char* data; // state, then picture
	int size;
};
static SRWLOCK g_save_lock = SRWLOCK_INIT;
static ResumeSaveJob* g_save_head = NULL;
static ResumeSaveJob* g_save_tail = NULL;
static bool g_save_running = false; // a thread is draining the queue
static HANDLE g_save_thread = NULL;
// kailleraShutdown() already waited: the DLL is about to be unloaded, so a
// later save (Kaillera closed mid-game - RetroArch ends the game right after)
// is written right away instead of on a thread that would outlive it.
static bool g_save_inline = false;

static void ResumeWriteJob(ResumeSaveJob* job) {
	// Packed here, off the game's thread (~0.5-1 s); raw if that fails.
	int packedSize = 0;
	char* packed = (char*)n02_pack(job->data, job->size, N02_PACK_LEVEL_DISK, &packedSize);
	if (packed != NULL) {
		free(job->data);
		job->data = packed;
		job->size = packedSize;
	}
	memcpy(job->hd.magic, "KRP3", 4);
	CreateDirectoryA("records", 0);
	CreateDirectoryA(RESUME_DIR, 0);
	HANDLE f = CreateFileA(job->tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (f != INVALID_HANDLE_VALUE) {
		DWORD w1 = 0, w2 = 0, w3 = 0;
		bool ok = WriteFile(f, &job->hd, sizeof(job->hd), &w1, NULL) && w1 == sizeof(job->hd)
			&& WriteFile(f, &job->ext, sizeof(job->ext), &w2, NULL) && w2 == sizeof(job->ext)
			&& WriteFile(f, job->data, (DWORD)job->size, &w3, NULL) && w3 == (DWORD)job->size;
		CloseHandle(f);
		if (ok && MoveFileExA(job->tmp, job->path, MOVEFILE_REPLACE_EXISTING)) {
			// A new game's first point: the right moment to drop the oldest games.
			static char s_pruned_for[48];
			if (strcmp(s_pruned_for, job->base) != 0) {
				strcpy(s_pruned_for, job->base);
				ResumePrune();
			}
		} else {
			DeleteFileA(job->tmp);
		}
	}
	free(job->data);
	free(job);
}

static ResumeSaveJob* ResumeQueuePop() {
	AcquireSRWLockExclusive(&g_save_lock);
	ResumeSaveJob* job = g_save_head;
	if (job != NULL) {
		g_save_head = job->next;
		if (g_save_head == NULL)
			g_save_tail = NULL;
	} else {
		g_save_running = false; // the next job starts another thread
	}
	ReleaseSRWLockExclusive(&g_save_lock);
	return job;
}

static DWORD WINAPI ResumeSaveThread(LPVOID) {
	ResumeSaveJob* job;
	// Behind the game (the next one may already be starting) and the UI.
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
	while ((job = ResumeQueuePop()) != NULL)
		ResumeWriteJob(job);
	return 0;
}

static void ResumeQueuePush(ResumeSaveJob* job) {
	if (g_save_inline) {
		ResumeWriteJob(job);
		return;
	}
	job->next = NULL;
	AcquireSRWLockExclusive(&g_save_lock);
	if (g_save_tail != NULL)
		g_save_tail->next = job;
	else
		g_save_head = job;
	g_save_tail = job;
	bool start = !g_save_running;
	g_save_running = true;
	ReleaseSRWLockExclusive(&g_save_lock);
	if (!start)
		return;
	if (g_save_thread != NULL)
		CloseHandle(g_save_thread); // the last one has nothing left to do
	g_save_thread = CreateThread(NULL, 0, ResumeSaveThread, NULL, 0, NULL);
	if (g_save_thread == NULL) {
		ResumeSaveJob* j;
		while ((j = ResumeQueuePop()) != NULL)
			ResumeWriteJob(j);
	}
}

void kaillera_resume_wait() {
	if (g_save_thread != NULL) {
		WaitForSingleObject(g_save_thread, 30000);
		CloseHandle(g_save_thread);
		g_save_thread = NULL;
	}
	g_save_inline = true;
}

bool kaillera_resume_save(int frame, const void* state, int state_size, const void* image, int image_size) {
	return kaillera_resume_save_slot(frame, state, state_size, image, image_size, NULL, 0);
}

bool kaillera_resume_save_slot(int frame, const void* state, int state_size, const void* image, int image_size,
		const ResumeClock* clock, int slot) {
	if (g_track_frames < 0 || frame <= 0 || state == NULL || state_size <= 0 || image_size < 0
			|| slot < 0 || slot >= RESUME_SLOTS)
		return false;
	const ResumeMark* e = NULL;
	for (int i = 0; i < RESUME_MARKS; i++) {
		if (g_marks[i].frame == frame) {
			e = &g_marks[i];
			break;
		}
	}
	if (e == NULL)
		return false; // not a marked point (or marked too long ago)
	if (!image)
		image_size = 0;

	ResumeSaveJob* job = (ResumeSaveJob*)calloc(1, sizeof(ResumeSaveJob));
	if (job == NULL)
		return false;
	job->size = state_size + image_size;
	job->data = (char*)malloc(job->size);
	if (job->data == NULL) {
		free(job);
		return false;
	}
	memcpy(job->data, state, state_size);
	if (image_size > 0)
		memcpy(job->data + state_size, image, image_size);

	memcpy(job->hd.magic, "KRP3", 4);
	job->hd.frame = frame;
	job->hd.hash = e->hash;
	job->hd.state_size = state_size;
	job->hd.image_size = image_size;
	memcpy(job->hd.game, g_track_game, sizeof(job->hd.game));
	job->hd.saved_at = (long long)time(0);
	if (clock != NULL)
		job->ext.clock = *clock;
	job->ext.slot = slot;
	strcpy(job->base, g_track_base);
	if (slot == 0)
		_snprintf(job->path, sizeof(job->path), RESUME_DIR "\\%s.krp", g_track_base);
	else
		_snprintf(job->path, sizeof(job->path), RESUME_DIR "\\%s-%d.krp", g_track_base, slot + 1);
	job->path[sizeof(job->path) - 1] = 0;
	_snprintf(job->tmp, sizeof(job->tmp), "%s.tmp", job->path);
	job->tmp[sizeof(job->tmp) - 1] = 0;

	ResumeQueuePush(job);
	return true;
}

// A saved point's header (and, in a KRP3 file, its clock and slot - zeros
// otherwise). false if it isn't one.
static bool ReadResumeHeader(const char* path, ResumeHeader* hd, ResumeHeaderExt* ext) {
	memset(ext, 0, sizeof(*ext));
	HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (f == INVALID_HANDLE_VALUE)
		return false;
	DWORD got = 0, got_ext = 0;
	bool ok = ReadFile(f, hd, sizeof(*hd), &got, NULL) && got == sizeof(*hd);
	if (ok && memcmp(hd->magic, "KRP3", 4) == 0)
		ok = ReadFile(f, ext, sizeof(*ext), &got_ext, NULL) && got_ext == sizeof(*ext);
	else if (ok)
		ok = memcmp(hd->magic, "KRP1", 4) == 0 || memcmp(hd->magic, "KRP2", 4) == 0;
	CloseHandle(f);
	hd->game[sizeof(hd->game) - 1] = 0;
	return ok;
}

// Right after the replay was opened (every PC): the saved points whose frame
// count and input hash match this replay - g_local_pts, newest first. The
// newest one is also g_resume_* (where an older chooser's Reconectar opens).
static void FindResumePoints() {
	struct Candidate {
		char path[MAX_PATH];
		int frame;
		unsigned long long hash;
		ResumeClock clock;
		bool matched;
	};
	static Candidate cands[64];
	int count = 0, max_frame = 0;

	g_resume_frame = -1;
	g_resume_path[0] = 0;
	g_resume_taken = false;
	AcquireSRWLockExclusive(&g_points_lock);
	g_local_count = 0;
	ReleaseSRWLockExclusive(&g_points_lock);
	if (g_total_frames <= 0)
		return;

	WIN32_FIND_DATAA fd;
	HANDLE h = FindFirstFileA(RESUME_DIR "\\*.krp", &fd);
	if (h == INVALID_HANDLE_VALUE)
		return;
	do {
		if (count >= 64)
			break;
		char path[MAX_PATH];
		_snprintf(path, sizeof(path), RESUME_DIR "\\%s", fd.cFileName);
		path[sizeof(path) - 1] = 0;
		ResumeHeader hd;
		ResumeHeaderExt ext;
		if (!ReadResumeHeader(path, &hd, &ext)
				|| hd.frame <= 0 || hd.frame >= g_total_frames || hd.state_size <= 0
				|| strcmp(hd.game, g_reader.gameName) != 0)
			continue;
		strcpy(cands[count].path, path);
		cands[count].frame = hd.frame;
		cands[count].hash = hd.hash;
		cands[count].clock = ext.clock;
		cands[count].matched = false;
		if (hd.frame > max_frame)
			max_frame = hd.frame;
		count++;
	} while (FindNextFileA(h, &fd));
	FindClose(h);
	if (count == 0)
		return;

	// One pass over the replay's input, the same hash as kaillera_resume_track().
	krec_reader scan;
	if (!scan.open_from_memory(g_reader.buffer, (DWORD)(g_reader.end - g_reader.buffer)))
		return;
	unsigned long long hash = 0xCBF29CE484222325ULL;
	char values[RESUME_RECORD_MAX];
	while (scan.frame_index() < max_frame) {
		int len = 0;
		int rt = scan.next_record(values, sizeof(values), &len);
		if (rt == KREC_EOF)
			break;
		if (rt != KREC_INPUT)
			continue;
		hash = ResumeHash(hash, values, len > RESUME_RECORD_MAX ? RESUME_RECORD_MAX : len);
		for (int i = 0; i < count; i++)
			if (cands[i].frame == scan.frame_index() && cands[i].hash == hash)
				cands[i].matched = true;
	}
	scan.close(); // not owning - g_reader's buffer stays

	// Newest first, one per frame (the same point saved twice is the same state).
	LocalPoint found[RC_POINTS_MAX];
	int n = 0;
	for (;;) {
		int best = -1;
		for (int i = 0; i < count; i++) {
			if (!cands[i].matched)
				continue;
			bool listed = false;
			for (int k = 0; k < n && !listed; k++)
				listed = found[k].frame == cands[i].frame;
			if (!listed && (best < 0 || cands[i].frame > cands[best].frame))
				best = i;
		}
		if (best < 0 || n == RC_POINTS_MAX)
			break;
		strcpy(found[n].path, cands[best].path);
		found[n].frame = cands[best].frame;
		found[n].clock = cands[best].clock;
		n++;
	}
	AcquireSRWLockExclusive(&g_points_lock);
	memcpy(g_local_pts, found, n * sizeof(found[0]));
	g_local_count = n;
	ReleaseSRWLockExclusive(&g_points_lock);
	if (n > 0) {
		g_resume_frame = found[0].frame;
		strcpy(g_resume_path, found[0].path);
	}
}

// g_resume_* = this PC's point of `frame`; false if it has none.
static bool UseLocalPoint(int frame) {
	g_resume_frame = -1;
	g_resume_path[0] = 0;
	g_resume_taken = false;
	AcquireSRWLockShared(&g_points_lock);
	for (int i = 0; i < g_local_count; i++) {
		if (g_local_pts[i].frame == frame) {
			g_resume_frame = frame;
			strcpy(g_resume_path, g_local_pts[i].path);
			break;
		}
	}
	ReleaseSRWLockShared(&g_points_lock);
	return g_resume_frame > 0;
}

static void ResumePointDebugLine() {
	if (g_resume_frame > 0 && kaillera_retryconnect_can_control()) {
		int at = g_resume_frame / 60, left = (g_total_frames - g_resume_frame) / 60;
		kaillera_core_debug("Reconectar: ponto salvo desta partida aos %d:%02d do replay (%d s antes do fim) - o replay abre direto nele.",
			at / 60, at % 60, left);
	}
}

#define RESUME_DATA_MAX (32 * 1024 * 1024) // state + picture, a sanity bound

// A saved point's file: its header, and the state + picture as stored -
// packed (n02_pack.h) in a KRP2 file, raw in a KRP1, either in a KRP3.
// malloc()'d; NULL if unreadable or damaged.
static char* ReadResumeFile(const char* path, ResumeHeader* hd, int* out_size) {
	*out_size = 0;
	HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (f == INVALID_HANDLE_VALUE)
		return NULL;
	DWORD got = 0;
	char* data = NULL;
	int size = 0;
	int packed = 0; // 1 must be, 2 may be
	if (ReadFile(f, hd, sizeof(*hd), &got, NULL) && got == sizeof(*hd)
			&& hd->state_size > 0 && hd->image_size >= 0
			&& (long long)hd->state_size + hd->image_size <= RESUME_DATA_MAX) {
		DWORD high = 0;
		DWORD low = GetFileSize(f, &high);
		bool sized = low != INVALID_FILE_SIZE && high == 0;
		if (memcmp(hd->magic, "KRP1", 4) == 0) {
			size = hd->state_size + hd->image_size;
		} else if (memcmp(hd->magic, "KRP2", 4) == 0) {
			if (sized && low > sizeof(*hd) && low - sizeof(*hd) <= RESUME_DATA_MAX) {
				size = (int)(low - sizeof(*hd));
				packed = 1;
			}
		} else if (memcmp(hd->magic, "KRP3", 4) == 0) {
			ResumeHeaderExt ext;
			const DWORD head = sizeof(*hd) + sizeof(ext);
			if (sized && low > head && low - head <= RESUME_DATA_MAX
					&& ReadFile(f, &ext, sizeof(ext), &got, NULL) && got == sizeof(ext)) {
				size = (int)(low - head);
				packed = 2;
			}
		}
		if (size > 0 && (data = (char*)malloc(size)) != NULL
				&& !(ReadFile(f, data, (DWORD)size, &got, NULL) && got == (DWORD)size)) {
			free(data);
			data = NULL;
		}
	}
	CloseHandle(f);
	if (data == NULL)
		return NULL;
	bool is_packed = n02_pack_is_packed(data, size);
	if ((packed == 1 && !is_packed)
			|| (packed == 2 && !is_packed && size != hd->state_size + hd->image_size)) {
		free(data);
		return NULL;
	}
	*out_size = size;
	return data;
}

// The saved point the host just loaded, as packed on disk: RetroArch hands
// those very bytes to kaillera_retryconnect_upload_state() next, and they go
// to WE Camp as stored instead of being packed again. One shot.
static char* g_upload_packed = NULL;
static int g_upload_packed_size = 0;
static int g_upload_raw_size = 0;
static unsigned long long g_upload_raw_hash = 0;

static unsigned long long BytesHash(const void* data, int size) {
	const unsigned char* p = (const unsigned char*)data;
	unsigned long long h = 0xCBF29CE484222325ULL;
	for (int i = 0; i < size; i++)
		h = (h ^ p[i]) * 0x100000001B3ULL;
	return h;
}

static void UploadCacheClear() {
	free(g_upload_packed);
	g_upload_packed = NULL;
	g_upload_packed_size = 0;
	g_upload_raw_size = 0;
}

int kaillera_retryconnect_take_resume_point(void* buf, int cap, int state_size, int* out_frame) {
	if (!kaillera_retryconnect_can_control() || g_resume_frame <= 0 || g_resume_taken || buf == NULL)
		return -1;
	g_resume_taken = true; // one try per Reconectar
	ResumeHeader hd;
	int stored_size = 0;
	char* stored = ReadResumeFile(g_resume_path, &hd, &stored_size);
	if (stored == NULL)
		return -1;
	char* raw = stored;
	int raw_size = stored_size;
	bool packed = n02_pack_is_packed(stored, stored_size);
	if (packed) {
		raw = (char*)n02_unpack(stored, stored_size, hd.state_size + hd.image_size, &raw_size);
		if (raw == NULL || raw_size != hd.state_size + hd.image_size) {
			free(raw);
			free(stored);
			return -1;
		}
	}
	int size = -1;
	// state_size: this core's - a point from another core version doesn't fit.
	if (hd.state_size == state_size && raw_size <= cap) {
		memcpy(buf, raw, raw_size);
		size = raw_size;
		if (out_frame) *out_frame = hd.frame;
		if (packed) {
			UploadCacheClear();
			g_upload_raw_hash = BytesHash(raw, raw_size);
			g_upload_raw_size = raw_size;
			g_upload_packed_size = stored_size;
			g_upload_packed = stored;
			stored = NULL;
		}
	}
	if (raw != stored)
		free(raw);
	free(stored);
	return size;
}

// A player's PC, when the host has no saved point for the chosen replay
// (RC_ACTION_NEED_POINT - its PC lost power, say, and never saved one): this
// PC's matching point goes to the replay's state on WE Camp and everyone -
// the host and this PC too - loads it like a pause (RC_ACTION_STATE_READY).
// The host keeps the controls; it's just where the replay opens.
// chosen: the replay's chooser picked this PC's point (RETRYCON_CHOICE) -
// the same, whatever the host has.
static void SupplyResumePoint(const char* host, bool chosen = false) {
	if (!g_active || kaillera_retryconnect_can_control() || g_resume_frame <= 0 || g_resume_taken)
		return;
	g_resume_taken = true;
	// As stored: a packed (KRP2/KRP3) one goes up as it is, a raw one is packed on the way.
	ResumeHeader hd;
	int size = 0;
	char* data = ReadResumeFile(g_resume_path, &hd, &size);
	if (data == NULL) {
		kaillera_core_debug("Reconectar: o ponto salvo deste PC nao abriu - %s pode usar o avanco rapido.", host);
		return;
	}
	bool sent = n02_replays_upload_state(g_session_id, hd.frame, data, size);
	free(data);
	if (!sent) {
		kaillera_core_debug("Reconectar: falha ao enviar o ponto salvo deste PC - %s pode usar o avanco rapido.", host);
		return;
	}
	kaillera_retryconnect_send_control(RC_ACTION_STATE_READY, hd.frame);
	// The server doesn't send it back to us: this PC loads it the same way.
	g_pending_action = RC_ACTION_STATE_READY;
	g_pending_frame = hd.frame;
	int at = hd.frame / 60;
	if (chosen)
		kaillera_core_debug("Reconectar: o ponto escolhido (aos %d:%02d do replay) foi enviado deste PC para todos.",
			at / 60, at % 60);
	else
		kaillera_core_debug("Reconectar: o PC de %s nao tinha o ponto salvo - este PC mandou o dele (aos %d:%02d do replay).",
			host, at / 60, at % 60);
}

bool kaillera_retryconnect_active() {
	return g_active;
}

bool kaillera_retryconnect_can_control() {
	return g_active && kaillera_is_host();
}

// Downloads `session_id`'s .krec from the community server into .\records\,
// under a name that can't collide with a normal recording or another
// retry-connect download (session ids are server-assigned and unique).
static bool DownloadReplay(const char* session_id, char* dest_path_out, size_t dest_path_cap) {
	CreateDirectory("records", 0);
	_snprintf(dest_path_out, dest_path_cap, ".\\records\\retryconnect_%s.krec", session_id);
	dest_path_out[dest_path_cap - 1] = 0;
	return n02_replays_download(session_id, dest_path_out);
}

// Placar ao vivo (common/n02_live.h): the replay was picked - WE Camp shows
// its interrupted match as "Reconectando", and every state the resumed match
// sends carries the replay's session id, so it continues that same card.
static bool g_announced = false; // "start" sent, no "cancel" yet

static void AnnounceReconnect(const char* session_id) {
	n02_live_set_resume(session_id);
	n02_live_reconnect(session_id, "start");
	g_announced = true;
}

// The attempt ended before the host released the controls (a NAK, the game
// ended): the match goes back to being the interrupted one on WE Camp. After
// the go-live (g_active false) the resumed match just stops sending "resume".
static void CancelReconnect() {
	if (g_announced && g_active)
		n02_live_reconnect(g_session_id, "cancel");
	g_announced = false;
	n02_live_set_resume(NULL);
}

static void ChoiceReset() {
	bool was_waiting;
	AcquireSRWLockExclusive(&g_points_lock);
	was_waiting = g_choice_state == RC_CHOICE_WAITING;
	g_choice_state = RC_CHOICE_NONE;
	g_chooser[0] = 0;
	g_timeline = false;
	g_remote_count = 0;
	g_local_count = 0;
	ReleaseSRWLockExclusive(&g_points_lock);
	if (was_waiting)
		kaillera_ui_rc_points_close(); // the dialog, if it's up on this PC
}

static void ResetSession() {
	g_active = false;
	g_host_nick[0] = 0;
	g_resume_frame = -1;
	g_resume_path[0] = 0;
	g_resume_taken = false;
	g_reader.close();
	g_last_frame_len = 0;
	g_pending_action = 0;
	g_loaded_count = 0;
	UploadCacheClear();
	g_track_adopt = false;
	g_total_frames = -1;
	g_pending_announce_deadline = 0;
	g_host_at = -1;
	ChoiceReset();
}

// This PC's nick.
static void MyNick(char* out, int cap) {
	out[0] = 0;
	kaillera_get_username(out, cap);
	out[cap - 1] = 0;
}

// Everyone gets this PC's points for the replay just opened (even none: the
// chooser then knows this PC answered). [count][frame int32, ResumeClock]...
static void SendPoints() {
	unsigned char payload[1 + RC_POINTS_MAX * (sizeof(int) + sizeof(ResumeClock))];
	int n = 0, at = 1;
	AcquireSRWLockShared(&g_points_lock);
	for (; n < g_local_count && n < RC_POINTS_MAX; n++) {
		memcpy(payload + at, &g_local_pts[n].frame, sizeof(int));
		at += sizeof(int);
		memcpy(payload + at, &g_local_pts[n].clock, sizeof(ResumeClock));
		at += sizeof(ResumeClock);
	}
	ReleaseSRWLockShared(&g_points_lock);
	payload[0] = (unsigned char)n;
	kaillera_retryconnect_send_points(payload, (unsigned short)at);
}

// The replay is open (host or player): `chooser` picks the point now.
static void ChoiceBegin(const char* chooser) {
	char me[32];
	MyNick(me, sizeof(me));
	AcquireSRWLockExclusive(&g_points_lock);
	g_choice_state = RC_CHOICE_WAITING;
	if (++g_choice_serial <= 0)
		g_choice_serial = 1;
	strncpy(g_chooser, chooser, sizeof(g_chooser) - 1);
	g_chooser[sizeof(g_chooser) - 1] = 0;
	g_timeline = false;
	g_remote_count = 0;
	ReleaseSRWLockExclusive(&g_points_lock);
	SendPoints();
	if (strcmp(chooser, me) == 0)
		kaillera_ui_rc_points_open();
}

// A session id another PC sent ("<pid>-<epoch>", see wg-camp's SESSION_ID_RE):
// it becomes part of a path on this disk (DownloadReplay()), so nothing else.
static bool SessionIdValid(const char* session_id) {
	size_t n = session_id ? strlen(session_id) : 0;
	if (n == 0 || n > 63)
		return false;
	for (size_t i = 0; i < n; i++) {
		char c = session_id[i];
		if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '-' || c == '_'))
			return false;
	}
	return true;
}

const char* kaillera_retryconnect_session_id() {
	return g_session_id;
}

// A pick still waiting (nothing started yet) gives way to a new replay choice.
static void ChoiceSupersede() {
	bool waiting;
	AcquireSRWLockShared(&g_points_lock);
	waiting = g_choice_state == RC_CHOICE_WAITING;
	ReleaseSRWLockShared(&g_points_lock);
	if (waiting && !kaillera_is_game_running()) {
		CancelReconnect();
		ResetSession();
	}
}

void kaillera_retryconnect_room_left(const char* nick) {
	int state;
	AcquireSRWLockShared(&g_points_lock);
	state = g_choice_state;
	ReleaseSRWLockShared(&g_points_lock);
	// Only before the game: once it runs, a player leaving is the game's Drop.
	if (state == RC_CHOICE_NONE || !g_active || kaillera_is_game_running())
		return;
	if (nick != NULL && nick[0] != 0)
		kaillera_core_debug("Reconectar cancelado: %s saiu da sala.", nick);
	else
		kaillera_core_debug("Reconectar cancelado: voce saiu da sala.");
	CancelReconnect();
	ResetSession(); // closes the list (and its picture) on this PC
}

// chooser: the player who picked the replay (a RETRYCON_REQUEST), NULL for this PC.
// choose: the chooser picks the point too (a version that has the list) -
// otherwise the replay opens at this PC's newest point, as before.
static bool HostSelect(const char* session_id, const char* when, const char* chooser, bool choose) {
	char dest_path[2000];
	ChoiceSupersede();
	if (!DownloadReplay(session_id, dest_path, sizeof(dest_path))) {
		kaillera_error_callback("retry-connect: falha ao baixar o replay escolhido do servidor.");
		return false;
	}
	if (!g_reader.open_file(dest_path)) {
		kaillera_error_callback("retry-connect: falha ao abrir o replay baixado (%s).", dest_path);
		return false;
	}

	if (!ValidateGameBeforePlay(g_reader.gameName)) {
		g_reader.close();
		return false;
	}

	strncpy(g_session_id, session_id, sizeof(g_session_id) - 1);
	g_session_id[sizeof(g_session_id) - 1] = 0;
	g_host_nick[0] = 0;
	g_active = true;
	g_last_frame_len = 0;
	g_pending_action = 0;
	g_loaded_count = 0;
	g_track_adopt = false;
	g_total_frames = g_reader.count_total_frames();
	FindResumePoints();
	AnnounceReconnect(session_id);

	char chooser_nick[32];
	if (chooser != NULL && chooser[0] != 0) {
		strncpy(chooser_nick, chooser, sizeof(chooser_nick) - 1);
		chooser_nick[sizeof(chooser_nick) - 1] = 0;
	} else {
		MyNick(chooser_nick, sizeof(chooser_nick));
	}
	if (choose) {
		// SELECT: the session id, then '\0' and who picks the point - an older
		// PC reads the id up to the '\0' and waits for the game as before.
		char payload[64 + 32];
		int a = (int)strlen(session_id), b = (int)strlen(chooser_nick);
		memcpy(payload, session_id, a);
		payload[a] = 0;
		memcpy(payload + a + 1, chooser_nick, b);
		kaillera_retryconnect_send_select(payload, (unsigned short)(a + 1 + b));
		ChoiceBegin(chooser_nick);
	} else {
		ResumePointDebugLine();
		unsigned short len = (unsigned short)strlen(session_id);
		kaillera_retryconnect_send_select(session_id, len);
		// No saved point here: maybe another player's PC has one (SupplyResumePoint()).
		if (g_resume_frame <= 0)
			kaillera_retryconnect_send_control(RC_ACTION_NEED_POINT, 0);
	}

	// The one line everyone in the room sees about this - see the
	// g_pending_announce comment above. Deferred a few seconds (see
	// kaillera_retryconnect_check_pending_announce()) rather than sent right
	// now, so it doesn't get buried under the room-join/game-start chatter
	// that fires around this same moment - lines up with about when the
	// peer's own auto-pause kicks in (retroarch-k3's
	// kailleraRetryConnectFrameTick()).
	char when_fmt[24];
	FormatReplayWhen(when ? when : "", when_fmt, sizeof(when_fmt));
	_snprintf(g_pending_announce, sizeof(g_pending_announce), "CONTINUANDO PARTIDA: Replay selecionado por %s: %s", chooser_nick, when_fmt);
	g_pending_announce[sizeof(g_pending_announce) - 1] = 0;
	g_pending_announce_deadline = p2p_GetTime() + 5000;
	if (g_pending_announce_deadline == 0)
		g_pending_announce_deadline = 1; // 0 is the "none pending" sentinel

	// The game starts once the point is picked (ApplyChoice()).
	if (choose)
		return true;

	// Converge on the normal GAMEBEGN/GAMRSRDY handshake, exactly as the
	// "Start" button would - the group replay rides on the same
	// kailleraModifyPlayValues() per-frame call that normal live play does,
	// it just sources its bytes differently (see
	// kaillera_retryconnect_modify_play_values() below).
	kaillera_start_game();
	return true;
}

bool kaillera_retryconnect_host_select(const char* session_id, const char* when) {
	return HostSelect(session_id, when, NULL, true);
}

bool kaillera_retryconnect_request(const char* session_id, const char* when) {
	if (kaillera_is_host())
		return kaillera_retryconnect_host_select(session_id, when);
	if (!SessionIdValid(session_id))
		return false;
	ChoiceSupersede();
	kaillera_retryconnect_send_request(session_id, when);
	kaillera_core_debug("Reconectar: replay escolhido - quando ele abrir nos PCs, aparece aqui a lista dos pontos salvos "
		"para voce escolher. Se nada acontecer, o dono da sala esta numa versao anterior: ele comeca a partida e fica "
		"com os controles.");
	return true;
}

void kaillera_retryconnect_request_callback(char* fromUser, const char* session_id, const char* when, bool choose) {
	// Only the room's owner starts a game - and not over one already running
	// or starting (a pick still waiting gives way, see ChoiceSupersede()).
	if (!kaillera_is_host() || kaillera_is_game_running() || !SessionIdValid(session_id))
		return;
	if (g_active) {
		bool waiting;
		AcquireSRWLockShared(&g_points_lock);
		waiting = g_choice_state == RC_CHOICE_WAITING;
		ReleaseSRWLockShared(&g_points_lock);
		if (!waiting)
			return;
	}
	if (!HostSelect(session_id, when, fromUser, choose)) {
		char msg[160];
		_snprintf(msg, sizeof(msg), "Reconectar: o replay que %s escolheu nao abriu no PC do dono da sala.", fromUser ? fromUser : "?");
		msg[sizeof(msg) - 1] = 0;
		kaillera_game_chat_send(msg);
	}
}

void kaillera_retryconnect_select_callback(char* fromUser, char* session_id, const char* chooser) {
	char dest_path[2000];
	ChoiceSupersede();
	if (!SessionIdValid(session_id)) {
		kaillera_retryconnect_send_nak();
		return;
	}
	if (!DownloadReplay(session_id, dest_path, sizeof(dest_path))) {
		kaillera_error_callback("retry-connect: falha ao baixar o replay que %s escolheu (%s).", fromUser, session_id);
		kaillera_retryconnect_send_nak();
		return;
	}
	if (!g_reader.open_file(dest_path)) {
		kaillera_error_callback("retry-connect: falha ao abrir o replay baixado (%s).", dest_path);
		kaillera_retryconnect_send_nak();
		return;
	}

	if (!ValidateGameBeforePlay(g_reader.gameName)) {
		g_reader.close();
		kaillera_retryconnect_send_nak();
		return;
	}

	strncpy(g_session_id, session_id, sizeof(g_session_id) - 1);
	g_session_id[sizeof(g_session_id) - 1] = 0;
	strncpy(g_host_nick, fromUser ? fromUser : "", sizeof(g_host_nick) - 1);
	g_host_nick[sizeof(g_host_nick) - 1] = 0;
	g_active = true;
	g_last_frame_len = 0;
	g_pending_action = 0;
	g_loaded_count = 0;
	g_track_adopt = false;
	g_total_frames = g_reader.count_total_frames();
	// For the chooser's list, or in case the host's PC has none (RC_ACTION_NEED_POINT).
	FindResumePoints();
	AnnounceReconnect(session_id);
	// A host with the list: the chooser picks now (this PC, maybe).
	if (chooser != NULL && chooser[0] != 0)
		ChoiceBegin(chooser);

	// No local debug/announce line here - the host's own deferred
	// "CONTINUANDO PARTIDA: ..." (kaillera_retryconnect_host_select() above)
	// is a real GAMECHAT broadcast, so it already reaches this peer the
	// normal way a moment from now; no need to also print something local.

	// Unlike kaillera_retryconnect_host_select() above, a peer must NOT call
	// kaillera_start_game() here - that sends a "start game" request, which
	// only the room's owner is allowed to make (the server rejects anyone
	// else's with "not the owner", logging a spurious error and sending the
	// peer an "Error" game-chat message for nothing). The peer doesn't need
	// to request anything: the host's own kaillera_start_game() call (in
	// kaillera_retryconnect_host_select()) already made that request, and the
	// server broadcasts the resulting GAMEBEGN to every player in the room,
	// this peer included (see kaillera_core.cpp's "case GAMEBEGN:") - that's
	// what advances this client's own PLAYERSTAT and lets
	// kaillera_modify_play_values() reach kaillera_GameStartSequence() on its
	// own, exactly as it would for a normal (non-retry-connect) join.
}

// The chooser's pick, on every PC (the chooser's own included): frame 0 = the
// replay's start. The room's owner starts the game; the PC named `supplier`
// sends that point to everyone like a pause - the host takes its own on the
// replay's first frames (kaillera_retryconnect_take_resume_point()).
static void ApplyChoice(int frame, bool timeline, const char* supplier) {
	AcquireSRWLockExclusive(&g_points_lock);
	bool waiting = g_choice_state == RC_CHOICE_WAITING;
	if (waiting) {
		g_choice_state = RC_CHOICE_MADE;
		g_timeline = timeline;
	}
	ReleaseSRWLockExclusive(&g_points_lock);
	if (!waiting)
		return;
	kaillera_ui_rc_points_close();

	char me[32];
	MyNick(me, sizeof(me));
	bool mine = frame > 0 && supplier != NULL && strcmp(supplier, me) == 0 && UseLocalPoint(frame);
	if (!mine) {
		g_resume_frame = -1; // the replay's start, or another PC's point
		g_resume_path[0] = 0;
		g_resume_taken = false;
	}
	if (kaillera_is_host()) {
		ResumePointDebugLine();
		kaillera_start_game();
	} else if (mine) {
		SupplyResumePoint(g_host_nick[0] ? g_host_nick : "o dono da sala", true);
	}
}

void kaillera_retryconnect_points_callback(char* fromUser, const unsigned char* payload, int len) {
	if (fromUser == NULL || len < 1)
		return;
	int n = payload[0];
	const int each = sizeof(int) + sizeof(ResumeClock);
	if (n > RC_POINTS_MAX)
		n = RC_POINTS_MAX;
	if (1 + n * each > len)
		n = (len - 1) / each;
	AcquireSRWLockExclusive(&g_points_lock);
	if (g_choice_state == RC_CHOICE_WAITING) {
		RemoteList* r = NULL;
		for (int i = 0; i < g_remote_count && r == NULL; i++)
			if (strcmp(g_remote[i].nick, fromUser) == 0)
				r = &g_remote[i];
		if (r == NULL && g_remote_count < RC_REMOTE_MAX)
			r = &g_remote[g_remote_count++];
		if (r != NULL) {
			strncpy(r->nick, fromUser, sizeof(r->nick) - 1);
			r->nick[sizeof(r->nick) - 1] = 0;
			r->count = 0;
			for (int i = 0; i < n; i++) {
				int frame;
				memcpy(&frame, payload + 1 + i * each, sizeof(int));
				if (frame <= 0)
					continue;
				r->frame[r->count] = frame;
				memcpy(&r->clock[r->count], payload + 1 + i * each + sizeof(int), sizeof(ResumeClock));
				r->count++;
			}
		}
	}
	ReleaseSRWLockExclusive(&g_points_lock);
	kaillera_ui_rc_points_changed();
}

void kaillera_retryconnect_choice_callback(char* fromUser, int frame, bool timeline, const char* supplier) {
	// Only from the one picking this replay's point.
	AcquireSRWLockShared(&g_points_lock);
	bool from_chooser = g_choice_state == RC_CHOICE_WAITING && fromUser != NULL && strcmp(fromUser, g_chooser) == 0;
	ReleaseSRWLockShared(&g_points_lock);
	if (!from_chooser || frame < 0)
		return;
	ApplyChoice(frame, timeline, supplier);
}

int kaillera_retryconnect_choosing_here() {
	char me[32];
	MyNick(me, sizeof(me));
	AcquireSRWLockShared(&g_points_lock);
	int serial = g_active && g_choice_state == RC_CHOICE_WAITING && strcmp(g_chooser, me) == 0 ? g_choice_serial : 0;
	ReleaseSRWLockShared(&g_points_lock);
	return serial;
}

bool kaillera_retryconnect_list_from(const char* nick) {
	bool from = false;
	AcquireSRWLockShared(&g_points_lock);
	for (int i = 0; i < g_remote_count && !from; i++)
		from = nick != NULL && strcmp(g_remote[i].nick, nick) == 0;
	ReleaseSRWLockShared(&g_points_lock);
	return from;
}

bool kaillera_retryconnect_timeline() {
	return g_active && g_timeline;
}

// "aos 77' (1 x 0)" for the chat, plain ASCII (the others' Kaillera shows it as is).
static void ChoiceChatMoment(int frame, const ResumeClock* c, char* out, size_t cap) {
	int at = frame / 60;
	int a = (c != NULL && (c->flags & RESUME_CLOCK_SWAPPED)) ? 1 : 0, b = 1 - a; // as the scoreboard shows it
	if (c != NULL && c->kind == RESUME_CLOCK_MATCH && c->period <= 3 && c->half > 0) {
		unsigned left = c->clock < c->half ? c->clock : c->half;
		int span = c->period >= 2 ? 15 : 45;
		int base = c->period >= 2 ? 90 + 15 * (c->period - 2) : 45 * c->period;
		int minute = base + (int)((long long)span * (c->half - left) / c->half);
		_snprintf(out, cap, "aos %d' do jogo (%u x %u), %d:%02d do replay", minute, c->score[a], c->score[b], at / 60, at % 60);
	} else if (c != NULL && c->kind == RESUME_CLOCK_MATCH && c->period == 4) {
		_snprintf(out, cap, "nos penaltis (%u x %u, penaltis %u x %u), %d:%02d do replay",
			c->score[a], c->score[b], c->pens[a], c->pens[b], at / 60, at % 60);
	} else {
		_snprintf(out, cap, "aos %d:%02d do replay", at / 60, at % 60);
	}
	out[cap - 1] = 0;
}

void kaillera_retryconnect_choose(int serial, int frame, bool timeline) {
	char me[32], supplier[32] = "";
	MyNick(me, sizeof(me));
	ResumeClock clock;
	memset(&clock, 0, sizeof(clock));
	AcquireSRWLockShared(&g_points_lock);
	bool ok = g_active && g_choice_state == RC_CHOICE_WAITING && strcmp(g_chooser, me) == 0 && g_choice_serial == serial;
	// Who sends it: this PC if it has it, else the room's owner, else the first other PC.
	if (ok && frame > 0) {
		for (int i = 0; i < g_local_count && !supplier[0]; i++) {
			if (g_local_pts[i].frame == frame) {
				strcpy(supplier, me);
				clock = g_local_pts[i].clock;
			}
		}
		const char* owner = kaillera_is_host() ? me : g_host_nick;
		for (int pass = 0; pass < 2 && !supplier[0]; pass++) {
			for (int i = 0; i < g_remote_count && !supplier[0]; i++) {
				if (pass == 0 && strcmp(g_remote[i].nick, owner) != 0)
					continue;
				for (int k = 0; k < g_remote[i].count; k++) {
					if (g_remote[i].frame[k] == frame) {
						strcpy(supplier, g_remote[i].nick);
						clock = g_remote[i].clock[k];
						break;
					}
				}
			}
		}
		if (!supplier[0])
			ok = false;
	}
	ReleaseSRWLockShared(&g_points_lock);
	if (!ok)
		return;

	kaillera_retryconnect_send_choice(frame, timeline, supplier);
	char moment[120], msg[240];
	if (frame > 0)
		ChoiceChatMoment(frame, &clock, moment, sizeof(moment));
	if (frame > 0 && !timeline)
		_snprintf(msg, sizeof(msg), "Reconectar: %s escolheu o ponto salvo %s - a partida continua sozinha depois da contagem.", me, moment);
	else if (frame > 0)
		_snprintf(msg, sizeof(msg), "Reconectar por timeline: %s escolheu o ponto salvo %s - o dono da sala acelera/pausa ate o momento e aperta Enter.", me, moment);
	else
		_snprintf(msg, sizeof(msg), "Reconectar por timeline: %s escolheu o inicio do replay - o dono da sala acelera/pausa ate o momento e aperta Enter.", me);
	msg[sizeof(msg) - 1] = 0;
	kaillera_game_chat_send(msg);
	ApplyChoice(frame, timeline, supplier);
}

bool kaillera_retryconnect_pick_waiting(char* chooser, int cap) {
	AcquireSRWLockShared(&g_points_lock);
	bool waiting = g_active && g_choice_state == RC_CHOICE_WAITING;
	if (waiting && chooser != NULL && cap > 0) {
		strncpy(chooser, g_chooser, cap - 1);
		chooser[cap - 1] = 0;
	}
	ReleaseSRWLockShared(&g_points_lock);
	return waiting;
}

void kaillera_retryconnect_abort_pick() {
	char who[32];
	if (!kaillera_retryconnect_pick_waiting(who, sizeof(who)))
		return;
	kaillera_retryconnect_send_nak();
	kaillera_core_debug("Reconectar cancelado (%s ainda escolhia o ponto).", who);
	CancelReconnect();
	ResetSession();
}

void kaillera_retryconnect_choose_cancel(int serial) {
	if (serial == 0 || kaillera_retryconnect_choosing_here() != serial)
		return;
	kaillera_retryconnect_send_nak();
	kaillera_core_debug("Reconectar cancelado.");
	CancelReconnect();
	ResetSession();
}

int kaillera_retryconnect_point_rows(RcPointRow* rows, int cap, char* status, int status_cap) {
	char me[32];
	MyNick(me, sizeof(me));
	int n = 0;
	AcquireSRWLockShared(&g_points_lock);
	// Every frame listed anywhere, newest first.
	for (;;) {
		int best = 0;
		for (int i = 0; i < g_local_count; i++) {
			int f = g_local_pts[i].frame;
			bool listed = false;
			for (int k = 0; k < n && !listed; k++)
				listed = rows[k].frame == f;
			if (!listed && f > best)
				best = f;
		}
		for (int r = 0; r < g_remote_count; r++) {
			for (int i = 0; i < g_remote[r].count; i++) {
				int f = g_remote[r].frame[i];
				bool listed = false;
				for (int k = 0; k < n && !listed; k++)
					listed = rows[k].frame == f;
				if (!listed && f > best)
					best = f;
			}
		}
		if (best <= 0 || n >= cap - 1)
			break;
		RcPointRow* row = &rows[n++];
		memset(row, 0, sizeof(*row));
		row->frame = best;
		// "PC de <nick>", this PC's first (Walter, 2026-12-08).
		for (int i = 0; i < g_local_count; i++) {
			if (g_local_pts[i].frame == best) {
				row->local = true;
				row->clock = g_local_pts[i].clock;
				_snprintf(row->where, sizeof(row->where), "PC de %s", me);
				row->where[sizeof(row->where) - 1] = 0;
			}
		}
		for (int r = 0; r < g_remote_count; r++) {
			for (int i = 0; i < g_remote[r].count; i++) {
				if (g_remote[r].frame[i] != best)
					continue;
				// The clock is the same game's: whichever PC read it (one may not have).
				if (row->clock.kind == RESUME_CLOCK_NONE)
					row->clock = g_remote[r].clock[i];
				size_t used = strlen(row->where);
				_snprintf(row->where + used, sizeof(row->where) - used, "%sPC de %s", used ? ", " : "", g_remote[r].nick);
				row->where[sizeof(row->where) - 1] = 0;
			}
		}
	}
	// The replay's start - by the timeline only.
	if (n < cap) {
		RcPointRow* row = &rows[n++];
		memset(row, 0, sizeof(*row));
		strcpy(row->where, "todos");
	}
	if (status != NULL && status_cap > 0) {
		// Each PC whose list is here, with how many it has.
		_snprintf(status, status_cap, "Pontos salvos: PC de %s (%d)", me, g_local_count);
		status[status_cap - 1] = 0;
		for (int r = 0; r < g_remote_count; r++) {
			size_t used = strlen(status);
			_snprintf(status + used, status_cap - used, ", PC de %s (%d)", g_remote[r].nick, g_remote[r].count);
			status[status_cap - 1] = 0;
		}
	}
	ReleaseSRWLockShared(&g_points_lock);
	return n;
}

// The picture after a state (retroarch-k3's rc_state_image_t): [pixels][trailer].
#pragma pack(push, 1)
struct RcStateImage {
	unsigned magic; // "RIG1"
	unsigned width;
	unsigned height;
	unsigned pix_fmt; // retro_pixel_format: 0 0RGB1555, 1 XRGB8888, 2 RGB565
	unsigned bytes;
};
#pragma pack(pop)

bool kaillera_retryconnect_point_image(int frame, unsigned char** bgra, int* width, int* height) {
	*bgra = NULL;
	char path[MAX_PATH] = "";
	AcquireSRWLockShared(&g_points_lock);
	for (int i = 0; i < g_local_count; i++)
		if (g_local_pts[i].frame == frame)
			strcpy(path, g_local_pts[i].path);
	ReleaseSRWLockShared(&g_points_lock);
	if (!path[0])
		return false;
	ResumeHeader hd;
	int stored_size = 0;
	char* stored = ReadResumeFile(path, &hd, &stored_size);
	if (stored == NULL)
		return false;
	char* raw = stored;
	int raw_size = stored_size;
	if (n02_pack_is_packed(stored, stored_size)) {
		raw = (char*)n02_unpack(stored, stored_size, hd.state_size + hd.image_size, &raw_size);
		free(stored);
		stored = NULL;
		if (raw == NULL)
			return false;
	}
	bool ok = false;
	RcStateImage t;
	if (raw_size == hd.state_size + hd.image_size && hd.image_size > (int)sizeof(t)) {
		const unsigned char* img = (const unsigned char*)raw + hd.state_size;
		memcpy(&t, img + hd.image_size - sizeof(t), sizeof(t));
		unsigned bpp = t.pix_fmt == 1 ? 4 : 2;
		if (t.magic == 0x31474952 && t.pix_fmt <= 2 && t.width > 0 && t.height > 0 && t.width <= 4096 && t.height <= 4096
				&& (long long)t.width * t.height * bpp == t.bytes && t.bytes == (unsigned)hd.image_size - sizeof(t)) {
			unsigned char* out = (unsigned char*)malloc((size_t)t.width * t.height * 4);
			if (out != NULL) {
				for (unsigned y = 0; y < t.height; y++) {
					const unsigned char* src = img + (size_t)y * t.width * bpp;
					unsigned char* dst = out + (size_t)y * t.width * 4;
					for (unsigned x = 0; x < t.width; x++, dst += 4) {
						if (t.pix_fmt == 1) {
							dst[0] = src[x * 4];     // B
							dst[1] = src[x * 4 + 1]; // G
							dst[2] = src[x * 4 + 2]; // R
						} else {
							unsigned p = src[x * 2] | (src[x * 2 + 1] << 8);
							unsigned r, g, b;
							if (t.pix_fmt == 2) { // RGB565
								r = (p >> 11) & 31; g = (p >> 5) & 63; b = p & 31;
								dst[1] = (unsigned char)((g << 2) | (g >> 4));
							} else { // 0RGB1555
								r = (p >> 10) & 31; g = (p >> 5) & 31; b = p & 31;
								dst[1] = (unsigned char)((g << 3) | (g >> 2));
							}
							dst[0] = (unsigned char)((b << 3) | (b >> 2));
							dst[2] = (unsigned char)((r << 3) | (r >> 2));
						}
						dst[3] = 255;
					}
				}
				*bgra = out;
				*width = (int)t.width;
				*height = (int)t.height;
				ok = true;
			}
		}
	}
	free(raw);
	return ok;
}

// Characters outside ASCII, by code (this file is compiled with the ANSI code page).
#define WCH_ORD    ((wchar_t)0x00BA) // o ordinal
#define WCH_E_CIRC ((wchar_t)0x00EA)
#define WCH_C_CED  ((wchar_t)0x00E7)
#define WCH_A_TIL  ((wchar_t)0x00E3)
#define WCH_I_ACUTE ((wchar_t)0x00ED)

void kaillera_retryconnect_clock_label(const ResumeClock* c, wchar_t* out, int cap) {
	out[0] = 0;
	if (c->kind == RESUME_CLOCK_MENU) {
		_snwprintf(out, cap, L"fora da partida (menus)");
	} else if (c->kind == RESUME_CLOCK_MATCH) {
		unsigned half = c->half ? c->half : 18000;
		unsigned left = c->clock;
		if (c->period >= 4) {
			_snwprintf(out, cap, L"P%lcnaltis", WCH_E_CIRC);
		} else if ((c->period == 0 || c->period == 2) && left == 0 && (c->flags & RESUME_CLOCK_OVER)) {
			_snwprintf(out, cap, L"Intervalo");
		} else if (c->period >= 1 && left >= half) {
			// The kickoff not taken yet (the clock still full) - the game shows "2do 0:00".
			if (c->period == 1)
				_snwprintf(out, cap, L"In%lccio do 2%lc tempo (45')", WCH_I_ACUTE, WCH_ORD);
			else if (c->period == 2)
				_snwprintf(out, cap, L"In%lccio da prorroga%lc%lco (90')", WCH_I_ACUTE, WCH_C_CED, WCH_A_TIL);
			else
				_snwprintf(out, cap, L"Prorroga%lc%lco, in%lccio do 2%lc tempo (105')", WCH_C_CED, WCH_A_TIL, WCH_I_ACUTE, WCH_ORD);
		} else if (c->period >= 2) {
			int no = c->period - 1; // extra time's 1st/2nd half
			int minute = 90 + 15 * (no - 1) + (left ? (int)((long long)15 * (half - left) / half) : 15);
			_snwprintf(out, cap, L"Prorroga%lc%lco, %d%lc tempo (%d%s')", WCH_C_CED, WCH_A_TIL, no, WCH_ORD, minute, left ? L"" : L"+");
		} else {
			int in_half = left ? (int)((long long)45 * (half - left) / half) : 45;
			int minute = in_half + 45 * c->period;
			const wchar_t* plus = left ? L"" : L"+"; // the half's stoppage time
			if (c->period == 0)
				_snwprintf(out, cap, L"%d%s' do 1%lc tempo", minute, plus, WCH_ORD);
			else
				_snwprintf(out, cap, L"%d%s' do 2%lc tempo (%d%s')", in_half, plus, WCH_ORD, minute, plus);
		}
	}
	out[cap - 1] = 0;
}

void kaillera_retryconnect_score_label(const ResumeClock* c, wchar_t* out, int cap) {
	out[0] = 0;
	if (c->kind == RESUME_CLOCK_MATCH) {
		// In the order the game's scoreboard shows it then (WE2002 swaps it in the 2nd half).
		int a = (c->flags & RESUME_CLOCK_SWAPPED) ? 1 : 0, b = 1 - a;
		if (c->period >= 4)
			_snwprintf(out, cap, L"%u x %u (p%lcn. %u x %u)", c->score[a], c->score[b], WCH_E_CIRC, c->pens[a], c->pens[b]);
		else
			_snwprintf(out, cap, L"%u x %u", c->score[a], c->score[b]);
	}
	out[cap - 1] = 0;
}

void kaillera_retryconnect_notify_local_control(int action, int frame_index) {
	if (!kaillera_retryconnect_can_control())
		return;
	// Its saved-point count first - see ResumeTrackAdopt().
	if (action == RC_ACTION_GO_LIVE && g_track_frames >= 0)
		kaillera_retryconnect_send_track(g_track_frames, g_track_hash);
	kaillera_retryconnect_send_control(action, frame_index);
	if (action == RC_ACTION_GO_LIVE) {
		// Mirrors control_callback's GO_LIVE handling below - the host
		// doesn't receive its own broadcast back (the server never echoes a
		// notification to its sender), so it has to apply this itself.
		g_active = false;
		kaillera_retryconnect_reset_live_frameno();
	}
}

int kaillera_retryconnect_host_at(int* age_ms) {
	int at = g_active ? (int)g_host_at : -1;
	if (age_ms)
		*age_ms = at >= 0 ? (int)(GetTickCount() - g_host_at_tick) : 0;
	return at;
}

void kaillera_retryconnect_control_callback(char* fromUser, int action, int frame_index) {
	if (action == RC_ACTION_HOST_AT) {
		// DLL-only: RetroArch asks kailleraRetryConnectHostAt() - not one
		// more action in the one-slot mailbox below (where it could take a
		// STATE_READY's place).
		if (g_active && !kaillera_retryconnect_can_control()) {
			g_host_at_tick = GetTickCount();
			g_host_at = frame_index;
		}
		return;
	}
	// The host stopped playing (its pause's state, a pause, the go-live).
	if (action == RC_ACTION_STATE_READY || action == RC_ACTION_PAUSE || action == RC_ACTION_GO_LIVE)
		g_host_at = -1;
	if (action == RC_ACTION_NEED_POINT) {
		SupplyResumePoint(fromUser); // DLL-only: RetroArch never sees it
		return;
	}
	if (action == RC_ACTION_STATE_LOADED) {
		// DLL-only too: the host asks kaillera_retryconnect_all_loaded().
		if (kaillera_retryconnect_can_control())
			LoadedRecord(fromUser, frame_index);
		return;
	}
	if (action == RC_ACTION_STATE_READY && kaillera_retryconnect_can_control()) {
		// Only a player's PC sends the host one: its saved point (SupplyResumePoint()).
		int at = frame_index / 60;
		kaillera_core_debug("Reconectar: ponto salvo recebido do PC de %s (aos %d:%02d do replay).",
			fromUser, at / 60, at % 60);
	}
	// Delivered to RetroArch via kaillera_retryconnect_poll() - see there.
	g_pending_action = action;
	g_pending_frame = frame_index;

	if (action == RC_ACTION_GO_LIVE) {
		// Flips kailleraModifyPlayValues() over to the normal live path
		// starting the very next call - independent of whether/when
		// RetroArch gets around to consuming the poll() mailbox above.
		// STATE_READY does NOT trigger this: the host can pause/resend a
		// fresh savestate any number of times while still searching for the
		// right moment (see kailleraRetryConnectCaptureAndSendState(),
		// retroarch-k3 repo) - only the host's actual commit (Enter, sent as
		// a separate GO_LIVE) ends the replay-serving phase.
		ResumeTrackAdopt(); // the host's count, sent right before (RETRYCON_TRACK)
		g_active = false;
		kaillera_retryconnect_reset_live_frameno();
	}
}

void kaillera_retryconnect_track_callback(char* fromUser, int frames, unsigned long long hash) {
	(void)fromUser;
	// Only the host sends it, and only a player in the attempt takes it.
	if (!g_active || kaillera_retryconnect_can_control() || frames < 0)
		return;
	g_track_adopt = true;
	g_track_adopt_frames = frames;
	g_track_adopt_hash = hash;
}

bool kaillera_retryconnect_poll(int* out_action, int* out_frame_index) {
	if (g_pending_action == 0)
		return false;
	if (out_action) *out_action = g_pending_action;
	if (out_frame_index) *out_frame_index = g_pending_frame;
	g_pending_action = 0;
	return true;
}

void kaillera_retryconnect_game_start(int numplayers) {
	g_numplayers = numplayers;
	// The room's owner pressed Start while the point was still being picked:
	// a normal game - the pick starts the game itself (ApplyChoice()), and
	// every PC got the pick before the game's start.
	bool waiting;
	AcquireSRWLockShared(&g_points_lock);
	waiting = g_choice_state == RC_CHOICE_WAITING;
	ReleaseSRWLockShared(&g_points_lock);
	if (waiting) {
		CancelReconnect();
		ResetSession();
	}
}

void kaillera_retryconnect_state_loaded(int frame_index) {
	// The host counts the others; after the go-live nobody is waiting.
	if (!g_active || kaillera_is_host())
		return;
	kaillera_retryconnect_send_control(RC_ACTION_STATE_LOADED, frame_index);
}

bool kaillera_retryconnect_all_loaded(int frame_index) {
	// By the timeline the host steers and presses Enter (an older RetroArch
	// would wait for this, then hint at the Enter).
	if (!kaillera_retryconnect_can_control() || g_numplayers <= 0 || g_timeline)
		return false;
	int loaded = 0;
	for (int i = 0; i < g_loaded_count; i++)
		if (g_loaded[i].frame == frame_index)
			loaded++;
	return loaded >= g_numplayers - 1;
}

bool kaillera_retryconnect_host_dropped(const char* nick) {
	if (!g_active || kaillera_retryconnect_can_control() || g_host_nick[0] == 0 || nick == NULL)
		return false;
	return strcmp(nick, g_host_nick) == 0;
}

void kaillera_retryconnect_nak_callback(char* fromUser) {
	// While the point was being picked: the chooser gave up, or the room's
	// owner started a new game instead (kaillera_retryconnect_abort_pick()).
	AcquireSRWLockShared(&g_points_lock);
	bool chooser_gave_up = g_choice_state == RC_CHOICE_WAITING && fromUser != NULL;
	ReleaseSRWLockShared(&g_points_lock);
	if (chooser_gave_up)
		kaillera_core_debug("Reconectar cancelado por %s.", fromUser);
	else
		kaillera_error_callback("retry-connect: %s nao conseguiu retomar a partir do replay escolhido.", fromUser);
	CancelReconnect();
	ResetSession();
}

void kaillera_retryconnect_game_ended(bool reset) {
	// Still serving the replay = the host never released the controls.
	CancelReconnect();
	// The attempt is over either way. A session left active (an attempt that
	// never went live) kept kailleraIsPlaybackMode() on and made the next
	// game of this Kaillera session - even a normal one - play this replay
	// instead of the players' input (TIERES x JeffersonCoimbra, 2026-11-30:
	// three Reconectar attempts in a row). Only from the game's own thread
	// (kailleraEndGame()): kailleraShutdown() runs on Kaillera's, while the
	// game may still be reading the replay - and the DLL is unloaded right
	// after it anyway.
	if (reset)
		ResetSession();
}

int kaillera_retryconnect_modify_play_values(void* values, int size) {
	(void)size; // NOT the real capacity of `values` - see below.
	for (;;) {
		int len = 0;
		// `size` is the caller's per-player convention constant (e.g. 12),
		// not the physical size of `values` - `values` is RetroArch's
		// contiguous multi-player buffer (netjoy/netjoy_ex), sized for every
		// player in the room. Capping the copy at `size` (as an earlier
		// version did) silently truncated recordings with more than one
		// player's worth of bytes, leaving every player past the first with
		// stale/zero input during replay. Mirror the live path
		// (kaillera_modify_play_values()'s memcpy(values, kd+2, l), which
		// trusts the recorded length outright) by capping only at the
		// sanity bound g_last_frame already uses.
		int rt = g_reader.next_record(values, sizeof(g_last_frame), &len);

		if (rt == KREC_INPUT) {
			int n = min(len, (int)sizeof(g_last_frame));
			memcpy(g_last_frame, values, n);
			g_last_frame_len = n;
			return len;
		}

		if (rt == KREC_CHAT || rt == KREC_DROP)
			continue; // not a simulation frame - keep reading (see krec_reader.h)

		// KREC_EOF or KREC_UNKNOWN: the recording ran out before the host
		// paused/went live. Not the normal path (the host is expected to
		// stop before this point) - safety net so the emulator keeps
		// getting *something* instead of erroring out. Same reasoning as
		// above: `size` is not `values`'s real capacity, so don't cap by it.
		int n = g_last_frame_len;
		if (n > 0)
			memcpy(values, g_last_frame, n);
		return g_last_frame_len;
	}
}

void kaillera_retryconnect_check_pending_announce() {
	if (g_pending_announce_deadline != 0 && p2p_GetTime() >= g_pending_announce_deadline) {
		g_pending_announce_deadline = 0;
		kaillera_game_chat_send(g_pending_announce);
	}
}

void kaillera_retryconnect_upload_state(const void* data, int size) {
	if (!kaillera_retryconnect_can_control())
		return;

	int frame_index = g_reader.frame_index();
	// The saved point just loaded: up as packed on disk (n02_replays_upload_state()
	// packs anything else on the way).
	if (g_upload_packed != NULL && size == g_upload_raw_size && BytesHash(data, size) == g_upload_raw_hash) {
		data = g_upload_packed;
		size = g_upload_packed_size;
	}
	bool sent = n02_replays_upload_state(g_session_id, frame_index, data, size);
	UploadCacheClear(); // (data may have pointed at it)
	if (sent) {
		// Just a fresh snapshot for the peer to reload - does NOT end the
		// replay-serving phase (see control_callback's GO_LIVE-only comment
		// above). The host may call this again after another Pause/Resume
		// cycle, any number of times, before finally committing with Enter.
		kaillera_retryconnect_send_control(RC_ACTION_STATE_READY, frame_index);
	} else {
		kaillera_error_callback("retry-connect: falha ao enviar o state save - os outros jogadores vao so pausar, sem sincronizar o frame exato.");
		kaillera_retryconnect_send_control(RC_ACTION_PAUSE, frame_index);
	}
}

int kaillera_retryconnect_download_state(void* outBuffer, int bufferCap, int* out_frame_index) {
	int frameIndex = 0, size = 0;
	void* data = n02_replays_download_state(g_session_id, &frameIndex, &size);
	if (data == NULL)
		return -1;

	int n = min(size, bufferCap);
	memcpy(outBuffer, data, n);
	free(data);

	g_reader.seek_to_frame(frameIndex);
	if (out_frame_index) *out_frame_index = frameIndex;
	return n;
}

int kaillera_retryconnect_no_memcard() {
	// A replay without the marker is from before it existed: with memory card.
	return g_reader.detect_memcard_marker() > 0 ? 1 : 0;
}

bool kaillera_retryconnect_mconline(char sha[2][65]) {
	memset(sha, 0, 2 * 65);
	return g_reader.detect_mconline_marker(sha);
}

int kaillera_retryconnect_multitap() {
	// A replay without the marker is from before it existed: multitap off.
	return g_reader.detect_multitap_marker() > 0 ? 1 : 0;
}

int kaillera_retryconnect_get_frame_index() {
	if (!g_active)
		return -1;
	return g_reader.frame_index();
}

int kaillera_retryconnect_get_total_frames() {
	if (!g_active)
		return -1;
	return g_total_frames;
}

void kaillera_retryconnect_seek_local(int frame_index) {
	if (!kaillera_retryconnect_can_control())
		return;
	g_reader.seek_to_frame(frame_index);
}
