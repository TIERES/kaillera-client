/******************************************************************************
***N***N**Y***Y**X***X*********************************************************
***NN**N***Y*Y****X*X**********************************************************
***N*N*N****Y******X***********************************************************
***N**NN****Y*****X*X************************ Make Date  : Jul 01, 2007 *******
***N***N****Y****X***X*********************** Last Update: Jul 01, 2007 *******
******************************************************************************/
#pragma once

#include <memory.h>
#include <limits.h>

#ifndef min
#define min(a,b) ((a<b)? a:b)
#endif

#ifndef max
#define max(a,b) ((a>b)? a:b)
#endif

///////////////////////////////////////////////////////////////////////////////
enum INSTRUCTION{
	INVDNONE, USERLEAV, USERJOIN, USERLOGN, LONGSUCC, SERVPING, USERPONG, PARTCHAT,
	GAMECHAT, TMOUTRST, GAMEMAKE, GAMRLEAV, GAMRJOIN, GAMRSLST, GAMESTAT, GAMRKICK,
	GAMESHUT, GAMEBEGN, GAMEDATA, GAMCDATA, GAMRDROP, GAMRSRDY, LOGNSTAT, MOTDLINE,
	RETRYCON
};
/////////////////////////////////////////////////////////////////////////////*/

//0x00
#define INSTRUCTION_CLNTSKIP INVDNONE
#define INSTRUCTION_USERLEAV USERLEAV
#define INSTRUCTION_USERJOIN USERJOIN
#define INSTRUCTION_USERLOGN USERLOGN
#define INSTRUCTION_LONGSUCC LONGSUCC
#define INSTRUCTION_SERVPING SERVPING
#define INSTRUCTION_USERPONG USERPONG
#define INSTRUCTION_PARTCHAT PARTCHAT
#define INSTRUCTION_GAMECHAT GAMECHAT
#define INSTRUCTION_TMOUTRST TMOUTRST
#define INSTRUCTION_GAMEMAKE GAMEMAKE
#define INSTRUCTION_GAMRLEAV GAMRLEAV
#define INSTRUCTION_GAMRJOIN GAMRJOIN
#define INSTRUCTION_GAMRSLST GAMRSLST
#define INSTRUCTION_GAMESTAT GAMESTAT
#define INSTRUCTION_GAMRKICK GAMRKICK
#define INSTRUCTION_GAMESHUT GAMESHUT
#define INSTRUCTION_GAMEBEGN GAMEBEGN
#define INSTRUCTION_GAMEDATA GAMEDATA
#define INSTRUCTION_GAMCDATA GAMCDATA
#define INSTRUCTION_GAMRDROP GAMRDROP
#define INSTRUCTION_GAMRSRDY GAMRSRDY
#define INSTRUCTION_LOGNSTAT LOGNSTAT
#define INSTRUCTION_MOTDCHAT MOTDLINE
//0x18 - opaque retry-connect relay (RetryConnect.kt on the server); subtype+payload are
//defined entirely client-side, see kaillera_core.cpp's "retry-connect" section.
#define INSTRUCTION_RETRYCON RETRYCON

// RETRYCON subtypes - carried in the message body as [subtype: 1 byte][payload_len: uint16 LE][payload].
// Flow: host picks a server-side replay -> RETRYCON_SELECT(session_id) tells everyone else to
// download that exact same file and start a synchronized group replay (each client feeds its own
// downloaded .krec into kailleraModifyPlayValues() instead of the real controller). The host
// navigates that replay using RetroArch's own native Pause key (repeatable - pause/resume as many
// times as needed) and, once satisfied, a dedicated "go live" key (Enter, only while paused) -
// RETRYCON_CONTROL relays whichever of those just happened to everyone else, so their local
// RetroArch instance mirrors it (see kcore/kaillera_retryconnect.h).
#define RETRYCON_SELECT  1  // payload: session_id, NOT NUL-terminated (length given by payload_len)
#define RETRYCON_CONTROL 2  // payload: [action: 1 byte][frame_index: int32 LE] - see RC_ACTION_*
#define RETRYCON_NAK     3  // payload: none - "can't resume" (download failed, no local recording, ...)
#define RETRYCON_REQUEST 4  // payload: session_id, '\0', the replay's date/time - a player who isn't the
                            // room's owner picked the replay (Walter, 2026-12-03): the owner starts it
                            // exactly as if it had picked it (kaillera_retryconnect_host_select()) and
                            // keeps the controls; everyone else ignores it. An older owner ignores it too.
#define RETRYCON_TRACK   5  // payload: [frames: int32 LE][hash: uint64 LE] - the host's saved-point input
                            // count and hash right before its GO_LIVE (= what its stream holds); the others
                            // take them at the GO_LIVE, so their saved points match the resumed match's
                            // replay too (see kaillera_retryconnect.cpp).
// The choice of the point (Walter, 2026-12-08): a SELECT from a host that has it carries "\0" and
// the chooser's nick after the session id, and a REQUEST from such a player "\0P" after the
// date/time - older PCs read up to the first '\0' and keep the old flow (no list, the newest point).
#define RETRYCON_POINTS  6  // payload: [count: 1][count x (frame: int32 LE, ResumeClock: 12 bytes)] - this
                            // PC's saved points for the replay just opened (every PC sends it, even 0)
#define RETRYCON_CHOICE  7  // payload: [frame: int32 LE, 0 = the replay's start][timeline: 1][supplier's
                            // nick, NUL-terminated] - the chooser's pick: the room's owner starts the game,
                            // the supplier sends that point (RC_ACTION_STATE_READY)

// RETRYCON_CONTROL actions (the payload's leading byte):
#define RC_ACTION_PAUSE     1  // host paused (RetroArch native pause) at frame_index - peers catch
                                // up to frame_index in their own local replay, then pause too
#define RC_ACTION_RESUME    2  // host resumed the recorded replay (still not live) from frame_index
#define RC_ACTION_GO_LIVE   3  // host committed (Enter, only valid while paused) - everyone switches
                                // from replay-driven input to the real controller from frame_index+1
#define RC_ACTION_REWIND_TO 4  // reserved - rewind support not implemented yet
#define RC_ACTION_STATE_READY 5 // host stopped fast-forwarding at frame_index and uploaded a
                                 // savestate for it (see n02_replays.h's upload/download_state) -
                                 // peers download+load that exact state and jump their own local
                                 // replay position to frame_index, instead of trying to reach it by
                                 // replaying frame-by-frame themselves (fast-forward is host-only and
                                 // purely local - real-time frame arrival isn't guaranteed to match
                                 // across different machines/cores). Implies pause, same as
                                 // RC_ACTION_PAUSE.
#define RC_ACTION_NEED_POINT 6  // host has no saved point for the chosen replay (see
                                 // kaillera_retryconnect.cpp) - a player whose PC saved one
                                 // uploads it and sends RC_ACTION_STATE_READY to everyone,
                                 // the host included. Never reaches RetroArch.
#define RC_ACTION_STATE_LOADED 7 // a player's PC loaded the state of frame_index (after a
                                 // STATE_READY). Only the host uses it: a Reconectar that opens
                                 // at the match's saved point goes live by itself once every
                                 // other PC has loaded it (kaillera_retryconnect_all_loaded()).
                                 // Never reaches RetroArch.
#define RC_ACTION_HOST_AT 8      // host: playing the replay (not paused), at frame_index - a few
                                 // times a second; the other PCs play along and fast-forward to
                                 // keep up (kailleraRetryConnectHostAt()). Never reaches
                                 // RetroArch as an action.

#pragma intrinsic(memcmp, memcpy, memset, strcat, strcmp, strcpy, strlen)


class k_instruction {
public:
	INSTRUCTION type: 8;
    char user[32];
	char * buffer;
    unsigned int buffer_len;
    unsigned int buffer_pos;
    
	k_instruction(){
        type = INVDNONE;
        user[0] = 0;
        buffer_pos = 0;
        buffer_len = 16;
        buffer = (char*)malloc(buffer_len);
        *buffer = 0x00;
    }

    ~k_instruction(){
        free (buffer);
    }

	    void clone(k_instruction * arg_0){
	        type = arg_0->type;
			strncpy(user, arg_0->user, 31);
			user[31] = 0;
	        buffer_len = arg_0->buffer_len;
	        buffer = (char*)malloc(buffer_len);
	        memcpy(buffer, arg_0->buffer, buffer_len);
	        buffer_pos = arg_0->buffer_pos;
	    }

    void ensure_sized(unsigned int arg_0){
        if (arg_0 > buffer_len) {
            for (;buffer_len < arg_0; buffer_len*=2);
            buffer = (char*)realloc(buffer, buffer_len);
        }
    }

    void set_username(char * arg_0){
        int p;
        strncpy(user, arg_0, (p=min((int)strlen(arg_0), 31)));
        user[p] = 0x00;
    }

    void store_bytes(const void * arg_0, int arg_4){
        ensure_sized(buffer_pos+arg_4);
        memcpy(buffer+buffer_pos, arg_0, arg_4);
        buffer_pos += arg_4;
    }

    void load_bytes(void * arg_0, unsigned int arg_4){
        if (buffer_pos != 0) {
            int p = min(arg_4, buffer_pos);
            memcpy(arg_0, buffer, p);
            buffer_pos -= p;
            memcpy(buffer, buffer+p, buffer_pos);
        }
    }

    void store_string(const char * arg_0){
        store_bytes(arg_0, (int)strlen(arg_0)+1);
    }

	    void load_str(char * arg_0, unsigned int arg_4){
			if (arg_0 == NULL || arg_4 == 0) {
				// Still consume the string bytes to keep the buffer aligned.
				unsigned int nul_pos = 0;
				while (nul_pos < buffer_pos && buffer[nul_pos] != 0)
					nul_pos++;
				unsigned int consume = (nul_pos < buffer_pos) ? (nul_pos + 1) : buffer_pos;
				char scratch[256];
				while (consume > 0) {
					unsigned int chunk = min((unsigned int)sizeof(scratch), consume);
					load_bytes(scratch, chunk);
					consume -= chunk;
				}
				return;
			}

			// Find the NUL terminator within the available buffer.
			unsigned int nul_pos = 0;
			while (nul_pos < buffer_pos && buffer[nul_pos] != 0)
				nul_pos++;

			// Consume the entire string (including its NUL if present) to keep parsing aligned.
			unsigned int consume = (nul_pos < buffer_pos) ? (nul_pos + 1) : buffer_pos;

			// Copy as much as fits (leaving room for NUL).
			unsigned int max_copy = arg_4 - 1;
			unsigned int to_copy = min(max_copy, consume);
			if (to_copy > 0)
				load_bytes(arg_0, to_copy);

			// Ensure NUL termination at the end of the destination buffer.
			arg_0[min(to_copy, max_copy)] = 0;

			// Skip any remaining bytes of the string that didn't fit in the destination.
			unsigned int remaining = consume - to_copy;
			char scratch[256];
			while (remaining > 0) {
				unsigned int chunk = min((unsigned int)sizeof(scratch), remaining);
				load_bytes(scratch, chunk);
				remaining -= chunk;
			}
	    }

    void store_int(const unsigned int x){
        store_bytes(&x, 4);
    }

	int load_int(){
        int x;
        load_bytes(&x,4);
        return x;
    }

    void store_short(const unsigned short x){
        store_bytes(&x, 2);
    }

    void store_char(const unsigned char x){
        store_bytes(&x, 1);
    }

    unsigned char load_char(){
        unsigned char x;
        load_bytes(&x,1);
        return x;
    }

    unsigned short load_short(){
        unsigned short x;
        load_bytes(&x,2);
        return x;
    }

    int write_to_message(char * arg_0, const unsigned int max_len){
        *arg_0 = type;
		int eax = (int)strlen(user) + 2;
        strcpy(arg_0 + 1, user);
		int ebx;
        memcpy(arg_0 + eax, buffer, ebx = min(max_len - eax, buffer_pos));
		return eax + ebx;
    }

	    void read_from_message(char * p_buffer, int p_buffer_len){
			if (p_buffer == NULL || p_buffer_len <= 0) {
				type = INVDNONE;
				user[0] = 0;
				buffer_pos = 0;
				if (buffer_len > 0)
					buffer[0] = 0;
				return;
			}

	        type = *(INSTRUCTION*)p_buffer++;
			p_buffer_len -= 1;
			
			const char* nul = (const char*)memchr(p_buffer, 0, (size_t)max(p_buffer_len, 0));
			if (!nul) {
				// Malformed (no NUL terminator for username).
				type = INVDNONE;
				user[0] = 0;
				buffer_pos = 0;
				if (buffer_len > 0)
					buffer[0] = 0;
				return;
			}

			unsigned int ul = (unsigned int)(nul - p_buffer);
			int px = min((int)ul, 31);
			
			memcpy(user, p_buffer, px);
			user[px] = 0;
			p_buffer += ul + 1;
			p_buffer_len -= (int)ul + 1;
			if (p_buffer_len < 0)
				p_buffer_len = 0;
			
	        ensure_sized((unsigned int)p_buffer_len);
	        if (p_buffer_len > 0)
	            memcpy(buffer, p_buffer, p_buffer_len);
			buffer_pos = p_buffer_len;
	    }
	};
