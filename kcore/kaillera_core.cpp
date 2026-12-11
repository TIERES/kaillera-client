
#include "kaillera_core.h"
#include "k_message.h"
#include "kaillera_retryconnect.h"
#include "../common/k_framecache.h"
#include "../common/n02_replays.h"
#include "../errr.h"
#include "../kailleraclient.h"
#include "../player.h"

#define KAILLERA_CONNECTION_RESP_MAX_DELAY 15000
#define KAILLERA_LOGIN_RESP_MAX_DELAY 10000
#define KAILLERA_GAME_LOSTCON_TIMEOUT 10000
#define KAILLERA_TIMEOUT_RESET 60000
#define KAILLERA_TIMEOUT_NETSYNC 120000
#define KAILLERA_TIMEOUT_NETSYNC_RETR_INTERVAL 5000

extern int PACKETLOSSCOUNT;
extern int kaillera_spoof_ping;  // 0 = auto (no spoofing), >0 = spoof ping in ms
extern int kaillera_30fps_mode;  // 0 = normal, 1 = halve delay for 30fps ROMs
static bool kaillera_spoofing = false;  // Set during connect based on kaillera_spoof_ping

typedef struct {
	k_message * connection;
	int frameno;
	int dframeno;
	int throughput;
	int pps;
	int REQDATALEN;
	int DATALEN;
	k_framecache USERDATA;
	oslist<char*, 256> kaillera_incoming_data_cache;
	oslist<char*, 256> kaillera_gv_queue;
	int playerno;
	int PORT;
	char IP[128];
	char APP[128];
	char GAME[128];
	char USERNAME[32];
	char conset;
	int USERSTAT; //0 = dc; 1 = connected; 2 = logged in; 3 = in game
	int PLAYERSTAT; //0 = idle; 1 = netsync; 2 = playing
	bool owner;
	bool game_id_requested;
	unsigned int game_id;
	bool user_id_requested;
	bool leave_game_requested;
	unsigned short user_id;
		int tmoutrsttime;
		bool pending_spoof_announce;
		int spoof_announce_time;
	} KAILLERAC_;

KAILLERAC_ KAILLERAC;

// Helper function to send a pong response
static void SendPong() {
	if (!KAILLERAC.connection) return;
	k_instruction pong;
	pong.type = USERPONG;
	int x = 0;
	while(x < 4)
		pong.store_int(x++);
	KAILLERAC.connection->send_instruction(&pong);
}

void kaillera_print_core_status(){
	kaillera_core_debug("USS/PS: %i/%i", KAILLERAC.USERSTAT, KAILLERAC.PLAYERSTAT);
	kaillera_core_debug("ICACHE: %i - %i", KAILLERAC.kaillera_incoming_data_cache.length, KAILLERAC.kaillera_gv_queue.length);
}

//void __cdecl kprintf(char * arg_0, ...);

bool kaillera_core_initialized = false;
static volatile bool kaillera_step_active = false;

// k_message::hold_holes - a live game (not retry-connect's replay phase, whose control
// messages have their own retries): a missing server message is waited for instead of
// skipped, see KMSG_GAME_HOLE_DROP_MS.
static bool kaillera_live_game_holds_holes() {
	return KAILLERAC.PLAYERSTAT == 2 && !kaillera_retryconnect_active();
}

void p2p_InitializeTime();
int p2p_GetTime();


bool kaillera_is_connected(){
	return KAILLERAC.USERSTAT > 0;
}
bool kaillera_is_host(){
	return KAILLERAC.owner;
}
void kaillera_get_username(char* out, int cap){
	if (cap <= 0) return;
	strncpy(out, KAILLERAC.USERNAME, cap - 1);
	out[cap - 1] = 0;
}
unsigned int kaillera_get_game_id(){
	return KAILLERAC.game_id;
}
int kaillera_get_frames_count(){
	return KAILLERAC.frameno;
}
int kaillera_get_delay(){
	return KAILLERAC.dframeno;
}

bool kaillera_core_cleanup(){
	//kprintf(__FILE__ ":%i", __LINE__);
	n02_TRACE();
	if (kaillera_core_initialized){
		// Null the pointer before deleting so the other thread
		// sees NULL if it races past the KAILLERA_CORE_INITIALIZED check.
		k_message* conn = KAILLERAC.connection;
		KAILLERAC.connection = 0;
		// Wait for any in-flight kaillera_step() to finish before
		// freeing the connection (it may be inside check_sockets which
		// blocks up to 200ms).
		while (kaillera_step_active)
			Sleep(10);
		if (conn)
			delete conn;

		while (KAILLERAC.kaillera_incoming_data_cache.length>0) {
			free(KAILLERAC.kaillera_incoming_data_cache[0]);
			KAILLERAC.kaillera_incoming_data_cache.removei(0);
		}

		while (KAILLERAC.kaillera_gv_queue.length>0) {
			free(KAILLERAC.kaillera_gv_queue[0]);
			KAILLERAC.kaillera_gv_queue.removei(0);
		}

		kaillera_core_initialized = false;
	}

	// Always reset state on cleanup
	KAILLERAC.USERSTAT = 0;
	KAILLERAC.PLAYERSTAT = -1;
	KAILLERAC.game_id_requested = false;
	KAILLERAC.user_id_requested = false;
	KAILLERAC.leave_game_requested = false;
	KAILLERAC.pending_spoof_announce = false;

	return true;
}

bool kaillera_disconnect(char * quitmsg){
	n02_TRACE();
	// Send leave message if connected and logged in
	if (KAILLERAC.USERSTAT > 1 && KAILLERAC.connection) {
		k_instruction ls;
		ls.type = USERLEAV;
		ls.store_short(-1);
		ls.store_string(quitmsg);
		// USERLEAV is a single fire-and-forget UDP packet sent right before
		// the caller tears down the connection (kaillera_core_cleanup()) -
		// there's no chance for the usual retransmission cache to resend it
		// if it's lost. Send it a few times back-to-back so a single dropped
		// packet doesn't leave a ghost session on the server that blocks a
		// quick reconnect (e.g. right after using the lobby's "Watch" menu).
		for (int i = 0; i < 3; i++) {
			KAILLERAC.connection->send_instruction(&ls);
			if (i < 2)
				Sleep(20);
		}
	}
	// Always reset state
	KAILLERAC.USERSTAT = 0;
	KAILLERAC.PLAYERSTAT = -1;
	return true;
}


void kaillera_set_spoof_ping(int spoof_ping_ms) {
	if (spoof_ping_ms > 0 && spoof_ping_ms < 1000) {
		kaillera_spoof_ping = spoof_ping_ms;
		kaillera_spoofing = true;
		kaillera_core_debug("Ping spoofing set to %dms", spoof_ping_ms);
	} else {
		kaillera_spoof_ping = 0;
		kaillera_spoofing = false;
	}
}

bool kaillera_core_initialize(int port, char * appname, char * username, char connection_setting){
	p2p_InitializeTime();

	if (kaillera_core_initialized) kaillera_core_cleanup();

	// Reset all state
	KAILLERAC.USERSTAT = 0;
	KAILLERAC.PLAYERSTAT = -1;
	KAILLERAC.game_id_requested = false;
	KAILLERAC.user_id_requested = false;
	KAILLERAC.leave_game_requested = false;
	KAILLERAC.pending_spoof_announce = false;
	KAILLERAC.owner = false;

	KAILLERAC.PORT = port;
	KAILLERAC.conset = connection_setting;

	strncpy(KAILLERAC.APP, (appname != NULL) ? appname : "", sizeof(KAILLERAC.APP) - 1);
	KAILLERAC.APP[sizeof(KAILLERAC.APP) - 1] = 0;
	strncpy(KAILLERAC.USERNAME, (username != NULL) ? username : "", sizeof(KAILLERAC.USERNAME) - 1);
	KAILLERAC.USERNAME[sizeof(KAILLERAC.USERNAME) - 1] = 0;

	KAILLERAC.connection = new k_message;
	KAILLERAC.connection->hold_holes = kaillera_live_game_holds_holes;
	if (!KAILLERAC.connection->initialize(KAILLERAC.PORT)){
		delete KAILLERAC.connection;
		KAILLERAC.connection = 0;
		return false;
	}
	KAILLERAC.PORT = KAILLERAC.connection->get_port();

	KAILLERAC.kaillera_incoming_data_cache.clear();
	KAILLERAC.kaillera_gv_queue.clear();

	kaillera_core_initialized = true;

	return true;
}

int kaillera_core_get_port(){
	return KAILLERAC.PORT;
}

bool kaillera_core_connect(char * ip, int port){
	
	if (ip == NULL)
		return false;

	kaillera_core_debug("Connecting to %s:%i", ip, port);
	
	strncpy(KAILLERAC.IP, (ip != NULL) ? ip : "", sizeof(KAILLERAC.IP) - 1);
	KAILLERAC.IP[sizeof(KAILLERAC.IP) - 1] = 0;
	
	k_socket ksock;
	ksock.initialize(0, 2048);
	
	if (ksock.set_address(ip, port)){
		ksock.send("HELLO0.83", 10);
		
		DWORD tout = p2p_GetTime();
		
		while ((!k_socket::check_sockets(0, 100) || !ksock.has_data()) && p2p_GetTime() - tout < KAILLERA_CONNECTION_RESP_MAX_DELAY);
		
		if (ksock.has_data()) {
			
				char srsp[257];
				srsp[0] = 0;
				int srspl = 256;
				sockaddr_in addr;
			
			kaillera_core_debug("server replied");
			
				if (ksock.check_recv(srsp, &srspl, false, &addr)) {
					if (srspl < 0)
						srspl = 0;
					if (srspl > 256)
						srspl = 256;
					srsp[srspl] = 0;

					if (srspl >= 9 && strncmp("HELLOD00D", srsp, 9) == 0) {
						
						kaillera_core_debug("logging in");
						
						int server_port = atoi(srsp + 9);
						if (server_port <= 0 || server_port > 65535) {
							kaillera_error_callback("error connecting to server");
							return false;
						}
						addr.sin_port = htons((u_short)server_port);
						KAILLERAC.connection->set_addr(&addr);
						KAILLERAC.USERSTAT = 1;
						KAILLERAC.PLAYERSTAT = -1;
					
					k_instruction ki;
					ki.type = USERLOGN;
					ki.store_string(KAILLERAC.APP);
					ki.store_char(KAILLERAC.conset);
					ki.set_username(KAILLERAC.USERNAME);
					
					KAILLERAC.connection->send_instruction(&ki);

					// Ping spoofing: send 4 delayed pongs to make server think we have higher latency
					// This allows us to control what frame delay the server calculates for us
					if (kaillera_spoofing && kaillera_spoof_ping > 0) {
						kaillera_core_debug("Ping spoofing enabled: %dms delay", kaillera_spoof_ping);
						Sleep(kaillera_spoof_ping);
						SendPong();
						Sleep(kaillera_spoof_ping);
						SendPong();
						Sleep(kaillera_spoof_ping);
						SendPong();
						Sleep(kaillera_spoof_ping);
						SendPong();
					}

					return true;
					}
				} else {
					if (strcmp("TOO", srsp) == 0) {
						kaillera_error_callback("Server is full");
					} else {
						kaillera_error_callback("error connecting to server");
					//protocol different or unrecognized protocol
				}
			}
		}
		
		return false;
	}
	return false;
}

void kaillera_ProcessGeneralInstruction(k_instruction * ki) {
	n02_TRACE();
	switch (ki->type) {
	case USERJOIN:
		{
			unsigned short id = ki->load_short();
			int ping = ki->load_int();
			int conn = ki->load_char();
			// The server announces our own join right after the login burst's ServerStatus
			// (LONGSUCC). If that ServerStatus was lost and k_message skipped the hole, this is
			// the first proof the login went through - without it USERSTAT would stay at 1 and
			// chat, game creation and the TMOUTRST keepalive would all stay disabled.
			if (KAILLERAC.USERSTAT == 1 && _stricmp(ki->user, KAILLERAC.USERNAME) == 0) {
				KAILLERAC.USERSTAT = 2;
				KAILLERAC.tmoutrsttime = p2p_GetTime();
				kaillera_core_debug("Login confirmed by own join (server status was lost)");
			}
			kaillera_user_join_callback(ki->user, ping, id, conn);
			break;
		}
	case USERLEAV:
		{
			unsigned short id = ki->load_short();
			char quitmsg[128];
			ki->load_str(quitmsg, 128);
			kaillera_user_leave_callback(ki->user, quitmsg, id);
			break;
		}
	case GAMEMAKE:
		{
			//kaillera_core_debug("GAMEMAKE");

			char gname[128];
			ki->load_str(gname, 128);
			char emulator[128];
			ki->load_str(emulator, 128);
			unsigned int id = ki->load_int();
			
			kaillera_game_create_callback(gname, id, emulator, ki->user);
			
			if (KAILLERAC.game_id_requested) {
				KAILLERAC.game_id = id;
				if (strcmp(gname, KAILLERAC.GAME)==0 && strcmp(emulator, KAILLERAC.APP)==0 && strcmp(ki->user, KAILLERAC.USERNAME)==0) {
					KAILLERAC.game_id_requested = false;
					KAILLERAC.user_id_requested = true;
					
					KAILLERAC.USERSTAT = 3;
					KAILLERAC.PLAYERSTAT = 0;
					
					kaillera_user_game_create_callback();
				}
			}
			break;
		}
	case INSTRUCTION_GAMESTAT:
		{
			unsigned int id = ki->load_int();
			char status = ki->load_char();
			int players = ki->load_char();
			int maxplayers = ki->load_char();
			kaillera_game_status_change_callback(id, status, players, maxplayers);
			break;
		}
	case INSTRUCTION_GAMESHUT:
		{
			unsigned int id = ki->load_int();
			kaillera_game_close_callback(id);
			if (id==KAILLERAC.game_id){
				kaillera_user_game_closed_callback();
				kaillera_end_game_callback();
				KAILLERAC.USERSTAT = 2;
				KAILLERAC.PLAYERSTAT = -1;
			}
			break;
		}
	case GAMEBEGN:
		{
			if (KAILLERAC.leave_game_requested) {
				kaillera_core_debug("Ignoring GAMEBEGN (leave requested)");
				break;
			}
			//KAILLERAC.USERSTAT = 3;
			KAILLERAC.PLAYERSTAT = 1;
			KAILLERAC.throughput = ki->load_short();
			KAILLERAC.dframeno = (KAILLERAC.throughput + 1) * KAILLERAC.conset - 1;

			// Halve delay for 30fps ROMs (new emulators call MPV at 30fps instead of 60fps)
			if (kaillera_30fps_mode && KAILLERAC.dframeno > 1) {
				int original = KAILLERAC.dframeno;
				KAILLERAC.dframeno = (KAILLERAC.dframeno + 1) / 2;  // Round up
				kaillera_core_debug("30fps mode: halved delay from %i to %i frames", original, KAILLERAC.dframeno);
			}

			// Skip during retry-connect: this is normally useful diagnostic
			// info, but retry-connect replaces it with a single clean
			// "CONTINUANDO PARTIDA: ..." line instead (see
			// kaillera_retryconnect_host_select()/select_callback()) - no
			// reason to also clutter the room chat with raw protocol
			// numbers nobody asked to resume a match needs to see.
			if (!kaillera_retryconnect_active())
				kaillera_core_debug("Server says: delay is %i frames (throughput=%i, conset=%i)",
					KAILLERAC.dframeno, KAILLERAC.throughput, KAILLERAC.conset);

			KAILLERAC.playerno = ki->load_char();
			int players = ki->load_char();
			kaillera_game_callback(0, KAILLERAC.playerno, players);
			break;
		}
	case GAMRSLST:
		{
			//kaillera_core_debug("GAMRSLST");

			if (!KAILLERAC.owner)
				kaillera_user_game_joined_callback();

			KAILLERAC.USERSTAT = 3;
			KAILLERAC.PLAYERSTAT = 0;
			int numplayers = ki->load_int();
			for (int x=0; x < numplayers; x++) {
				char name[32];
				ki->load_str(name, 32);
				int ping = ki->load_int();
				unsigned short id = ki->load_short();
				int conn = ki->load_char();
				kaillera_player_add_callback(name, ping, id, conn);
			}

			// Schedule ping spoof announcement when joining game (delayed to avoid flood control)
			if (kaillera_spoofing && kaillera_spoof_ping > 0) {
				KAILLERAC.pending_spoof_announce = true;
				KAILLERAC.spoof_announce_time = p2p_GetTime() + 2000;
			}
			break;
		}
	case GAMRJOIN:
		{
			//kaillera_core_debug("GAMRJOIN");
			ki->load_int();
			char username[32];
			ki->load_str(username, 32);					
			int ping = ki->load_int();					
			unsigned short uid = ki->load_short();
			char connset = ki->load_char();

			kaillera_player_joined_callback(username, ping, uid, connset);

			if (KAILLERAC.user_id_requested) {
				KAILLERAC.user_id = uid;
				if (KAILLERAC.conset == connset && strcmp(username, KAILLERAC.USERNAME)==0) {
					KAILLERAC.user_id_requested = false;
					KAILLERAC.USERSTAT = 3;
					KAILLERAC.PLAYERSTAT = 0;
				}
			}
			break;
		}
	case GAMRLEAV:
		{
			unsigned short id;
			kaillera_player_left_callback(ki->user, id = ki->load_short());
			if (id==KAILLERAC.user_id && !KAILLERAC.leave_game_requested) {
				kaillera_user_kicked_callback();
				KAILLERAC.USERSTAT = 2;
				KAILLERAC.PLAYERSTAT = -1;
			}
			break;
		}
	case GAMRDROP:
		{
			int gdpl = ki->load_char();
			if (KAILLERAC.playerno == gdpl) {
				KAILLERAC.USERSTAT = 3;
				KAILLERAC.PLAYERSTAT = 0;
				kaillera_end_game_callback();
				// Don't call dropped callback here for local player -
				// already called in kaillera_game_drop() before sending
			} else {
				// Only notify for remote players dropping
				kaillera_player_dropped_callback(ki->user, gdpl);
				// Reconectar: the host left before going live - the attempt
				// is over here too (kailleraRetryConnectPoll() gets a paused
				// RetroArch to notice, see kailleraclient.cpp).
				if (kaillera_retryconnect_host_dropped(ki->user))
					kaillera_end_game_callback();
			}
			break;
		}
	case RETRYCON:
		{
			unsigned char subtype = ki->load_char();
			unsigned short payload_len = ki->load_short();
			switch (subtype) {
			case RETRYCON_SELECT:
				{
					// "session_id" or, from a host with the points list, "session_id\0chooser".
					char payload[64 + 32];
					unsigned int n = min((unsigned int)payload_len, (unsigned int)sizeof(payload) - 1);
					ki->load_bytes(payload, n);
					payload[n] = 0;
					char session_id[64];
					strncpy(session_id, payload, sizeof(session_id) - 1);
					session_id[sizeof(session_id) - 1] = 0;
					const char* chooser = payload + strlen(payload) + 1;
					if (chooser > payload + n)
						chooser = payload + n; // none
					kaillera_retryconnect_select_callback(ki->user, session_id, chooser);
					break;
				}
			case RETRYCON_CONTROL:
				{
					unsigned char action = ki->load_char();
					int frame_index = 0;
					ki->load_bytes(&frame_index, sizeof(frame_index));
					kaillera_retryconnect_control_callback(ki->user, action, frame_index);
					break;
				}
			case RETRYCON_NAK:
				kaillera_retryconnect_nak_callback(ki->user);
				break;
			case RETRYCON_REQUEST:
				{
					// "session_id\0when"
					char payload[160];
					unsigned int n = min((unsigned int)payload_len, (unsigned int)sizeof(payload) - 1);
					ki->load_bytes(payload, n);
					payload[n] = 0;
					const char* when = payload + strlen(payload) + 1;
					if (when > payload + n)
						when = payload + n; // no date/time sent
					// "...\0P": the requester's version lists the points for it to pick.
					const char* flags = when + strlen(when) + 1;
					bool choose = flags < payload + n && flags[0] == 'P';
					kaillera_retryconnect_request_callback(ki->user, payload, when, choose);
					break;
				}
			case RETRYCON_POINTS:
				{
					unsigned char payload[1 + 8 * 16];
					unsigned int n = min((unsigned int)payload_len, (unsigned int)sizeof(payload));
					ki->load_bytes(payload, n);
					kaillera_retryconnect_points_callback(ki->user, payload, (int)n);
					break;
				}
			case RETRYCON_CHOICE:
				{
					// [frame int32][timeline 1][supplier nick, NUL-terminated]
					char payload[4 + 1 + 32];
					unsigned int n = min((unsigned int)payload_len, (unsigned int)sizeof(payload) - 1);
					ki->load_bytes(payload, n);
					payload[n] = 0;
					if (n >= 5) {
						int frame = 0;
						memcpy(&frame, payload, sizeof(frame));
						kaillera_retryconnect_choice_callback(ki->user, frame, payload[4] != 0, payload + 5);
					}
					break;
				}
			case RETRYCON_TRACK:
				{
					int frames = 0;
					unsigned long long hash = 0;
					if (payload_len >= sizeof(frames) + sizeof(hash)) {
						ki->load_bytes(&frames, sizeof(frames));
						ki->load_bytes(&hash, sizeof(hash));
						kaillera_retryconnect_track_callback(ki->user, frames, hash);
					}
					break;
				}
			}
			break;
		}
	case PARTCHAT:
		kaillera_chat_callback(ki->user, ki->buffer);
		break;
	case GAMECHAT:
		kaillera_game_chat_callback(ki->user, ki->buffer);
		break;
	case MOTDLINE:
		kaillera_motd_callback(ki->user, ki->buffer);
		break;				
	case LONGSUCC:
		{
			KAILLERAC.USERSTAT = KAILLERAC.USERSTAT == 1? 2:KAILLERAC.USERSTAT;
			int gameZ;
			int userZ;
			userZ = ki->load_int();
			gameZ = ki->load_int();
			int x;
			bool duplicateUsername = false;
			char duplicateName[32] = { 0 };
			//users
			for(x=0;x<userZ; x++) {
				char name[32];
				ki->load_str(name, 32);
				int ping = ki->load_int();
				int status = ki->load_char();
				unsigned short id = ki->load_short();
				int conn = ki->load_char();
				// This roster lists everyone already on the server before we
				// logged in (it never includes ourselves), so any name match
				// here means a real, pre-existing connection with the same
				// username - not us. Some Kaillera servers respond to that
				// by kicking the *existing* connection when a duplicate
				// login arrives, which can silently drop a user mid-game.
				// We can't undo that server-side, but we can stop making it
				// worse: refuse to proceed with a colliding name and send
				// ourselves back to nickname entry instead.
				if (!duplicateUsername && _stricmp(name, KAILLERAC.USERNAME) == 0) {
					duplicateUsername = true;
					strncpy(duplicateName, name, sizeof(duplicateName) - 1);
				}
				kaillera_user_add_callback(name, ping, status, id, conn);
			}
			if (duplicateUsername) {
				kaillera_duplicate_username_callback(duplicateName);
				break;
			}
			for(x=0;x<gameZ; x++) {
				char gname[128];
				ki->load_str(gname, 128);
				unsigned int id = ki->load_int();
				char emulator[128];
				ki->load_str(emulator, 128);
				char owner[32];
				ki->load_str(owner, 32);
				char users[20];
				ki->load_str(users, 20);
				int status = ki->load_char();
				kaillera_game_add_callback(gname, id, emulator, owner, users, status);
			}
			KAILLERAC.tmoutrsttime = p2p_GetTime();

			// Schedule ping spoof announcement (delayed to avoid flood control)
			if (kaillera_spoofing && kaillera_spoof_ping > 0) {
				KAILLERAC.pending_spoof_announce = true;
				KAILLERAC.spoof_announce_time = p2p_GetTime() + 2000;
			}
			break;
		}
	case SERVPING:
		{
			// Only respond to pings if not spoofing (spoofed pongs were sent during login)
			if (!kaillera_spoofing) {
				SendPong();
			}
			break;
		}
	case LOGNSTAT:
		{
			ki->load_short();
			char lsmsg[128];
			ki->load_str(lsmsg, 128);
			kaillera_login_stat_callback(lsmsg);
			break;
		}
	default:
		return;
	}
}

/////////////////////////////////////////////////

void kaillera_step(){
	n02_TRACE();//kprintf(__FILE__ ":%i", __LINE__);
	if (!KAILLERAC.connection) return;
	kaillera_step_active = true;
	if (!KAILLERAC.connection) { kaillera_step_active = false; return; }
	k_socket::check_sockets(0,200);
	while (KAILLERAC.connection && KAILLERAC.connection->has_data()){
		//kprintf(__FILE__ ":%i", __LINE__);
		k_instruction ki;
		sockaddr_in saddr;
		if (!KAILLERAC.connection) break;
		if (KAILLERAC.connection->receive_instruction(&ki, false, &saddr)){
			kaillera_ProcessGeneralInstruction(&ki);
		}
	}
	// Send pending ping spoof announcement after delay
	if (KAILLERAC.pending_spoof_announce && p2p_GetTime() >= KAILLERAC.spoof_announce_time) {
		KAILLERAC.pending_spoof_announce = false;
		// Calculate target frame delay from spoof ping: (spoof_ping + 8) / 16
		int target_delay = (kaillera_spoof_ping + 8) / 16;
		char spoof_msg[64];
		sprintf(spoof_msg, "Ping spoofing: %dms (target: %df)", kaillera_spoof_ping, target_delay);
		// Use game chat if in a game room, otherwise lobby chat
		if (KAILLERAC.USERSTAT == 3) {
			kaillera_game_chat_send(spoof_msg);
		} else {
			kaillera_chat_send(spoof_msg);
		}
	}
	if (KAILLERAC.USERSTAT > 1 && KAILLERAC.connection && p2p_GetTime() - KAILLERAC.tmoutrsttime > KAILLERA_TIMEOUT_RESET) {
		KAILLERAC.tmoutrsttime = p2p_GetTime();
		k_instruction trst;
		trst.type = TMOUTRST;
		KAILLERAC.connection->send_instruction(&trst);
		//kaillera_core_debug("TMOUTRST");
	}
	kaillera_step_active = false;
}

void kaillera_chat_send(char * text) {
	if (KAILLERAC.USERSTAT > 1 && KAILLERAC.connection) {
		k_instruction sgc;
		sgc.type = PARTCHAT;
		sgc.store_string(text);
		KAILLERAC.connection->send_instruction(&sgc);
	}
}
void kaillera_game_chat_send(char * text) {
	if (KAILLERAC.USERSTAT > 1 && KAILLERAC.connection) {
		k_instruction sgc;
		sgc.type = GAMECHAT;
		sgc.store_string(text);
		KAILLERAC.connection->send_instruction(&sgc);
	}
}


// --- retry-connect - transport only, see kaillera_retryconnect.cpp for the
// state machine that calls these and implements the *_callback functions
// dispatched above. ---
static void RetryConnectSend(unsigned char subtype, const void* payload, unsigned short payload_len) {
	if (!(KAILLERAC.USERSTAT > 1 && KAILLERAC.connection)) return;
	k_instruction kx;
	kx.type = RETRYCON;
	kx.store_char(subtype);
	kx.store_short(payload_len);
	if (payload_len > 0 && payload != NULL)
		kx.store_bytes(payload, payload_len);
	// The last 8 messages in each packet - see k_message::send_instruction(ki, ipm).
	KAILLERAC.connection->send_instruction(&kx, 8);
}

void kaillera_retryconnect_send_select(const char* session_id, unsigned short session_id_len) {
	RetryConnectSend(RETRYCON_SELECT, session_id, session_id_len);
}
void kaillera_retryconnect_send_control(int action, int frame_index) {
	unsigned char payload[1 + sizeof(int)];
	payload[0] = (unsigned char)action;
	memcpy(payload + 1, &frame_index, sizeof(frame_index));
	RetryConnectSend(RETRYCON_CONTROL, payload, sizeof(payload));
}
void kaillera_retryconnect_send_nak() {
	RetryConnectSend(RETRYCON_NAK, NULL, 0);
}
void kaillera_retryconnect_send_request(const char* session_id, const char* when) {
	// "session_id\0when\0P" - an older owner reads the date/time up to the
	// second '\0'; the "P" says this PC lists the points for its player to pick.
	char payload[160];
	int a = min((int)strlen(session_id), 63); // session ids are short ("<pid>-<epoch>")
	memcpy(payload, session_id, a);
	payload[a] = 0;
	int b = when ? min((int)strlen(when), (int)sizeof(payload) - a - 3) : 0;
	if (b > 0)
		memcpy(payload + a + 1, when, b);
	payload[a + 1 + b] = 0;
	payload[a + 2 + b] = 'P';
	RetryConnectSend(RETRYCON_REQUEST, payload, (unsigned short)(a + 3 + b));
}
void kaillera_retryconnect_send_points(const void* payload, unsigned short len) {
	RetryConnectSend(RETRYCON_POINTS, payload, len);
}
void kaillera_retryconnect_send_choice(int frame, bool timeline, const char* supplier) {
	char payload[4 + 1 + 32];
	memcpy(payload, &frame, sizeof(frame));
	payload[4] = timeline ? 1 : 0;
	int b = supplier ? min((int)strlen(supplier), 31) : 0;
	if (b > 0)
		memcpy(payload + 5, supplier, b);
	payload[5 + b] = 0;
	RetryConnectSend(RETRYCON_CHOICE, payload, (unsigned short)(6 + b));
}
void kaillera_retryconnect_send_track(int frames, unsigned long long hash) {
	unsigned char payload[sizeof(int) + sizeof(unsigned long long)];
	memcpy(payload, &frames, sizeof(frames));
	memcpy(payload + sizeof(frames), &hash, sizeof(hash));
	RetryConnectSend(RETRYCON_TRACK, payload, sizeof(payload));
}

// Non-blocking drain of any pending instructions - RETRYCON included, same
// dispatch as kaillera_step()'s loop above. Needed because kaillera_step()
// itself stops running once KSSDFA reaches "game running"
// (kailleraSelectServerDialog()'s state==2 branch only pumps window
// messages - see kailleraclient.cpp), so this is the only place retry-connect
// messages get processed once actual gameplay/replay is underway. Returns
// false immediately (no socket work at all) when there's no retry-connect
// session active, so this is a no-op for every normal match.
bool kaillera_retryconnect_pump() {
	if (!kaillera_retryconnect_active())
		return false;

	kaillera_retryconnect_check_pending_announce();

	// has_data() below only reflects whatever k_socket::check_sockets() (a
	// select() over every registered socket) last found, at whatever moment
	// something ELSE happened to call it - k_message::has_data() itself never
	// asks the OS anything. Every other reader of a connection's has_data()
	// in this codebase (kaillera_GameStartSequence()'s wait loop, the live
	// GAMEDATA loop) calls check_sockets() right beforehand for exactly this
	// reason; this function was the one place that didn't, so a packet could
	// sit fully arrived at the OS socket buffer completely invisible to us
	// for as long as retry-connect stayed on this path - a lost-looking
	// RETRYCON_CONTROL/STATE_READY/GO_LIVE that only ever "shows up" once
	// something unrelated (entering the post-GO_LIVE handshake, for one)
	// finally calls check_sockets() and surfaces the whole backlog at once.
	k_socket::check_sockets(0, 0);

	while (KAILLERAC.connection && KAILLERAC.connection->has_data()) {
		k_instruction ki;
		sockaddr_in saddr;
		if (!KAILLERAC.connection) break;
		if (KAILLERAC.connection->receive_instruction(&ki, false, &saddr))
			kaillera_ProcessGeneralInstruction(&ki);
	}

	// Unlike kaillera_GameStartSequence() and the live GAMEDATA loop (both in
	// this same file), nothing else in this function's call path ever calls
	// resend_message() - those are, in fact, the ONLY two call sites in the
	// entire codebase. A RETRYCON_CONTROL/SELECT/NAK packet this reliable-UDP
	// layer fails to get acknowledged on the first try (any ordinary dropped
	// UDP datagram, not unusual even on a LAN) would otherwise sit in the
	// output cache un-retransmitted for the rest of the retry-connect
	// session - it only gets flushed whenever something UNRELATED happens to
	// trigger a resend later (rejoining the game, going live and finally
	// reaching the live loop's own resend, etc.), which is exactly the
	// multi-*second*-to-multi-*minute* delayed "everything arrives in one
	// burst" delivery this project's testing kept running into. Mirror the
	// same periodic nudge those two call sites already use (resend every
	// KAILLERA_TIMEOUT_NETSYNC_RETR_INTERVAL) so a lost retry-connect packet
	// gets retransmitted on the same timescale a lost GAMEDATA/GAMRSRDY
	// packet already does.
	static DWORD s_last_resend = 0;
	DWORD now = p2p_GetTime();
	if (KAILLERAC.connection && (now - s_last_resend) > KAILLERA_TIMEOUT_NETSYNC_RETR_INTERVAL) {
		s_last_resend = now;
		KAILLERAC.connection->resend_message(8); // as many as RetryConnectSend() repeats
	}

	// Keepalive, same as kaillera_step()'s: that one stops running once the
	// game has started, and the replay phase sends no GAMEDATA either - the
	// only other thing a server counts as "still here" - so the server's
	// keepAliveTimeout (EmuLinker-K: 190s) dropped every player with "Ping
	// timeout" whenever the host took longer than that to go live (seen
	// 2026-09-28, both players at the same instant ~3.5 min in). Runs paused
	// too: RetroArch's paused tick polls kailleraRetryConnectPoll(), which
	// lands here.
	if (KAILLERAC.USERSTAT > 1 && KAILLERAC.connection && now - KAILLERAC.tmoutrsttime > KAILLERA_TIMEOUT_RESET) {
		KAILLERAC.tmoutrsttime = now;
		k_instruction trst;
		trst.type = TMOUTRST;
		KAILLERAC.connection->send_instruction(&trst);
	}

	// Re-check: a RETRYCON_CONTROL(GO_LIVE) or RETRYCON_NAK processed just
	// above may have cleared it.
	return kaillera_retryconnect_active();
}

// retry-connect GO_LIVE (host and peers alike): the live path's own
// input-delay frames (frameno < dframeno) must restart from zero - their
// alignment with the server's initial-delay padding, which only starts
// counting once the first live GAMEDATA arrives (the replay phase never sends
// any), depends on it. frameno is in practice still 0 here - the replay
// bypass in kaillera_modify_play_values() never touches it after
// kaillera_GameStartSequence() - so this only makes that explicit instead of
// incidental.
void kaillera_retryconnect_reset_live_frameno() {
	KAILLERAC.frameno = 0;
	KAILLERAC.USERDATA.reset();
}

void kaillera_kick_user (unsigned short id) {
	if (KAILLERAC.USERSTAT > 1 && KAILLERAC.connection) {
		k_instruction sgc;
		sgc.type = GAMRKICK;
		sgc.store_short(id);
		KAILLERAC.connection->send_instruction(&sgc);
	}
}

void kaillera_join_game(unsigned int id){
	if (!KAILLERAC.connection) return;

	KAILLERAC.game_id_requested = false;
	KAILLERAC.game_id = id;
	KAILLERAC.leave_game_requested = false;

	KAILLERAC.owner = false;

	k_instruction jog;
	jog.type = GAMRJOIN;
	jog.store_int(id);
	jog.store_char(0);
	jog.store_int(0);
	jog.store_short(-1);
	jog.store_char(KAILLERAC.conset);

	KAILLERAC.connection->send_instruction(&jog);
}
void kaillera_create_game(char * name) {
	if (!KAILLERAC.connection) return;

	strncpy(KAILLERAC.GAME, (name != NULL) ? name : "", sizeof(KAILLERAC.GAME) - 1);
	KAILLERAC.GAME[sizeof(KAILLERAC.GAME) - 1] = 0;
	KAILLERAC.game_id_requested = true;
	k_instruction cg;
	cg.type = GAMEMAKE;
	cg.store_string(name);
	cg.store_char(0);
	cg.store_int(-1);

	KAILLERAC.owner = true;

	KAILLERAC.connection->send_instruction(&cg);
}

void kaillera_leave_game (){
	KAILLERAC.leave_game_requested = true;
	if (KAILLERAC.connection) {
		k_instruction lg;
		lg.type = INSTRUCTION_GAMRLEAV;
		lg.store_short(-1);
		KAILLERAC.connection->send_instruction(&lg);
	}

	// Notify RMG to stop emulation (same as dropping)
	kaillera_player_dropped_callback(KAILLERAC.USERNAME, KAILLERAC.playerno);
	KAILLERAC.PLAYERSTAT = 0;
	kaillera_end_game_callback();

	kaillera_user_game_closed_callback();
}

void kaillera_start_game() {
	KAILLERAC.leave_game_requested = false;

	if (KAILLERAC.connection) {
		// Always send GAMEBEGN to server first - this notifies other players
		k_instruction kx;
		kx.type = INSTRUCTION_GAMEBEGN;
		kx.store_int(-1);
		KAILLERAC.connection->send_instruction(&kx);
	}
}
void kaillera_game_drop(){
	KAILLERAC.leave_game_requested = false;
	if (KAILLERAC.connection) {
		k_instruction kx;
		kx.type=GAMRDROP;
		kx.store_char(0);  // First byte (matches Supraclient)
		kx.store_char(0);  // Second byte (matches Supraclient)
		KAILLERAC.connection->send_instruction(&kx);
	}
	// Notify RMG that the local player dropped (must be before PLAYERSTAT=0)
	kaillera_player_dropped_callback(KAILLERAC.USERNAME, KAILLERAC.playerno);
	KAILLERAC.PLAYERSTAT = 0;
	kaillera_end_game_callback();
}

void kaillera_end_game(){
	//kaillera_core_debug("kailleraEndGame");
	if (KAILLERAC.connection) {
		k_instruction kx;
		kx.type = GAMRDROP;
		kx.store_char(0);  // First byte (matches Supraclient)
		kx.store_char(0);  // Second byte (matches Supraclient)
		KAILLERAC.connection->send_instruction(&kx);
	}
	if (KAILLERAC.USERSTAT > 1) {
		kaillera_player_dropped_callback(KAILLERAC.USERNAME, KAILLERAC.playerno);
		KAILLERAC.PLAYERSTAT = 0;
	}
	kaillera_end_game_callback();
}
bool kaillera_is_game_running(){
	return KAILLERAC.USERSTAT == 3 && KAILLERAC.PLAYERSTAT > 1;
}


inline void kaillera_GameStartSequence(int size){
	n02_TRACE();
	if (!KAILLERAC.connection) {
		KAILLERAC.PLAYERSTAT = 0;
		return;
	}

	KAILLERAC.DATALEN = size;
	KAILLERAC.REQDATALEN = size * KAILLERAC.conset;
	KAILLERAC.USERDATA.reset();
	KAILLERAC.frameno = 0;
	while (KAILLERAC.kaillera_incoming_data_cache.length>0) {
		free(KAILLERAC.kaillera_incoming_data_cache[0]);
		KAILLERAC.kaillera_incoming_data_cache.removei(0);
	}

	while (KAILLERAC.kaillera_gv_queue.length>0) {
		free(KAILLERAC.kaillera_gv_queue[0]);
		KAILLERAC.kaillera_gv_queue.removei(0);
	}

	KAILLERAC.kaillera_incoming_data_cache.clear();
	KAILLERAC.kaillera_gv_queue.clear();

	k_instruction kx;
	kx.type = GAMRSRDY;
	DWORD ti = p2p_GetTime();
	DWORD tit = KAILLERA_TIMEOUT_NETSYNC_RETR_INTERVAL + ti;
	KAILLERAC.connection->send_instruction(&kx);
	while (KAILLERAC.PLAYERSTAT == 1 && KAILLERAC.connection) {
		if (k_socket::check_sockets(0,100) && KAILLERAC.connection && KAILLERAC.connection->has_data()){
			k_instruction ki;
			sockaddr_in saddr;
			if (KAILLERAC.connection->receive_instruction(&ki, false, &saddr)){
				if (ki.type== GAMRSRDY) {
					KAILLERAC.PLAYERSTAT = 2;
					KAILLERAC.connection->lost_in_game = false;
					// See the "Server says: delay is..." comment above - same
					// reasoning, suppressed only for retry-connect.
					if (!kaillera_retryconnect_active())
						kaillera_core_debug("All players are ready");
					break;
				} else {
					kaillera_ProcessGeneralInstruction(&ki);
				}
			}
		}
		int tx;
		if ((tx = p2p_GetTime() - ti) > KAILLERA_TIMEOUT_NETSYNC) {
			KAILLERAC.PLAYERSTAT = 0;
			break;
		} else {
			kaillera_game_netsync_wait_callback(KAILLERA_TIMEOUT_NETSYNC - tx);
			if (tit <= ti && KAILLERAC.connection) {
				tit = KAILLERA_TIMEOUT_NETSYNC_RETR_INTERVAL + ti;
				KAILLERAC.connection->resend_message(5);
			}
		}
	}
}
inline void kaillera_ProcessGameInstruction(k_instruction * ki) {
	n02_TRACE();
	if (ki->type==GAMEDATA) {
		
		short len = ki->load_short();
		char * kd;
		
		if (KAILLERAC.kaillera_incoming_data_cache.length == 256){
			kd = KAILLERAC.kaillera_incoming_data_cache[0];
			KAILLERAC.kaillera_incoming_data_cache.removei(0);
			if (*((short*)kd) != len)
				realloc(kd, len + 2);
		} else {
			kd = (char*)malloc(len+2);
		}
		
		*((short*)kd) = len;
		
		char * kdd = kd + 2;
		ki->load_bytes(kdd, len);
		
		//kaillera_core_debug("GAMEDATA %08X  l = %i", *((DWORD*)kdd), *((short*)kd));
		KAILLERAC.kaillera_incoming_data_cache.add(kd);
		int ilen = len / KAILLERAC.conset;
		
		//kaillera_core_debug("CACHESI = %i, PLC = %i, INCL = %i", KAILLERAC.kaillera_incoming_data_cache.length, PACKETLOSSCOUNT, KAILLERAC.connection->in_cache.length);
		
		for (int x = 0; x < len; x+= ilen) {
			char * kds = (char *)malloc(ilen + 2);
			*((short*)kds) = ilen;
			//kaillera_core_debug("GVADD %i, x=%i D: %i", x, ilen, *((DWORD*)(kds+2)));
			memcpy(kds+2, kdd + x, ilen);
			KAILLERAC.kaillera_gv_queue.add(kds);
		}
		
	} else if (ki->type==GAMCDATA) {
		
		//kaillera_core_debug("GAMCDATA");
		
		int index = ki->load_char();
		
		char * kd = KAILLERAC.kaillera_incoming_data_cache[index];
		
		short len = *((short*)kd);
		
		char * kdd = kd + 2;
		int ilen = len / KAILLERAC.conset;
		for (int x = 0; x < len; x+= ilen) {
			char * kds = (char *)malloc(ilen + 2);
			*((short*)kds) = ilen;
			//kaillera_core_debug("GVADD %i, x=%i D: %i", x, ilen, *((DWORD*)(kds+2)));
			memcpy(kds+2, kdd + x, ilen);
			KAILLERAC.kaillera_gv_queue.add(kds);
		}
	} else {
		kaillera_ProcessGeneralInstruction(ki);
	}
}

int kaillera_modify_play_values (void * values, int size) {
	n02_TRACE();
	if (!KAILLERAC.connection) return -1;

	// "Acompanhar ao vivo!" (Watch Live): delegates straight to Playback
	// module's own player_MPV() while spectating, without ever switching
	// active_mod away from mod_kaillera - unlike the old activate_mode(2)
	// flow, the server/lobby connection (and this dialog's own message loop,
	// on a separate thread from KSSDFA - see kailleraclient.cpp's GuiThread)
	// just keeps running untouched. player_watch_begin() only needs to force
	// KSSDFA into "game running" locally (no server round trip - watching
	// never touches KAILLERAC.USERSTAT/PLAYERSTAT at all), so this is safe to
	// check unconditionally, before any of the state gating below.
	if (player_is_watching())
		return player_MPV(values, size);

	// retry-connect: drains pending RETRYCON messages (no-op unless a
	// retry-connect session is active) and, while one is, serves this frame
	// from the local recording instead of falling through to the normal live
	// exchange below. kaillera_retryconnect_pump() itself may flip us out of
	// the session this same call (RETRYCON_CONTROL GO_LIVE / RETRYCON_NAK),
	// in which case it returns false and we fall straight through to the
	// unmodified live-play code below, for this same frame.
	//
	// Gated on PLAYERSTAT == 2 (the real handshake below already completed)
	// so the bypass only ever kicks in *after* kaillera_GameStartSequence()
	// has run at least once. Without this, PLAYERSTAT stays at 1 for the
	// entire group replay (this bypass never lets the code below run), and
	// the real GAMRSRDY handshake ends up deferred to the moment GO_LIVE
	// fires - a synchronous, mutual, up-to-120-SECOND-BLOCKING wait
	// (KAILLERA_TIMEOUT_NETSYNC below) that stalls whichever player commits
	// first while it waits for a peer that's still catching up on its own
	// queued retry-connect messages. Requiring PLAYERSTAT == 2 first makes
	// that handshake happen right at the start of the replay instead, while
	// it's cheap (both players just called kaillera_start_game() within
	// milliseconds of each other via the same RETRYCON_SELECT broadcast) -
	// by the time GO_LIVE happens, PLAYERSTAT is already 2 and the live
	// path below runs immediately, no renewed handshake needed.
	if (KAILLERAC.PLAYERSTAT == 2 && kaillera_retryconnect_pump())
		return kaillera_retryconnect_modify_play_values(values, size);

	if (KAILLERAC.USERSTAT > 2 && KAILLERAC.PLAYERSTAT > 0) {
		if (KAILLERAC.PLAYERSTAT == 2) {
			KAILLERAC.USERDATA.put_data(values, size);
			if (KAILLERAC.USERDATA.pos >= KAILLERAC.REQDATALEN && KAILLERAC.connection){
				//outgoing caching goes here
				k_instruction kx;
				kx.type = GAMEDATA;
				kx.store_short(KAILLERAC.REQDATALEN);
				kx.store_bytes(KAILLERAC.USERDATA.buffer, KAILLERAC.REQDATALEN);
				// The last KMSG_GAME_IPM messages, not 3: see the define (k_message.h).
				KAILLERAC.connection->send_instruction(&kx, KMSG_GAME_IPM);
				KAILLERAC.USERDATA.reset();
			}
			int pix = 0;
			int ttx = 0;
			do {
				if (!KAILLERAC.connection) return -1;
				if (KAILLERAC.connection->has_data() || (k_socket::check_sockets(0,pix) && KAILLERAC.connection && KAILLERAC.connection->has_data())){
					k_instruction ki;
					sockaddr_in saddr;
					if (KAILLERAC.connection->receive_instruction(&ki, false, &saddr)){
						kaillera_ProcessGameInstruction(&ki);
					}
				}
				if (KAILLERAC.frameno < KAILLERAC.dframeno) {
					KAILLERAC.frameno++;
					return 0;
				}
				if (KAILLERAC.connection && (KAILLERAC.connection->lost_in_game ||
				    (KAILLERAC.kaillera_gv_queue.length <= 0 &&
				     KAILLERAC.connection->head_hole_ms() > KMSG_GAME_HOLE_DROP_MS))) {
					// Game data from the server is lost and the server can no longer resend
					// it (see KMSG_GAME_HOLE_DROP_MS): carrying on would play the rest of the
					// match with shifted/wrong input - a desync. Leave instead (Reconectar).
					KAILLERAC.connection->lost_in_game = false;
					kaillera_core_debug("Lost game data from the server");
					kaillera_error_callback("* A conexao perdeu dados da partida e o servidor nao conseguiu reenviar: "
						"voce saiu do jogo para nao dessincronizar. Use Reconectar para continuar.");
					kaillera_game_drop();
					return -1;
				}
				if (KAILLERAC.kaillera_gv_queue.length <= 0) {
					if (ttx == 0) {
						pix++;
						ttx = p2p_GetTime();
					} else {
						DWORD tttx = p2p_GetTime();
						if (tttx - ttx > 10) {
							ttx = tttx;
							// After a long burst this is the first packet the server gets: it
							// must carry every GAMEDATA we sent meanwhile (see KMSG_GAME_IPM).
							if (KAILLERAC.connection)
								KAILLERAC.connection->resend_message(KMSG_GAME_IPM);
							pix++;
							if (pix == 500){
								kaillera_core_debug("Lost Connection");
								kaillera_game_drop();
								return -1;
							}
						}
					}
				}
			} while ((KAILLERAC.kaillera_gv_queue.length <= 0) && KAILLERAC.PLAYERSTAT > 1 && KAILLERAC.connection);
			if (KAILLERAC.PLAYERSTAT > 1 && KAILLERAC.kaillera_gv_queue.length > 0) {
				char * kd = KAILLERAC.kaillera_gv_queue[0];
				KAILLERAC.kaillera_gv_queue.removei(0);
				int l = *((short*)kd);
				memcpy(values, kd+2, l);
				free(kd);
				KAILLERAC.frameno++;
				return l;
			} else {
				return -1;
			}
		} else {
			kaillera_GameStartSequence(size);
			return kaillera_modify_play_values(values, size);
		}
	}
	return -1;
}



int kaillera_ping_server(char * host, int port, int limit) {
	k_socket psk;
	psk.initialize(0);
	psk.set_address(host, port);
	k_socket::check_sockets(0,0);
	DWORD ti = GetTickCount();
	psk.send("PING", 5);
	
	while (!psk.has_data() && (unsigned long)(GetTickCount() - ti) < (unsigned long)limit) {
		k_socket::check_sockets(0,10);
	}
	
	return GetTickCount() - ti;
}
