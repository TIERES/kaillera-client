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
#define RESUME_MARKS 16    // restore points marked (RetroArch keeps 6 at a time)
#define RESUME_KEEP  10    // newest games kept (one file each, ~1.5 MB packed)
#define RESUME_RECORD_MAX 509 // n02_stream_push_frame()'s length cap

// "KRP1": the header, then state + picture raw (~5 MB). "KRP2" (2026-12-03):
// the same header, then state + picture packed (common/n02_pack.h, ~25-30%)
// - and in a Reconectar that blob goes to WE Camp as it is. An older DLL
// doesn't know KRP2 and skips the file, as with another game's point.
#pragma pack(push, 1)
struct ResumeHeader {
	char magic[4];           // "KRP1" or "KRP2"
	int frame;               // input records consumed when it was taken
	unsigned long long hash; // ResumeHash() of those records
	int state_size;          // core_serialize() bytes...
	int image_size;          // ...then the picture + trailer (retroarch-k3's rc_state_image_t), maybe 0
	char game[128];
	long long saved_at;      // time()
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
static char g_track_file[64];

// The point found for the replay the host just chose.
static char g_resume_path[MAX_PATH];
static int g_resume_frame = -1;
static bool g_resume_taken = false;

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

// Keeps the newest RESUME_KEEP files (their names are the games' start times).
static void ResumePrune() {
	char names[64][64];
	int count = 0;
	WIN32_FIND_DATAA fd;
	HANDLE h = FindFirstFileA(RESUME_DIR "\\*.krp", &fd);
	if (h == INVALID_HANDLE_VALUE)
		return;
	do {
		if (count < 64 && strlen(fd.cFileName) < sizeof(names[0])) {
			strcpy(names[count], fd.cFileName);
			count++;
		}
	} while (FindNextFileA(h, &fd));
	FindClose(h);
	qsort(names, count, sizeof(names[0]), ResumeNameCompare);
	for (int i = 0; i < count - RESUME_KEEP; i++) {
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
	if (lt == NULL || strftime(g_track_file, sizeof(g_track_file), "%Y%m%d-%H%M%S.krp", lt) == 0)
		_snprintf(g_track_file, sizeof(g_track_file), "%lld.krp", (long long)t);
	g_track_file[sizeof(g_track_file) - 1] = 0;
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

// The file is written by a thread of its own: ~5 MB written on the game's
// thread every ~10 s made the game stutter (Batocera, 2026-11-30). The
// game's thread only copies it; one write at a time.
struct ResumeSaveJob {
	char path[MAX_PATH];
	char tmp[MAX_PATH];
	char file[64];
	ResumeHeader hd;
	char* data; // state, then picture
	int size;
};
static HANDLE g_save_thread = NULL;
// kailleraShutdown() already waited: the DLL is about to be unloaded, so a
// later save (Kaillera closed mid-game - RetroArch ends the game right after)
// is written right away instead of on a thread that would outlive it.
static bool g_save_inline = false;

static DWORD WINAPI ResumeSaveThread(LPVOID param) {
	ResumeSaveJob* job = (ResumeSaveJob*)param;
	// Packed here, off the game's thread (~0.5-1 s); raw (KRP1) if that fails.
	int packedSize = 0;
	char* packed = (char*)n02_pack(job->data, job->size, N02_PACK_LEVEL_DISK, &packedSize);
	if (packed != NULL) {
		free(job->data);
		job->data = packed;
		job->size = packedSize;
		memcpy(job->hd.magic, "KRP2", 4);
	}
	CreateDirectoryA("records", 0);
	CreateDirectoryA(RESUME_DIR, 0);
	HANDLE f = CreateFileA(job->tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (f != INVALID_HANDLE_VALUE) {
		DWORD w1 = 0, w2 = 0;
		bool ok = WriteFile(f, &job->hd, sizeof(job->hd), &w1, NULL) && w1 == sizeof(job->hd)
			&& WriteFile(f, job->data, (DWORD)job->size, &w2, NULL) && w2 == (DWORD)job->size;
		CloseHandle(f);
		if (ok && MoveFileExA(job->tmp, job->path, MOVEFILE_REPLACE_EXISTING)) {
			// A new game's first point: the right moment to drop the oldest files.
			static char s_pruned_for[64];
			if (strcmp(s_pruned_for, job->file) != 0) {
				strcpy(s_pruned_for, job->file);
				ResumePrune();
			}
		} else {
			DeleteFileA(job->tmp);
		}
	}
	free(job->data);
	free(job);
	return 0;
}

// No write running (a finished one is released).
static bool ResumeWriterIdle() {
	if (g_save_thread == NULL)
		return true;
	if (WaitForSingleObject(g_save_thread, 0) == WAIT_TIMEOUT)
		return false;
	CloseHandle(g_save_thread);
	g_save_thread = NULL;
	return true;
}

void kaillera_resume_wait() {
	if (g_save_thread != NULL) {
		WaitForSingleObject(g_save_thread, 15000);
		CloseHandle(g_save_thread);
		g_save_thread = NULL;
	}
	g_save_inline = true;
}

bool kaillera_resume_save(int frame, const void* state, int state_size, const void* image, int image_size) {
	if (g_track_frames < 0 || frame <= 0 || state == NULL || state_size <= 0 || image_size < 0)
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
	if (!ResumeWriterIdle())
		return false; // the previous point is still being written - the next one comes in ~10 s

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

	memcpy(job->hd.magic, "KRP1", 4);
	job->hd.frame = frame;
	job->hd.hash = e->hash;
	job->hd.state_size = state_size;
	job->hd.image_size = image_size;
	memcpy(job->hd.game, g_track_game, sizeof(job->hd.game));
	job->hd.saved_at = (long long)time(0);
	strcpy(job->file, g_track_file);
	_snprintf(job->path, sizeof(job->path), RESUME_DIR "\\%s", g_track_file);
	job->path[sizeof(job->path) - 1] = 0;
	_snprintf(job->tmp, sizeof(job->tmp), "%s.tmp", job->path);
	job->tmp[sizeof(job->tmp) - 1] = 0;

	if (g_save_inline) {
		ResumeSaveThread(job);
		return true;
	}
	g_save_thread = CreateThread(NULL, 0, ResumeSaveThread, job, 0, NULL);
	if (g_save_thread == NULL) {
		free(job->data);
		free(job);
		return false;
	}
	return true;
}

// Host, right after the replay was opened: the newest saved point whose frame
// count and input hash match this replay. Sets g_resume_*.
static void FindResumePoint() {
	struct Candidate {
		char path[MAX_PATH];
		int frame;
		unsigned long long hash;
	};
	static Candidate cands[32];
	int count = 0, max_frame = 0;

	g_resume_frame = -1;
	g_resume_path[0] = 0;
	g_resume_taken = false;
	if (g_total_frames <= 0)
		return;

	WIN32_FIND_DATAA fd;
	HANDLE h = FindFirstFileA(RESUME_DIR "\\*.krp", &fd);
	if (h == INVALID_HANDLE_VALUE)
		return;
	do {
		if (count >= 32)
			break;
		char path[MAX_PATH];
		_snprintf(path, sizeof(path), RESUME_DIR "\\%s", fd.cFileName);
		path[sizeof(path) - 1] = 0;
		HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
		if (f == INVALID_HANDLE_VALUE)
			continue;
		ResumeHeader hd;
		DWORD got = 0;
		BOOL rd = ReadFile(f, &hd, sizeof(hd), &got, NULL);
		CloseHandle(f);
		hd.game[sizeof(hd.game) - 1] = 0;
		if (!rd || got != sizeof(hd)
				|| (memcmp(hd.magic, "KRP1", 4) != 0 && memcmp(hd.magic, "KRP2", 4) != 0)
				|| hd.frame <= 0 || hd.frame >= g_total_frames || hd.state_size <= 0
				|| strcmp(hd.game, g_reader.gameName) != 0)
			continue;
		strcpy(cands[count].path, path);
		cands[count].frame = hd.frame;
		cands[count].hash = hd.hash;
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
		for (int i = 0; i < count; i++) {
			if (cands[i].frame == scan.frame_index() && cands[i].hash == hash && cands[i].frame > g_resume_frame) {
				g_resume_frame = cands[i].frame;
				strcpy(g_resume_path, cands[i].path);
			}
		}
	}
	scan.close(); // not owning - g_reader's buffer stays

	if (g_resume_frame > 0 && kaillera_retryconnect_can_control()) {
		int at = g_resume_frame / 60, left = (g_total_frames - g_resume_frame) / 60;
		kaillera_core_debug("Reconectar: ponto salvo desta partida aos %d:%02d do replay (%d s antes do fim) - o replay abre direto nele.",
			at / 60, at % 60, left);
	}
}

#define RESUME_DATA_MAX (32 * 1024 * 1024) // state + picture, a sanity bound

// A saved point's file: its header, and the state + picture as stored -
// packed (n02_pack.h) in a KRP2 file, raw in a KRP1. malloc()'d; NULL if
// unreadable or damaged.
static char* ReadResumeFile(const char* path, ResumeHeader* hd, int* out_size) {
	*out_size = 0;
	HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (f == INVALID_HANDLE_VALUE)
		return NULL;
	DWORD got = 0;
	char* data = NULL;
	int size = 0;
	bool packed = false;
	if (ReadFile(f, hd, sizeof(*hd), &got, NULL) && got == sizeof(*hd)
			&& hd->state_size > 0 && hd->image_size >= 0
			&& (long long)hd->state_size + hd->image_size <= RESUME_DATA_MAX) {
		if (memcmp(hd->magic, "KRP1", 4) == 0) {
			size = hd->state_size + hd->image_size;
		} else if (memcmp(hd->magic, "KRP2", 4) == 0) {
			DWORD high = 0;
			DWORD low = GetFileSize(f, &high);
			if (low != INVALID_FILE_SIZE && high == 0 && low > sizeof(*hd) && low - sizeof(*hd) <= RESUME_DATA_MAX) {
				size = (int)(low - sizeof(*hd));
				packed = true;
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
	if (packed && !n02_pack_is_packed(data, size)) {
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
static void SupplyResumePoint(const char* host) {
	if (!g_active || kaillera_retryconnect_can_control() || g_resume_frame <= 0 || g_resume_taken)
		return;
	g_resume_taken = true;
	// As stored: a packed (KRP2) one goes up as it is, a raw one is packed on the way.
	ResumeHeader hd;
	int size = 0;
	char* data = ReadResumeFile(g_resume_path, &hd, &size);
	if (data == NULL)
		return;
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

// chooser: the player who picked the replay (a RETRYCON_REQUEST), NULL for this PC.
static bool HostSelect(const char* session_id, const char* when, const char* chooser) {
	char dest_path[2000];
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
	FindResumePoint();
	AnnounceReconnect(session_id);

	unsigned short len = (unsigned short)strlen(session_id);
	kaillera_retryconnect_send_select(session_id, len);
	// No saved point here: maybe another player's PC has one (SupplyResumePoint()).
	if (g_resume_frame <= 0)
		kaillera_retryconnect_send_control(RC_ACTION_NEED_POINT, 0);

	// The one line everyone in the room sees about this - see the
	// g_pending_announce comment above. Deferred a few seconds (see
	// kaillera_retryconnect_check_pending_announce()) rather than sent right
	// now, so it doesn't get buried under the room-join/game-start chatter
	// that fires around this same moment - lines up with about when the
	// peer's own auto-pause kicks in (retroarch-k3's
	// kailleraRetryConnectFrameTick()).
	char host_name[32];
	char when_fmt[24];
	if (chooser != NULL && chooser[0] != 0) {
		strncpy(host_name, chooser, sizeof(host_name) - 1);
		host_name[sizeof(host_name) - 1] = 0;
	} else {
		kaillera_get_username(host_name, sizeof(host_name));
	}
	FormatReplayWhen(when ? when : "", when_fmt, sizeof(when_fmt));
	_snprintf(g_pending_announce, sizeof(g_pending_announce), "CONTINUANDO PARTIDA: Replay selecionado por %s: %s", host_name, when_fmt);
	g_pending_announce[sizeof(g_pending_announce) - 1] = 0;
	g_pending_announce_deadline = p2p_GetTime() + 5000;
	if (g_pending_announce_deadline == 0)
		g_pending_announce_deadline = 1; // 0 is the "none pending" sentinel

	// Converge on the normal GAMEBEGN/GAMRSRDY handshake, exactly as the
	// "Start" button would - the group replay rides on the same
	// kailleraModifyPlayValues() per-frame call that normal live play does,
	// it just sources its bytes differently (see
	// kaillera_retryconnect_modify_play_values() below).
	kaillera_start_game();
	return true;
}

bool kaillera_retryconnect_host_select(const char* session_id, const char* when) {
	return HostSelect(session_id, when, NULL);
}

bool kaillera_retryconnect_request(const char* session_id, const char* when) {
	if (kaillera_is_host())
		return kaillera_retryconnect_host_select(session_id, when);
	if (!SessionIdValid(session_id))
		return false;
	kaillera_retryconnect_send_request(session_id, when);
	kaillera_core_debug("Reconectar: replay escolhido - o PC do dono da sala comeca a partida e fica com os controles "
		"(sem ponto salvo, e ele quem acha o momento e aperta Enter). Se nada acontecer, o dono da sala esta numa versao "
		"anterior e precisa escolher o replay.");
	return true;
}

void kaillera_retryconnect_request_callback(char* fromUser, const char* session_id, const char* when) {
	// Only the room's owner starts a game - and not over one already running or starting.
	if (!kaillera_is_host() || g_active || kaillera_is_game_running() || !SessionIdValid(session_id))
		return;
	if (!HostSelect(session_id, when, fromUser)) {
		char msg[160];
		_snprintf(msg, sizeof(msg), "Reconectar: o replay que %s escolheu nao abriu no PC do dono da sala.", fromUser ? fromUser : "?");
		msg[sizeof(msg) - 1] = 0;
		kaillera_game_chat_send(msg);
	}
}

void kaillera_retryconnect_select_callback(char* fromUser, char* session_id) {
	char dest_path[2000];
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
	FindResumePoint(); // in case the host's PC has none (RC_ACTION_NEED_POINT)
	AnnounceReconnect(session_id);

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

void kaillera_retryconnect_control_callback(char* fromUser, int action, int frame_index) {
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
}

void kaillera_retryconnect_state_loaded(int frame_index) {
	// The host counts the others; after the go-live nobody is waiting.
	if (!g_active || kaillera_is_host())
		return;
	kaillera_retryconnect_send_control(RC_ACTION_STATE_LOADED, frame_index);
}

bool kaillera_retryconnect_all_loaded(int frame_index) {
	if (!kaillera_retryconnect_can_control() || g_numplayers <= 0)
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
