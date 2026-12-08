#include "kaillera_ui.h"

#include <windows.h>
#include "uihlp.h"
#include "stats.h"

#include "resource.h"
#include "kailleraclient.h"
#include "common/nSTL.h"
#include "common/k_socket.h"
#include "common/nThread.h"
#include "common/nSettings.h"
#include "common/n02_stream.h"
#include "common/n02_watch.h"
#include "common/n02_replays.h"
#include "common/n02_wecamp.h"
#include "common/n02_mcchoice.h"
#include "common/n02_isocheck.h"
#include "common/n02_thread.h"
#include "kcore/kaillera_retryconnect.h"
#include "player.h"

static bool IsNonGameLobbyName(const char* name);

bool KAILLERA_CORE_INITIALIZED = false;
bool inGame = false;

bool ValidateGameBeforePlay(const char* gameName) {
	if (!gameName || *gameName == 0)
		return false;

	bool foundInList = false;
	char * cx = gamelist;
	while (*cx != 0) {
		if (strcmp(cx, gameName) == 0) {
			foundInList = true;
			break;
		}
		cx += strlen(cx) + 1;
	}

	if (!foundInList) {
		if (infos.findOrBrowseGameCallback == NULL || !infos.findOrBrowseGameCallback((char*)gameName)) {
			// The emulator's own find/browse already said why (RetroArch TIERES:
			// the ISO's old path, then a file picker) - this is the red line in the chat.
			kaillera_error_callback("* A ISO do jogo \"%s\" nao esta no seu PC (nem no Historico do RetroArch): sem ela a partida "
				"nao abre. Coloque o arquivo de volta ou abra o jogo pelo \"Carregar conteudo\" e tente de novo.", gameName);
			return false;
		}
	}
	return true;
}

//extern int PACKETMISOTDERCOUNT;


bool kaillera_SelectServerDlgStep(){
	if (KAILLERA_CORE_INITIALIZED) {
		kaillera_step();
		return true;
	}
	Sleep(100);
	return true;
	return false;
}

char * CONNECTION_TYPES [] = 
{
	"",
	"LAN",
	"Exc",
	"Good",
	"Avg",
	"Low",
	"Bad"
};

char * USER_STATUS [] =
{
	"Playing",
	"Idle",
	"Playing"
};
char * GAME_STATUS [] = 
{
	"Waiting",
	"Playing",
	"Playing",
};

//===========================================================================
//===========================================================================
//===========================================================================
//===========================================================================
HWND kaillera_sdlg;
char kaillera_sdlg_NAME[128];
int kaillera_sdlg_port;
char kaillera_sdlg_ip[128];
nLVw kaillera_sdlg_gameslv;
nLVw kaillera_sdlg_userslv;
HWND kaillera_sdlg_partchat;



HWND kaillera_sdlg_CHK_REC;
HWND kaillera_sdlg_RE_GCHAT;
HWND kaillera_sdlg_TXT_GINP;
nLVw kaillera_sdlg_LV_GULIST;
HWND kaillera_sdlg_BTN_START;
HWND kaillera_sdlg_BTN_DROP;
HWND kaillera_sdlg_BTN_LEAVE;
HWND kaillera_sdlg_BTN_KICK;
HWND kaillera_sdlg_BTN_LAGSTAT;
HWND kaillera_sdlg_BTN_OPTIONS;
HWND kaillera_sdlg_BTN_ADVERTISE;
HWND kaillera_sdlg_BTN_RETRYCONNECT;
HWND kaillera_sdlg_BTN_GCHAT;
HWND kaillera_sdlg_MINGUIUPDATE;
HWND kaillera_sdlg_TXT_MSG;
HWND kaillera_sdlg_JOINMSG_LBL;
UINT_PTR kaillera_sdlg_sipd_timer;
int kaillera_spoof_ping = 0;  // 0 = auto (no spoofing), >0 = spoof ping in ms
int kaillera_30fps_mode = 0;  // 0 = normal, 1 = halve delay for 30fps ROMs
bool MINGUIUPDATE;
bool hosting = false;
bool kaillera_sdlg_toggle = false;

static int g_flash_on_user_join = 0;
static int g_beep_on_user_join = 1;
static bool g_join_message_host_context = false;

enum {
	MENU_ID_USERS_COL_BASE = 20000,
	MENU_ID_LOBBY_COL_BASE = 20100,
	MENU_ID_GAMES_COL_BASE = 20200
};

struct KailleraColumnMenuItem {
	UINT id;
	const char* title;
	int defaultWidth;
};

static KailleraColumnMenuItem g_users_column_menu[] = {
	{ MENU_ID_USERS_COL_BASE + 0, "Name", 80 },
	{ MENU_ID_USERS_COL_BASE + 1, "Ping", 35 },
	{ MENU_ID_USERS_COL_BASE + 2, "UID", 44 },
	{ MENU_ID_USERS_COL_BASE + 3, "Status", 85 },
	{ MENU_ID_USERS_COL_BASE + 4, "Connection", 55 },
};

static KailleraColumnMenuItem g_lobby_column_menu[] = {
	{ MENU_ID_LOBBY_COL_BASE + 0, "Nick", 100 },
	{ MENU_ID_LOBBY_COL_BASE + 1, "Ping", 60 },
	{ MENU_ID_LOBBY_COL_BASE + 2, "Connection", 60 },
	{ MENU_ID_LOBBY_COL_BASE + 3, "Delay", 120 },
};

static KailleraColumnMenuItem g_games_column_menu[] = {
	{ MENU_ID_GAMES_COL_BASE + 0, "Game", 285 },
	{ MENU_ID_GAMES_COL_BASE + 1, "GameID", 60 },
	{ MENU_ID_GAMES_COL_BASE + 2, "Emulator", 130 },
	{ MENU_ID_GAMES_COL_BASE + 3, "User", 150 },
	{ MENU_ID_GAMES_COL_BASE + 4, "Status", 50 },
	{ MENU_ID_GAMES_COL_BASE + 5, "Users", 45 },
};

static int g_users_column_restore_widths[5] = { 80, 35, 44, 85, 55 };
static int g_lobby_column_restore_widths[4] = { 100, 60, 60, 120 };
static int g_games_column_restore_widths[6] = { 285, 60, 130, 150, 50, 45 };
static const int KAILLERA_MIN_COLUMN_WIDTH = 16;
static bool g_kaillera_allow_zero_width_columns = false;
static bool g_hidden_column_track_active = false;
static HWND g_hidden_column_track_list = NULL;
static int g_hidden_column_track_item = -1;
static int g_hidden_column_track_prev_item = -1;
static int g_hidden_column_track_start_prev_width = 0;
static int g_hidden_column_track_start_cursor_x = 0;

static void ExecuteOptions();
static void ApplyKailleraDialogResizeLayout(HWND hDlg, int clientWidth, int clientHeight);
static void SyncColumnRestoreWidths(HWND listHandle, int* restoreWidths, KailleraColumnMenuItem* columns, int count);
static int FindPreviousVisibleColumn(HWND listHandle, int fromColumn);

enum {
	KAILLERA_ANCHOR_LEFT = 1 << 0,
	KAILLERA_ANCHOR_RIGHT = 1 << 1,
	KAILLERA_ANCHOR_TOP = 1 << 2,
	KAILLERA_ANCHOR_BOTTOM = 1 << 3
};

struct KailleraResizeItem {
	int id;
	unsigned int anchors;
	RECT baseRect;
};

static KailleraResizeItem g_kaillera_resize_items[] = {
	{ RE_PART, KAILLERA_ANCHOR_LEFT | KAILLERA_ANCHOR_TOP | KAILLERA_ANCHOR_RIGHT, { 0, 0, 0, 0 } },
	{ LV_ULIST, KAILLERA_ANCHOR_RIGHT | KAILLERA_ANCHOR_TOP, { 0, 0, 0, 0 } },
	{ TXT_CHAT, KAILLERA_ANCHOR_LEFT | KAILLERA_ANCHOR_TOP | KAILLERA_ANCHOR_RIGHT, { 0, 0, 0, 0 } },
	{ IDC_CHAT, KAILLERA_ANCHOR_RIGHT | KAILLERA_ANCHOR_TOP, { 0, 0, 0, 0 } },
	{ IDC_CREATE, KAILLERA_ANCHOR_RIGHT | KAILLERA_ANCHOR_TOP, { 0, 0, 0, 0 } },
	{ LV_GLIST, KAILLERA_ANCHOR_LEFT | KAILLERA_ANCHOR_TOP | KAILLERA_ANCHOR_RIGHT | KAILLERA_ANCHOR_BOTTOM, { 0, 0, 0, 0 } },
	{ RE_GCHAT, KAILLERA_ANCHOR_LEFT | KAILLERA_ANCHOR_TOP | KAILLERA_ANCHOR_RIGHT | KAILLERA_ANCHOR_BOTTOM, { 0, 0, 0, 0 } },
	{ LV_GULIST, KAILLERA_ANCHOR_RIGHT | KAILLERA_ANCHOR_TOP | KAILLERA_ANCHOR_BOTTOM, { 0, 0, 0, 0 } },
	{ TXT_GINP, KAILLERA_ANCHOR_LEFT | KAILLERA_ANCHOR_BOTTOM | KAILLERA_ANCHOR_RIGHT, { 0, 0, 0, 0 } },
	{ BTN_GCHAT, KAILLERA_ANCHOR_RIGHT | KAILLERA_ANCHOR_BOTTOM, { 0, 0, 0, 0 } },
	{ BTN_START, KAILLERA_ANCHOR_RIGHT | KAILLERA_ANCHOR_TOP, { 0, 0, 0, 0 } },
	{ BTN_DROP, KAILLERA_ANCHOR_RIGHT | KAILLERA_ANCHOR_TOP, { 0, 0, 0, 0 } },
	{ BTN_LEAVE, KAILLERA_ANCHOR_RIGHT | KAILLERA_ANCHOR_TOP, { 0, 0, 0, 0 } },
	{ BTN_KICK, KAILLERA_ANCHOR_RIGHT | KAILLERA_ANCHOR_TOP, { 0, 0, 0, 0 } },
	{ BTN_LAGSTAT, KAILLERA_ANCHOR_RIGHT | KAILLERA_ANCHOR_TOP, { 0, 0, 0, 0 } },
	{ CHK_STREAM, KAILLERA_ANCHOR_RIGHT | KAILLERA_ANCHOR_BOTTOM, { 0, 0, 0, 0 } },
	{ CHK_NOMEMCARD, KAILLERA_ANCHOR_RIGHT | KAILLERA_ANCHOR_BOTTOM, { 0, 0, 0, 0 } },
	{ CHK_MULTITAP, KAILLERA_ANCHOR_RIGHT | KAILLERA_ANCHOR_BOTTOM, { 0, 0, 0, 0 } },
	{ CMB_MEMCARD, KAILLERA_ANCHOR_RIGHT | KAILLERA_ANCHOR_BOTTOM, { 0, 0, 0, 0 } },
	{ CHK_REC, KAILLERA_ANCHOR_RIGHT | KAILLERA_ANCHOR_BOTTOM, { 0, 0, 0, 0 } },
	{ BTN_OPTIONS, KAILLERA_ANCHOR_RIGHT | KAILLERA_ANCHOR_BOTTOM, { 0, 0, 0, 0 } },
	{ BTN_ADVERTISE, KAILLERA_ANCHOR_RIGHT | KAILLERA_ANCHOR_BOTTOM, { 0, 0, 0, 0 } },
	{ BTN_RETRYCONNECT, KAILLERA_ANCHOR_RIGHT | KAILLERA_ANCHOR_BOTTOM, { 0, 0, 0, 0 } },
	{ IDC_JOINMSG_LBL, KAILLERA_ANCHOR_RIGHT | KAILLERA_ANCHOR_BOTTOM, { 0, 0, 0, 0 } },
	{ TXT_MSG, KAILLERA_ANCHOR_RIGHT | KAILLERA_ANCHOR_BOTTOM, { 0, 0, 0, 0 } },
};

static SIZE g_kaillera_base_client_size = { 0, 0 };
static SIZE g_kaillera_min_track_size = { 0, 0 };
static bool g_kaillera_resize_initialized = false;
static int g_kaillera_top_right_width = 0;
static int g_kaillera_top_right_margin = 0;
static int g_kaillera_top_gap_repart_to_list = 0;
static int g_kaillera_top_gap_txtchat_to_chat = 0;
static int g_kaillera_top_gap_chat_to_create = 0;
static int g_kaillera_top_gap_create_to_list = 0;
static int g_kaillera_bottom_right_width = 0;
static int g_kaillera_bottom_right_margin = 0;
static int g_kaillera_bottom_gap_regchat_to_list = 0;
static int g_kaillera_bottom_gap_txtginp_to_btn = 0;
static int g_kaillera_bottom_gap_btn_to_list = 0;
static const int KAILLERA_SPLITTER_GRAB_WIDTH = 4;

enum KailleraSplitterDragMode {
	KAILLERA_SPLITTER_NONE = 0,
	KAILLERA_SPLITTER_TOP = 1,
	KAILLERA_SPLITTER_BOTTOM = 2
};

static KailleraSplitterDragMode g_kaillera_active_splitter = KAILLERA_SPLITTER_NONE;

static int ClampInt(int value, int minimum, int maximum) {
	if (value < minimum)
		return minimum;
	if (value > maximum)
		return maximum;
	return value;
}

static KailleraResizeItem* FindKailleraResizeItem(int controlId) {
	const size_t itemCount = sizeof(g_kaillera_resize_items) / sizeof(g_kaillera_resize_items[0]);
	for (size_t i = 0; i < itemCount; ++i) {
		if (g_kaillera_resize_items[i].id == controlId)
			return &g_kaillera_resize_items[i];
	}
	return NULL;
}

static int GetTopRightPanelWidthForClient(int clientWidth) {
	const int minRightWidth = 120;
	int maxRightWidth = clientWidth - g_kaillera_top_right_margin - 140;
	if (maxRightWidth < minRightWidth)
		maxRightWidth = minRightWidth;
	return ClampInt(g_kaillera_top_right_width, minRightWidth, maxRightWidth);
}

static int GetTopSplitterXForClient(int clientWidth) {
	const int rightWidth = GetTopRightPanelWidthForClient(clientWidth);
	return clientWidth - g_kaillera_top_right_margin - rightWidth;
}

static int GetBottomRightPanelWidthForClient(int clientWidth) {
	const int minRightWidth = 120;
	int maxRightWidth = clientWidth - g_kaillera_bottom_right_margin - 140;
	if (maxRightWidth < minRightWidth)
		maxRightWidth = minRightWidth;
	return ClampInt(g_kaillera_bottom_right_width, minRightWidth, maxRightWidth);
}

static int GetBottomSplitterXForClient(int clientWidth) {
	const int rightWidth = GetBottomRightPanelWidthForClient(clientWidth);
	return clientWidth - g_kaillera_bottom_right_margin - rightWidth;
}

static bool IsTopSplitterHit(HWND hDlg, int mouseX, int mouseY) {
	RECT clientRect;
	if (!GetClientRect(hDlg, &clientRect))
		return false;

	KailleraResizeItem* rePartItem = FindKailleraResizeItem(RE_PART);
	KailleraResizeItem* txtChatItem = FindKailleraResizeItem(TXT_CHAT);
	if (rePartItem == NULL || txtChatItem == NULL)
		return false;

	const int splitterX = GetTopSplitterXForClient(clientRect.right - clientRect.left);
	const int hotTop = rePartItem->baseRect.top;
	const int hotBottom = txtChatItem->baseRect.bottom;
	return mouseX >= splitterX - KAILLERA_SPLITTER_GRAB_WIDTH &&
		mouseX <= splitterX + KAILLERA_SPLITTER_GRAB_WIDTH &&
		mouseY >= hotTop &&
		mouseY <= hotBottom;
}

static bool IsBottomSplitterHit(HWND hDlg, int mouseX, int mouseY) {
	RECT clientRect;
	if (!GetClientRect(hDlg, &clientRect))
		return false;

	KailleraResizeItem* gameChatItem = FindKailleraResizeItem(RE_GCHAT);
	KailleraResizeItem* gameInputItem = FindKailleraResizeItem(TXT_GINP);
	if (gameChatItem == NULL || gameInputItem == NULL)
		return false;

	const int clientWidth = clientRect.right - clientRect.left;
	const int clientHeight = clientRect.bottom - clientRect.top;
	const int deltaY = clientHeight - g_kaillera_base_client_size.cy;
	const int splitterX = GetBottomSplitterXForClient(clientWidth);
	const int hotTop = gameChatItem->baseRect.top;
	const int hotBottom = gameInputItem->baseRect.bottom + deltaY;
	return mouseX >= splitterX - KAILLERA_SPLITTER_GRAB_WIDTH &&
		mouseX <= splitterX + KAILLERA_SPLITTER_GRAB_WIDTH &&
		mouseY >= hotTop &&
		mouseY <= hotBottom;
}

static void ApplyTopSectionSplitterLayout(HWND hDlg, int clientWidth) {
	KailleraResizeItem* rePartItem = FindKailleraResizeItem(RE_PART);
	KailleraResizeItem* usersListItem = FindKailleraResizeItem(LV_ULIST);
	KailleraResizeItem* txtChatItem = FindKailleraResizeItem(TXT_CHAT);
	KailleraResizeItem* chatBtnItem = FindKailleraResizeItem(IDC_CHAT);
	KailleraResizeItem* createBtnItem = FindKailleraResizeItem(IDC_CREATE);
	if (rePartItem == NULL || usersListItem == NULL || txtChatItem == NULL || chatBtnItem == NULL || createBtnItem == NULL)
		return;

	const int rightPanelWidth = GetTopRightPanelWidthForClient(clientWidth);
	g_kaillera_top_right_width = rightPanelWidth;

	const int usersListLeft = clientWidth - g_kaillera_top_right_margin - rightPanelWidth;
	const int usersListTop = usersListItem->baseRect.top;
	const int usersListHeight = usersListItem->baseRect.bottom - usersListItem->baseRect.top;
	SetWindowPos(GetDlgItem(hDlg, LV_ULIST), NULL, usersListLeft, usersListTop, rightPanelWidth, usersListHeight,
		SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);

	const int rePartLeft = rePartItem->baseRect.left;
	const int rePartTop = rePartItem->baseRect.top;
	int rePartRight = usersListLeft - g_kaillera_top_gap_repart_to_list;
	if (rePartRight < rePartLeft + 80)
		rePartRight = rePartLeft + 80;
	SetWindowPos(GetDlgItem(hDlg, RE_PART), NULL, rePartLeft, rePartTop,
		rePartRight - rePartLeft, rePartItem->baseRect.bottom - rePartTop,
		SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);

	const int createWidth = createBtnItem->baseRect.right - createBtnItem->baseRect.left;
	const int chatWidth = chatBtnItem->baseRect.right - chatBtnItem->baseRect.left;
	const int createLeft = usersListLeft - g_kaillera_top_gap_create_to_list - createWidth;
	const int chatLeft = createLeft - g_kaillera_top_gap_chat_to_create - chatWidth;
	int txtChatRight = chatLeft - g_kaillera_top_gap_txtchat_to_chat;
	if (txtChatRight < txtChatItem->baseRect.left + 80)
		txtChatRight = txtChatItem->baseRect.left + 80;

	SetWindowPos(GetDlgItem(hDlg, IDC_CREATE), NULL, createLeft, createBtnItem->baseRect.top,
		createWidth, createBtnItem->baseRect.bottom - createBtnItem->baseRect.top,
		SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
	SetWindowPos(GetDlgItem(hDlg, IDC_CHAT), NULL, chatLeft, chatBtnItem->baseRect.top,
		chatWidth, chatBtnItem->baseRect.bottom - chatBtnItem->baseRect.top,
		SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
	SetWindowPos(GetDlgItem(hDlg, TXT_CHAT), NULL, txtChatItem->baseRect.left, txtChatItem->baseRect.top,
		txtChatRight - txtChatItem->baseRect.left, txtChatItem->baseRect.bottom - txtChatItem->baseRect.top,
		SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
}

static void ApplyBottomSectionSplitterLayout(HWND hDlg, int clientWidth, int deltaY) {
	KailleraResizeItem* gameChatItem = FindKailleraResizeItem(RE_GCHAT);
	KailleraResizeItem* gameUsersItem = FindKailleraResizeItem(LV_GULIST);
	KailleraResizeItem* gameInputItem = FindKailleraResizeItem(TXT_GINP);
	KailleraResizeItem* gameChatBtnItem = FindKailleraResizeItem(BTN_GCHAT);
	if (gameChatItem == NULL || gameUsersItem == NULL || gameInputItem == NULL || gameChatBtnItem == NULL)
		return;

	const int rightPanelWidth = GetBottomRightPanelWidthForClient(clientWidth);
	g_kaillera_bottom_right_width = rightPanelWidth;

	const int usersLeft = clientWidth - g_kaillera_bottom_right_margin - rightPanelWidth;
	const int usersTop = gameUsersItem->baseRect.top;
	const int usersHeight = (gameUsersItem->baseRect.bottom - gameUsersItem->baseRect.top) + deltaY;
	SetWindowPos(GetDlgItem(hDlg, LV_GULIST), NULL, usersLeft, usersTop, rightPanelWidth, usersHeight,
		SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);

	const int gameChatLeft = gameChatItem->baseRect.left;
	const int gameChatTop = gameChatItem->baseRect.top;
	int gameChatRight = usersLeft - g_kaillera_bottom_gap_regchat_to_list;
	if (gameChatRight < gameChatLeft + 80)
		gameChatRight = gameChatLeft + 80;
	const int gameChatHeight = (gameChatItem->baseRect.bottom - gameChatItem->baseRect.top) + deltaY;
	SetWindowPos(GetDlgItem(hDlg, RE_GCHAT), NULL, gameChatLeft, gameChatTop,
		gameChatRight - gameChatLeft, gameChatHeight,
		SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);

	const int chatBtnWidth = gameChatBtnItem->baseRect.right - gameChatBtnItem->baseRect.left;
	const int chatBtnHeight = gameChatBtnItem->baseRect.bottom - gameChatBtnItem->baseRect.top;
	const int chatBtnLeft = usersLeft - g_kaillera_bottom_gap_btn_to_list - chatBtnWidth;
	const int chatBtnTop = gameChatBtnItem->baseRect.top + deltaY;
	SetWindowPos(GetDlgItem(hDlg, BTN_GCHAT), NULL, chatBtnLeft, chatBtnTop, chatBtnWidth, chatBtnHeight,
		SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);

	const int gameInputTop = gameInputItem->baseRect.top + deltaY;
	int gameInputRight = chatBtnLeft - g_kaillera_bottom_gap_txtginp_to_btn;
	if (gameInputRight < gameInputItem->baseRect.left + 80)
		gameInputRight = gameInputItem->baseRect.left + 80;
	SetWindowPos(GetDlgItem(hDlg, TXT_GINP), NULL, gameInputItem->baseRect.left, gameInputTop,
		gameInputRight - gameInputItem->baseRect.left, gameInputItem->baseRect.bottom - gameInputItem->baseRect.top,
		SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
}

static void ApplyJoinMessageLayout(HWND hDlg, int deltaY) {
	KailleraResizeItem* joinLabelItem = FindKailleraResizeItem(IDC_JOINMSG_LBL);
	KailleraResizeItem* joinMsgItem = FindKailleraResizeItem(TXT_MSG);
	if (joinLabelItem == NULL || joinMsgItem == NULL)
		return;

	RECT gameUsersRect;
	HWND gameUsersList = GetDlgItem(hDlg, LV_GULIST);
	if (gameUsersList == NULL || !GetWindowRect(gameUsersList, &gameUsersRect))
		return;
	MapWindowPoints(HWND_DESKTOP, hDlg, (LPPOINT)&gameUsersRect, 2);

	const int joinOffset = joinMsgItem->baseRect.left - joinLabelItem->baseRect.left;
	int joinMsgWidth = (gameUsersRect.right - gameUsersRect.left) - joinOffset;
	if (joinMsgWidth < 40)
		joinMsgWidth = 40;

	const int joinLabelWidth = joinLabelItem->baseRect.right - joinLabelItem->baseRect.left;
	const int joinLabelHeight = joinLabelItem->baseRect.bottom - joinLabelItem->baseRect.top;
	const int joinMsgHeight = joinMsgItem->baseRect.bottom - joinMsgItem->baseRect.top;

	SetWindowPos(GetDlgItem(hDlg, IDC_JOINMSG_LBL), NULL,
		gameUsersRect.left, joinLabelItem->baseRect.top + deltaY,
		joinLabelWidth, joinLabelHeight,
		SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
	SetWindowPos(GetDlgItem(hDlg, TXT_MSG), NULL,
		gameUsersRect.left + joinOffset, joinMsgItem->baseRect.top + deltaY,
		joinMsgWidth, joinMsgHeight,
		SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
}

static void SaveListViewColumnWidths(HWND listHandle, const char* keyPrefix, int count) {
	if (listHandle == NULL || keyPrefix == NULL || count <= 0)
		return;

	for (int i = 0; i < count; ++i) {
		char key[64];
		wsprintf(key, "%s%i", keyPrefix, i);
		nSettings::set_int(key, ListView_GetColumnWidth(listHandle, i));
	}
}

static void LoadListViewColumnWidths(HWND listHandle, const char* keyPrefix, int count) {
	if (listHandle == NULL || keyPrefix == NULL || count <= 0)
		return;

	g_kaillera_allow_zero_width_columns = true;
	for (int i = 0; i < count; ++i) {
		char key[64];
		wsprintf(key, "%s%i", keyPrefix, i);
		int savedWidth = nSettings::get_int(key, -1);
		if (savedWidth > 0 && savedWidth < KAILLERA_MIN_COLUMN_WIDTH)
			savedWidth = KAILLERA_MIN_COLUMN_WIDTH;
		if (savedWidth >= 0)
			ListView_SetColumnWidth(listHandle, i, savedWidth);
	}
	g_kaillera_allow_zero_width_columns = false;
}

static void SaveKailleraDialogLayout(HWND hDlg) {
	if (hDlg == NULL || !g_kaillera_resize_initialized)
		return;

	WINDOWPLACEMENT wp;
	memset(&wp, 0, sizeof(wp));
	wp.length = sizeof(wp);
	if (GetWindowPlacement(hDlg, &wp)) {
		const int w = wp.rcNormalPosition.right - wp.rcNormalPosition.left;
		const int h = wp.rcNormalPosition.bottom - wp.rcNormalPosition.top;
		if (w > 100 && h > 100) {
			nSettings::set_int((char*)"KSDLG_X", wp.rcNormalPosition.left);
			nSettings::set_int((char*)"KSDLG_Y", wp.rcNormalPosition.top);
			nSettings::set_int((char*)"KSDLG_W", w);
			nSettings::set_int((char*)"KSDLG_H", h);
		}
	}

	nSettings::set_int((char*)"KSDLG_TOPRW", g_kaillera_top_right_width);
	nSettings::set_int((char*)"KSDLG_BOTRW", g_kaillera_bottom_right_width);

	SaveListViewColumnWidths(GetDlgItem(hDlg, LV_ULIST), "KSDLG_UCOL_", 5);
	SaveListViewColumnWidths(GetDlgItem(hDlg, LV_GLIST), "KSDLG_GCOL_", 6);
	SaveListViewColumnWidths(GetDlgItem(hDlg, LV_GULIST), "KSDLG_PCOL_", 4);
}

static void LoadKailleraDialogLayout(HWND hDlg) {
	if (hDlg == NULL || !g_kaillera_resize_initialized)
		return;

	const int savedW = nSettings::get_int((char*)"KSDLG_W", 0);
	const int savedH = nSettings::get_int((char*)"KSDLG_H", 0);
	if (savedW > 100 && savedH > 100) {
		RECT windowRect = { 0, 0, 0, 0 };
		GetWindowRect(hDlg, &windowRect);
		const int savedX = nSettings::get_int((char*)"KSDLG_X", windowRect.left);
		const int savedY = nSettings::get_int((char*)"KSDLG_Y", windowRect.top);
		SetWindowPos(hDlg, NULL, savedX, savedY, savedW, savedH,
			SWP_NOZORDER | SWP_NOACTIVATE);
	}

	g_kaillera_top_right_width = nSettings::get_int((char*)"KSDLG_TOPRW", g_kaillera_top_right_width);
	g_kaillera_bottom_right_width = nSettings::get_int((char*)"KSDLG_BOTRW", g_kaillera_bottom_right_width);

	LoadListViewColumnWidths(GetDlgItem(hDlg, LV_ULIST), "KSDLG_UCOL_", 5);
	LoadListViewColumnWidths(GetDlgItem(hDlg, LV_GLIST), "KSDLG_GCOL_", 6);
	LoadListViewColumnWidths(GetDlgItem(hDlg, LV_GULIST), "KSDLG_PCOL_", 4);
	SyncColumnRestoreWidths(GetDlgItem(hDlg, LV_ULIST), g_users_column_restore_widths, g_users_column_menu, 5);
	SyncColumnRestoreWidths(GetDlgItem(hDlg, LV_GLIST), g_games_column_restore_widths, g_games_column_menu, 6);
	SyncColumnRestoreWidths(GetDlgItem(hDlg, LV_GULIST), g_lobby_column_restore_widths, g_lobby_column_menu, 4);

	RECT clientRect;
	if (GetClientRect(hDlg, &clientRect)) {
		ApplyKailleraDialogResizeLayout(hDlg,
			clientRect.right - clientRect.left,
			clientRect.bottom - clientRect.top);
	}
}

static bool GetChildRectInClient(HWND hDlg, int controlId, RECT* outRect) {
	HWND hCtrl = GetDlgItem(hDlg, controlId);
	if (hCtrl == NULL || outRect == NULL)
		return false;
	if (!GetWindowRect(hCtrl, outRect))
		return false;
	MapWindowPoints(HWND_DESKTOP, hDlg, (LPPOINT)outRect, 2);
	return true;
}

static void InitializeKailleraDialogResizeLayout(HWND hDlg) {
	RECT clientRect;
	RECT windowRect;
	if (!GetClientRect(hDlg, &clientRect))
		return;
	if (!GetWindowRect(hDlg, &windowRect))
		return;

	g_kaillera_base_client_size.cx = clientRect.right - clientRect.left;
	g_kaillera_base_client_size.cy = clientRect.bottom - clientRect.top;
	g_kaillera_min_track_size.cx = windowRect.right - windowRect.left;
	g_kaillera_min_track_size.cy = windowRect.bottom - windowRect.top;

	const size_t itemCount = sizeof(g_kaillera_resize_items) / sizeof(g_kaillera_resize_items[0]);
	for (size_t i = 0; i < itemCount; ++i) {
		GetChildRectInClient(hDlg, g_kaillera_resize_items[i].id, &g_kaillera_resize_items[i].baseRect);
	}

	KailleraResizeItem* rePartItem = FindKailleraResizeItem(RE_PART);
	KailleraResizeItem* usersListItem = FindKailleraResizeItem(LV_ULIST);
	KailleraResizeItem* txtChatItem = FindKailleraResizeItem(TXT_CHAT);
	KailleraResizeItem* chatBtnItem = FindKailleraResizeItem(IDC_CHAT);
	KailleraResizeItem* createBtnItem = FindKailleraResizeItem(IDC_CREATE);
	if (rePartItem != NULL && usersListItem != NULL && txtChatItem != NULL && chatBtnItem != NULL && createBtnItem != NULL) {
		g_kaillera_top_right_width = usersListItem->baseRect.right - usersListItem->baseRect.left;
		g_kaillera_top_right_margin = g_kaillera_base_client_size.cx - usersListItem->baseRect.right;
		g_kaillera_top_gap_repart_to_list = usersListItem->baseRect.left - rePartItem->baseRect.right;
		g_kaillera_top_gap_txtchat_to_chat = chatBtnItem->baseRect.left - txtChatItem->baseRect.right;
		g_kaillera_top_gap_chat_to_create = createBtnItem->baseRect.left - chatBtnItem->baseRect.right;
		g_kaillera_top_gap_create_to_list = usersListItem->baseRect.left - createBtnItem->baseRect.right;
	}

	KailleraResizeItem* gameChatItem = FindKailleraResizeItem(RE_GCHAT);
	KailleraResizeItem* gameUsersItem = FindKailleraResizeItem(LV_GULIST);
	KailleraResizeItem* gameInputItem = FindKailleraResizeItem(TXT_GINP);
	KailleraResizeItem* gameChatBtnItem = FindKailleraResizeItem(BTN_GCHAT);
	if (gameChatItem != NULL && gameUsersItem != NULL && gameInputItem != NULL && gameChatBtnItem != NULL) {
		g_kaillera_bottom_right_width = gameUsersItem->baseRect.right - gameUsersItem->baseRect.left;
		g_kaillera_bottom_right_margin = g_kaillera_base_client_size.cx - gameUsersItem->baseRect.right;
		g_kaillera_bottom_gap_regchat_to_list = gameUsersItem->baseRect.left - gameChatItem->baseRect.right;
		g_kaillera_bottom_gap_txtginp_to_btn = gameChatBtnItem->baseRect.left - gameInputItem->baseRect.right;
		g_kaillera_bottom_gap_btn_to_list = gameUsersItem->baseRect.left - gameChatBtnItem->baseRect.right;
	}

	g_kaillera_active_splitter = KAILLERA_SPLITTER_NONE;
	g_kaillera_resize_initialized = true;
}

static void ApplyKailleraDialogResizeLayout(HWND hDlg, int clientWidth, int clientHeight) {
	if (!g_kaillera_resize_initialized)
		return;

	const int deltaX = clientWidth - g_kaillera_base_client_size.cx;
	const int deltaY = clientHeight - g_kaillera_base_client_size.cy;
	const size_t itemCount = sizeof(g_kaillera_resize_items) / sizeof(g_kaillera_resize_items[0]);

	for (size_t i = 0; i < itemCount; ++i) {
		const KailleraResizeItem& item = g_kaillera_resize_items[i];
		HWND hCtrl = GetDlgItem(hDlg, item.id);
		if (hCtrl == NULL)
			continue;

		RECT rect = item.baseRect;
		const bool anchorLeft = (item.anchors & KAILLERA_ANCHOR_LEFT) != 0;
		const bool anchorRight = (item.anchors & KAILLERA_ANCHOR_RIGHT) != 0;
		const bool anchorTop = (item.anchors & KAILLERA_ANCHOR_TOP) != 0;
		const bool anchorBottom = (item.anchors & KAILLERA_ANCHOR_BOTTOM) != 0;

		if (anchorLeft && anchorRight) {
			rect.right += deltaX;
		} else if (!anchorLeft && anchorRight) {
			rect.left += deltaX;
			rect.right += deltaX;
		}

		if (anchorTop && anchorBottom) {
			rect.bottom += deltaY;
		} else if (!anchorTop && anchorBottom) {
			rect.top += deltaY;
			rect.bottom += deltaY;
		}

		const int width = rect.right - rect.left;
		const int height = rect.bottom - rect.top;
		if (width <= 0 || height <= 0)
			continue;

		SetWindowPos(hCtrl, NULL, rect.left, rect.top, width, height,
			SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
	}

	ApplyTopSectionSplitterLayout(hDlg, clientWidth);
	ApplyBottomSectionSplitterLayout(hDlg, clientWidth, deltaY);
	ApplyJoinMessageLayout(hDlg, deltaY);

	// Redraw once after all children have moved to avoid flat-button paint artifacts while resizing.
	RedrawWindow(hDlg, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
}

static bool IsKailleraDialogFocused(){
	HWND fg = GetForegroundWindow();
	if (fg == NULL)
		return false;
	return GetAncestor(fg, GA_ROOT) == kaillera_sdlg;
}

static void LoadJoinNotifySettings(){
	int flash = nSettings::get_int("FLASH");
	int beep = nSettings::get_int("BEEP");

	g_flash_on_user_join = (flash == -1) ? 0 : (flash != 0);
	g_beep_on_user_join = (beep == -1) ? 1 : (beep != 0);
}

static void LoadJoinMessageSettingForContext(bool hostContext){
	g_join_message_host_context = hostContext;

	if (kaillera_sdlg_TXT_MSG == NULL)
		return;

	char msg[128];
	if (hostContext) {
		nSettings::get_str((char*)"JOINMSG_HOST", msg, (char*)"");
	} else {
		nSettings::get_str((char*)"JOINMSG_JOIN", msg, (char*)"");
	}
	SetWindowText(kaillera_sdlg_TXT_MSG, msg);
}

static void SaveJoinMessageSetting(){
	if (kaillera_sdlg_TXT_MSG == NULL)
		return;

	char msg[128];
	GetWindowText(kaillera_sdlg_TXT_MSG, msg, (int)sizeof(msg));
	nSettings::set_str(g_join_message_host_context ? (char*)"JOINMSG_HOST" : (char*)"JOINMSG_JOIN", msg);
}

static void SwitchJoinMessageContext(bool hostContext){
	if (g_join_message_host_context == hostContext)
		return;
	SaveJoinMessageSetting();
	LoadJoinMessageSettingForContext(hostContext);
}

static void FlashKailleraDialogIfNotFocused(){
	if (!g_flash_on_user_join)
		return;
	if (IsKailleraDialogFocused())
		return;

	FLASHWINFO fwi;
	fwi.cbSize = sizeof(fwi);
	fwi.hwnd = kaillera_sdlg;
	fwi.dwFlags = FLASHW_TIMERNOFG | FLASHW_TRAY;
	fwi.uCount = 0;
	fwi.dwTimeout = 0;
	FlashWindowEx(&fwi);
}
//=======================================================================
bool kaillera_RecordingEnabled(){
	return SendMessage(GetDlgItem(kaillera_sdlg, CHK_REC), BM_GETCHECK, 0, 0)==BST_CHECKED;
}
bool kaillera_IsHost(){
	return kaillera_is_host();
}
bool kaillera_StreamingEnabled(){
	return SendMessage(GetDlgItem(kaillera_sdlg, CHK_STREAM), BM_GETCHECK, 0, 0)==BST_CHECKED;
}
void kaillera_ConfigureStream(){
	n02_stream_configure(N02_STREAM_DEFAULT_HOST, N02_STREAM_DEFAULT_PORT, N02_STREAM_DEFAULT_PATH, N02_STREAM_DEFAULT_API_KEY);
}

// Kaillera's protocol has no room-status field of its own for this, so the
// host announces "Stream ao vivo!" toggles over the room's own game chat -
// every n02 client in the room (see kaillera_game_chat_callback) recognizes
// this exact prefix, updates its own (disabled, for non-hosts) checkbox to
// match instead of displaying the line as a normal chat message, and shows
// a "* someone ativou/desativou..." notice in its place. Non-n02 clients in
// the room just see it as an ordinary chat line.
#define N02_STREAM_LIVE_CHAT_PREFIX "[Stream ao vivo]"
// RetroArch (retroarch-k3's kaillera_sync.c) posts one anti-desync
// fingerprint line with this prefix per player at game start - still handed
// to the emulator, just kept out of the room chat since it's raw hashes.
#define N02_SYNC_CHAT_PREFIX "[SYNC] "
static void kaillera_BroadcastStreamState(bool live){
	kaillera_game_chat_send(live ? (char*)N02_STREAM_LIVE_CHAT_PREFIX " ativado!" : (char*)N02_STREAM_LIVE_CHAT_PREFIX " desativado.");
}

// "MultiTap": when checked (the default) RetroArch plugs a PSX Multitap into
// PCSX ReARMed for rooms with more than 2 players - port 1 for 3-4 players,
// ports 1 and 2 for 5-8 (retroarch-k3's kaillera_sync.c decides from the
// player count; this flag only lets the host turn it off for games that
// don't support a multitap). Host-only and announced over the room's chat
// like "Stream ao vivo!" above (on every change and to every player who
// joins): every player must agree.
#define N02_MULTITAP_CHAT_PREFIX "[MultiTap]"
//
// It follows the room's size: unchecked and disabled up to 2 players; when a
// 3rd player joins it turns on (checked) and the host can still uncheck it;
// back to 2 or fewer, it's unchecked and disabled again. See
// kaillera_UpdateMultiTapForPlayers().
static volatile bool g_multitap = false;
static int g_multitap_players = 0; // room size the box last reacted to
bool kaillera_MultiTapEnabled(){
	return g_multitap;
}
static void kaillera_SetMultiTapCheck(bool on){
	g_multitap = on;
	SendMessage(GetDlgItem(kaillera_sdlg, CHK_MULTITAP), BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0);
}
static void kaillera_BroadcastMultiTapState(bool on){
	kaillera_game_chat_send(on ? (char*)N02_MULTITAP_CHAT_PREFIX " ativado!" : (char*)N02_MULTITAP_CHAT_PREFIX " desativado.");
}

// Room list changed (someone joined/left, or we entered the room).
void __cdecl kaillera_ui_gdebug(char* arg_0, ...);
static void kaillera_UpdateMultiTapForPlayers(){
	HWND chk = GetDlgItem(kaillera_sdlg, CHK_MULTITAP);
	int players = kaillera_sdlg_LV_GULIST.RowsCount();
	bool enough = players >= 3;
	if (hosting) {
		bool wasEnough = g_multitap_players >= 3;
		if (enough && !wasEnough) {
			kaillera_SetMultiTapCheck(true);
			kaillera_BroadcastMultiTapState(true);
			kaillera_ui_gdebug("* %d jogadores na sala: MultiTap ativado (desmarque se o jogo nao suportar multitap).", players);
		} else if (!enough && g_multitap) {
			kaillera_SetMultiTapCheck(false);
			kaillera_BroadcastMultiTapState(false);
			kaillera_ui_gdebug("* Menos de 3 jogadores na sala: MultiTap desativado.");
		}
	} else if (!enough && g_multitap) {
		// The host does the same - don't wait for its announcement.
		kaillera_SetMultiTapCheck(false);
	}
	g_multitap_players = players;
	EnableWindow(chk, hosting && enough);
}

// The memory card: each player picks their own slot's in the room's list -
// "Sem M. Card", "M. Card Online" or "M. Card da ISO" (common/n02_mcchoice.h:
// the 1P's fills slot 1, the 2P's slot 2) - which every PCSX ReARMed of the
// match plays with, fetched from WE Camp (wg-camp) at game start and sent
// back as the game saves (kailleraclient.cpp's kailleraMemcardPrepare/
// Finish). Only enabled while logged in to WE Camp in a PS1 room (whoever
// isn't stays on "Sem M. Card"), and remembered for the next rooms
// (KAILLERA_MEMCARD_CHOICE). Everybody's choice comes in over the room's
// chat - ours too, the server sends it back - so all the PCs have the same
// table when the game starts; the slots are fixed then
// (kaillera_game_callback()). The old "Sem M. Card" checkbox stays hidden.
extern int kaillera_sdlg_MODE;
static n02_mcchoices g_room_mc;
static int g_mc_announced = -1;          // the choice we last told this room (-1: nothing yet)
static bool g_mc_announced_nologin = false;
static int g_game_mc_slots[2] = { N02_MEMCARD_CHOICE_NONE, N02_MEMCARD_CHOICE_NONE };
void kaillera_GetGameMcSlots(int slot[2]){
	slot[0] = g_game_mc_slots[0];
	slot[1] = g_game_mc_slots[1];
}
static bool McRoomIsPcsx(){
	return n02_mcchoice_is_pcsx(GAME);
}
// Ours, as the room should see it.
static int McOwnChoice(){
	if (!n02_wecamp_logged_in() || !McRoomIsPcsx())
		return N02_MEMCARD_CHOICE_NONE;
	int choice = nSettings::get_int("KAILLERA_MEMCARD_CHOICE", N02_MEMCARD_CHOICE_ONLINE);
	return choice >= N02_MEMCARD_CHOICE_NONE && choice <= N02_MEMCARD_CHOICE_ISO ? choice : N02_MEMCARD_CHOICE_NONE;
}
static bool McCanChoose(){
	return n02_wecamp_logged_in() && McRoomIsPcsx() && !kaillera_is_game_running()
		&& KSSDFA.state == 0 && KSSDFA.input != KSSDFA_START_GAME;
}
static void kaillera_UpdateMemcardControls(){
	HWND chk = GetDlgItem(kaillera_sdlg, CHK_NOMEMCARD);
	HWND cmb = GetDlgItem(kaillera_sdlg, CMB_MEMCARD);
	if (chk == NULL || cmb == NULL)
		return;
	bool inRoom = kaillera_sdlg_MODE == 0 && !kaillera_sdlg_toggle; // not the "Swap" game-list view
	ShowWindow(chk, SW_HIDE);
	SendMessage(cmb, CB_SETCURSEL, McOwnChoice(), 0);
	ShowWindow(cmb, inRoom ? SW_SHOW : SW_HIDE);
	EnableWindow(cmb, McCanChoose());
}

// "M. Card Online" and "M. Card da ISO" only count for a player whose WE Camp
// account the room confirmed (Walter, 2026-10-14: whoever isn't confirmed
// gets an empty slot, nothing to load or save).
// Kaillera itself has no passwords (anybody can use any nick), so the proof
// goes through wg-camp. The host - logged in or not - checks every player as
// soon as they enter the room: it asks in the room chat
// (N02_TICKET_REQUEST), the newcomer's DLL answers with a single-use
// "ticket" bound to this room (the game id) that it gets from WE Camp - or
// N02_TICKET_NOACCOUNT when it isn't logged in - and the host's DLL checks
// the ticket with WE Camp and tells the room who confirmed
// (N02_TICKET_CONFIRMED) or who didn't (N02_TICKET_NOLOGIN: no valid ticket,
// a ticket of another account than its nick, or no answer within
// N02_LOGIN_CHECK_TIMEOUT_MS). All of it goes after N02_TICKET_CHAT_PREFIX.
// The host also announces the room's confirmed accounts (N02_TICKET_ACCOUNTS:
// its own when logged in, plus everybody it confirmed) on every change and
// to every joiner; at game start every PC asks WE Camp for the cards of
// exactly that list, so they all load the same slots. Nobody is removed:
// whoever didn't confirm gets a notice and plays without a card.
// Network calls run on worker threads, which hand their result back to the
// room dialog (WM_N02_*) - chat sends happen on the dialog's thread, like
// the buttons'.
void __cdecl kaillera_gdebug_color(COLORREF color, char* arg_0, ...);
void __cdecl kaillera_gdebug_alert(char* arg_0, ...);
void __cdecl kaillera_gdebug(char* arg_0, ...);
void __cdecl kaillera_ui_gdebug(char* arg_0, ...);
#define N02_LOGIN_COLOR_OK  RGB(0, 153, 0)
#define N02_LOGIN_COLOR_BAD RGB(192, 0, 0)
#define N02_TICKET_CHAT_PREFIX "[WE Camp] "
#define N02_TICKET_REQUEST   "conta?"     // host: "show me your account"
#define N02_TICKET_NOACCOUNT "sem conta"  // player: not logged in to WE Camp
#define N02_TICKET_CONFIRMED "ok "        // host: "ok <nick>" - that player confirmed
#define N02_TICKET_NOLOGIN   "sem login " // host: "sem login <nick>" - that one didn't
#define N02_TICKET_ACCOUNTS  "contas: "   // host: "contas: <nick>,<nick>" ("-" = none) - the confirmed accounts
#define N02_LOGIN_CHECK_TIMEOUT_MS 25000
#define WM_N02_SENDCHAT    (WM_APP + 80)
#define WM_N02_LOGINRESULT (WM_APP + 81)

static bool IsOwnNick(const char* nick){
	char me[32];
	kaillera_get_username(me, sizeof(me));
	return _stricmp(nick, me) == 0;
}
// Only the room's owner asks for accounts and confirms them.
static bool IsRoomOwner(const char* nick){
	int x = kaillera_sdlg_gameslv.Find(kaillera_get_game_id());
	if (x < 0)
		return true; // our room isn't in the list (shouldn't happen) - don't break the check
	char owner[64];
	kaillera_sdlg_gameslv.CheckRow(owner, sizeof(owner), 3, x); // "User" column
	owner[sizeof(owner) - 1] = 0;
	return _stricmp(owner, nick) == 0;
}

// Tells the room our memory card choice: on entering, again whenever somebody
// else enters (force - so they learn it) and when it changes (the list, or a
// login the site refused).
static void McAnnounceOwn(bool force){
	if (!inGame || kaillera_sdlg_MODE != 0)
		return; // not in a room
	int choice = McOwnChoice();
	bool noLogin = !n02_wecamp_logged_in();
	if (!force && (kaillera_is_game_running() || (choice == g_mc_announced && noLogin == g_mc_announced_nologin)))
		return;
	g_mc_announced = choice;
	g_mc_announced_nologin = noLogin;
	char line[64];
	n02_mcchoice_line(choice, noLogin, line, sizeof(line));
	kaillera_game_chat_send(line);
}

// Where a player is in the room's list - 0 = 1P (the server's join order,
// see kaillera_game_callback()); -1 = not in it.
static int McRoomPosition(const char* nick){
	char name[32];
	int n = kaillera_sdlg_LV_GULIST.RowsCount();
	for (int i = 0; i < n; i++) {
		kaillera_sdlg_LV_GULIST.CheckRow(name, sizeof(name) - 1, 0, i);
		name[sizeof(name) - 1] = 0;
		if (_stricmp(name, nick) == 0)
			return i;
	}
	return -1;
}

// Every player's chat: somebody's choice came in (ours too) - only in PS1
// rooms, the others play without memory card anyway.
static void McChoiceNotice(const char* nick, int choice, bool noLogin){
	if (!McRoomIsPcsx())
		return;
	bool own = IsOwnNick(nick);
	if (noLogin) {
		if (own)
			kaillera_gdebug_color(N02_LOGIN_COLOR_BAD, "* Voce nao esta logado no WE Camp: Sem M. Card. Para usar o M. Card Online ou o da ISO, "
				"entre na sua conta pelo botao \"Conta WE Camp\" da tela inicial do Kaillera.");
		else
			kaillera_gdebug("* %s nao esta logado no WE Camp: Sem M. Card.", nick);
		return;
	}
	int pos = McRoomPosition(nick);
	char slot[64] = "";
	if (pos == 0 || pos == 1)
		_snprintf(slot, sizeof(slot) - 1, " (slot %d)", pos + 1);
	else if (pos > 1)
		_snprintf(slot, sizeof(slot) - 1, " (do 3P em diante nao ha slot de memory card)");
	if (own)
		kaillera_gdebug("* Voce escolheu %s%s.", n02_mcchoice_label(choice), slot);
	else
		kaillera_gdebug("* %s escolheu %s%s.", nick, n02_mcchoice_label(choice), slot);
}

// Host side: every other player in the room and where their account check
// is. Touched by the core thread (joins/parts/chat) and the dialog thread
// (timeouts, results).
struct LoginCheck {
	char nick[32];
	unsigned short uid;
	DWORD since;
	int state; // 0 = waiting for an answer, 1 = checking it, 2 = confirmed,
	           // 3 = not confirmed (their memory card choice doesn't count)
};
static LoginCheck g_login_checks[16];
static int g_login_check_count = 0;
static CRITICAL_SECTION g_login_checks_cs;
static bool g_login_checks_cs_ready = false;
static void LoginChecksLock(){
	if (!g_login_checks_cs_ready) {
		InitializeCriticalSection(&g_login_checks_cs);
		g_login_checks_cs_ready = true;
	}
	EnterCriticalSection(&g_login_checks_cs);
}
static void LoginChecksUnlock(){
	LeaveCriticalSection(&g_login_checks_cs);
}
static void LoginChecksClear(){
	LoginChecksLock();
	g_login_check_count = 0;
	LoginChecksUnlock();
}
static void LoginCheckAdd(const char* nick, unsigned short uid){
	LoginChecksLock();
	int i;
	for (i = 0; i < g_login_check_count; i++)
		if (g_login_checks[i].uid == uid)
			break;
	if (i == g_login_check_count && g_login_check_count < 16)
		g_login_check_count++;
	if (i < 16) {
		strncpy(g_login_checks[i].nick, nick, 31);
		g_login_checks[i].nick[31] = 0;
		g_login_checks[i].uid = uid;
		g_login_checks[i].since = GetTickCount();
		g_login_checks[i].state = 0;
	}
	LoginChecksUnlock();
}
static void LoginCheckRemove(unsigned short uid){
	LoginChecksLock();
	for (int i = 0; i < g_login_check_count; i++) {
		if (g_login_checks[i].uid == uid) {
			g_login_checks[i] = g_login_checks[--g_login_check_count];
			break;
		}
	}
	LoginChecksUnlock();
}
static void LoginCheckSetState(unsigned short uid, int state){
	LoginChecksLock();
	for (int i = 0; i < g_login_check_count; i++)
		if (g_login_checks[i].uid == uid)
			g_login_checks[i].state = state;
	LoginChecksUnlock();
}

// The room's confirmed WE Camp accounts, comma separated: the host's own
// (when logged in - its nick is the account's then) and every player it
// confirmed. Other players keep the owner's last announcement. The game's
// list is fixed at game start (kaillera_game_callback()).
#define N02_ACCOUNTS_LEN (16 * 32 + 16)
static char g_room_accounts[N02_ACCOUNTS_LEN] = ""; // non-host: the owner's last list
static char g_game_accounts[N02_ACCOUNTS_LEN] = ""; // the game that started
// An older host never announces the list: then nobody's card counts.
static bool g_room_accounts_known = false;
static bool g_game_accounts_known = false;
static void kaillera_UpdateStreamLock();
static void HostAccounts(char* out, int cap){
	out[0] = 0;
	if (n02_wecamp_logged_in())
		kaillera_get_username(out, cap);
	LoginChecksLock();
	for (int i = 0; i < g_login_check_count; i++) {
		if (g_login_checks[i].state != 2)
			continue;
		if (out[0] && strlen(out) + 1 < (size_t)cap)
			strcat(out, ",");
		if (strlen(out) + strlen(g_login_checks[i].nick) < (size_t)cap)
			strcat(out, g_login_checks[i].nick);
	}
	LoginChecksUnlock();
}
static void CurrentAccounts(char* out, int cap){
	if (hosting) {
		HostAccounts(out, cap);
	} else {
		strncpy(out, g_room_accounts, cap - 1);
		out[cap - 1] = 0;
	}
}
static void BroadcastAccounts(){
	if (!hosting)
		return;
	char list[N02_ACCOUNTS_LEN], line[N02_ACCOUNTS_LEN + 32];
	HostAccounts(list, sizeof(list));
	_snprintf(line, sizeof(line), "%s%s%s", N02_TICKET_CHAT_PREFIX, N02_TICKET_ACCOUNTS, list[0] ? list : "-");
	line[sizeof(line) - 1] = 0;
	kaillera_game_chat_send(line);
	kaillera_UpdateStreamLock();
}

// "Stream ao vivo!" is mandatory once 2+ players in the room have a confirmed
// WE Camp account (HostAccounts()): the host's box is checked and disabled,
// so every such match has its stream - WE Camp's live scores and the
// friendly's "who left mid-game" come from it (Walter, 2026-11-07). Under 2
// again, the box goes back to the host's own choice (KAILLERA_STREAM_LIVE),
// which the forced "on" never overwrites. Other players follow the host's
// announcement, as always (kaillera_game_chat_callback()).
static bool g_stream_forced = false;
static int CountAccounts(const char* list){
	int n = 0;
	for (const char* p = list; *p; p++)
		if (*p != ',' && (p == list || p[-1] == ','))
			n++;
	return n;
}
static void kaillera_UpdateStreamLock(){
	HWND chk = GetDlgItem(kaillera_sdlg, CHK_STREAM);
	bool forced = false;
	if (hosting) {
		char list[N02_ACCOUNTS_LEN];
		HostAccounts(list, sizeof(list));
		forced = CountAccounts(list) >= 2;
	}
	bool checked = SendMessage(chk, BM_GETCHECK, 0, 0) == BST_CHECKED;
	if (forced && !checked) {
		SendMessage(chk, BM_SETCHECK, BST_CHECKED, 0);
		kaillera_BroadcastStreamState(true);
	} else if (!forced && g_stream_forced && hosting) {
		bool saved = nSettings::get_int("KAILLERA_STREAM_LIVE", 0) != 0;
		if (saved != checked) {
			SendMessage(chk, BM_SETCHECK, saved ? BST_CHECKED : BST_UNCHECKED, 0);
			kaillera_BroadcastStreamState(saved);
		}
	}
	if (forced && !g_stream_forced)
		kaillera_ui_gdebug("* 2 ou mais jogadores logados no WE Camp: o Stream ao vivo e obrigatorio. Joguem ate o fim, mesmo "
			"faltando pouco tempo: quem sai no meio de um jogo (ou perde a conexao) perde o triplo de XP, no campeonato ou no "
			"amistoso - se a conexao cair, voltem em ate 20 minutos e terminem outra partida antes de sair.");
	g_stream_forced = forced;
	EnableWindow(chk, hosting && !forced);
}
// The game that started: its confirmed WE Camp accounts (nicks, comma
// separated, the host's list at the start) - false when the host never told
// them (an older DLL): nobody's counts then. kailleraclient.cpp's notice of
// who isn't logged in / "play to the end" (PrepareAccountNotice()).
bool kaillera_GetGameAccounts(char* out, int cap){
	out[0] = 0;
	if (!g_game_accounts_known)
		return false;
	strncpy(out, g_game_accounts, cap - 1);
	out[cap - 1] = 0;
	return true;
}

static void PostRoomChat(const char* text){
	char* copy = _strdup(text);
	if (copy && !PostMessage(kaillera_sdlg, WM_N02_SENDCHAT, 0, (LPARAM)copy))
		free(copy);
}

// Joiner side: post a fresh ticket for this room (worker thread).
static unsigned int g_ticket_room = 0xFFFFFFFF;           // room whose host we answered
static unsigned int g_ticket_confirmed_room = 0xFFFFFFFF; // room whose host confirmed us
static DWORD WINAPI SendTicketThread(LPVOID){
	char room[16], ticket[64], err[300];
	wsprintf(room, "%u", kaillera_get_game_id());
	if (!n02_wecamp_get_ticket(room, ticket, sizeof(ticket), err, sizeof(err))) {
		kaillera_ui_gdebug("* Nao consegui confirmar sua conta WE Camp para esta sala: %s", err);
		// The site refused our login (it's forgotten now): answer like any
		// player without one, so the host doesn't wait for the timeout.
		if (!n02_wecamp_logged_in())
			PostRoomChat(N02_TICKET_CHAT_PREFIX N02_TICKET_NOACCOUNT);
		return 0;
	}
	char line[128];
	wsprintf(line, "%s%s", N02_TICKET_CHAT_PREFIX, ticket);
	PostRoomChat(line);
	return 0;
}
// Joiner side: answer the host's account check - our ticket, or "sem conta".
// Once per room (the host asks the whole room on every join).
static void AnswerAccountCheck(){
	unsigned int room = kaillera_get_game_id();
	if (g_ticket_confirmed_room == room || g_ticket_room == room)
		return;
	g_ticket_room = room;
	if (!n02_wecamp_logged_in()) {
		PostRoomChat(N02_TICKET_CHAT_PREFIX N02_TICKET_NOACCOUNT);
		return;
	}
	HANDLE t = n02_create_thread(SendTicketThread, NULL);
	if (t) CloseHandle(t);
}

// Host side: check one ticket (worker thread) and hand the verdict to the
// dialog thread.
struct LoginResult {
	char nick[32];
	char account[32];
	char err[200];
	bool ok;
};
struct VerifyJob {
	char nick[32];
	char ticket[64];
	char room[16];
};
static DWORD WINAPI VerifyTicketThread(LPVOID param){
	VerifyJob* job = (VerifyJob*)param;
	LoginResult* r = new LoginResult;
	memset(r, 0, sizeof(*r));
	strncpy(r->nick, job->nick, 31);
	r->ok = n02_wecamp_verify_ticket(job->ticket, job->room, r->account, sizeof(r->account), r->err, sizeof(r->err));
	delete job;
	if (!PostMessage(kaillera_sdlg, WM_N02_LOGINRESULT, 0, (LPARAM)r))
		delete r;
	return 0;
}
// Host side (core thread): a player answered the account check - with its
// ticket, or N02_TICKET_NOACCOUNT.
static void StartTicketCheck(const char* nick, const char* answer){
	bool noAccount = strcmp(answer, N02_TICKET_NOACCOUNT) == 0;
	LoginChecksLock();
	bool start = false;
	for (int i = 0; i < g_login_check_count; i++) {
		int state = g_login_checks[i].state;
		// A ticket that took longer than the timeout (state 3) still counts.
		if (_stricmp(g_login_checks[i].nick, nick) == 0 && (state == 0 || (state == 3 && !noAccount))) {
			g_login_checks[i].state = 1;
			start = true;
			break;
		}
	}
	LoginChecksUnlock();
	if (!start)
		return; // already confirmed / being checked, or not someone we wait for
	if (noAccount) {
		// Same way to the dialog thread as a checked ticket's verdict.
		LoginResult* r = new LoginResult;
		memset(r, 0, sizeof(*r));
		strncpy(r->nick, nick, 31);
		strcpy(r->err, "nao esta logado");
		if (!PostMessage(kaillera_sdlg, WM_N02_LOGINRESULT, 0, (LPARAM)r))
			delete r;
		return;
	}
	VerifyJob* job = new VerifyJob;
	memset(job, 0, sizeof(*job));
	strncpy(job->nick, nick, 31);
	strncpy(job->ticket, answer, 63);
	wsprintf(job->room, "%u", kaillera_get_game_id());
	HANDLE t = n02_create_thread(VerifyTicketThread, job);
	if (t) CloseHandle(t); else delete job;
}

// Every player's chat: this one's WE Camp account wasn't confirmed, so their
// slot goes without a card whatever they chose (the others' work as usual).
// why = the host's reason (NULL on the other players' DLLs, which only get
// the nick). Nothing to add for a player who isn't logged in at all - their
// own "[M. Card] sem login" already said so (McChoiceNotice()).
static void kaillera_NoLoginNotice(const char* nick, const char* why){
	if (!McRoomIsPcsx() || n02_mcchoices_no_login(&g_room_mc, nick) || (why && strcmp(why, "nao esta logado") == 0))
		return;
	if (IsOwnNick(nick)) {
		kaillera_gdebug_color(N02_LOGIN_COLOR_BAD, "* O host nao conseguiu confirmar a sua conta WE Camp: o seu slot vai sem memory card.");
		return;
	}
	char reason[160] = "";
	if (why)
		_snprintf(reason, sizeof(reason) - 1, " (%s)", why);
	kaillera_gdebug_color(N02_LOGIN_COLOR_BAD, "* A conta WE Camp de %s nao foi confirmada%s: o slot dele vai sem memory card.",
		nick, reason);
}

// Host: a player didn't prove a WE Camp account. They stay and play - with
// an empty slot - and every player is told why.
static void LoginCheckFailed(unsigned short uid, const char* nick, const char* why){
	LoginCheckSetState(uid, 3);
	char line[64];
	wsprintf(line, "%s%s%s", N02_TICKET_CHAT_PREFIX, N02_TICKET_NOLOGIN, nick);
	kaillera_game_chat_send(line);
	kaillera_NoLoginNotice(nick, why);
	kaillera_UpdateMemcardControls();
}

// Dialog thread, once a second (WM_TIMER): whoever never answered the check.
static void LoginChecksTick(){
	if (!hosting)
		return;
	unsigned short late[16];
	char lateNick[16][32];
	int n = 0;
	DWORD now = GetTickCount();
	LoginChecksLock();
	for (int i = 0; i < g_login_check_count; i++) {
		if (g_login_checks[i].state == 0 && now - g_login_checks[i].since > N02_LOGIN_CHECK_TIMEOUT_MS) {
			late[n] = g_login_checks[i].uid;
			memcpy(lateNick[n], g_login_checks[i].nick, 32);
			n++;
		}
	}
	LoginChecksUnlock();
	for (int i = 0; i < n; i++)
		LoginCheckFailed(late[i], lateNick[i], "nao respondeu a tempo");
}

// Host: players whose account check hasn't finished although they picked a
// WE Camp card - the game can't start before (a late answer would change
// their slot on some PCs only).
static int McChecksPendingWithCard(){
	int n = 0;
	LoginChecksLock();
	for (int i = 0; i < g_login_check_count; i++) {
		int state = g_login_checks[i].state;
		if ((state == 0 || state == 1) && n02_mcchoices_get(&g_room_mc, g_login_checks[i].nick) > N02_MEMCARD_CHOICE_NONE)
			n++;
	}
	LoginChecksUnlock();
	return n;
}

// Host: players who told the room they're logged in to WE Camp (their
// "[M. Card]" line) but whose account check hasn't finished.
static int LoginChecksPendingLoggedIn(){
	int n = 0;
	LoginChecksLock();
	for (int i = 0; i < g_login_check_count; i++) {
		int state = g_login_checks[i].state;
		const char* nick = g_login_checks[i].nick;
		if ((state == 0 || state == 1) && n02_mcchoices_get(&g_room_mc, nick) >= 0 && !n02_mcchoices_no_login(&g_room_mc, nick))
			n++;
	}
	LoginChecksUnlock();
	return n;
}
// Host: a check still running could make "Stream ao vivo!" mandatory
// (kaillera_UpdateStreamLock()) - a game started now would go without it.
static bool StreamLockPending(){
	if (!hosting || g_stream_forced)
		return false;
	char list[N02_ACCOUNTS_LEN];
	HostAccounts(list, sizeof(list));
	return CountAccounts(list) + LoginChecksPendingLoggedIn() >= 2;
}

// Dialog thread: a player's answer to the check was looked at.
static void LoginCheckResult(LoginResult* r){
	bool confirmed = r->ok && _stricmp(r->account, r->nick) == 0;
	unsigned short uid = 0;
	bool known = false;
	LoginChecksLock();
	for (int i = 0; i < g_login_check_count; i++) {
		if (_stricmp(g_login_checks[i].nick, r->nick) == 0 && g_login_checks[i].state == 1) {
			uid = g_login_checks[i].uid;
			known = true;
			if (confirmed)
				g_login_checks[i].state = 2;
			break;
		}
	}
	LoginChecksUnlock();
	if (!known || !hosting)
		return;
	if (confirmed) {
		kaillera_gdebug_color(N02_LOGIN_COLOR_OK, "* %s confirmou a conta WE Camp.", r->nick);
		// Everybody else sees it too (and that player stops answering).
		char line[64];
		wsprintf(line, "%s%s%s", N02_TICKET_CHAT_PREFIX, N02_TICKET_CONFIRMED, r->nick);
		kaillera_game_chat_send(line);
		BroadcastAccounts();
	} else if (r->ok) {
		char why[96];
		wsprintf(why, "o login e da conta %s", r->account);
		LoginCheckFailed(uid, r->nick, why);
	} else {
		LoginCheckFailed(uid, r->nick, r->err[0] ? r->err : "login invalido");
	}
}

// Players of the game that just started, in the room list's order - which is
// the server's join order, i.e. 1P, 2P, ... (kaillera_game_callback()).
static char g_game_players[8][32];
static int g_game_player_count = 0;
int kaillera_GetGamePlayers(char out[][32], int max){
	int n = g_game_player_count < max ? g_game_player_count : max;
	for (int i = 0; i < n; i++)
		memcpy(out[i], g_game_players[i], 32);
	return n;
}
void kaillera_GetOwnerName(char* out, int cap){
	kaillera_get_username(out, cap);
}
extern char kaillera_sdlg_NAME[128];
extern char kaillera_sdlg_ip[128];
void kaillera_GetServerName(char* out, int cap){
	strncpy(out, kaillera_sdlg_NAME[0] ? kaillera_sdlg_NAME : kaillera_sdlg_ip, cap - 1);
	out[cap - 1] = 0;
}
int kaillera_sdlg_MODE;
void kaillera_sdlgGameMode(bool toggle = false){
	kaillera_sdlg_MODE = 0;
	if (!toggle){
		SetWindowText(GetDlgItem(kaillera_sdlg, IDC_CREATE), "Swap");
		kaillera_sdlg_toggle = false;
	} else {
		kaillera_sdlg_toggle = false;
	}
	ShowWindow(kaillera_sdlg_CHK_REC,SW_SHOW);
	{
		HWND chkStream = GetDlgItem(kaillera_sdlg, CHK_STREAM);
		ShowWindow(chkStream, SW_SHOW);
		if (!toggle) {
			// Entering the room: the host starts from its saved choice, alone
			// in the room too (a solo game streams like any other); a non-host
			// follows the host's announcement (kaillera_game_chat_callback()).
			int streamChecked = hosting ? nSettings::get_int("KAILLERA_STREAM_LIVE", 0) : 0;
			SendMessage(chkStream, BM_SETCHECK, streamChecked ? BST_CHECKED : BST_UNCHECKED, 0);
		}
		EnableWindow(chkStream, hosting);
	}
	{
		ShowWindow(GetDlgItem(kaillera_sdlg, CHK_MULTITAP), SW_SHOW);
		// Everybody starts unchecked; it follows the room's size from here
		// (the host's announcement is what the other players go by).
		if (!toggle) {
			g_multitap_players = 0;
			kaillera_SetMultiTapCheck(false);
		}
		kaillera_UpdateMultiTapForPlayers();
	}
	if (!toggle) {
		// Only when entering the room, not on the "Swap" view toggle - that
		// would wipe the choices the room already told us.
		LoginChecksClear();
		g_ticket_room = 0xFFFFFFFF;
		g_ticket_confirmed_room = 0xFFFFFFFF;
		n02_mcchoices_clear(&g_room_mc);
		g_mc_announced = -1;
		g_room_accounts[0] = 0;
		g_room_accounts_known = false;
		g_stream_forced = false; // the box starts from the saved choice above
	}
	kaillera_UpdateStreamLock();
	kaillera_UpdateMemcardControls();
	ShowWindow(kaillera_sdlg_RE_GCHAT,SW_SHOW);
	ShowWindow(kaillera_sdlg_TXT_GINP,SW_SHOW);
	ShowWindow(kaillera_sdlg_LV_GULIST.handle,SW_SHOW);
	ShowWindow(kaillera_sdlg_BTN_START,SW_SHOW);
	ShowWindow(kaillera_sdlg_BTN_DROP,SW_SHOW);
	ShowWindow(kaillera_sdlg_BTN_LEAVE,SW_SHOW);
	ShowWindow(kaillera_sdlg_BTN_KICK,SW_SHOW);
	ShowWindow(kaillera_sdlg_BTN_LAGSTAT,SW_SHOW);
	ShowWindow(kaillera_sdlg_BTN_OPTIONS,SW_SHOW);
	ShowWindow(kaillera_sdlg_BTN_ADVERTISE,SW_SHOW);
	// retry-connect: any player picks the replay (Walter, 2026-12-03) - one
	// who isn't the room's owner asks the owner's PC, which starts it and
	// keeps the controls (kaillera_retryconnect_request()).
	ShowWindow(kaillera_sdlg_BTN_RETRYCONNECT, SW_SHOW);
	EnableWindow(kaillera_sdlg_BTN_RETRYCONNECT, TRUE);
	ShowWindow(kaillera_sdlg_BTN_GCHAT,SW_SHOW);
	ShowWindow(kaillera_sdlg_MINGUIUPDATE,SW_SHOW);
	ShowWindow(kaillera_sdlg_TXT_MSG,SW_SHOW);
	ShowWindow(kaillera_sdlg_JOINMSG_LBL,SW_SHOW);
	ShowWindow(kaillera_sdlg_gameslv.handle,SW_HIDE);
}

void kaillera_sdlgNormalMode(bool toggle = false){
	if (!toggle){
		kaillera_sdlg_MODE = 1;
		hosting = false;
		SetWindowText(GetDlgItem(kaillera_sdlg, IDC_CREATE), "Create");
	} else {
		kaillera_sdlg_toggle = true;
	}
	ShowWindow(kaillera_sdlg_CHK_REC,SW_HIDE);
	ShowWindow(GetDlgItem(kaillera_sdlg, CHK_STREAM), SW_HIDE);
	ShowWindow(GetDlgItem(kaillera_sdlg, CHK_NOMEMCARD), SW_HIDE);
	ShowWindow(GetDlgItem(kaillera_sdlg, CHK_MULTITAP), SW_HIDE);
	ShowWindow(GetDlgItem(kaillera_sdlg, CMB_MEMCARD), SW_HIDE);
	if (!toggle)
		LoginChecksClear();
	ShowWindow(kaillera_sdlg_RE_GCHAT,SW_HIDE);
	ShowWindow(kaillera_sdlg_TXT_GINP,SW_HIDE);
	ShowWindow(kaillera_sdlg_LV_GULIST.handle,SW_HIDE);
	ShowWindow(kaillera_sdlg_BTN_START,SW_HIDE);
	ShowWindow(kaillera_sdlg_BTN_DROP,SW_HIDE);
	ShowWindow(kaillera_sdlg_BTN_LEAVE,SW_HIDE);
	ShowWindow(kaillera_sdlg_BTN_KICK,SW_HIDE);
	ShowWindow(kaillera_sdlg_BTN_LAGSTAT,SW_HIDE);
	ShowWindow(kaillera_sdlg_BTN_OPTIONS,SW_HIDE);
	ShowWindow(kaillera_sdlg_BTN_ADVERTISE,SW_HIDE);
	ShowWindow(kaillera_sdlg_BTN_RETRYCONNECT,SW_HIDE);
	ShowWindow(kaillera_sdlg_BTN_GCHAT,SW_HIDE);
	ShowWindow(kaillera_sdlg_MINGUIUPDATE,SW_HIDE);
	ShowWindow(kaillera_sdlg_TXT_MSG,SW_HIDE);
	ShowWindow(kaillera_sdlg_JOINMSG_LBL,SW_HIDE);
	ShowWindow(kaillera_sdlg_gameslv.handle,SW_SHOW);
}
//===================================

int kaillera_sdlg_gameslvColumn;
int kaillera_sdlg_gameslvColumnTypes[7] = {1, 0, 1, 1, 1, 0, 0};  // 1=string, 0=numeric; columns: Game, GameID, Emulator, User, Status, Users
int kaillera_sdlg_gameslvColumnOrder[7];

static int kaillera_game_status_rank(const char *status){
	if (status == NULL)
		return INT_MAX;
	if (strcmp(status, "Waiting") == 0)
		return 0;
	if (strcmp(status, "Playing") == 0)
		return 1;
	return 2;
}

int CALLBACK kaillera_sdlg_gameslvCompareFunc(LPARAM lParam1, LPARAM lParam2, LPARAM lParamSort){
	const int sortColumn = (int)lParamSort;

	int ind1 = kaillera_sdlg_gameslv.Find(lParam1);
	int ind2 = kaillera_sdlg_gameslv.Find(lParam2);
	if (ind1 == -1 || ind2 == -1)
		return 0;

	char ItemText1[128];
	char ItemText2[128];

		
	kaillera_sdlg_gameslv.CheckRow(ItemText1, 128, sortColumn, ind1);
	kaillera_sdlg_gameslv.CheckRow(ItemText2, 128, sortColumn, ind2);

	const bool ascending = kaillera_sdlg_gameslvColumnOrder[sortColumn] != 0;
	if (sortColumn == 4) {
		int rank1 = kaillera_game_status_rank(ItemText1);
		int rank2 = kaillera_game_status_rank(ItemText2);

		if (rank1 != rank2)
			return ascending ? (rank1 > rank2 ? 1 : -1) : (rank1 > rank2 ? -1 : 1);

		// Tie-break by game name to keep status grouping stable.
		char name1[128];
		char name2[128];
		kaillera_sdlg_gameslv.CheckRow(name1, 128, 0, ind1);
		kaillera_sdlg_gameslv.CheckRow(name2, 128, 0, ind2);
		int nameCmp = strcmp(name1, name2);
		if (nameCmp != 0)
			return ascending ? nameCmp : -nameCmp;
		return 0;
	}

	if (kaillera_sdlg_gameslvColumnTypes[sortColumn]) {
		if (ascending)
			return strcmp(ItemText1, ItemText2);
		else
			return -1*strcmp(ItemText1, ItemText2);
	} else {
		ind1 = atoi(ItemText1);
		ind2 = atoi(ItemText2);

		if (ascending)
			return (ind1==ind2? 0 : (ind1>ind2? 1 : -1));
		else
			return (ind1==ind2? 0 : (ind1>ind2? -1 : 1));

	}
}

void kaillera_sdlg_gameslvReSort() {
	ListView_SortItems(kaillera_sdlg_gameslv.handle, kaillera_sdlg_gameslvCompareFunc, kaillera_sdlg_gameslvColumn);
}

void kaillera_sdlg_gameslvSort(int column) {
	kaillera_sdlg_gameslvColumn = column;

	if (kaillera_sdlg_gameslvColumnOrder[column])
		kaillera_sdlg_gameslvColumnOrder[column] = 0;
	else
		kaillera_sdlg_gameslvColumnOrder[column] = 5;

	kaillera_sdlg_gameslvReSort();
}
//========================


int kaillera_sdlg_userslvColumn;
int kaillera_sdlg_userslvColumnTypes[5] = {1, 0, 0, 1, 1};  // Name, Ping, UID, Status, Connection
int kaillera_sdlg_userslvColumnOrder[5];

int CALLBACK kaillera_sdlg_userslvCompareFunc(LPARAM lParam1, LPARAM lParam2, LPARAM lParamSort){
	const int sortColumn = (int)lParamSort;
	int ind1 = kaillera_sdlg_userslv.Find(lParam1);
	int ind2 = kaillera_sdlg_userslv.Find(lParam2);
	if (ind1 == -1 || ind2 == -1)
		return 0;
	char ItemText1[128];
	char ItemText2[128];
	kaillera_sdlg_userslv.CheckRow(ItemText1, 128, sortColumn, ind1);
	kaillera_sdlg_userslv.CheckRow(ItemText2, 128, sortColumn, ind2);
	if (kaillera_sdlg_userslvColumnTypes[sortColumn]) {
		if (kaillera_sdlg_userslvColumnOrder[sortColumn])
			return strcmp(ItemText1, ItemText2);
		else
			return -1* strcmp(ItemText1, ItemText2);
	} else {
		ind1 = atoi(ItemText1);
		ind2 = atoi(ItemText2);
		if (kaillera_sdlg_userslvColumnOrder[sortColumn])
			return (ind1==ind2? 0 : (ind1>ind2? 1 : -1));
		else
			return (ind1==ind2? 0 : (ind1>ind2? -1 : 1));
	}
}

void kaillera_sdlg_userslvReSort() {
	ListView_SortItems(kaillera_sdlg_userslv.handle, kaillera_sdlg_userslvCompareFunc, kaillera_sdlg_userslvColumn);
}

void kaillera_sdlg_userslvSort(int column) {
	kaillera_sdlg_userslvColumn = column;

	if (kaillera_sdlg_userslvColumnOrder[column])
		kaillera_sdlg_userslvColumnOrder[column] = 0;
	else
		kaillera_sdlg_userslvColumnOrder[column] = 5;

	kaillera_sdlg_userslvReSort();
}

//====================

void kaillera_outp(char * line){
	re_append(kaillera_sdlg_partchat, line, 0);
}


void kaillera_goutp(char * line){
	re_append(kaillera_sdlg_RE_GCHAT, line, 0);
}

static const COLORREF KAILLERA_COLOR_GREEN = 0x00009900; // matches kaillera_ui_motd()
static const COLORREF KAILLERA_COLOR_DARK_BLUE = RGB(0, 0, 102); // join/leave in lobby chat
static const COLORREF KAILLERA_COLOR_RED = RGB(192, 0, 0); // something to fix before starting

static void AppendFormattedLine(HWND hwnd, COLORREF color, char* fmt, va_list args, bool bold = false) {
	char msg[2048];
	msg[0] = 0;
	vsnprintf_s(msg, sizeof(msg), _TRUNCATE, fmt, args);

	char ts[20];
	get_timestamp(ts, sizeof(ts));

	char line[4096];
	_snprintf_s(line, sizeof(line), _TRUNCATE, "%s%s\r\n", ts, msg);
	re_append(hwnd, line, color, bold);
}


void __cdecl kaillera_gdebug(char * arg_0, ...) {
	va_list args;
	va_start (args, arg_0);
	AppendFormattedLine(kaillera_sdlg_RE_GCHAT, 0x00000000, arg_0, args);
	va_end (args);
}

void __cdecl kaillera_gdebug_color(COLORREF color, char* arg_0, ...) {
	va_list args;
	va_start(args, arg_0);
	AppendFormattedLine(kaillera_sdlg_RE_GCHAT, color, arg_0, args);
	va_end(args);
}
// Room chat, red and bold - for what every player must notice.
void __cdecl kaillera_gdebug_alert(char* arg_0, ...) {
	va_list args;
	va_start(args, arg_0);
	AppendFormattedLine(kaillera_sdlg_RE_GCHAT, RGB(192, 0, 0), arg_0, args, true);
	va_end(args);
}
void __cdecl kaillera_ui_gdebug(char* arg_0, ...) {
	va_list args;
	va_start(args, arg_0);
	AppendFormattedLine(kaillera_sdlg_RE_GCHAT, 0x00000000, arg_0, args);
	va_end(args);
}

void __cdecl kaillera_ui_gdebug_color(COLORREF color, char* arg_0, ...) {
	va_list args;
	va_start(args, arg_0);
	AppendFormattedLine(kaillera_sdlg_RE_GCHAT, color, arg_0, args);
	va_end(args);
}

void __cdecl kaillera_core_debug(char * arg_0, ...) {
	va_list args;
	va_start (args, arg_0);
	AppendFormattedLine(kaillera_sdlg_partchat, 0x00FF0000, arg_0, args);
	va_end (args);
}
void __cdecl kaillera_ui_motd(char * arg_0, ...) {
	va_list args;
	va_start (args, arg_0);
	AppendFormattedLine(kaillera_sdlg_partchat, KAILLERA_COLOR_GREEN, arg_0, args);
	va_end (args);
}
void __cdecl kaillera_error_callback(char * arg_0, ...) {
	va_list args;
	va_start (args, arg_0);
	AppendFormattedLine(kaillera_sdlg_partchat, 0x000000FF, arg_0, args);
	va_end (args);
}

void __cdecl kaillera_ui_debug(char * arg_0, ...) {
	va_list args;
	va_start (args, arg_0);
	AppendFormattedLine(kaillera_sdlg_partchat, 0x00000000, arg_0, args);
	va_end (args);
}

void __cdecl kaillera_outpf(char * arg_0, ...) {
	va_list args;
	va_start (args, arg_0);
	AppendFormattedLine(kaillera_sdlg_partchat, 0x00000000, arg_0, args);
	va_end (args);
}


void kaillera_user_add_callback(char*name, int ping, int status, unsigned short id, char conn){
	char bfx[500];
	int x;
	kaillera_sdlg_userslv.AddRow(name, id);
	x = kaillera_sdlg_userslv.Find(id);
	wsprintf(bfx, "%i", ping);
	kaillera_sdlg_userslv.FillRow(bfx, 1, x);  // Ping
	wsprintf(bfx, "%u", id);
	kaillera_sdlg_userslv.FillRow(bfx, 2, x);  // UID
	kaillera_sdlg_userslv.FillRow(USER_STATUS[status], 3, x);  // Status
	kaillera_sdlg_userslv.FillRow(CONNECTION_TYPES[conn], 4, x);  // Connection

}
void kaillera_game_add_callback(char*gname, unsigned int id, char*emulator, char*owner, char*users, char status){
	int x;

	kaillera_sdlg_gameslv.AddRow(gname, id);
	x = kaillera_sdlg_gameslv.Find(id);

	char idStr[16];
	wsprintf(idStr, "%u", id);
	kaillera_sdlg_gameslv.FillRow(idStr, 1, x);
	kaillera_sdlg_gameslv.FillRow(emulator, 2, x);
	kaillera_sdlg_gameslv.FillRow(owner, 3, x);
	kaillera_sdlg_gameslv.FillRow(GAME_STATUS[status], 4, x);
	kaillera_sdlg_gameslv.FillRow(users, 5, x);
	kaillera_sdlg_gameslvReSort();
}
void kaillera_game_create_callback(char*gname, unsigned int id, char*emulator, char*owner){
	if (MINGUIUPDATE && KSSDFA.state==2) 
		return;
	kaillera_game_add_callback(gname, id, emulator, owner, "1/2", 0);
}

void kaillera_chat_callback(char*name, char * msg){
	if (MINGUIUPDATE && KSSDFA.state==2)
		return;
	kaillera_outpf("<%s> %s", name, msg);
}
static void IsoChatReceived(const char* name, const char* text);
void kaillera_game_chat_callback(char*name, char * msg){
	if (msg != NULL && strncmp(msg, N02_ISO_CHAT_PREFIX, strlen(N02_ISO_CHAT_PREFIX)) == 0) {
		// The room's ISO check - nobody shows its lines.
		IsoChatReceived(name, msg + strlen(N02_ISO_CHAT_PREFIX));
		return;
	}
	if (msg != NULL && strncmp(msg, N02_STREAM_LIVE_CHAT_PREFIX, strlen(N02_STREAM_LIVE_CHAT_PREFIX)) == 0) {
		// "desativado" contains "ativado" as a substring, so it must be
		// checked first, or the "off" message would also match as "on".
		bool live = strstr(msg, "desativado") == NULL;
		if (!hosting)
			SendMessage(GetDlgItem(kaillera_sdlg, CHK_STREAM), BM_SETCHECK, live ? BST_CHECKED : BST_UNCHECKED, 0);
		kaillera_gdebug("* %s %s o Stream ao vivo!", name, live ? "ativou" : "desativou");
		return;
	}
	if (msg != NULL && strncmp(msg, N02_MCCHOICE_CHAT_PREFIX, strlen(N02_MCCHOICE_CHAT_PREFIX)) == 0) {
		// A player's memory card choice (see kaillera_UpdateMemcardControls()) -
		// everybody re-announces theirs to every joiner, so only say something
		// when it's new or changed here.
		int choice;
		bool noLogin;
		if (name != NULL && n02_mcchoice_parse(msg + strlen(N02_MCCHOICE_CHAT_PREFIX), &choice, &noLogin)
			&& n02_mcchoices_set(&g_room_mc, name, choice, noLogin))
			McChoiceNotice(name, choice, noLogin);
		return;
	}
	if (msg != NULL && strncmp(msg, N02_TICKET_CHAT_PREFIX, strlen(N02_TICKET_CHAT_PREFIX)) == 0) {
		// The WE Camp account check (see LoginCheck) - nobody shows its lines.
		const char* arg = msg + strlen(N02_TICKET_CHAT_PREFIX);
		if (hosting) {
			// Another player's answer: its ticket or "sem conta" (our own
			// request/confirmations come back to us too). Logged in or not:
			// a host without an account checks with the DLL's key.
			if (!IsOwnNick(name))
				StartTicketCheck(name, arg);
		} else if (IsRoomOwner(name)) {
			if (strncmp(arg, N02_TICKET_ACCOUNTS, strlen(N02_TICKET_ACCOUNTS)) == 0) {
				const char* list = arg + strlen(N02_TICKET_ACCOUNTS);
				strncpy(g_room_accounts, strcmp(list, "-") == 0 ? "" : list, sizeof(g_room_accounts) - 1);
				g_room_accounts[sizeof(g_room_accounts) - 1] = 0;
				g_room_accounts_known = true;
			} else if (strcmp(arg, N02_TICKET_REQUEST) == 0) {
				AnswerAccountCheck();
			} else if (strncmp(arg, N02_TICKET_CONFIRMED, strlen(N02_TICKET_CONFIRMED)) == 0) {
				const char* who = arg + strlen(N02_TICKET_CONFIRMED);
				if (IsOwnNick(who)) {
					g_ticket_confirmed_room = kaillera_get_game_id();
					kaillera_gdebug_color(N02_LOGIN_COLOR_OK, "* Sua conta WE Camp (%s) foi confirmada pelo host.", who);
				} else {
					kaillera_gdebug_color(N02_LOGIN_COLOR_OK, "* %s confirmou a conta WE Camp.", who);
				}
			} else if (strncmp(arg, N02_TICKET_NOLOGIN, strlen(N02_TICKET_NOLOGIN)) == 0) {
				kaillera_NoLoginNotice(arg + strlen(N02_TICKET_NOLOGIN), NULL);
			}
		}
		return;
	}
	if (msg != NULL && strncmp(msg, N02_MULTITAP_CHAT_PREFIX, strlen(N02_MULTITAP_CHAT_PREFIX)) == 0) {
		// Same "desativado" contains "ativado" gotcha as above.
		bool on = strstr(msg, "desativado") == NULL;
		if (!hosting && on != kaillera_MultiTapEnabled()) {
			kaillera_SetMultiTapCheck(on);
			kaillera_gdebug(on ? "* %s ativou o MultiTap (PCSX com 3 ou mais jogadores)."
				: "* %s desativou o MultiTap - so os jogadores 1 e 2 controlam o jogo.", name);
		}
		return;
	}
	if (msg != NULL && strncmp(msg, N02_SYNC_CHAT_PREFIX, strlen(N02_SYNC_CHAT_PREFIX)) == 0) {
		if (KSSDFA.state==2 && infos.chatReceivedCallback)
			infos.chatReceivedCallback(name, msg);
		return;
	}
	if (name != NULL && _stricmp(name, "server") == 0) {
		kaillera_gdebug_color(KAILLERA_COLOR_GREEN, "<%s> %s", name, msg);
	} else {
		kaillera_gdebug("<%s> %s", name, msg);
	}
	if (KSSDFA.state==2 && infos.chatReceivedCallback) {
		infos.chatReceivedCallback(name, msg);
	}
}
void kaillera_motd_callback(char*name, char * msg){
	if (MINGUIUPDATE && KSSDFA.state==2)
		return;

	// Check if this is a private message (format: "TO: <user>(id): msg" or "<user>(id): msg")
	bool is_pm = false;
	if (strncmp(msg, "TO: <", 5) == 0) {
		is_pm = true;  // Outgoing PM confirmation
	} else if (msg[0] == '<' && strstr(msg, "): ") != NULL) {
		is_pm = true;  // Incoming PM
	}

	if (is_pm) {
		// Display private messages in bright green
		char ts[20];
		get_timestamp(ts, sizeof(ts));

		char line[4096];
		_snprintf_s(line, sizeof(line), _TRUNCATE, "%s- %s\r\n", ts, msg);
		re_append(kaillera_sdlg_partchat, line, KAILLERA_COLOR_GREEN);
	} else {
		kaillera_ui_motd("- %s", msg);
	}
}
void kaillera_user_join_callback(char*name, int ping, unsigned short id, char conn){
	if (MINGUIUPDATE && KSSDFA.state==2) 
		return;
	kaillera_user_add_callback(name, ping, 1, id, conn);
	kaillera_ui_debug("* Joins: %s (Ping: %i)", name, ping);
	kaillera_sdlg_userslvReSort();
}
void kaillera_user_leave_callback(char*name, char*quitmsg, unsigned short id){
	if (MINGUIUPDATE && KSSDFA.state==2)
		return;
	kaillera_sdlg_userslv.DeleteRow(kaillera_sdlg_userslv.Find(id));
	kaillera_ui_debug("* Parts: %s", name);
}
void kaillera_game_close_callback(unsigned int id){
	if (MINGUIUPDATE && KSSDFA.state==2) 
		return;
	kaillera_sdlg_gameslv.DeleteRow(kaillera_sdlg_gameslv.Find(id));
}
void kaillera_game_status_change_callback(unsigned int id, char status, int players, int maxplayers){
	if (MINGUIUPDATE && KSSDFA.state==2) 
		return;
	char * GAME_STATUS [] = 
	{
		"Waiting",
		"Playing",
		"Playing",
	};
	int x = kaillera_sdlg_gameslv.Find(id);
	kaillera_sdlg_gameslv.FillRow(GAME_STATUS[status], 4, x);
	char users [32];
	wsprintf(users, "%i/%i", players, maxplayers);
	kaillera_sdlg_gameslv.FillRow(users, 5, x);
	kaillera_sdlg_gameslvReSort();
}

// Start pressed: the button stays off until that game ends - a second Start
// while the server is still synchronizing only earns its "Please Wait: Game
// is synchronizing!" error. Back on after N02_START_ANSWER_MS if no game
// began (the server refused the Start: fewer than 2 players...).
#define N02_START_ANSWER_MS 8000
static DWORD g_start_sent_tick;	// 0 = no Start pending
static bool g_start_game_seen;

static void StartButtonReset(){
	g_start_sent_tick = 0;
	g_start_game_seen = false;
}

static void StartButtonPressed(){
	g_start_sent_tick = GetTickCount() | 1;
	g_start_game_seen = false;
	EnableWindow(kaillera_sdlg_BTN_START, FALSE);
}

// Dialog thread, once a second (WM_TIMER) - same thread as the KSSDFA loop.
static void StartButtonTick(){
	if (KSSDFA.state != 0 || KSSDFA.input == KSSDFA_START_GAME) {
		// A game is on - a retry-connect start, too.
		if (!g_start_game_seen && hosting)
			EnableWindow(kaillera_sdlg_BTN_START, FALSE);
		g_start_sent_tick = GetTickCount() | 1;
		g_start_game_seen = true;
		return;
	}
	if (!g_start_sent_tick)
		return;
	if (!g_start_game_seen && GetTickCount() - g_start_sent_tick < N02_START_ANSWER_MS)
		return;
	StartButtonReset();
	if (hosting)
		EnableWindow(kaillera_sdlg_BTN_START, !IsNonGameLobbyName(GAME));
}

// "M. Card da ISO" is one match at a time per game (wg-camp's lock, taken at
// the game's checkout - kailleraclient.cpp's McPrepareLive). So before the
// Start, when a slot would play with it, the host asks WE Camp whether
// another match of this game (by the room's game name - the content id only
// exists once RetroArch opened the game) holds it: if so, no Start - the
// room is told who has it and that whoever picked "M. Card da ISO" can
// switch to another card to play now. No answer (or a server without the
// lock): the Start goes ahead, the checkout checks again.
#define WM_N02_ISOCHECK (WM_APP + 82)
static volatile LONG g_iso_check_running = 0;
struct IsoCheckJob {
	char players[8 * 32 + 8];
	char game[128];
	char server[128];
};
struct IsoCheckResult {
	int r;          // n02_wecamp_iso_lock: 1 free, 0 taken, -1 no answer
	char msg[300];
	char who[8 * 32 + 8]; // whoever picked "M. Card da ISO"
};
static DWORD WINAPI IsoCheckThread(LPVOID param){
	IsoCheckJob* job = (IsoCheckJob*)param;
	IsoCheckResult* r = new IsoCheckResult;
	memset(r, 0, sizeof(*r));
	r->r = n02_wecamp_iso_lock("status", NULL, job->players, job->game, job->server, r->msg, sizeof(r->msg));
	delete job;
	if (!PostMessage(kaillera_sdlg, WM_N02_ISOCHECK, 0, (LPARAM)r)) {
		delete r;
		InterlockedExchange(&g_iso_check_running, 0);
	}
	return 0;
}
// The room as the game would start now: the players (1P, 2P, ... - the
// list's order) and who of them fills a slot with "M. Card da ISO" - the same
// rule as kaillera_game_callback().
static bool McRoomUsesIso(char* players, int playersCap, char* who, int whoCap){
	char names[8][32];
	int count = kaillera_sdlg_LV_GULIST.RowsCount();
	if (count > 8)
		count = 8;
	players[0] = who[0] = 0;
	for (int i = 0; i < count; i++) {
		kaillera_sdlg_LV_GULIST.CheckRow(names[i], 31, 0, i);
		names[i][31] = 0;
		if (i && strlen(players) + 1 < (size_t)playersCap)
			strcat(players, ",");
		if (strlen(players) + strlen(names[i]) < (size_t)playersCap)
			strcat(players, names[i]);
	}
	char accounts[N02_ACCOUNTS_LEN];
	CurrentAccounts(accounts, sizeof(accounts));
	int slot[2];
	bool outdated;
	n02_mcchoice_game_slots(names, count, &g_room_mc, accounts, McRoomIsPcsx(), slot, &outdated);
	for (int s = 0; s < 2; s++) {
		if (slot[s] != N02_MEMCARD_CHOICE_ISO)
			continue;
		const char* name = names[s < count ? s : 0];
		if (s == 1 && count < 2)
			continue; // solo: the 1P's slot 2 - already named
		if (who[0] && strlen(who) + 2 < (size_t)whoCap)
			strcat(who, ", ");
		if (strlen(who) + strlen(name) < (size_t)whoCap)
			strcat(who, name);
	}
	return who[0] != 0;
}
// Start pressed by the host: true when it waits for the check instead.
static bool IsoCheckBeforeStart(){
	if (g_iso_check_running)
		return true; // already asking - the answer starts the game
	IsoCheckJob* job = new IsoCheckJob;
	char who[8 * 32 + 8];
	if (!McRoomIsPcsx() || !McRoomUsesIso(job->players, sizeof(job->players), who, sizeof(who))) {
		delete job;
		return false;
	}
	strncpy(job->game, GAME, sizeof(job->game) - 1);
	job->game[sizeof(job->game) - 1] = 0;
	kaillera_GetServerName(job->server, sizeof(job->server));
	InterlockedExchange(&g_iso_check_running, 1);
	EnableWindow(kaillera_sdlg_BTN_START, FALSE);
	HANDLE t = n02_create_thread(IsoCheckThread, job);
	if (!t) {
		delete job;
		InterlockedExchange(&g_iso_check_running, 0);
		EnableWindow(kaillera_sdlg_BTN_START, TRUE);
		return false;
	}
	CloseHandle(t);
	kaillera_gdebug("* Conferindo se o M. Card da ISO deste jogo esta livre...");
	return true;
}
// Dialog thread: WE Camp answered.
static void IsoCheckDone(IsoCheckResult* r){
	InterlockedExchange(&g_iso_check_running, 0);
	if (!hosting || !inGame || kaillera_sdlg_MODE != 0 || kaillera_is_game_running() || KSSDFA.state != 0)
		return; // left the room (or a game began) meanwhile
	if (r->r == 0) {
		char who[8 * 32 + 8], players[8 * 32 + 8];
		McRoomUsesIso(players, sizeof(players), who, sizeof(who));
		kaillera_gdebug_color(N02_LOGIN_COLOR_BAD, "* %s A partida nao pode comecar enquanto %s estiver com \"M. Card da ISO\": "
			"mude para \"Sem M. Card\" ou \"M. Card Online\" para jogar agora, ou espere a outra partida terminar.",
			r->msg, who[0] ? who : "alguem");
		// Short - servers cap the chat line's length.
		char line[128];
		_snprintf(line, sizeof(line), "M. Card da ISO em uso em outra partida: %s, mude de M. Card para iniciar.",
			who[0] ? who : "quem escolheu");
		line[sizeof(line) - 1] = 0;
		kaillera_game_chat_send(line);
		EnableWindow(kaillera_sdlg_BTN_START, !IsNonGameLobbyName(GAME));
		return;
	}
	if (r->r < 0)
		kaillera_gdebug("* Nao consegui conferir o M. Card da ISO no WE Camp - a partida comeca assim mesmo.");
	kaillera_start_game();
	StartButtonPressed();
}

// The room's ISO check (common/n02_isocheck.h): everybody's id of the room's
// game, ours too (the server sends our line back as well). RetroArch hashes
// ours as we enter the room (n02_content_id_cb - never blocks, polled once a
// second); the room learns it then, and again whenever somebody enters.
#define WM_N02_ISOWARN (WM_APP + 83)
#define N02_ISO_SETTLE_MS 8000 // a player who never announces (an older DLL): the chat line waits this long
static n02_isoids g_room_iso;
static int g_iso_own_state = -1;        // 1 RetroArch hashing, 2 known, -1 none (no RetroArch TIERES, lobby, unreadable)
static char g_iso_own[N02_ISOID_LEN];
static bool g_iso_announce_pending = false;
static char g_iso_room_game[128];       // the game of the ids above
static char g_iso_noticed[1024];        // the verdict the chat last got ("" = same ISOs)
static DWORD g_iso_changed_tick;        // the table's last change
static volatile LONG g_iso_host_popup = 0;   // the host's "start anyway?" is up
static volatile LONG g_iso_player_popup = 0; // a player's warning is up
static unsigned int g_iso_popup_room;        // the room the host's popup is about

static int IsoRoomPlayers(char names[][32], int cap){
	int count = kaillera_sdlg_LV_GULIST.RowsCount();
	if (count > cap)
		count = cap;
	for (int i = 0; i < count; i++) {
		kaillera_sdlg_LV_GULIST.CheckRow(names[i], 31, 0, i);
		names[i][31] = 0;
	}
	return count;
}

static void IsoTableChanged(){
	g_iso_changed_tick = GetTickCount();
}

// Entering a room - ours or somebody else's: a new table, and RetroArch
// starts on our ISO of its game.
static void IsoRoomEnter(){
	n02_isoids_clear(&g_room_iso);
	g_iso_own[0] = 0;
	g_iso_noticed[0] = 0;
	g_iso_announce_pending = false;
	IsoTableChanged();
	strncpy(g_iso_room_game, GAME, sizeof(g_iso_room_game) - 1);
	g_iso_room_game[sizeof(g_iso_room_game) - 1] = 0;
	g_iso_own_state = -1;
	if (n02_content_id_cb == NULL || !g_iso_room_game[0] || IsNonGameLobbyName(g_iso_room_game))
		return;
	char id[N02_ISOID_LEN + 8];
	int r = n02_content_id_cb(g_iso_room_game, 1, id, sizeof(id));
	g_iso_own_state = 1;
	if (r != 0) {
		// Known already (the same file, hashed for an earlier room): the
		// announcement goes on the next tick, once we're surely in the room.
		g_iso_own_state = r > 0 && n02_isoid_valid(id) ? 2 : -1;
		if (g_iso_own_state == 2) {
			strncpy(g_iso_own, id, sizeof(g_iso_own) - 1);
			g_iso_own[sizeof(g_iso_own) - 1] = 0;
			g_iso_announce_pending = true;
		}
	}
}

static void IsoRoomLeave(){
	n02_isoids_clear(&g_room_iso);
	g_iso_own_state = -1;
	g_iso_announce_pending = false;
	g_iso_noticed[0] = 0;
}

// To the room: "[ISO] <id>" - on knowing it, and to whoever enters after us.
static void IsoAnnounceOwn(){
	if (g_iso_own_state != 2 || !inGame || kaillera_sdlg_MODE != 0 || kaillera_is_game_running())
		return;
	char me[32];
	kaillera_get_username(me, sizeof(me));
	if (n02_isoids_set(&g_room_iso, me, g_iso_own))
		IsoTableChanged();
	char line[64];
	_snprintf(line, sizeof(line) - 1, N02_ISO_CHAT_PREFIX "%s", g_iso_own);
	line[sizeof(line) - 1] = 0;
	kaillera_game_chat_send(line);
	g_iso_announce_pending = false;
}

// Every player's chat: somebody's id, or the host's Start with different ISOs.
static void IsoShowPopup(bool host);
static void IsoChatReceived(const char* name, const char* text){
	if (name == NULL || text == NULL)
		return;
	if (strcmp(text, N02_ISO_WARN) == 0) {
		if (!hosting && IsRoomOwner(name))
			IsoShowPopup(false);
		return;
	}
	if (n02_isoid_valid(text) && n02_isoids_set(&g_room_iso, name, text))
		IsoTableChanged();
}

// The popup runs on a thread of its own, so the room keeps going (chat,
// joins, the server's keepalive) while it's up; the host's answer comes back
// as WM_N02_ISOWARN.
struct IsoPopup {
	wchar_t text[3000];
	bool host;
};
// MB_TOPMOST alone didn't always stick (the local room test saw popups
// without WS_EX_TOPMOST), and a player whose Kaillera window is behind the
// browser must still see it: the box's own thread puts it back on top while
// it is up (the box's modal loop runs this thread timer).
static BOOL CALLBACK IsoPopupRaise(HWND w, LPARAM){
	if (IsWindowVisible(w) && !(GetWindowLongA(w, GWL_EXSTYLE) & WS_EX_TOPMOST))
		SetWindowPos(w, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
	return TRUE;
}
static VOID CALLBACK IsoPopupKeepOnTop(HWND, UINT, UINT_PTR, DWORD){
	EnumThreadWindows(GetCurrentThreadId(), IsoPopupRaise, 0);
}
static DWORD WINAPI IsoPopupThread(LPVOID param){
	IsoPopup* p = (IsoPopup*)param;
	bool host = p->host;
	UINT_PTR onTop = SetTimer(NULL, 0, 250, IsoPopupKeepOnTop);
	int answer = MessageBoxW(NULL, p->text, N02_ISO_POPUP_TITLE,
		(host ? MB_YESNO | MB_DEFBUTTON2 : MB_OK) | MB_ICONWARNING | MB_TOPMOST | MB_SETFOREGROUND);
	if (onTop)
		KillTimer(NULL, onTop);
	delete p;
	if (!host)
		InterlockedExchange(&g_iso_player_popup, 0);
	else if (!PostMessage(kaillera_sdlg, WM_N02_ISOWARN, answer == IDYES ? 1 : 0, 0))
		InterlockedExchange(&g_iso_host_popup, 0);
	return 0;
}
static void IsoShowPopup(bool host){
	char names[N02_ISOIDS_MAX][32];
	int count = IsoRoomPlayers(names, N02_ISOIDS_MAX);
	n02_isoverdict v;
	if (!n02_iso_verdict(&g_room_iso, names, count, &v))
		return; // this PC doesn't know of a difference (yet) - nothing to show
	volatile LONG* open = host ? &g_iso_host_popup : &g_iso_player_popup;
	if (InterlockedCompareExchange(open, 1, 0) != 0)
		return; // one is up already
	IsoPopup* p = new IsoPopup;
	char me[32];
	kaillera_get_username(me, sizeof(me));
	n02_iso_popup_text(&v, me, g_iso_room_game, host, p->text, sizeof(p->text) / sizeof(p->text[0]));
	p->host = host;
	HANDLE t = n02_create_thread(IsoPopupThread, p);
	if (t == NULL) {
		delete p;
		InterlockedExchange(open, 0);
		return;
	}
	CloseHandle(t);
}

// Dialog thread, once a second: RetroArch's answer for our id, and the red
// line in the chat when the room's ISOs turn out different - once everybody
// announced (or nothing new came for a while), and once per verdict. Back to
// the same ISOs (the one with another file left): nothing to say.
static void IsoTick(){
	if (!inGame || kaillera_sdlg_MODE != 0)
		return;
	if (g_iso_own_state == 1 && n02_content_id_cb != NULL) {
		char id[N02_ISOID_LEN + 8];
		int r = n02_content_id_cb(g_iso_room_game, 0, id, sizeof(id));
		if (r > 0 && n02_isoid_valid(id)) {
			strncpy(g_iso_own, id, sizeof(g_iso_own) - 1);
			g_iso_own[sizeof(g_iso_own) - 1] = 0;
			g_iso_own_state = 2;
			g_iso_announce_pending = true;
		} else if (r != 0) {
			g_iso_own_state = -1;
		}
	}
	if (kaillera_is_game_running() || KSSDFA.state != 0)
		return;
	if (g_iso_announce_pending)
		IsoAnnounceOwn();

	char names[N02_ISOIDS_MAX][32];
	int count = IsoRoomPlayers(names, N02_ISOIDS_MAX);
	n02_isoverdict v;
	bool differs = n02_iso_verdict(&g_room_iso, names, count, &v);
	char sig[sizeof(g_iso_noticed)];
	n02_iso_signature(&v, sig, sizeof(sig));
	if (strcmp(sig, g_iso_noticed) == 0)
		return;
	if (differs && v.unknown > 0 && GetTickCount() - g_iso_changed_tick < N02_ISO_SETTLE_MS)
		return;
	strncpy(g_iso_noticed, sig, sizeof(g_iso_noticed) - 1);
	g_iso_noticed[sizeof(g_iso_noticed) - 1] = 0;
	if (!differs)
		return;
	char line[1024];
	n02_iso_chat_line(&v, line, sizeof(line));
	kaillera_gdebug_color(N02_LOGIN_COLOR_BAD, (char*)"%s", line);
}

// Start pressed by the host with different ISOs in the room: every PC shows
// its popup (N02_ISO_WARN) and ours asks whether to start anyway - true when
// it waits for that answer instead of starting.
static bool IsoDiffBeforeStart(){
	if (g_iso_host_popup)
		return true; // asking already
	char names[N02_ISOIDS_MAX][32];
	int count = IsoRoomPlayers(names, N02_ISOIDS_MAX);
	n02_isoverdict v;
	if (!n02_iso_verdict(&g_room_iso, names, count, &v))
		return false;
	kaillera_game_chat_send((char*)N02_ISO_CHAT_PREFIX N02_ISO_WARN);
	g_iso_popup_room = kaillera_get_game_id();
	IsoShowPopup(true);
	if (!g_iso_host_popup)
		return false; // no popup (no thread) - don't hold the Start
	EnableWindow(kaillera_sdlg_BTN_START, FALSE);
	kaillera_gdebug_color(N02_LOGIN_COLOR_BAD, (char*)"* As ISOs da sala sao diferentes - avisei todos os jogadores. Confirme na janela se quer iniciar mesmo assim.");
	return true;
}

static void StartPressed(bool isoConfirmed);
// Dialog thread: the host's answer.
static void IsoWarnAnswered(bool startAnyway){
	InterlockedExchange(&g_iso_host_popup, 0);
	if (!hosting || !inGame || kaillera_sdlg_MODE != 0 || kaillera_is_game_running() || KSSDFA.state != 0)
		return; // left the room (or a game began) meanwhile
	if (kaillera_get_game_id() != g_iso_popup_room) {
		// Another room of ours by now - that answer was about the old one.
		EnableWindow(kaillera_sdlg_BTN_START, !IsNonGameLobbyName(GAME));
		return;
	}
	if (!startAnyway) {
		kaillera_gdebug_color(N02_LOGIN_COLOR_BAD, (char*)"* Partida nao iniciada: as ISOs da sala sao diferentes.");
		EnableWindow(kaillera_sdlg_BTN_START, !IsNonGameLobbyName(GAME));
		return;
	}
	kaillera_gdebug("* Iniciando mesmo com ISOs diferentes (confirmado pelo host).");
	StartPressed(true);
}

// The Start button: what has to be settled first, then the game.
static void StartPressed(bool isoConfirmed){
	if (IsNonGameLobbyName(GAME)) {
		kaillera_error_callback("This lobby has no game to start.");
	} else if (hosting && McRoomIsPcsx() && McChecksPendingWithCard() > 0) {
		kaillera_gdebug_color(N02_LOGIN_COLOR_BAD, "* Aguarde: %d jogador(es) que escolheram memory card ainda nao "
			"confirmaram a conta WE Camp.", McChecksPendingWithCard());
	} else if (StreamLockPending()) {
		kaillera_gdebug_color(N02_LOGIN_COLOR_BAD, "* Aguarde: conferindo a conta WE Camp de %d jogador(es) - com 2 ou mais "
			"logados, o Stream ao vivo e obrigatorio.", LoginChecksPendingLoggedIn());
	} else if (hosting && !isoConfirmed && IsoDiffBeforeStart()) {
		// the host's answer (WM_N02_ISOWARN) starts the game, or not
	} else if (hosting && IsoCheckBeforeStart()) {
		// the answer (WM_N02_ISOCHECK) starts the game, or says why not
	} else {
		kaillera_start_game();
		StartButtonPressed();
	}
	if (isoConfirmed && !g_start_sent_tick && !g_iso_check_running)
		EnableWindow(kaillera_sdlg_BTN_START, !IsNonGameLobbyName(GAME)); // held by a "wait" above
}

void kaillera_user_game_create_callback(){
	inGame = true;
	SwitchJoinMessageContext(true);
	hosting = true;
	StartButtonReset();
	kaillera_sdlgGameMode();
	kaillera_sdlg_LV_GULIST.DeleteAllRows();
	SetWindowText(kaillera_sdlg_RE_GCHAT, "");
	EnableWindow(kaillera_sdlg_BTN_KICK, TRUE);
	EnableWindow(kaillera_sdlg_BTN_START, !IsNonGameLobbyName(GAME));
	IsoRoomEnter();

	ExecuteOptions();
}
void kaillera_user_game_closed_callback(){
	kaillera_retryconnect_room_left(NULL); // a Reconectar being picked ends with the room
	inGame = false;
	SwitchJoinMessageContext(false);
	hosting = false;
	StartButtonReset();
	IsoRoomLeave();
	kaillera_sdlgNormalMode();
}

void kaillera_user_game_joined_callback(){
	inGame = true;
	SwitchJoinMessageContext(false);
	hosting = false;
	StartButtonReset();
	kaillera_sdlgGameMode();
	kaillera_sdlg_LV_GULIST.DeleteAllRows();
	SetWindowText(kaillera_sdlg_RE_GCHAT, "");
	EnableWindow(kaillera_sdlg_BTN_KICK, FALSE);
	EnableWindow(kaillera_sdlg_BTN_START, FALSE);
	IsoRoomEnter();
}

void kaillera_player_add_callback(char *name, int ping, unsigned short id, char conn){
	char bfx[32];
	kaillera_sdlg_LV_GULIST.AddRow(name, id);
	int x = kaillera_sdlg_LV_GULIST.Find(id);
	wsprintf(bfx, "%i", ping);
	kaillera_sdlg_LV_GULIST.FillRow(bfx, 1, x);
	kaillera_sdlg_LV_GULIST.FillRow(CONNECTION_TYPES[conn], 2, x);
	int thrp = (ping * 60 / 1000 / conn) + 2;
	wsprintf(bfx, "%i frames", thrp * conn - 1);
	kaillera_sdlg_LV_GULIST.FillRow(bfx, 3, x);
	kaillera_UpdateMultiTapForPlayers();
}
void kaillera_player_joined_callback(char * username, int ping, unsigned short uid, char connset){
	kaillera_ui_gdebug_color(KAILLERA_COLOR_DARK_BLUE, "* Joins: %s", username);
	kaillera_player_add_callback(username, ping, uid, connset);
	if (hosting && kaillera_sdlg_TXT_MSG != NULL) {
		char msg[128];
		GetWindowText(kaillera_sdlg_TXT_MSG, msg, (int)sizeof(msg));
		if (msg[0] != 0)
			kaillera_game_chat_send(msg);
	}
	if (hosting && kaillera_StreamingEnabled()) {
		// Let a player who joined after streaming was already turned on
		// learn about it too - kaillera_game_chat_callback picks this back
		// up on everyone's client (including this one) to sync the
		// checkbox and print the notice.
		kaillera_BroadcastStreamState(true);
	}
	if (hosting) {
		// Always, on or off - a joiner starts from "off" and must learn an
		// "on" too, or its RetroArch would boot with a different setup. The
		// room's accounts too (whose cards count).
		BroadcastAccounts();
		kaillera_BroadcastMultiTapState(kaillera_MultiTapEnabled());
		// Check the newcomer's WE Camp account right away, whatever their card
		// choice - logged in or not, the host does it. Our own join is the
		// server reporting the room we just created.
		if (!IsOwnNick(username) && !kaillera_is_game_running()) {
			LoginCheckAdd(username, uid);
			kaillera_game_chat_send((char*)N02_TICKET_CHAT_PREFIX N02_TICKET_REQUEST);
		}
	}
	// Everybody: our memory card choice - to the room as we enter, and again
	// to whoever enters after us. The same for our ISO's id, once known.
	if (!kaillera_is_game_running()) {
		McAnnounceOwn(true);
		if (!IsOwnNick(username))
			IsoAnnounceOwn();
	}
	if (g_beep_on_user_join)
		MessageBeep(MB_OK);
	FlashKailleraDialogIfNotFocused();
	if (kaillera_is_game_running())
		kaillera_kick_user(uid);
}
void kaillera_player_left_callback(char * user, unsigned short id){
	kaillera_ui_gdebug_color(KAILLERA_COLOR_DARK_BLUE, "* Parts: %s", user);
	kaillera_retryconnect_room_left(user); // the point's list closes on every PC
	kaillera_sdlg_LV_GULIST.DeleteRow (kaillera_sdlg_LV_GULIST.Find(id));
	LoginCheckRemove(id);
	n02_mcchoices_remove(&g_room_mc, user);
	n02_isoids_remove(&g_room_iso, user);
	IsoTableChanged();
	kaillera_UpdateMultiTapForPlayers();
	BroadcastAccounts();
}
void kaillera_user_kicked_callback(){
	kaillera_retryconnect_room_left(NULL);
	inGame = false;
	SwitchJoinMessageContext(false);
	hosting = false;
	kaillera_error_callback("* You have been kicked out of the game");
	KSSDFA.input = KSSDFA_END_GAME;
	KSSDFA.state = 0;
	kaillera_sdlgNormalMode();
}
void kaillera_login_stat_callback(char*lsmsg){
	kaillera_core_debug("* %s", lsmsg);
}
void kaillera_duplicate_username_callback(char* conflictingName){
	char msg[256];
	wsprintf(msg, "A user named \"%s\" is already connected to this server.\nPlease choose a different nickname and reconnect.", conflictingName);
	MessageBox(kaillera_sdlg, msg, "Nickname already in use", MB_OK | MB_ICONWARNING);
	// Disconnects and returns to the server-select dialog, same as closing
	// this dialog any other way - see ConnectToServer()'s post-DialogBox
	// cleanup (kaillera_disconnect/kaillera_core_cleanup).
	SendMessage(kaillera_sdlg, WM_CLOSE, 0, 0);
}
void kaillera_player_dropped_callback(char * user, int gdpl){
	kaillera_gdebug("* Dropped: %s (Player %i)", user, gdpl);
	if (infos.clientDroppedCallback)
		infos.clientDroppedCallback(user,gdpl);
	if (gdpl == playerno) {
		KSSDFA.input = KSSDFA_END_GAME;
		KSSDFA.state = 0;
	}
}
void kaillera_game_callback(char * game, char player, char players){
	if (game!= 0)
	{
		strncpy(GAME, game, sizeof(GAME) - 1);
		GAME[sizeof(GAME) - 1] = 0;
	}
	playerno = player;
	numplayers = players;
	kaillera_gdebug("* Starting: %s (%i/%i)", GAME, playerno, numplayers);
	kaillera_gdebug("- press \"Drop\" if emulator fails");

	if (MINGUIUPDATE)
		kaillera_gdebug("- Minimal gui update mode is on. GUI related items outside your game will be disabled. Please reconnect to server once you've finished playing.");

	if (kaillera_RecordingEnabled())
		kaillera_gdebug("- your game will be recorded");

	// Populate player names for recording filename
	memset(recording_player_names, 0, sizeof(recording_player_names));
	memset(g_game_players, 0, sizeof(g_game_players));
	int guCount = kaillera_sdlg_LV_GULIST.RowsCount();
	for (int pi = 0; pi < guCount && pi < 8; pi++) {
		kaillera_sdlg_LV_GULIST.CheckRow(g_game_players[pi], 31, 0, pi);
		g_game_players[pi][31] = 0;
		if (pi < 4)
			memcpy(recording_player_names[pi], g_game_players[pi], 32);
	}
	g_game_player_count = guCount < 8 ? guCount : 8;
	// The accounts whose memory card choice counts in this game - the host's
	// own list, which every other PC got before the start.
	CurrentAccounts(g_game_accounts, sizeof(g_game_accounts));
	g_game_accounts_known = hosting || g_room_accounts_known;
	// The memory card of each slot - the choices every PC had when the
	// server's start reached it, which all of them got in the same order.
	{
		bool outdated;
		n02_mcchoice_game_slots(g_game_players, g_game_player_count < numplayers ? g_game_player_count : numplayers,
			&g_room_mc, g_game_accounts_known ? g_game_accounts : NULL, McRoomIsPcsx(), g_game_mc_slots, &outdated);
		if (outdated)
			kaillera_gdebug("* Memory Card: alguem na sala usa uma versao antiga do DLL - partida sem memory card.");
	}
	EnableWindow(GetDlgItem(kaillera_sdlg, CMB_MEMCARD), FALSE);

	KSSDFA.input = KSSDFA_START_GAME;
}
void kaillera_game_netsync_wait_callback(int tx){
}
void kaillera_end_game_callback(){
	KSSDFA.input = KSSDFA_END_GAME;
	KSSDFA.state = 0;
}
//=============================================================

// Menu item IDs for game list menu
#define MENU_ID_JOIN 1
#define MENU_ID_SEND_MSG 2
#define MENU_ID_FINDUSER 3
#define MENU_ID_IGNORE 4
#define MENU_ID_UNIGNORE 5
#define MENU_ID_CREATE_AWAY 6
#define MENU_ID_CREATE_CHAT 7
#define MENU_ID_WATCH 8
#define MENU_ID_CREATE_BASE 1000

static const char* kNonGameLobbyAway = "*Away (leave messages)";
static const char* kNonGameLobbyChat = "*Chat (not game)";

static bool IsNonGameLobbyName(const char* name) {
	if (name == NULL || *name == 0)
		return false;
	return strcmp(name, kNonGameLobbyAway) == 0 || strcmp(name, kNonGameLobbyChat) == 0;
}

HMENU kaillera_sdlg_CreateGamesMenu = 0;
int kaillera_sdlg_GamesCount = 0;
void kaillera_sdlg_create_games_list_menu() {
	{
		kaillera_sdlg_GamesCount = 0;
		char * xx = gamelist;
		if (xx != NULL) {
			size_t p;
			while ((p = strlen(xx)) != 0){
				xx += p + 1;
				kaillera_sdlg_GamesCount++;
			}
		}
	}

	MENUITEMINFO mi;
	char * cx = gamelist;
	HMENU ht = kaillera_sdlg_CreateGamesMenu = CreatePopupMenu();
	char last_char = 0;
	char new_char_buffer[4];
	mi.fMask = MIIM_ID | MIIM_TYPE | MFT_STRING;
	mi.fType = MFT_STRING;
	int counter = MENU_ID_CREATE_BASE;
	if (cx != NULL) {
		while (*cx != 0) {
			mi.wID = counter;
			mi.dwTypeData = cx;
			mi.dwItemData = 0;
			if (*cx != last_char && kaillera_sdlg_GamesCount > 20){
				new_char_buffer[0] = *cx;
				new_char_buffer[1] = 0;
				ht = CreatePopupMenu();
				AppendMenu(kaillera_sdlg_CreateGamesMenu, MF_POPUP, (UINT_PTR) ht, new_char_buffer);
				last_char = *cx;
			}
			AppendMenu(ht, MF_STRING, counter, cx);
			cx += strlen(cx) + 1;
			counter++;
		}
	}

	if (kaillera_sdlg_GamesCount > 20) {
		HMENU starMenu = CreatePopupMenu();
		AppendMenu(kaillera_sdlg_CreateGamesMenu, MF_POPUP, (UINT_PTR)starMenu, "*");
		AppendMenu(starMenu, MF_STRING, MENU_ID_CREATE_AWAY, kNonGameLobbyAway);
		AppendMenu(starMenu, MF_STRING, MENU_ID_CREATE_CHAT, kNonGameLobbyChat);
	} else {
		if (kaillera_sdlg_GamesCount > 0)
			AppendMenu(kaillera_sdlg_CreateGamesMenu, MF_SEPARATOR, 0, NULL);
		AppendMenu(kaillera_sdlg_CreateGamesMenu, MF_STRING, MENU_ID_CREATE_AWAY, kNonGameLobbyAway);
		AppendMenu(kaillera_sdlg_CreateGamesMenu, MF_STRING, MENU_ID_CREATE_CHAT, kNonGameLobbyChat);
	}
}

void kailelra_sdlg_join_selected_game(){
	int sel = kaillera_sdlg_gameslv.SelectedRow();
	if (sel >= 0 && sel < kaillera_sdlg_gameslv.RowsCount() && !inGame) {
		unsigned int id = (unsigned int)(UINT_PTR)kaillera_sdlg_gameslv.RowNo(sel);
		char temp[128];
		kaillera_sdlg_gameslv.CheckRow(temp, 128, 4, sel);  // Status column
		if (strcmp(temp, "Waiting") != 0) {
			kaillera_error_callback("Joining running game is not allowed");
			return;
		}

		kaillera_sdlg_gameslv.CheckRow(temp, 128, 0, sel);  // Game column
		if (IsNonGameLobbyName(temp)) {
			strncpy(GAME, temp, sizeof(GAME) - 1);
			GAME[sizeof(GAME) - 1] = 0;
			kaillera_join_game(id);
			return;
		}

		if (!ValidateGameBeforePlay(temp))
			return;

		strncpy(GAME, temp, sizeof(GAME) - 1);
		GAME[sizeof(GAME) - 1] = 0;
		kaillera_sdlg_gameslv.CheckRow(temp, 128, 2, sel);  // Emulator column
		if (strcmp(temp, APP) != 0) {
			if (MessageBox(kaillera_sdlg, "Emulator/version mismatch and the game may desync.\nDo you want to continue?", "Error", MB_YESNO | MB_ICONEXCLAMATION) != IDYES)
				return;
		}
		kaillera_join_game(id);
	}
}

// "Acompanhar ao vivo!" (Watch Live) - local-only Status override for our
// own row in the lobby user list while spectating. The Kaillera protocol's
// Status column is server-authoritative (see USER_STATUS[]/
// kaillera_user_add_callback) - there's no "watching" status the server
// itself can broadcast to everyone else, so this only ever affects our own
// view. Restored via RestoreOwnStatusAfterWatch() (registered as
// player_watch_ended_callback below) once watching ends.
static char g_own_status_before_watch[32] = { 0 };
static bool g_own_status_saved = false;

// Nome do jogo e do primeiro jogador da partida sendo assistida - guardados
// uma vez ao entrar (kaillera_sdlg_watch_selected_game()) e reaproveitados
// na mensagem de saida (RestoreOwnStatusAfterWatch()), ja que nesse ponto o
// watch em si ja foi encerrado.
static char g_watch_game_name[128] = { 0 };
static char g_watch_first_player[32] = { 0 };

static int FindOwnUserRow() {
	char myName[32];
	kaillera_get_username(myName, sizeof(myName));
	int count = kaillera_sdlg_userslv.RowsCount();
	for (int i = 0; i < count; i++) {
		char name[32];
		kaillera_sdlg_userslv.CheckRow(name, sizeof(name), 0, i);
		if (_stricmp(name, myName) == 0)
			return i;
	}
	return -1;
}

static void RestoreOwnStatusAfterWatch() {
	if (!g_own_status_saved)
		return;
	int row = FindOwnUserRow();
	if (row >= 0)
		kaillera_sdlg_userslv.FillRow(g_own_status_before_watch, 3, row);
	g_own_status_saved = false;

	char myName[32];
	kaillera_get_username(myName, sizeof(myName));
	char msg[300];
	wsprintf(msg, "%s nao quer mais ver %s de %s!", myName, g_watch_game_name, g_watch_first_player);
	kaillera_chat_send(msg);
}

// "Watch" on a lobby room: looks up (blocking, brief) whether that room is
// currently streaming to the community spectate server (see n02_stream.h /
// n02_watch.h), and if so starts spectating right here in the lobby -
// without leaving the Kaillera server connection or closing any dialog, the
// same way "Reconectar" (retry-connect) stays in-session:
// kaillera_modify_play_values() (kcore/kaillera_core.cpp) delegates to
// player_MPV() while player_is_watching() is true, regardless of which
// module is "active" (see player_watch_begin(), player.cpp).
void kaillera_sdlg_watch_selected_game(HWND handle){
	(void)handle;
	int sel = kaillera_sdlg_gameslv.SelectedRow();
	if (sel < 0 || sel >= kaillera_sdlg_gameslv.RowsCount() || inGame)
		return;

	char room[128];
	kaillera_sdlg_gameslv.CheckRow(room, 128, 0, sel);  // Game column (== room name)
	char owner[128];
	kaillera_sdlg_gameslv.CheckRow(owner, 128, 3, sel);  // Owner column - disambiguates same-named rooms

	// The host's stream sender only POSTs its first batch (the one carrying
	// the room/game name the server needs to resolve this lookup) after its
	// own N02_STREAM_BATCH_MS tick, so a spectator clicking "Assistir ao
	// vivo!" right as the match starts can lose this race against a single
	// lookup attempt. Measured in practice (cross-machine over LAN) this can
	// take several seconds, not just one batch interval - retry for up to
	// ~8s before giving up, instead of making the user re-click. This runs
	// on the lobby's own thread (like the blocking lookup call itself), not
	// RetroArch's main thread, so a wait here is safe; it only delays the
	// true-negative case (host never enabled "Stream ao vivo!" at all).
	char sessionId[64];
	bool found = false;
	for (int attempt = 0; attempt < 20 && !found; attempt++) {
		if (attempt > 0)
			Sleep(400);
		found = n02_watch_lookup_session(room, owner, sessionId, sizeof(sessionId));
	}
	if (!found) {
		kaillera_error_callback("No live stream found for room '%s'.\nThe host may not have \"Stream ao vivo!\" enabled, or it hasn't started sending data yet - try again in a moment.", room);
		return;
	}

	if (!player_watch_begin(sessionId, room))
		return; // already showed its own error MessageBox

	player_watch_ended_callback = RestoreOwnStatusAfterWatch;

	int row = FindOwnUserRow();
	if (row >= 0) {
		kaillera_sdlg_userslv.CheckRow(g_own_status_before_watch, sizeof(g_own_status_before_watch), 3, row);
		g_own_status_saved = true;
		kaillera_sdlg_userslv.FillRow((char*)"Ao vivo!", 3, row);
	}

	// Server-wide announcement (this is the actual "let everyone know"
	// mechanism, since the Status column override above is local-only) -
	// player names come from the watched stream's own KRC1 header, not the
	// lobby room list (which only has an aggregate "users" count, not names).
	strncpy(g_watch_game_name, room, sizeof(g_watch_game_name) - 1);
	g_watch_game_name[sizeof(g_watch_game_name) - 1] = 0;

	char players[4][32];
	player_watch_get_player_names(players);
	strncpy(g_watch_first_player, players[0], sizeof(g_watch_first_player) - 1);
	g_watch_first_player[sizeof(g_watch_first_player) - 1] = 0;

	char myName[32];
	kaillera_get_username(myName, sizeof(myName));
	char msg[300];
	wsprintf(msg, "%s esta acompanhando ao vivo %s de %s!", myName, g_watch_game_name, g_watch_first_player);
	kaillera_chat_send(msg);
}

void kaillera_sdlg_show_games_list_menu(HWND handle, bool incjoin = false){
	POINT pi;
	GetCursorPos(&pi);
	HMENU mmainmenuu = kaillera_sdlg_CreateGamesMenu;
	bool rowIsPlaying = false;
	if(incjoin){
		mmainmenuu = CreatePopupMenu();
		MENUITEMINFO mi;
		mi.cbSize = sizeof(MENUITEMINFO);
		mi.fMask = MIIM_TYPE | MFT_STRING | MIIM_SUBMENU | MIIM_ID;
		mi.fType = MFT_STRING;
		mi.hSubMenu = kaillera_sdlg_CreateGamesMenu;
		mi.dwTypeData = "Create";
		mi.wID = 0; // Submenu doesn't need ID
		InsertMenuItem(mmainmenuu, 0, TRUE, &mi);
		mi.fMask = MIIM_TYPE | MFT_STRING | MIIM_ID;
		mi.hSubMenu = NULL;
		mi.dwTypeData = "Join";
		mi.wID = MENU_ID_JOIN;
		InsertMenuItem(mmainmenuu, 1, TRUE, &mi);

		int sel = kaillera_sdlg_gameslv.SelectedRow();
		if (sel >= 0 && sel < kaillera_sdlg_gameslv.RowsCount()) {
			char status[128];
			kaillera_sdlg_gameslv.CheckRow(status, 128, 4, sel);  // Status column
			rowIsPlaying = strcmp(status, "Playing") == 0;
		}
		if (rowIsPlaying) {
			mi.dwTypeData = "Acompanhar ao vivo!";
			mi.wID = MENU_ID_WATCH;
			InsertMenuItem(mmainmenuu, 2, TRUE, &mi);
		}
	}
	int result = TrackPopupMenu(mmainmenuu, TPM_RETURNCMD, pi.x, pi.y, 0, handle, NULL);
	if(result != 0){
		if(result == MENU_ID_JOIN){
			kailelra_sdlg_join_selected_game();
		} else if (result == MENU_ID_WATCH) {
			kaillera_sdlg_watch_selected_game(handle);
		} else if (result == MENU_ID_CREATE_AWAY || result == MENU_ID_CREATE_CHAT) {
			if (!inGame) {
				const char* lobby = (result == MENU_ID_CREATE_AWAY) ? kNonGameLobbyAway : kNonGameLobbyChat;
				strncpy(GAME, lobby, sizeof(GAME) - 1);
				GAME[sizeof(GAME) - 1] = 0;
				kaillera_create_game(GAME);
			}
		} else if (result >= MENU_ID_CREATE_BASE) {
			if (!inGame) {
					// Get the game name from the submenu item
					char gameName[256];
					GetMenuStringA(kaillera_sdlg_CreateGamesMenu, result, gameName, sizeof(gameName), MF_BYCOMMAND);
					strncpy(GAME, gameName, sizeof(GAME) - 1);
					GAME[sizeof(GAME) - 1] = 0;
					kaillera_create_game(GAME);
				}
		}
	}
}
void kaillera_sdlg_destroy_games_list_menu(){

}

static void SyncColumnRestoreWidths(HWND listHandle, int* restoreWidths, KailleraColumnMenuItem* columns, int count) {
	if (listHandle == NULL || restoreWidths == NULL || columns == NULL || count <= 0)
		return;

	for (int i = 0; i < count; ++i) {
		const int width = ListView_GetColumnWidth(listHandle, i);
		if (width > 0) {
			restoreWidths[i] = (width < KAILLERA_MIN_COLUMN_WIDTH) ? KAILLERA_MIN_COLUMN_WIDTH : width;
		} else if (restoreWidths[i] <= 0) {
			restoreWidths[i] = columns[i].defaultWidth;
		}
	}
}

static int FindPreviousVisibleColumn(HWND listHandle, int fromColumn) {
	if (listHandle == NULL || fromColumn <= 0)
		return -1;
	for (int i = fromColumn - 1; i >= 0; --i) {
		if (ListView_GetColumnWidth(listHandle, i) > 0)
			return i;
	}
	return -1;
}

static void ShowColumnVisibilityMenu(
	HWND hDlg,
	HWND listHandle,
	KailleraColumnMenuItem* columns,
	int* restoreWidths,
	int count) {
	if (hDlg == NULL || listHandle == NULL || columns == NULL || restoreWidths == NULL || count <= 0)
		return;

	SyncColumnRestoreWidths(listHandle, restoreWidths, columns, count);

	HMENU menu = CreatePopupMenu();
	for (int i = 0; i < count; ++i) {
		const int width = ListView_GetColumnWidth(listHandle, i);
		UINT flags = MF_STRING;
		if (width > 0)
			flags |= MF_CHECKED;
		AppendMenuA(menu, flags, columns[i].id, columns[i].title);
	}

	POINT pi;
	GetCursorPos(&pi);
	const int result = TrackPopupMenu(menu, TPM_RETURNCMD, pi.x, pi.y, 0, hDlg, NULL);
	if (result != 0) {
		for (int i = 0; i < count; ++i) {
			if ((int)columns[i].id != result)
				continue;

			const int width = ListView_GetColumnWidth(listHandle, i);
			if (width > 0) {
				int visibleCount = 0;
				for (int j = 0; j < count; ++j) {
					if (ListView_GetColumnWidth(listHandle, j) > 0)
						visibleCount++;
				}
				if (visibleCount <= 1)
					break;

				restoreWidths[i] = width;
				g_kaillera_allow_zero_width_columns = true;
				ListView_SetColumnWidth(listHandle, i, 0);
				g_kaillera_allow_zero_width_columns = false;
			} else {
				int restoreWidth = restoreWidths[i];
				if (restoreWidth <= 0)
					restoreWidth = columns[i].defaultWidth;
				if (restoreWidth > 0 && restoreWidth < KAILLERA_MIN_COLUMN_WIDTH)
					restoreWidth = KAILLERA_MIN_COLUMN_WIDTH;
				g_kaillera_allow_zero_width_columns = true;
				ListView_SetColumnWidth(listHandle, i, restoreWidth);
				g_kaillera_allow_zero_width_columns = false;
			}
			break;
		}

		SyncColumnRestoreWidths(listHandle, restoreWidths, columns, count);
		InvalidateRect(listHandle, NULL, TRUE);
	}

	DestroyMenu(menu);
}

void kaillera_sdlg_show_users_list_menu(HWND hDlg) {
	int sel = kaillera_sdlg_userslv.SelectedRow();
	if (sel < 0 || sel >= kaillera_sdlg_userslv.RowsCount()) {
		return;
	}

	POINT pi;
	GetCursorPos(&pi);

	HMENU menu = CreatePopupMenu();
	AppendMenu(menu, MF_STRING, MENU_ID_SEND_MSG, "Send Message");
	AppendMenu(menu, MF_STRING, MENU_ID_FINDUSER, "Find user");
	AppendMenu(menu, MF_STRING, MENU_ID_IGNORE, "Ignore");
	AppendMenu(menu, MF_STRING, MENU_ID_UNIGNORE, "Unignore");

	int result = TrackPopupMenu(menu, TPM_RETURNCMD, pi.x, pi.y, 0, hDlg, NULL);
	if (result != 0) {
		// Get the user ID and username from the selected row
		unsigned short userId = (unsigned short)(UINT_PTR)kaillera_sdlg_userslv.RowNo(sel);
		char username[128];
		kaillera_sdlg_userslv.CheckRow(username, (int)sizeof(username), 0, sel);

		if (result == MENU_ID_SEND_MSG) {
			// Fill the chat input with /msg <UserID>
			char msgCmd[64];
			wsprintf(msgCmd, "/msg %u ", userId);
			SetWindowText(GetDlgItem(hDlg, TXT_CHAT), msgCmd);

			// Set focus to the chat input
			SetFocus(GetDlgItem(hDlg, TXT_CHAT));

			// Move cursor to end of text
			SendMessage(GetDlgItem(hDlg, TXT_CHAT), EM_SETSEL, (WPARAM)strlen(msgCmd), (LPARAM)strlen(msgCmd));
		} else if (result == MENU_ID_FINDUSER) {
			char command[256];
			wsprintf(command, "/finduser %s", username);
			kaillera_chat_send(command);
		} else if (result == MENU_ID_IGNORE) {
			char command[64];
			wsprintf(command, "/ignore %u", userId);
			kaillera_chat_send(command);
		} else if (result == MENU_ID_UNIGNORE) {
			char command[64];
			wsprintf(command, "/unignore %u", userId);
			kaillera_chat_send(command);
		}
	}

	DestroyMenu(menu);
}

bool reconn = false;
//===========================================================================================
void kaillera_ui_chat_send(char * text){
	if (*text == '/') {
		if (strcmp(text, "/pcs")==0) {
			kaillera_core_debug("============= Core status begin ===============");
			kaillera_print_core_status();
			unsigned int sta =  KSSDFA.state;
			unsigned int inp = KSSDFA.input;
			kaillera_core_debug("KSSDFA { state: %i, input: %i }", sta, inp);
			kaillera_core_debug("PACKETLOSSCOUNT=%u", PACKETLOSSCOUNT);
			kaillera_core_debug("PACKETMISOTDERCOUNT=%u", PACKETMISOTDERCOUNT);
			kaillera_core_debug("============ Core status end =================");
			return;
		} else if (strcmp(text, "/swm")==0) {
			if (kaillera_sdlg_MODE!=0)
				kaillera_sdlgGameMode();
			else
				kaillera_sdlgNormalMode();
			return;
		} else if (strcmp(text, "/clear")==0) {
			SetWindowText(kaillera_sdlg_partchat, "");
			return;
		} else if (strcmp(text, "/stats") == 0) {
			StatsDisplayThreadBegin();
			return;
		}
	}

	kaillera_chat_send(text);
}

static void LoadOptions(HWND hwnd){
	char str[64];
	int maxplayers = nSettings::get_int("MAXPLAYERS");
	int maxping = nSettings::get_int("MAXPING");
	int flash = nSettings::get_int("FLASH");
	int beep = nSettings::get_int("BEEP");

	if (maxplayers == -1) maxplayers = 4;
	wsprintf(str, "%d", maxplayers);
	SetWindowText(GetDlgItem(hwnd, IDC_MAXPLAYERS), str);

	if (maxping == -1) maxping = 999;
	wsprintf(str, "%d", maxping);
	SetWindowText(GetDlgItem(hwnd, IDC_MAXPING), str);

	HWND flashCombo = GetDlgItem(hwnd, IDC_FLASH);
	SendMessage(flashCombo, CB_ADDSTRING, 0, (LPARAM)"False");
	SendMessage(flashCombo, CB_ADDSTRING, 0, (LPARAM)"True");
	SendMessage(flashCombo, CB_SETCURSEL, (flash == 1) ? 1 : 0, 0);

	HWND beepCombo = GetDlgItem(hwnd, IDC_BEEP);
	SendMessage(beepCombo, CB_ADDSTRING, 0, (LPARAM)"False");
	SendMessage(beepCombo, CB_ADDSTRING, 0, (LPARAM)"True");
	SendMessage(beepCombo, CB_SETCURSEL, (beep == 0) ? 0 : 1, 0);
}

static void SaveOptions(HWND hwnd){
	char str[64];

	GetWindowText(GetDlgItem(hwnd, IDC_MAXPLAYERS), str, (int)sizeof(str));
	int maxplayers = atoi(str);

	GetWindowText(GetDlgItem(hwnd, IDC_MAXPING), str, (int)sizeof(str));
	int maxping = atoi(str);

	int flashSel = (int)SendMessage(GetDlgItem(hwnd, IDC_FLASH), CB_GETCURSEL, 0, 0);
	int flash = (flashSel == 1) ? 1 : 0;

	int beepSel = (int)SendMessage(GetDlgItem(hwnd, IDC_BEEP), CB_GETCURSEL, 0, 0);
	int beep = (beepSel == 1) ? 1 : 0;

	nSettings::set_int("MAXPLAYERS", maxplayers);
	nSettings::set_int("MAXPING", maxping);
	nSettings::set_int("FLASH", flash);
	nSettings::set_int("BEEP", beep);

	LoadJoinNotifySettings();
}

static void ExecuteOptions(){
	if (!hosting)
		return;

	int maxplayers = nSettings::get_int("MAXPLAYERS");
	int maxping = nSettings::get_int("MAXPING");

	char cmd[128];
	if (maxplayers != -1){
		wsprintf(cmd, "/maxusers %d", maxplayers);
		kaillera_game_chat_send(cmd);
	}
	if (maxping != -1){
		wsprintf(cmd, "/maxping %d", maxping);
		kaillera_game_chat_send(cmd);
	}
}

static INT_PTR CALLBACK OptionsDialogProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam){
	(void)lParam;
	switch (uMsg){
		case WM_INITDIALOG:
			LoadOptions(hDlg);
			return (INT_PTR)TRUE;
		case WM_COMMAND:
			switch (LOWORD(wParam)){
				case IDOK:
					SaveOptions(hDlg);
					ExecuteOptions();
					EndDialog(hDlg, 0);
					return (INT_PTR)TRUE;
				case IDCANCEL:
					EndDialog(hDlg, 0);
					return (INT_PTR)TRUE;
			}
			break;
	}
	return (INT_PTR)FALSE;
}
//===========================================================================================
// retry-connect (Fase 3): host-only "Reconectar" flow - lets the room's owner
// pick a server-side replay to resume from, filtered to only the ones of this
// same match: the room's exact game and exactly the players in the room (see
// RetryConnectEntryMatchesRoom()).

static N02ReplayEntry g_retryconnect_entries[N02_REPLAYS_MAX_ENTRIES];
static int g_retryconnect_filtered[N02_REPLAYS_MAX_ENTRIES]; // indices into g_retryconnect_entries
static int g_retryconnect_filtered_count;
static nLVw g_retryconnect_list;

static void FormatRetryConnectDuration(int seconds, char* out, size_t cap) {
	if (seconds < 0) seconds = 0;
	_snprintf(out, cap, "%d:%02d", seconds / 60, seconds % 60);
}

// Calls `fn` for every nick in a replay's player_names - the server joins the
// .krec header's names with ", " (wg-camp app/spectate.py). Stops early (and
// returns true) as soon as `fn` does.
static bool ForEachReplayPlayer(const char* list, bool (*fn)(const char* nick, size_t len, void* ctx), void* ctx) {
	const char* p = list;
	while (p != NULL && *p != 0) {
		while (*p == ' ') p++;
		const char* end = strchr(p, ',');
		size_t len = end ? (size_t)(end - p) : strlen(p);
		while (len > 0 && p[len - 1] == ' ') len--;
		if (len > 0 && fn(p, len, ctx))
			return true;
		p = end ? end + 1 : NULL;
	}
	return false;
}

// Whole nicks only (case-insensitive) - "TIERES" must not match
// "TIERES_AO_VIVO", which a substring search would.
static bool ReplayNickEquals(const char* nick, size_t len, void* ctx) {
	const char* name = (const char*)ctx;
	return strlen(name) == len && _strnicmp(nick, name, (int)len) == 0;
}

static bool CountReplayNick(const char* nick, size_t len, void* ctx) {
	(void)nick; (void)len;
	(*(int*)ctx)++;
	return false;
}

// A replay can only be resumed by the same match: the exact game registered
// in this room (GAME - e.g. "PCSX ReARMed: MasterLeague12TemporadaLWS2F.bin")
// and exactly the players in the room (kaillera_sdlg_LV_GULIST) - no one
// missing, no one extra.
static bool RetryConnectEntryMatchesRoom(const N02ReplayEntry* e) {
	if (strcmp(e->game_name, GAME) != 0)
		return false;

	int roomCount = kaillera_sdlg_LV_GULIST.RowsCount();
	if (roomCount == 0)
		return false;

	int replayCount = 0;
	ForEachReplayPlayer(e->player_names, CountReplayNick, &replayCount);
	if (replayCount != roomCount)
		return false;

	for (int i = 0; i < roomCount; i++) {
		char name[32];
		kaillera_sdlg_LV_GULIST.CheckRow(name, sizeof(name) - 1, 0, i);
		name[sizeof(name) - 1] = 0;
		if (name[0] == 0 || !ForEachReplayPlayer(e->player_names, ReplayNickEquals, name))
			return false;
	}
	return true;
}

static void RetryConnect_PopulateList(HWND hDlg) {
	g_retryconnect_list.DeleteAllRows();
	g_retryconnect_filtered_count = 0;

	// The server filters by the room's players and game before taking the
	// newest N, so an old match between them still shows up after many other
	// games on the server. RetryConnectEntryMatchesRoom() below still checks
	// each entry: an older server ignores the filter.
	char roomPlayers[512] = "";
	int roomCount = kaillera_sdlg_LV_GULIST.RowsCount();
	for (int i = 0; i < roomCount; i++) {
		char name[32];
		kaillera_sdlg_LV_GULIST.CheckRow(name, sizeof(name) - 1, 0, i);
		name[sizeof(name) - 1] = 0;
		if (name[0] == 0) continue;
		if (roomPlayers[0]) strncat(roomPlayers, ",", sizeof(roomPlayers) - strlen(roomPlayers) - 1);
		strncat(roomPlayers, name, sizeof(roomPlayers) - strlen(roomPlayers) - 1);
	}

	int total = n02_replays_fetch_list_between(g_retryconnect_entries, N02_REPLAYS_MAX_ENTRIES, roomPlayers, GAME);
	if (total < 0) {
		MessageBox(hDlg, "Nao foi possivel buscar a lista de replays do servidor.", "Continuar", MB_OK | MB_ICONEXCLAMATION);
		return;
	}

	for (int i = 0; i < total; i++) {
		N02ReplayEntry* e = &g_retryconnect_entries[i];
		if (!RetryConnectEntryMatchesRoom(e))
			continue;

		int row = g_retryconnect_filtered_count++;
		g_retryconnect_filtered[row] = i;

		char durBuf[16];
		FormatRetryConnectDuration(e->duration_seconds, durBuf, sizeof(durBuf));

		g_retryconnect_list.AddRow(e->when, row);
		g_retryconnect_list.FillRow(e->player_names[0] ? e->player_names : (char*)"?", 1, row);
		g_retryconnect_list.FillRow(e->game_name, 2, row);
		g_retryconnect_list.FillRow(durBuf, 3, row);
	}

	if (g_retryconnect_filtered_count == 0) {
		char players[160] = "";
		for (int i = 0; i < roomCount; i++) {
			char name[32];
			kaillera_sdlg_LV_GULIST.CheckRow(name, sizeof(name) - 1, 0, i);
			name[sizeof(name) - 1] = 0;
			if (players[0]) strncat(players, ", ", sizeof(players) - strlen(players) - 1);
			strncat(players, name, sizeof(players) - strlen(players) - 1);
		}
		char msg[512];
		_snprintf(msg, sizeof(msg),
			"Nenhum replay no servidor com exatamente estes jogadores e este jogo:\n\n"
			"Jogadores: %s\nJogo: %s\n\n"
			"Todos os jogadores da partida original precisam estar na sala.",
			players, GAME);
		msg[sizeof(msg) - 1] = 0;
		MessageBox(hDlg, msg, "Continuar", MB_OK | MB_ICONINFORMATION);
	}
}

// Shared by the IDOK handler and the NM_DBLCLK handler below - same pattern
// already used elsewhere for a list+OK-button dialog (e.g.
// kailelra_sdlg_join_selected_game(), RecordsList_PlaySelected()).
static void RetryConnect_TrySelectHighlighted(HWND hDlg) {
	int sel = g_retryconnect_list.SelectedRow();
	if (sel < 0 || sel >= g_retryconnect_list.RowsCount()) {
		MessageBox(hDlg, "Selecione um replay na lista.", "Continuar", MB_OK | MB_ICONEXCLAMATION);
		return;
	}
	int row = (int)g_retryconnect_list.RowNo(sel);
	if (row < 0 || row >= g_retryconnect_filtered_count)
		return;
	N02ReplayEntry* e = &g_retryconnect_entries[g_retryconnect_filtered[row]];
	// The room's owner starts it here; anyone else asks the owner's PC to.
	if (kaillera_retryconnect_request(e->session_id, e->when))
		EndDialog(hDlg, 1);
	// On failure, kaillera_retryconnect_host_select() already raised an
	// error via kaillera_error_callback - leave the dialog open so the host
	// can try a different replay.
}

static INT_PTR CALLBACK RetryConnectSelectDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam) {
	switch (uMsg) {
	case WM_INITDIALOG:
		{
			g_retryconnect_list.initialize();
			g_retryconnect_list.handle = GetDlgItem(hDlg, LV_RETRYLIST);
			g_retryconnect_list.AddColumn("Data/hora", 100);
			g_retryconnect_list.AddColumn("Jogadores", 130);
			g_retryconnect_list.AddColumn("Jogo", 225);
			g_retryconnect_list.AddColumn("Duracao", 60);
			g_retryconnect_list.FullRowSelect();
			RetryConnect_PopulateList(hDlg);
			return (INT_PTR)TRUE;
		}
	case WM_NOTIFY:
		if (((LPNMHDR)lParam)->code == NM_DBLCLK && ((LPNMHDR)lParam)->hwndFrom == g_retryconnect_list.handle) {
			RetryConnect_TrySelectHighlighted(hDlg);
			return (INT_PTR)TRUE;
		}
		break;
	case WM_COMMAND:
		switch (LOWORD(wParam)) {
		case IDOK:
			RetryConnect_TrySelectHighlighted(hDlg);
			return (INT_PTR)TRUE;
		case IDCANCEL:
			EndDialog(hDlg, 0);
			return (INT_PTR)TRUE;
		}
		break;
	}
	return (INT_PTR)FALSE;
}

static void RetryConnect_ShowSelectDialog(HWND owner) {
	DialogBox(hx, (LPCTSTR)RETRYCONNECT_SELECT_DLG, owner, (DLGPROC)RetryConnectSelectDlgProc);
}

//===========================================================================================
// Reconectar - the choice of the point (Walter, 2026-12-08; see
// kcore/kaillera_retryconnect.h). Whoever picked the replay gets the match's
// saved points - this PC's with a thumbnail (a click opens it at 640x480),
// the other PCs' as text, as their lists come in - and the replay's start;
// "Reconectar por timeline" opens it paused there for the host to steer.
#define WM_N02_RC_POINTS         (WM_APP + 84) // to kaillera_sdlg: open the list
#define WM_N02_RC_POINTS_CHANGED (WM_APP + 85) // to the list: another PC's points came
#define WM_N02_RC_POINTS_CLOSE   (WM_APP + 86) // to the list: picked/cancelled elsewhere
#define RCP_THUMB_W 96
#define RCP_THUMB_H 72
#define RCP_PREVIEW_W 640
#define RCP_PREVIEW_H 480
#define RCP_ROWS_MAX (RC_POINTS_MAX * 9 + 1)

static volatile HWND g_rcp_dlg = NULL;
static nLVw g_rcp_list;
static HIMAGELIST g_rcp_images = NULL;
static RcPointRow g_rcp_rows[RCP_ROWS_MAX];
static int g_rcp_row_count = 0;
static int g_rcp_pick_frame = -1;
static bool g_rcp_pick_timeline = false;
static HWND g_rcp_preview = NULL;

// This PC's points' pictures, decoded once per dialog.
struct RcpImage {
	int frame;
	unsigned char* bgra; // top-down, 32-bit
	int width, height;
};
static RcpImage g_rcp_pics[RC_POINTS_MAX];
static int g_rcp_pic_count = 0;

static const RcpImage* RcpPicture(int frame) {
	for (int i = 0; i < g_rcp_pic_count; i++)
		if (g_rcp_pics[i].frame == frame)
			return g_rcp_pics[i].bgra ? &g_rcp_pics[i] : NULL;
	if (g_rcp_pic_count == RC_POINTS_MAX)
		return NULL;
	RcpImage* p = &g_rcp_pics[g_rcp_pic_count++];
	p->frame = frame;
	p->bgra = NULL;
	if (!kaillera_retryconnect_point_image(frame, &p->bgra, &p->width, &p->height))
		p->bgra = NULL;
	return p->bgra ? p : NULL;
}

static void RcpFreePictures() {
	for (int i = 0; i < g_rcp_pic_count; i++)
		free(g_rcp_pics[i].bgra);
	g_rcp_pic_count = 0;
}

static void RcpDibInfo(BITMAPINFO* bi, int width, int height) {
	memset(bi, 0, sizeof(*bi));
	bi->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	bi->bmiHeader.biWidth = width;
	bi->bmiHeader.biHeight = -height; // top-down
	bi->bmiHeader.biPlanes = 1;
	bi->bmiHeader.biBitCount = 32;
	bi->bmiHeader.biCompression = BI_RGB;
}

// A thumbnail: the picture scaled down, or a gray box with `text`.
static HBITMAP RcpThumb(const RcpImage* pic, const char* text) {
	BITMAPINFO bi;
	RcpDibInfo(&bi, RCP_THUMB_W, RCP_THUMB_H);
	HDC screen = GetDC(NULL);
	void* bits = NULL;
	HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
	HDC dc = CreateCompatibleDC(screen);
	ReleaseDC(NULL, screen);
	if (bmp == NULL || dc == NULL) {
		if (dc) DeleteDC(dc);
		if (bmp) DeleteObject(bmp);
		return NULL;
	}
	HGDIOBJ old = SelectObject(dc, bmp);
	RECT r = { 0, 0, RCP_THUMB_W, RCP_THUMB_H };
	if (pic != NULL) {
		BITMAPINFO src;
		RcpDibInfo(&src, pic->width, pic->height);
		SetStretchBltMode(dc, HALFTONE);
		SetBrushOrgEx(dc, 0, 0, NULL);
		StretchDIBits(dc, 0, 0, RCP_THUMB_W, RCP_THUMB_H, 0, 0, pic->width, pic->height,
			pic->bgra, &src, DIB_RGB_COLORS, SRCCOPY);
	} else {
		HBRUSH gray = CreateSolidBrush(RGB(64, 64, 64));
		FillRect(dc, &r, gray);
		DeleteObject(gray);
		SetBkMode(dc, TRANSPARENT);
		SetTextColor(dc, RGB(220, 220, 220));
		HGDIOBJ oldFont = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
		DrawTextA(dc, text, -1, &r, DT_CENTER | DT_VCENTER | DT_WORDBREAK | DT_NOPREFIX);
		SelectObject(dc, oldFont);
	}
	SelectObject(dc, old);
	DeleteDC(dc);
	return bmp;
}

// The picture at 640x480 (a PlayStation screen's 4:3 - whatever the game's
// own resolution), until a click, Esc or the close box.
static LRESULT CALLBACK RcpPreviewProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
	switch (msg) {
	case WM_PAINT:
		{
			PAINTSTRUCT ps;
			HDC dc = BeginPaint(hwnd, &ps);
			const RcpImage* pic = (const RcpImage*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
			RECT rc;
			GetClientRect(hwnd, &rc);
			if (pic != NULL && pic->bgra != NULL) {
				BITMAPINFO src;
				RcpDibInfo(&src, pic->width, pic->height);
				SetStretchBltMode(dc, HALFTONE);
				SetBrushOrgEx(dc, 0, 0, NULL);
				StretchDIBits(dc, 0, 0, rc.right, rc.bottom, 0, 0, pic->width, pic->height,
					pic->bgra, &src, DIB_RGB_COLORS, SRCCOPY);
			} else {
				FillRect(dc, &rc, (HBRUSH)GetStockObject(BLACK_BRUSH));
			}
			EndPaint(hwnd, &ps);
		}
		return 0;
	case WM_LBUTTONUP:
	case WM_RBUTTONUP:
		DestroyWindow(hwnd);
		return 0;
	case WM_KEYDOWN:
		if (wParam == VK_ESCAPE || wParam == VK_RETURN || wParam == VK_SPACE)
			DestroyWindow(hwnd);
		return 0;
	case WM_DESTROY:
		if (g_rcp_preview == hwnd)
			g_rcp_preview = NULL;
		return 0;
	}
	return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void RcpShowPreview(HWND owner, const RcPointRow* row) {
	const RcpImage* pic = row->local ? RcpPicture(row->frame) : NULL;
	if (pic == NULL) {
		MessageBox(owner, row->frame > 0
			? "A imagem deste ponto so existe no PC que o salvou - aqui chegou so o momento do jogo."
			: "O inicio do replay nao tem imagem.", "Reconectar", MB_OK | MB_ICONINFORMATION);
		return;
	}
	static bool registered = false;
	if (!registered) {
		WNDCLASSW wc;
		memset(&wc, 0, sizeof(wc));
		wc.lpfnWndProc = RcpPreviewProc;
		wc.hInstance = hx;
		wc.hCursor = LoadCursor(NULL, IDC_HAND);
		wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
		wc.lpszClassName = L"N02RcpPreview";
		registered = RegisterClassW(&wc) != 0;
	}
	if (g_rcp_preview != NULL)
		DestroyWindow(g_rcp_preview);
	wchar_t clock[80], score[48], title[200];
	kaillera_retryconnect_clock_label(&row->clock, clock, 80);
	kaillera_retryconnect_score_label(&row->clock, score, 48);
	int at = row->frame / 60;
	_snwprintf(title, 200, L"Ponto salvo - %s%s%s%s%d:%02d do replay (imagem %dx%d)", clock, clock[0] ? L" " : L"",
		score, score[0] ? L" - " : (clock[0] ? L"- " : L""), at / 60, at % 60, pic->width, pic->height);
	title[199] = 0;
	DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
	RECT r = { 0, 0, RCP_PREVIEW_W, RCP_PREVIEW_H };
	AdjustWindowRectEx(&r, style, FALSE, WS_EX_DLGMODALFRAME);
	RECT o;
	GetWindowRect(owner, &o);
	int w = r.right - r.left, h = r.bottom - r.top;
	int x = (o.left + o.right - w) / 2, y = (o.top + o.bottom - h) / 2;
	if (x < 0) x = 0;
	if (y < 0) y = 0;
	g_rcp_preview = CreateWindowExW(WS_EX_DLGMODALFRAME, L"N02RcpPreview", title, style,
		x, y, w, h, owner, NULL, hx, NULL);
	if (g_rcp_preview == NULL)
		return;
	SetWindowLongPtrW(g_rcp_preview, GWLP_USERDATA, (LONG_PTR)pic);
	ShowWindow(g_rcp_preview, SW_SHOW);
	SetForegroundWindow(g_rcp_preview);
	SetFocus(g_rcp_preview);
}

static void RcpSetItemTextW(HWND list, int item, int sub, const wchar_t* text) {
	LVITEMW it;
	memset(&it, 0, sizeof(it));
	it.iSubItem = sub;
	it.pszText = (LPWSTR)text;
	SendMessageW(list, LVM_SETITEMTEXTW, item, (LPARAM)&it);
}

static int RcpSelectedRow() {
	int sel = g_rcp_list.SelectedRow();
	if (sel < 0 || sel >= g_rcp_list.RowsCount())
		return -1;
	int row = (int)g_rcp_list.RowNo(sel);
	return row >= 0 && row < g_rcp_row_count ? row : -1;
}

// (Re)builds the list - this PC's points first decoded for their thumbnails.
static void RcpRefresh(HWND hDlg) {
	int keep_frame = -1;
	int sel = RcpSelectedRow();
	if (sel >= 0)
		keep_frame = g_rcp_rows[sel].frame;

	char status[300];
	g_rcp_row_count = kaillera_retryconnect_point_rows(g_rcp_rows, RCP_ROWS_MAX, status, sizeof(status));

	// The players whose list hasn't come yet.
	char me[32];
	kaillera_get_username(me, sizeof(me));
	me[sizeof(me) - 1] = 0;
	char waiting[200] = "";
	for (int i = 0; i < kaillera_sdlg_LV_GULIST.RowsCount(); i++) {
		char name[32];
		kaillera_sdlg_LV_GULIST.CheckRow(name, sizeof(name) - 1, 0, i);
		name[sizeof(name) - 1] = 0;
		if (name[0] == 0 || strcmp(name, me) == 0 || kaillera_retryconnect_list_from(name))
			continue;
		if (waiting[0]) strncat(waiting, ", ", sizeof(waiting) - strlen(waiting) - 1);
		strncat(waiting, name, sizeof(waiting) - strlen(waiting) - 1);
	}
	if (waiting[0]) {
		strncat(status, " - aguardando a lista de: ", sizeof(status) - strlen(status) - 1);
		strncat(status, waiting, sizeof(status) - strlen(status) - 1);
	}
	SetDlgItemText(hDlg, IDC_RCP_STATUS, status);

	ImageList_RemoveAll(g_rcp_images);
	HBITMAP b = RcpThumb(NULL, "sem imagem (outro PC)");
	ImageList_Add(g_rcp_images, b, NULL); // 0
	DeleteObject(b);
	b = RcpThumb(NULL, "inicio do replay");
	ImageList_Add(g_rcp_images, b, NULL); // 1
	DeleteObject(b);

	HWND list = g_rcp_list.handle;
	SendMessage(list, WM_SETREDRAW, FALSE, 0);
	g_rcp_list.DeleteAllRows();
	int select_row = 0;
	for (int i = 0; i < g_rcp_row_count; i++) {
		RcPointRow* r = &g_rcp_rows[i];
		int image = r->frame > 0 ? 0 : 1;
		if (r->local) {
			const RcpImage* pic = RcpPicture(r->frame);
			if (pic != NULL) {
				b = RcpThumb(pic, NULL);
				if (b != NULL) {
					int at = ImageList_Add(g_rcp_images, b, NULL);
					if (at >= 0)
						image = at;
					DeleteObject(b);
				}
			}
		}
		wchar_t clock[80], score[48], when[24], where[110];
		if (r->frame > 0) {
			kaillera_retryconnect_clock_label(&r->clock, clock, 80);
			if (!clock[0])
				_snwprintf(clock, 80, L"(momento do jogo desconhecido)");
			kaillera_retryconnect_score_label(&r->clock, score, 48);
			int at = r->frame / 60;
			_snwprintf(when, 24, L"%d:%02d", at / 60, at % 60);
			_snwprintf(where, 110, L"%S", r->where);
		} else {
			_snwprintf(clock, 80, L"In%lccio da partida (s%lc pela timeline)", (wchar_t)0x00ED, (wchar_t)0x00F3);
			score[0] = 0;
			_snwprintf(when, 24, L"0:00");
			where[0] = 0;
		}
		clock[79] = score[47] = when[23] = where[109] = 0;
		LVITEMW it;
		memset(&it, 0, sizeof(it));
		it.mask = LVIF_TEXT | LVIF_PARAM | LVIF_IMAGE;
		it.iItem = i;
		it.pszText = clock;
		it.iImage = image;
		it.lParam = i;
		int item = (int)SendMessageW(list, LVM_INSERTITEMW, 0, (LPARAM)&it);
		if (item < 0)
			continue;
		RcpSetItemTextW(list, item, 1, score);
		RcpSetItemTextW(list, item, 2, when);
		RcpSetItemTextW(list, item, 3, where);
		if (r->frame == keep_frame)
			select_row = item;
	}
	SendMessage(list, WM_SETREDRAW, TRUE, 0);
	InvalidateRect(list, NULL, TRUE);
	if (g_rcp_list.RowsCount() > 0)
		ListView_SetItemState(list, select_row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
}

// A message box the list opened (its owner): closed as if by Esc.
static BOOL CALLBACK RcpCloseOwnedBox(HWND wnd, LPARAM owner) {
	char cls[16];
	if (GetWindow(wnd, GW_OWNER) == (HWND)owner && GetClassNameA(wnd, cls, sizeof(cls)) && strcmp(cls, "#32770") == 0)
		PostMessage(wnd, WM_COMMAND, IDCANCEL, 0);
	return TRUE;
}

// The replay's start only goes by the timeline.
static void RcpSelectionChanged(HWND hDlg) {
	int row = RcpSelectedRow();
	if (row >= 0 && g_rcp_rows[row].frame == 0)
		CheckDlgButton(hDlg, CHK_RCP_TIMELINE, BST_CHECKED);
	EnableWindow(GetDlgItem(hDlg, BTN_RCP_VIEW), row >= 0 && g_rcp_rows[row].local);
}

static void RcpPick(HWND hDlg) {
	int row = RcpSelectedRow();
	if (row < 0) {
		MessageBox(hDlg, "Selecione um ponto na lista.", "Reconectar", MB_OK | MB_ICONEXCLAMATION);
		return;
	}
	g_rcp_pick_frame = g_rcp_rows[row].frame;
	g_rcp_pick_timeline = g_rcp_pick_frame == 0 || IsDlgButtonChecked(hDlg, CHK_RCP_TIMELINE) == BST_CHECKED;
	EndDialog(hDlg, 1);
}

static INT_PTR CALLBACK RetryConnectPointsDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam) {
	switch (uMsg) {
	case WM_INITDIALOG:
		{
			g_rcp_dlg = hDlg;
			g_rcp_pic_count = 0;
			g_rcp_row_count = 0;
			g_rcp_list.initialize();
			g_rcp_list.handle = GetDlgItem(hDlg, LV_RCPOINTS);
			// "Salvo em" holds "PC de <nick>, PC de <nick>" - no horizontal scroll bar.
			g_rcp_list.AddColumn("Momento do jogo", 285);
			g_rcp_list.AddColumn("Placar", 105);
			g_rcp_list.AddColumn("Replay", 55);
			g_rcp_list.AddColumn("Salvo em", 200);
			g_rcp_list.FullRowSelect();
			g_rcp_images = ImageList_Create(RCP_THUMB_W, RCP_THUMB_H, ILC_COLOR24, 4, 4);
			ListView_SetImageList(g_rcp_list.handle, g_rcp_images, LVSIL_SMALL);
			RcpRefresh(hDlg);
			RcpSelectionChanged(hDlg);
			SetForegroundWindow(hDlg);
			return (INT_PTR)TRUE;
		}
	case WM_N02_RC_POINTS_CHANGED:
		RcpRefresh(hDlg);
		RcpSelectionChanged(hDlg);
		return (INT_PTR)TRUE;
	case WM_N02_RC_POINTS_CLOSE:
		// Picked/cancelled elsewhere, or a player left the room: the picture
		// and any message box over the list go too - EndDialog() alone waits
		// for a message box to be closed by hand.
		if (g_rcp_preview != NULL)
			DestroyWindow(g_rcp_preview);
		EnumThreadWindows(GetCurrentThreadId(), RcpCloseOwnedBox, (LPARAM)hDlg);
		EndDialog(hDlg, 0);
		return (INT_PTR)TRUE;
	case WM_NOTIFY:
		{
			LPNMHDR nm = (LPNMHDR)lParam;
			if (nm->hwndFrom != g_rcp_list.handle)
				break;
			if (nm->code == NM_CUSTOMDRAW) {
				// The selected row's thumbnail drawn again over the list's
				// blue tint, so the picture can be checked as it is.
				LPNMLVCUSTOMDRAW cd = (LPNMLVCUSTOMDRAW)lParam;
				LRESULT res = CDRF_DODEFAULT;
				if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) {
					res = CDRF_NOTIFYITEMDRAW;
				} else if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
					res = CDRF_NOTIFYPOSTPAINT;
				} else if (cd->nmcd.dwDrawStage == CDDS_ITEMPOSTPAINT) {
					int item = (int)cd->nmcd.dwItemSpec;
					if (ListView_GetItemState(nm->hwndFrom, item, LVIS_SELECTED)) {
						LVITEMW it;
						memset(&it, 0, sizeof(it));
						it.mask = LVIF_IMAGE;
						it.iItem = item;
						RECT rc;
						if (SendMessageW(nm->hwndFrom, LVM_GETITEMW, 0, (LPARAM)&it)
								&& ListView_GetItemRect(nm->hwndFrom, item, &rc, LVIR_ICON) && g_rcp_images != NULL)
							ImageList_Draw(g_rcp_images, it.iImage, cd->nmcd.hdc, rc.left, rc.top, ILD_NORMAL);
					}
				}
				SetWindowLongPtr(hDlg, DWLP_MSGRESULT, res);
				return (INT_PTR)TRUE;
			}
			if (nm->code == LVN_ITEMCHANGED) {
				RcpSelectionChanged(hDlg);
			} else if (nm->code == NM_CLICK || nm->code == NM_DBLCLK) {
				LPNMITEMACTIVATE act = (LPNMITEMACTIVATE)lParam;
				LVHITTESTINFO hit;
				memset(&hit, 0, sizeof(hit));
				hit.pt = act->ptAction;
				int item = ListView_SubItemHitTest(g_rcp_list.handle, &hit);
				if (item < 0)
					break;
				int row = (int)g_rcp_list.RowNo(item);
				if (row < 0 || row >= g_rcp_row_count)
					break;
				if (hit.iSubItem == 0 && (hit.flags & LVHT_ONITEMICON))
					RcpShowPreview(hDlg, &g_rcp_rows[row]); // the thumbnail
				else if (nm->code == NM_DBLCLK)
					RcpPick(hDlg);
			}
		}
		break;
	case WM_COMMAND:
		switch (LOWORD(wParam)) {
		case BTN_RCP_VIEW:
			{
				int row = RcpSelectedRow();
				if (row >= 0)
					RcpShowPreview(hDlg, &g_rcp_rows[row]);
			}
			return (INT_PTR)TRUE;
		case IDOK:
			RcpPick(hDlg);
			return (INT_PTR)TRUE;
		case IDCANCEL:
			EndDialog(hDlg, 0);
			return (INT_PTR)TRUE;
		}
		break;
	case WM_DESTROY:
		if (g_rcp_preview != NULL)
			DestroyWindow(g_rcp_preview);
		g_rcp_dlg = NULL;
		if (g_rcp_images != NULL) {
			ImageList_Destroy(g_rcp_images); // LVS_SHAREIMAGELISTS: the list leaves it
			g_rcp_images = NULL;
		}
		RcpFreePictures();
		break;
	}
	return (INT_PTR)FALSE;
}

// WM_N02_RC_POINTS (UI thread): the list while this PC picks. Closed from
// elsewhere (the pick made, a new replay), it opens again for a new pick.
static void RetryConnect_ShowPointsDialog() {
	for (int tries = 0; tries < 4; tries++) {
		int serial = kaillera_retryconnect_choosing_here();
		if (serial == 0 || g_rcp_dlg != NULL)
			return;
		g_rcp_pick_frame = -1;
		INT_PTR r = DialogBox(hx, (LPCTSTR)RETRYCONNECT_POINTS_DLG, kaillera_sdlg, (DLGPROC)RetryConnectPointsDlgProc);
		if (r == 1 && g_rcp_pick_frame >= 0) {
			kaillera_retryconnect_choose(serial, g_rcp_pick_frame, g_rcp_pick_timeline);
			return;
		}
		if (kaillera_retryconnect_choosing_here() == serial) {
			kaillera_retryconnect_choose_cancel(serial); // Cancelar / the close box
			return;
		}
	}
}

void kaillera_ui_rc_points_open() {
	PostMessage(kaillera_sdlg, WM_N02_RC_POINTS, 0, 0);
}

void kaillera_ui_rc_points_changed() {
	HWND d = g_rcp_dlg;
	if (d != NULL)
		PostMessage(d, WM_N02_RC_POINTS_CHANGED, 0, 0);
}

void kaillera_ui_rc_points_close() {
	HWND d = g_rcp_dlg;
	if (d != NULL)
		PostMessage(d, WM_N02_RC_POINTS_CLOSE, 0, 0);
}
//===========================================================================================

LRESULT CALLBACK KailleraServerDialogProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam) {
	switch (uMsg) {
	case WM_INITDIALOG:
		{
			RECT originalClientRect = { 0, 0, 0, 0 };
			GetClientRect(hDlg, &originalClientRect);

			// Add WS_EX_APPWINDOW and remove WS_EX_TOOLWINDOW to show in Windows taskbar
			LONG_PTR exStyle = GetWindowLongPtr(hDlg, GWL_EXSTYLE);
			exStyle |= WS_EX_APPWINDOW;
			exStyle &= ~WS_EX_TOOLWINDOW;
			SetWindowLongPtr(hDlg, GWL_EXSTYLE, exStyle);

			// Enable standard resize/maximize chrome for the Kaillera main window.
			LONG_PTR style = GetWindowLongPtr(hDlg, GWL_STYLE);
			style |= (WS_THICKFRAME | WS_MAXIMIZEBOX);
			SetWindowLongPtr(hDlg, GWL_STYLE, style);
			SetWindowPos(hDlg, NULL, 0, 0, 0, 0,
				SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);

			// Keep the original client area so bottom-row controls don't get clipped after enabling WS_THICKFRAME.
			RECT resizedClientRect = { 0, 0, 0, 0 };
			if (GetClientRect(hDlg, &resizedClientRect)) {
				const int originalClientWidth = originalClientRect.right - originalClientRect.left;
				const int originalClientHeight = originalClientRect.bottom - originalClientRect.top;
				const int resizedClientWidth = resizedClientRect.right - resizedClientRect.left;
				const int resizedClientHeight = resizedClientRect.bottom - resizedClientRect.top;
				const int growWidth = originalClientWidth - resizedClientWidth;
				const int growHeight = originalClientHeight - resizedClientHeight;
				if (growWidth > 0 || growHeight > 0) {
					RECT windowRect = { 0, 0, 0, 0 };
					if (GetWindowRect(hDlg, &windowRect)) {
						const int windowWidth = windowRect.right - windowRect.left;
						const int windowHeight = windowRect.bottom - windowRect.top;
						SetWindowPos(hDlg, NULL, 0, 0, windowWidth + growWidth, windowHeight + growHeight,
							SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
					}
				}
			}

			kaillera_sdlg = hDlg;
			LoadJoinNotifySettings();
			{
				char xx[256];
				wsprintf(xx, "Connecting to %s", kaillera_sdlg_NAME);
				SetWindowText(hDlg, xx);
			}
			kaillera_sdlg_userslv.handle = GetDlgItem(hDlg, LV_ULIST);
			kaillera_sdlg_userslv.AddColumn("Name", 80);
			kaillera_sdlg_userslv.AddColumn("Ping", 35);
			kaillera_sdlg_userslv.AddColumn("UID", 44);
			kaillera_sdlg_userslv.AddColumn("Status", 85);
			kaillera_sdlg_userslv.AddColumn("Connection", 0);
			kaillera_sdlg_userslv.FullRowSelect();
			kaillera_sdlg_userslvColumn = 1;
			kaillera_sdlg_userslvColumnOrder[1] = 1;

			kaillera_sdlg_gameslv.handle = GetDlgItem(hDlg, LV_GLIST);
			kaillera_sdlg_gameslv.AddColumn("Game", 285);
			kaillera_sdlg_gameslv.AddColumn("GameID", 60);
			kaillera_sdlg_gameslv.AddColumn("Emulator", 130);
			kaillera_sdlg_gameslv.AddColumn("User", 150);
			kaillera_sdlg_gameslv.AddColumn("Status", 50);
			kaillera_sdlg_gameslv.AddColumn("Users", 45);
			kaillera_sdlg_gameslv.FullRowSelect();
			kaillera_sdlg_gameslvColumn = 4;
			kaillera_sdlg_gameslvColumnOrder[4] = 5;

			kaillera_sdlg_partchat = GetDlgItem(hDlg, RE_PART);
			re_enable_hyperlinks(kaillera_sdlg_partchat);

			//Sleep(100);
			
			kaillera_sdlg_CHK_REC = GetDlgItem(hDlg, CHK_REC);
			kaillera_sdlg_RE_GCHAT = GetDlgItem(hDlg, RE_GCHAT);
			kaillera_sdlg_TXT_GINP = GetDlgItem(hDlg, TXT_GINP);
			kaillera_sdlg_LV_GULIST.handle = GetDlgItem(hDlg, LV_GULIST);
			kaillera_sdlg_BTN_START = GetDlgItem(hDlg, BTN_START);
			kaillera_sdlg_BTN_DROP = GetDlgItem(hDlg, BTN_DROP);
			kaillera_sdlg_BTN_LEAVE = GetDlgItem(hDlg, BTN_LEAVE);
			kaillera_sdlg_BTN_KICK = GetDlgItem(hDlg, BTN_KICK);
			kaillera_sdlg_BTN_LAGSTAT = GetDlgItem(hDlg, BTN_LAGSTAT);
			kaillera_sdlg_BTN_OPTIONS = GetDlgItem(hDlg, BTN_OPTIONS);
			kaillera_sdlg_BTN_ADVERTISE = GetDlgItem(hDlg, BTN_ADVERTISE);
			kaillera_sdlg_BTN_RETRYCONNECT = GetDlgItem(hDlg, BTN_RETRYCONNECT);
			{
				// Tooltip explaining what "Reconectar" does, since the label
				// alone doesn't say this only resumes a match dropped mid-game
				// (not a way to start a brand new one) - TTF_SUBCLASS keeps it
				// working even though this button gets created fresh every
				// time this dialog reopens.
				HWND hRetryTip = CreateWindowEx(0, TOOLTIPS_CLASS, NULL,
					WS_POPUP | TTS_ALWAYSTIP,
					CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
					hDlg, NULL, hx, NULL);
				if (hRetryTip) {
					TOOLINFO ti = { 0 };
					ti.cbSize = sizeof(ti);
					ti.uFlags = TTF_SUBCLASS | TTF_IDISHWND;
					ti.hwnd = hDlg;
					ti.uId = (UINT_PTR)kaillera_sdlg_BTN_RETRYCONNECT;
					ti.hinst = hx;
					ti.lpszText = (LPSTR)"Escolha um replay que ocorreu durante a queda de conexao para continuar uma partida!";
					SendMessage(hRetryTip, TTM_ADDTOOL, 0, (LPARAM)&ti);
				}
			}
			kaillera_sdlg_BTN_GCHAT = GetDlgItem(hDlg, BTN_GCHAT);
			kaillera_sdlg_MINGUIUPDATE = GetDlgItem(hDlg, CHK_MINGUIUPD);
			kaillera_sdlg_TXT_MSG = GetDlgItem(hDlg, TXT_MSG);
			kaillera_sdlg_JOINMSG_LBL = GetDlgItem(hDlg, IDC_JOINMSG_LBL);
			LoadJoinMessageSettingForContext(false);

			{
				int streamChecked = nSettings::get_int("KAILLERA_STREAM_LIVE", 0);
				SendMessage(GetDlgItem(hDlg, CHK_STREAM), BM_SETCHECK, streamChecked ? BST_CHECKED : BST_UNCHECKED, 0);
				kaillera_SetMultiTapCheck(false);
				{
					HWND cmb = GetDlgItem(hDlg, CMB_MEMCARD);
					SendMessage(cmb, CB_ADDSTRING, 0, (LPARAM)"Sem M. Card");    // N02_MEMCARD_CHOICE_NONE
					SendMessage(cmb, CB_ADDSTRING, 0, (LPARAM)"M. Card Online"); // N02_MEMCARD_CHOICE_ONLINE
					SendMessage(cmb, CB_ADDSTRING, 0, (LPARAM)"M. Card da ISO"); // N02_MEMCARD_CHOICE_ISO
				}
				kaillera_UpdateMemcardControls();
			}

			re_enable_hyperlinks(kaillera_sdlg_RE_GCHAT);


			kaillera_sdlg_LV_GULIST.AddColumn("Nick", 100);
			kaillera_sdlg_LV_GULIST.AddColumn("Ping", 60);
			kaillera_sdlg_LV_GULIST.AddColumn("Connection", 0);
			kaillera_sdlg_LV_GULIST.AddColumn("Delay", 120);
			kaillera_sdlg_LV_GULIST.FullRowSelect();

			kaillera_sdlgNormalMode();
			kaillera_sdlg_create_games_list_menu();
			kaillera_core_connect(kaillera_sdlg_ip, kaillera_sdlg_port);

			kaillera_sdlg_sipd_timer = SetTimer(hDlg, 0, 1000, 0);

			g_hidden_column_track_active = false;
			g_hidden_column_track_list = NULL;
			g_hidden_column_track_item = -1;
			g_hidden_column_track_prev_item = -1;
			g_hidden_column_track_start_prev_width = 0;
			g_hidden_column_track_start_cursor_x = 0;

			MINGUIUPDATE = false;
			InitializeKailleraDialogResizeLayout(hDlg);
			LoadKailleraDialogLayout(hDlg);

			return 0;
			
		}
	case WM_GETMINMAXINFO:
		if (g_kaillera_resize_initialized) {
			MINMAXINFO* minMaxInfo = (MINMAXINFO*)lParam;
			minMaxInfo->ptMinTrackSize.x = g_kaillera_min_track_size.cx;
			minMaxInfo->ptMinTrackSize.y = g_kaillera_min_track_size.cy;
			return 0;
		}
		break;
	case WM_SIZE:
		if (wParam != SIZE_MINIMIZED) {
			RECT clientRect;
			if (GetClientRect(hDlg, &clientRect)) {
				ApplyKailleraDialogResizeLayout(hDlg,
					clientRect.right - clientRect.left,
					clientRect.bottom - clientRect.top);
			}
		}
		break;
	case WM_SETCURSOR:
		if (LOWORD(lParam) == HTCLIENT && g_kaillera_resize_initialized) {
			POINT cursorPos;
			if (GetCursorPos(&cursorPos)) {
				ScreenToClient(hDlg, &cursorPos);
				if (IsTopSplitterHit(hDlg, cursorPos.x, cursorPos.y) || IsBottomSplitterHit(hDlg, cursorPos.x, cursorPos.y)) {
					SetCursor(LoadCursor(NULL, IDC_SIZEWE));
					return TRUE;
				}
			}
		}
		break;
	case WM_LBUTTONDOWN:
		if (g_kaillera_resize_initialized) {
			const int mouseX = (int)(short)LOWORD(lParam);
			const int mouseY = (int)(short)HIWORD(lParam);
			if (IsTopSplitterHit(hDlg, mouseX, mouseY)) {
				g_kaillera_active_splitter = KAILLERA_SPLITTER_TOP;
				SetCapture(hDlg);
				return 0;
			}
			if (IsBottomSplitterHit(hDlg, mouseX, mouseY)) {
				g_kaillera_active_splitter = KAILLERA_SPLITTER_BOTTOM;
				SetCapture(hDlg);
				return 0;
			}
		}
		break;
	case WM_MOUSEMOVE:
		if (g_kaillera_active_splitter != KAILLERA_SPLITTER_NONE && g_kaillera_resize_initialized) {
			const int mouseX = (int)(short)LOWORD(lParam);
			RECT clientRect;
			if (GetClientRect(hDlg, &clientRect)) {
				const int clientWidth = clientRect.right - clientRect.left;
				int maxRightWidth;
				int newRightWidth;
				if (g_kaillera_active_splitter == KAILLERA_SPLITTER_TOP) {
					newRightWidth = clientWidth - g_kaillera_top_right_margin - mouseX;
					maxRightWidth = clientWidth - g_kaillera_top_right_margin - 140;
					if (maxRightWidth < 120)
						maxRightWidth = 120;
					newRightWidth = ClampInt(newRightWidth, 120, maxRightWidth);
					if (newRightWidth != g_kaillera_top_right_width) {
						g_kaillera_top_right_width = newRightWidth;
						ApplyKailleraDialogResizeLayout(hDlg, clientWidth, clientRect.bottom - clientRect.top);
					}
				} else if (g_kaillera_active_splitter == KAILLERA_SPLITTER_BOTTOM) {
					newRightWidth = clientWidth - g_kaillera_bottom_right_margin - mouseX;
					maxRightWidth = clientWidth - g_kaillera_bottom_right_margin - 140;
					if (maxRightWidth < 120)
						maxRightWidth = 120;
					newRightWidth = ClampInt(newRightWidth, 120, maxRightWidth);
					if (newRightWidth != g_kaillera_bottom_right_width) {
						g_kaillera_bottom_right_width = newRightWidth;
						ApplyKailleraDialogResizeLayout(hDlg, clientWidth, clientRect.bottom - clientRect.top);
					}
				}
			}
			return 0;
		}
		break;
	case WM_LBUTTONUP:
		if (g_kaillera_active_splitter != KAILLERA_SPLITTER_NONE) {
			g_kaillera_active_splitter = KAILLERA_SPLITTER_NONE;
			ReleaseCapture();
			return 0;
		}
		break;
	case WM_CAPTURECHANGED:
		g_kaillera_active_splitter = KAILLERA_SPLITTER_NONE;
		break;
	case WM_N02_SENDCHAT:
		{
			char* text = (char*)lParam;
			if (text) {
				if (kaillera_sdlg_MODE == 0)
					kaillera_game_chat_send(text);
				free(text);
			}
		}
		return 0;
	case WM_N02_LOGINRESULT:
		{
			LoginResult* r = (LoginResult*)lParam;
			if (r) {
				LoginCheckResult(r);
				delete r;
			}
		}
		return 0;
	case WM_N02_ISOCHECK:
		{
			IsoCheckResult* r = (IsoCheckResult*)lParam;
			if (r) {
				IsoCheckDone(r);
				delete r;
			}
		}
		return 0;
	case WM_N02_ISOWARN:
		IsoWarnAnswered(wParam != 0);
		return 0;
	case WM_N02_RC_POINTS:
		RetryConnect_ShowPointsDialog();
		return 0;
	case WM_TIMER:
		{
			LoginChecksTick();
			StartButtonTick();
			IsoTick();
			// The memory card list after a game, and a login the site refused.
			EnableWindow(GetDlgItem(hDlg, CMB_MEMCARD), McCanChoose());
			McAnnounceOwn(false);
			if (kaillera_sdlg_MODE==1) {
				char xx[256];
				if (kaillera_is_connected())
					wsprintf(xx, "Connected to %s (%i users & %i games)", kaillera_sdlg_NAME, kaillera_sdlg_userslv.RowsCount(), kaillera_sdlg_gameslv.RowsCount());
				else
					wsprintf(xx, "Connecting to %s", kaillera_sdlg_NAME);
				SetWindowText(kaillera_sdlg, xx);
			} else {
				char xx[256];
				wsprintf(xx, "Game %s", GAME);
				SetWindowText(kaillera_sdlg, xx);
			}
		}
		break;
	case WM_CLOSE:
		SaveJoinMessageSetting();
		SaveKailleraDialogLayout(hDlg);
		kaillera_retryconnect_room_left(NULL);

		KillTimer(hDlg, kaillera_sdlg_sipd_timer);
		
		kaillera_sdlg_destroy_games_list_menu();

		if (KSSDFA.state != 0)
			kaillera_end_game();

		inGame = false;

		KSSDFA.state = 0;
		KSSDFA.input = KSSDFA_END_GAME;

		EndDialog(hDlg, 0);

		break;
			case WM_COMMAND:
			switch (LOWORD(wParam)) {
			case TXT_MSG:
				if (HIWORD(wParam) == EN_KILLFOCUS)
					SaveJoinMessageSetting();
				break;
				case IDC_CREATE:
					if (kaillera_sdlg_MODE == 1){
						kaillera_sdlg_show_games_list_menu(hDlg);
					} else {
						if (!kaillera_sdlg_toggle)
							kaillera_sdlgNormalMode(true);
						else
							kaillera_sdlgGameMode(true);
					}
					break;
				case IDC_CHAT:
					{
						char buffrr[2024];
						GetWindowText(GetDlgItem(hDlg, TXT_CHAT), buffrr, 2024);
						size_t l = strlen(buffrr);
						if (l>0) {
							size_t p = (l < 127) ? l : 127;
							char sbf[128];
							memcpy(sbf, buffrr, p);
							sbf[p] = 0;
							kaillera_ui_chat_send(sbf);
						if (l > p) {
							l -= p;
							memcpy(buffrr, buffrr+p, l+1);
						} else
							buffrr[0] = 0;
							SetWindowText(GetDlgItem(hDlg, TXT_CHAT), buffrr);
							break;
						}
						
					}				
				case BTN_GCHAT:
					{
						char buffrr[2024];
						GetWindowText(kaillera_sdlg_TXT_GINP, buffrr, 2024);
						size_t l = strlen(buffrr);
						if (l>0) {
							// Handle /halfdelay command locally
							if (strcmp(buffrr, "/halfdelay") == 0) {
								kaillera_30fps_mode = !kaillera_30fps_mode;
								kaillera_core_debug("Half delay mode %s (for 30fps games: Mario Kart, 1080, THPS)", kaillera_30fps_mode ? "ENABLED" : "DISABLED");
								SetWindowText(kaillera_sdlg_TXT_GINP, "");
								break;
							}
							size_t p = (l < 127) ? l : 127;
							char sbf[128];
							memcpy(sbf, buffrr, p);
							sbf[p] = 0;
							kaillera_game_chat_send(sbf);
						if (l > p) {
							l -= p;
							memcpy(buffrr, buffrr+p, l+1);
						} else
							buffrr[0] = 0;
						SetWindowText(kaillera_sdlg_TXT_GINP, buffrr);
					}
					break;
				}
			case BTN_LEAVE:
				SaveJoinMessageSetting();
				kaillera_retryconnect_room_left(NULL);
				kaillera_leave_game();
				kaillera_sdlgNormalMode();
				kaillera_30fps_mode = 0;
				KSSDFA.input = KSSDFA_END_GAME;
				KSSDFA.state = 0;
				break;
			case BTN_DROP:
				kaillera_game_drop();
				break;
			case BTN_START:
				{
					// A player is picking the Reconectar's point: the game starts by
					// itself on the pick - a Start now would be a new match.
					char who[32];
					if (kaillera_retryconnect_pick_waiting(who, sizeof(who))) {
						char msg[300];
						_snprintf(msg, sizeof(msg), "%s esta escolhendo o ponto do Reconectar - a partida comeca sozinha "
							"quando o ponto for escolhido.\n\nComecar uma partida nova mesmo assim? (o Reconectar e cancelado)", who);
						msg[sizeof(msg) - 1] = 0;
						if (MessageBox(hDlg, msg, "Reconectar", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES)
							break;
						kaillera_retryconnect_abort_pick();
					}
					StartPressed(false);
				}
				break;
			case BTN_RETRYCONNECT:
				RetryConnect_ShowSelectDialog(hDlg);
				break;
			case BTN_LAGSTAT:
				{
					char cmd[] = "/lagstat";
					kaillera_game_chat_send(cmd);
				}
				break;
			case BTN_OPTIONS:
				DialogBox(hx, (LPCTSTR)KAILLERA_OPTIONS, hDlg, (DLGPROC)OptionsDialogProc);
				break;
			case BTN_ADVERTISE:
				{
					char ad[512];
					char hostname[128];
					hostname[0] = 0;
					int maxplayers = kaillera_sdlg_LV_GULIST.RowsCount();
					if (maxplayers > 0) {
						kaillera_sdlg_LV_GULIST.CheckRow(hostname, (int)sizeof(hostname), 0, 0);
					}

					if (hosting) {
						wsprintf(ad, "%s - %d player(s)", GAME, maxplayers);
					} else {
						wsprintf(ad, "<%s> | %s - %d player(s)", hostname, GAME, maxplayers);
					}

					kaillera_chat_send(ad);
				}
				break;
				case BTN_KICK:
					{
					int x = kaillera_sdlg_LV_GULIST.SelectedRow();
					if (x > 0 && x < kaillera_sdlg_LV_GULIST.RowsCount()) {
						kaillera_kick_user((unsigned short)(UINT_PTR)kaillera_sdlg_LV_GULIST.RowNo(x));
					}
					}
					break;
				case CHK_MINGUIUPD:
					// Option removed from UI; always treat as unchecked.
					MINGUIUPDATE = false;
					break;
				case CHK_STREAM:
					// BS_AUTOCHECKBOX sends WM_COMMAND for more than just clicks
					// (e.g. BN_SETFOCUS/BN_KILLFOCUS as focus passes through it,
					// since it is a WS_TABSTOP control) - only react to an actual
					// toggle, or a focus-change notification would re-broadcast
					// the unchanged state to the room every time.
					if (HIWORD(wParam) == BN_CLICKED)
					{
						bool checked = SendMessage(GetDlgItem(hDlg, CHK_STREAM), BM_GETCHECK, 0, 0)==BST_CHECKED;
						nSettings::set_int("KAILLERA_STREAM_LIVE", checked ? 1 : 0);
						if (hosting)
							kaillera_BroadcastStreamState(checked);
					}
					break;
				case CMB_MEMCARD:
					// Our own slot's - see kaillera_UpdateMemcardControls().
					if (HIWORD(wParam) == CBN_SELCHANGE)
					{
						int choice = (int)SendMessage(GetDlgItem(hDlg, CMB_MEMCARD), CB_GETCURSEL, 0, 0);
						if (choice != CB_ERR && McCanChoose()) {
							nSettings::set_int("KAILLERA_MEMCARD_CHOICE", choice);
							McAnnounceOwn(false); // the notice comes with the server's echo
						}
						kaillera_UpdateMemcardControls();
					}
					break;
				case CHK_MULTITAP:
					// Same BN_CLICKED-only reasoning as CHK_STREAM; host-only.
					if (HIWORD(wParam) == BN_CLICKED && hosting)
					{
						bool on = SendMessage(GetDlgItem(hDlg, CHK_MULTITAP), BM_GETCHECK, 0, 0)==BST_CHECKED;
						g_multitap = on;
						kaillera_BroadcastMultiTapState(on);
						kaillera_gdebug(on ? "* MultiTap ativado: com 3 ou mais jogadores o PCSX usa o multitap."
							: "* MultiTap desativado: so os jogadores 1 e 2 vao controlar o jogo.");
					}
					break;
			};
			break;
			case WM_NOTIFY:
			if (re_handle_link_click(lParam))
				break;
			{
				LPNMHDR hdr = (LPNMHDR)lParam;
				HWND gamesHeader = (kaillera_sdlg_gameslv.handle != NULL) ? ListView_GetHeader(kaillera_sdlg_gameslv.handle) : NULL;
				HWND usersHeader = (kaillera_sdlg_userslv.handle != NULL) ? ListView_GetHeader(kaillera_sdlg_userslv.handle) : NULL;
				HWND lobbyHeader = (kaillera_sdlg_LV_GULIST.handle != NULL) ? ListView_GetHeader(kaillera_sdlg_LV_GULIST.handle) : NULL;
				HWND headerOwnerList = NULL;
				if (hdr->hwndFrom == gamesHeader)
					headerOwnerList = kaillera_sdlg_gameslv.handle;
				else if (hdr->hwndFrom == usersHeader)
					headerOwnerList = kaillera_sdlg_userslv.handle;
				else if (hdr->hwndFrom == lobbyHeader)
					headerOwnerList = kaillera_sdlg_LV_GULIST.handle;

				if ((hdr->code == HDN_BEGINTRACKA || hdr->code == HDN_BEGINTRACKW) && headerOwnerList != NULL) {
					NMHEADERA* nmh = (NMHEADERA*)lParam;
					g_hidden_column_track_active = false;
					if (!g_kaillera_allow_zero_width_columns && nmh->iItem >= 0 &&
						ListView_GetColumnWidth(headerOwnerList, nmh->iItem) == 0) {
						const int prevVisible = FindPreviousVisibleColumn(headerOwnerList, nmh->iItem);
						if (prevVisible >= 0) {
							POINT cursorPos;
							if (GetCursorPos(&cursorPos)) {
								g_hidden_column_track_active = true;
								g_hidden_column_track_list = headerOwnerList;
								g_hidden_column_track_item = nmh->iItem;
								g_hidden_column_track_prev_item = prevVisible;
								g_hidden_column_track_start_prev_width = ListView_GetColumnWidth(headerOwnerList, prevVisible);
								g_hidden_column_track_start_cursor_x = cursorPos.x;
							}
						}
					}
				}

				if ((hdr->code == HDN_ENDTRACKA || hdr->code == HDN_ENDTRACKW || hdr->code == HDN_ENDDRAG) &&
					headerOwnerList != NULL) {
					g_hidden_column_track_active = false;
					g_hidden_column_track_list = NULL;
					g_hidden_column_track_item = -1;
					g_hidden_column_track_prev_item = -1;
				}

				if ((hdr->code == HDN_TRACKA || hdr->code == HDN_TRACKW) &&
					headerOwnerList != NULL) {
					NMHEADERA* nmh = (NMHEADERA*)lParam;
					if (!g_kaillera_allow_zero_width_columns && g_hidden_column_track_active &&
						headerOwnerList == g_hidden_column_track_list &&
						nmh->iItem == g_hidden_column_track_item &&
						g_hidden_column_track_prev_item >= 0) {
						POINT cursorPos;
						if (GetCursorPos(&cursorPos)) {
							int nextWidth = g_hidden_column_track_start_prev_width + (cursorPos.x - g_hidden_column_track_start_cursor_x);
							if (nextWidth < KAILLERA_MIN_COLUMN_WIDTH)
								nextWidth = KAILLERA_MIN_COLUMN_WIDTH;
							ListView_SetColumnWidth(headerOwnerList, g_hidden_column_track_prev_item, nextWidth);
						}
						if (nmh->pitem != NULL && (nmh->pitem->mask & HDI_WIDTH) != 0)
							nmh->pitem->cxy = 0;
					}
				}

				if ((hdr->code == HDN_ITEMCHANGINGA || hdr->code == HDN_ITEMCHANGINGW) &&
					headerOwnerList != NULL) {
					NMHEADERA* nmh = (NMHEADERA*)lParam;
					if (nmh->pitem != NULL && (nmh->pitem->mask & HDI_WIDTH) != 0) {
						int currentWidth = -1;
						if (nmh->iItem >= 0)
							currentWidth = ListView_GetColumnWidth(headerOwnerList, nmh->iItem);

						// Hidden columns can only be changed by explicit menu/load paths.
						if (!g_kaillera_allow_zero_width_columns && currentWidth == 0) {
							// If user drags a border for a hidden column, resize the previous visible column instead.
							const bool trackingThisHiddenColumn =
								g_hidden_column_track_active &&
								headerOwnerList == g_hidden_column_track_list &&
								nmh->iItem == g_hidden_column_track_item &&
								g_hidden_column_track_prev_item >= 0;

							if (!trackingThisHiddenColumn) {
								const int prevVisible = FindPreviousVisibleColumn(headerOwnerList, nmh->iItem);
								if (prevVisible >= 0) {
									POINT cursorPos;
									if (GetCursorPos(&cursorPos)) {
										g_hidden_column_track_active = true;
										g_hidden_column_track_list = headerOwnerList;
										g_hidden_column_track_item = nmh->iItem;
										g_hidden_column_track_prev_item = prevVisible;
										g_hidden_column_track_start_prev_width = ListView_GetColumnWidth(headerOwnerList, prevVisible);
										// If the notification already has a positive width delta, account for it so the first drag event takes effect.
										const int initialDelta = (nmh->pitem->cxy > 0) ? nmh->pitem->cxy : 0;
										g_hidden_column_track_start_cursor_x = cursorPos.x - initialDelta;
									}
								}
							}

							if (g_hidden_column_track_active &&
								headerOwnerList == g_hidden_column_track_list &&
								nmh->iItem == g_hidden_column_track_item &&
								g_hidden_column_track_prev_item >= 0) {
								POINT cursorPos;
								if (GetCursorPos(&cursorPos)) {
									int nextWidth = g_hidden_column_track_start_prev_width + (cursorPos.x - g_hidden_column_track_start_cursor_x);
									if (nextWidth < KAILLERA_MIN_COLUMN_WIDTH)
										nextWidth = KAILLERA_MIN_COLUMN_WIDTH;
									ListView_SetColumnWidth(headerOwnerList, g_hidden_column_track_prev_item, nextWidth);
								}
							}
							nmh->pitem->cxy = 0;
						} else if (nmh->pitem->cxy == 0 && !g_kaillera_allow_zero_width_columns) {
							nmh->pitem->cxy = (currentWidth == 0) ? 0 : KAILLERA_MIN_COLUMN_WIDTH;
						} else if (nmh->pitem->cxy > 0 && nmh->pitem->cxy < KAILLERA_MIN_COLUMN_WIDTH) {
							nmh->pitem->cxy = KAILLERA_MIN_COLUMN_WIDTH;
						}
					}
				}
				if (hdr->code == NM_RCLICK && hdr->hwndFrom == gamesHeader) {
					ShowColumnVisibilityMenu(hDlg, kaillera_sdlg_gameslv.handle, g_games_column_menu, g_games_column_restore_widths, 6);
					break;
				}
				if (hdr->code == NM_RCLICK && hdr->hwndFrom == usersHeader) {
					ShowColumnVisibilityMenu(hDlg, kaillera_sdlg_userslv.handle, g_users_column_menu, g_users_column_restore_widths, 5);
					break;
				}
				if (hdr->code == NM_RCLICK && hdr->hwndFrom == lobbyHeader) {
					ShowColumnVisibilityMenu(hDlg, kaillera_sdlg_LV_GULIST.handle, g_lobby_column_menu, g_lobby_column_restore_widths, 4);
					break;
				}
			}
			if(((LPNMHDR)lParam)->code==NM_DBLCLK && ((LPNMHDR)lParam)->hwndFrom==kaillera_sdlg_gameslv.handle){
				kailelra_sdlg_join_selected_game();
			}
			if(((LPNMHDR)lParam)->code==LVN_COLUMNCLICK && ((LPNMHDR)lParam)->hwndFrom==kaillera_sdlg_gameslv.handle){
				kaillera_sdlg_gameslvSort(((NMLISTVIEW*)lParam)->iSubItem);
			}
			if(((LPNMHDR)lParam)->code==LVN_COLUMNCLICK && ((LPNMHDR)lParam)->hwndFrom==kaillera_sdlg_userslv.handle){
				kaillera_sdlg_userslvSort(((NMLISTVIEW*)lParam)->iSubItem);
			}
			if(((LPNMHDR)lParam)->code==NM_RCLICK && (((LPNMHDR)lParam)->hwndFrom==kaillera_sdlg_gameslv.handle)){
				kaillera_sdlg_show_games_list_menu(hDlg, kaillera_sdlg_gameslv.SelectedRow() >= 0 && kaillera_sdlg_gameslv.SelectedRow() < kaillera_sdlg_gameslv.RowsCount());
			}
			if(((LPNMHDR)lParam)->code==NM_RCLICK && (((LPNMHDR)lParam)->hwndFrom==kaillera_sdlg_userslv.handle)){
				kaillera_sdlg_show_users_list_menu(hDlg);
			}
			break;
		};
		return 0;
}



HWND kaillera_ssdlg;

static void UpdateModeRadioButtons(HWND hDlg){
	int mode = get_active_mode_index();
	if (mode < 0 || mode > 2)
		mode = 1;
	CheckRadioButton(hDlg, RB_MODE_P2P, RB_MODE_PLAYBACK, RB_MODE_P2P + mode);
}

void ConnectToServer(char * ip, int port, HWND pDlg,char * name) {
	KAILLERA_CORE_INITIALIZED = true;

	strncpy(kaillera_sdlg_NAME, (name != NULL) ? name : "", sizeof(kaillera_sdlg_NAME) - 1);
	kaillera_sdlg_NAME[sizeof(kaillera_sdlg_NAME) - 1] = 0;

	// Get ping spoof setting from dropdown (0=auto, 1-9=frame delay)
	int fdly_index = (int)SendMessage(GetDlgItem(kaillera_ssdlg, IDC_QUITMSG), CB_GETCURSEL, 0, 0);
	if (fdly_index > 0 && fdly_index <= 9) {
		// Calculate spoof ping: x * 16 - 8 = ms
		kaillera_spoof_ping = fdly_index * 16 - 8;
		kaillera_set_spoof_ping(kaillera_spoof_ping);
	} else {
		kaillera_set_spoof_ping(0);  // Auto - no spoofing
	}

	char un[32];
	GetWindowText(GetDlgItem(kaillera_ssdlg, IDC_USRNAME), un, 32);
	un[31]=0;
	const char conset = 1; // Always treat as LAN (highest packet rate)
		if (kaillera_core_initialize(0, APP, un, conset)) {
			//Sleep(150);
			kaillera_sdlg_port = port;
			strncpy(kaillera_sdlg_ip, (ip != NULL) ? ip : "", sizeof(kaillera_sdlg_ip) - 1);
			kaillera_sdlg_ip[sizeof(kaillera_sdlg_ip) - 1] = 0;

		// Hide the server selection dialog (and intermediate dialog if different)
		ShowWindow(kaillera_ssdlg, SW_HIDE);
		if (pDlg != kaillera_ssdlg) {
			ShowWindow(pDlg, SW_HIDE);
		}

		DialogBox(hx, (LPCTSTR)KAILLERA_SDLG, pDlg, (DLGPROC)KailleraServerDialogProc);
		//disconnect
		KAILLERA_CORE_INITIALIZED = false;
		char quitmsg[128] = "Open Kaillera - n02 " KAILLERA_VERSION;
		// Frame delay field repurposed - use default quit message
		kaillera_disconnect(quitmsg);
		kaillera_core_cleanup();
		kaillera_30fps_mode = 0;

		KSSDFA.state = 0;
		KSSDFA.input = KSSDFA_END_GAME;
		//core cleanup

		if (get_active_mode_index() != 1) {
			// A mode switch (e.g. the lobby's "Watch" menu, which calls
			// activate_mode() before closing the connected dialog) was
			// requested while we were connected. kaillera_ssdlg's own
			// DialogBox() call is what GuiThread::run()'s mod_rerun loop is
			// actually waiting on to reopen with the new mode - re-showing
			// it here (the normal "back to server list" path) would never
			// let that loop see the switch, since this dialog never closes
			// on its own otherwise.
			// PostMessage (not SendMessage) is required here: we're several
			// stack frames below kaillera_ssdlg's own DialogProc
			// (KLSListConnect() -> ConnectToServer(), itself already past a
			// full nested DialogBox() for kaillera_sdlg), and a SendMessage
			// reentering that DialogProc from this depth never came back -
			// it deadlocked Windows' modal dialog dispatch instead of
			// unwinding it. Posting queues the WM_CLOSE for kaillera_ssdlg's
			// own DialogBox() loop to pick up and dispatch itself, once we
			// return control to it normally, which processes it as a plain
			// top-level message instead of a reentrant call.
			PostMessage(kaillera_ssdlg, WM_CLOSE, 0, 0);
			return;
		}

		// Show the server selection dialog again
		ShowWindow(kaillera_ssdlg, SW_SHOW);
		if (pDlg != kaillera_ssdlg) {
			ShowWindow(pDlg, SW_SHOW);
		}
	} else {
		MessageBox(pDlg, "Core Initialization Failed", 0, 0);
	}
}
//===============================================================================
//===============================================================================
//===============================================================================

typedef struct {
	char servname[32];
	char hostname[128];
}KLSNST;

KLSNST KLSNST_temp;
odlist<KLSNST, 32> KLSList;
nLVw KLSListLv;

// Forward declaration
void KLSListSave();

void KLSListDisplay(){
	KLSListLv.DeleteAllRows();
	for (int x = 0; x< KLSList.length; x++){
		KLSListLv.AddRow(KLSList[x].servname, x);
		KLSListLv.FillRow(KLSList[x].hostname, 1, x);
		KLSListLv.FillRow("-", 2, x);  // Ping
	}
}

void KLSListRefreshStatus(){
	for (int x = 0; x < KLSList.length; x++){
		char host_copy[128];
		strncpy(host_copy, KLSList[x].hostname, 127);
		host_copy[127] = 0;

		char* host = host_copy;
		int port = 27888;

		// Parse host:port
		char* colon = strchr(host_copy, ':');
		if (colon) {
			*colon = 0;
			port = atoi(colon + 1);
			if (port == 0) port = 27888;
		}

		int ping = kaillera_ping_server(host, port, 500);
		char pingstr[32];
		if (ping < 500)
			wsprintf(pingstr, "%ims", ping);
		else
			strcpy(pingstr, "N/A");
		KLSListLv.FillRow(pingstr, 2, x);
	}
}





LRESULT CALLBACK KLSListModifyDlgProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam) {
	if (uMsg==WM_INITDIALOG){
		SetWindowText(GetDlgItem(hDlg, IDC_NAME), KLSNST_temp.servname);
		SetWindowText(GetDlgItem(hDlg, IDC_IP), KLSNST_temp.hostname);
		if (lParam)	SetWindowText(hDlg, "Edit");
		else SetWindowText(hDlg, "Add");
	} else if (uMsg==WM_CLOSE){
		EndDialog(hDlg, 0);
	} else if (uMsg==WM_COMMAND){
		if (LOWORD(wParam)==IDOK){
			GetWindowText(GetDlgItem(hDlg, IDC_NAME), KLSNST_temp.servname,32);
			GetWindowText(GetDlgItem(hDlg, IDC_IP), KLSNST_temp.hostname,128);
			EndDialog(hDlg, 1);
		} else if (LOWORD(wParam)==IDCANCEL)
			EndDialog(hDlg, 0);
	}
	return 0;
}


void KLSListEdit(){
	int i = KLSListLv.SelectedRow();
	if (i>=0&&i<KLSList.length) {
		KLSNST_temp = KLSList[i];
		if (DialogBoxParam(hx, (LPCTSTR)P2P_ITEM_EDIT, kaillera_ssdlg, (DLGPROC)KLSListModifyDlgProc, 1)){
			KLSList.set(KLSNST_temp, i);
			KLSListSave();
		}
	}
	KLSListDisplay();
}


void KLSListAdd(){
	memset(&KLSNST_temp, 0, sizeof(KLSNST));
	if (DialogBoxParam(hx, (LPCTSTR)P2P_ITEM_EDIT, kaillera_ssdlg, (DLGPROC)KLSListModifyDlgProc, 0)){
		KLSList.add(KLSNST_temp);
		KLSListSave();
	}
	KLSListDisplay();
}


void KLSListAdd(char * name, char * hostt){
	strncpy(KLSNST_temp.servname, (name != NULL) ? name : "", sizeof(KLSNST_temp.servname) - 1);
	KLSNST_temp.servname[sizeof(KLSNST_temp.servname) - 1] = 0;
	strncpy(KLSNST_temp.hostname, (hostt != NULL) ? hostt : "", sizeof(KLSNST_temp.hostname) - 1);
	KLSNST_temp.hostname[sizeof(KLSNST_temp.hostname) - 1] = 0;
	KLSList.add(KLSNST_temp);
	KLSListSave();
	KLSListDisplay();
}


void KLSListPING(){
	int i = KLSListLv.SelectedRow();
	if (i>=0&&i<KLSList.length) {
		
		KLSNST xx = KLSList[i];
		
		char * host = xx.hostname;
		int port = 27888;
		while (*++host != ':' && *host != 0);
		if (*host == ':') {
			*host++ = 0x00;
			port = atoi(host);
			port = port==0?27886:port;
		}
		host = xx.hostname;

		int ping = kaillera_ping_server(host, port);
		char pingstr[128];
		wsprintf(pingstr, "%ims", ping);
		KLSListLv.FillRow(pingstr, 2, i);  // Ping column

		//CreateProcess(0, "cmd /k tracert", 0, 0, 0, 0, 0, 0, 0, 0);
	}
}

void KLSListTRACE() {
	int i = KLSListLv.SelectedRow();
	if (i>=0&&i<KLSList.length) {

		KLSNST xx = KLSList[i];

		char* host = xx.hostname;
		int port = 27888;
		while (*++host != ':' && *host != 0);
		if (*host == ':') {
			*host++ = 0x00;
			port = atoi(host);
			port = port == 0?27888 : port;
		}
		host = xx.hostname;

		char pingstr[128];
		wsprintf(pingstr, "cmd /k tracert -w 250 %s", host);

		STARTUPINFO si;
		PROCESS_INFORMATION pi;
		ZeroMemory(&si, sizeof(si));
		si.cb = sizeof(si);
		ZeroMemory(&pi, sizeof(pi));
		CreateProcess(NULL, pingstr, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
		CloseHandle(pi.hProcess);
		CloseHandle(pi.hThread);
	}
}


void KLSListDelete(){
	int i = KLSListLv.SelectedRow();
	if (i>=0&&i<KLSList.length) {
		KLSList.removei(i);
		KLSListSave();
	}
	KLSListDisplay();
}

void KLSListConnect(){
	int i = KLSListLv.SelectedRow();
	if (i>=0&&i<KLSList.length) {
		KLSNST xx = KLSList[i];
		
		char * host = xx.hostname;
		int port = 27888;
		while (*++host != ':' && *host != 0);
		if (*host == ':') {
			*host++ = 0x00;
			port = atoi(host);
			port = port==0?27888:port;
		}
		host = xx.hostname;

		ConnectToServer(host, port, kaillera_ssdlg, xx.servname);
	}
}


void KLSListSelect(HWND hDlg){
	int i = KLSListLv.SelectedRow();
	if (i>=0&&i<KLSList.length)
		SetDlgItemText(hDlg, IDC_IP, KLSList[i].hostname);
}

void KLSListDblClick(HWND hDlg){
	int i = KLSListLv.SelectedRow();
	if (i>=0&&i<KLSList.length)
		SetDlgItemText(hDlg, IDC_IP, KLSList[i].hostname);
}

void KLSListLoad(){
	KLSList.clear();

	int initialized = nSettings::get_int("SLInit", 0);
	if (initialized) {
		// Load servers from n02.ini
		int count = nSettings::get_int("SLC", 0);
		for (int x=1;x<=count;x++){
			char idt[32];
			KLSNST sx;
			wsprintf(idt, "SLS%i", x);
			nSettings::get_str(idt,sx.servname, "UserName");
			wsprintf(idt, "SLH%i", x);
			nSettings::get_str(idt,sx.hostname, "127.0.0.1");
			KLSList.add(sx);
		}
	} else {
		int existingCount = nSettings::get_int("SLC", 0);
		if (existingCount > 0) {
			// Existing user upgrading — preserve their server list
			for (int x=1;x<=existingCount;x++){
				char idt[32];
				KLSNST sx;
				wsprintf(idt, "SLS%i", x);
				nSettings::get_str(idt,sx.servname, "UserName");
				wsprintf(idt, "SLH%i", x);
				nSettings::get_str(idt,sx.hostname, "127.0.0.1");
				KLSList.add(sx);
			}
		} else {
			// Truly first run — seed default servers
			KLSNST sx;
			strcpy(sx.servname, "Chicago SSB"); strcpy(sx.hostname, "92.38.176.115:27888"); KLSList.add(sx);
			strcpy(sx.servname, "SSBL Georgia Netplay"); strcpy(sx.hostname, "45.61.60.96:27888"); KLSList.add(sx);
			strcpy(sx.servname, "Miami Secret"); strcpy(sx.hostname, "185.144.159.190:27888"); KLSList.add(sx);
			strcpy(sx.servname, "Seattle"); strcpy(sx.hostname, "23.227.163.253:27888"); KLSList.add(sx);
			strcpy(sx.servname, "San Fran"); strcpy(sx.hostname, "165.227.60.3:27888"); KLSList.add(sx);
			KLSListSave();
		}
		nSettings::set_int("SLInit", 1);
	}
	KLSListDisplay();
	KLSListRefreshStatus();
}

void KLSListSave(){
	nSettings::set_int("SLC",KLSList.length);
	for (int x=0;x<KLSList.length;x++){
		char idt[32];
		KLSNST sx = KLSList[x];
		wsprintf(idt, "SLS%i", x+1);
		nSettings::set_str(idt,sx.servname);
		wsprintf(idt, "SLH%i", x+1);
		nSettings::set_str(idt,sx.hostname);
	}
}
//---------------------------------------


LRESULT CALLBACK AboutDialogProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam) {
	switch (uMsg) {
	case WM_INITDIALOG:
		SetDlgItemText(hDlg, IDC_ABOUT_VERSION,
			"n02 (c) Open Kaillera\nn02.p2p (c) Open Kaillera\n------------------------------------------------------\nStream ao vivo! " N02_VERSION);
		break;
	case WM_CLOSE:
		EndDialog(hDlg, 0);
		break;
	case WM_SETCURSOR:
		// Show a hand cursor over the GitHub link, like a browser hyperlink.
		if ((HWND)wParam == GetDlgItem(hDlg, IDC_ABOUT_GITHUB)) {
			SetCursor(LoadCursor(NULL, IDC_HAND));
			return TRUE;
		}
		break;
	case WM_COMMAND:
		switch (LOWORD(wParam)) {
		case BTN_LICENSE:
			ShellExecute(NULL, NULL, "http://p2p.kaillera.ru/license.html", NULL, NULL, SW_SHOWNORMAL);
			break;
		case BTN_OKAI:
			ShellExecute(NULL, NULL, "http://sourceforge.net/projects/okai/", NULL, NULL, SW_SHOWNORMAL);
			break;
		case BTN_USEAGE:
			ShellExecute(NULL, NULL, "http://p2p.kaillera.ru/", NULL, NULL, SW_SHOWNORMAL);
			break;
		case IDC_ABOUT_GITHUB:
			if (HIWORD(wParam) == STN_CLICKED)
				ShellExecute(NULL, NULL, "https://github.com/TIERES/kaillera-client", NULL, NULL, SW_SHOWNORMAL);
			break;
		};
		break;
	};
	return 0;
}
void ShowAboutDialog(HWND hDlg) {
	DialogBox(hx, (LPCTSTR)KAILLERA_ABOUT, hDlg, (DLGPROC)AboutDialogProc);
}



//////////////

LRESULT CALLBACK CustomIPDialogProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam) {
	switch (uMsg) {
		case WM_CLOSE:
			EndDialog(hDlg, 0);
			break;
		case WM_COMMAND:
			if (LOWORD(wParam)==BTN_CONNECT){
				char * host = KLSNST_temp.hostname;
				GetWindowText(GetDlgItem(hDlg, IDC_IP), host, 128);
				int port = 27888;
				while (*++host != ':' && *host != 0);
				if (*host == ':') {
					*host++ = 0x00;
					port = atoi(host);
					port = port==0?27888:port;
				}
				host = KLSNST_temp.hostname;
				if (strlen(host) > 2)
					ConnectToServer(host, port, kaillera_ssdlg,host);
				EndDialog(hDlg, 0);
			}
			break;
	};
	return 0;
}
void ShowCustomIPDialog(HWND hDlg) {
	DialogBox(hx, (LPCTSTR)KAILLERA_CUSTOMIP, hDlg, (DLGPROC)CustomIPDialogProc);
}

//////////////////////////////////////////
// "WE Camp" (server list) - log in to the player's WE Camp account (wg-camp)
// with e-mail + password. Only the API token returned by the site is kept
// (n02.ini, see common/n02_wecamp.h), never the password. While logged in,
// the nick IS the account's username: the server list's Nick field shows it
// and is locked until "Desconectar".

static void WeCampApplyNick(HWND ssdlg) {
	HWND nick = GetDlgItem(ssdlg, IDC_USRNAME);
	if (n02_wecamp_logged_in()) {
		SetWindowText(nick, n02_wecamp_username());
		EnableWindow(nick, FALSE);
	} else {
		EnableWindow(nick, TRUE);
	}
}

// "Chamada de voz no Discord" (logged-in face): enabled only when the
// account has a Discord linked on the site; checked = DISCORD_VOICE (see
// n02_wecamp_voice_enabled()). The link state is refreshed from the site
// when the dialog opens (WM_N02_WECAMP_DISCORD).
#define WM_N02_WECAMP_DISCORD (WM_APP + 0x51)

static void WeCampDiscordRefresh(HWND hDlg) {
	HWND chk = GetDlgItem(hDlg, CHK_WECAMP_DISCORD);
	bool linked = n02_wecamp_discord_linked();
	EnableWindow(chk, linked);
	CheckDlgButton(hDlg, CHK_WECAMP_DISCORD, n02_wecamp_voice_enabled() ? BST_CHECKED : BST_UNCHECKED);
	char text[512];
	if (!linked)
		_snprintf(text, sizeof(text) - 1, "Para usar, vincule seu Discord no site WE Camp (Minha conta > Vincular Discord) e abra esta janela de novo.");
	else if (n02_wecamp_voice_enabled())
		_snprintf(text, sizeof(text) - 1, "Discord vinculado: %s. No inicio de cada partida voce entra no canal de voz da sala no Discord da WE Camp "
			"(fique no canal \"Aguardando partida\" para entrar sozinho). Desmarque para ficar fora das chamadas.", n02_wecamp_discord_name());
	else
		_snprintf(text, sizeof(text) - 1, "Discord vinculado: %s. Desmarcado: voce fica fora das chamadas de voz, e a sala e avisada no chat.", n02_wecamp_discord_name());
	text[sizeof(text) - 1] = 0;
	SetWindowText(GetDlgItem(hDlg, IDC_WECAMP_DISCORD_INFO), text);
}

// Two faces: logged out (e-mail, password, Entrar, links) and logged in
// (the account's e-mail and username, the Discord voice call, Desconectar).
static void WeCampDialogRefresh(HWND hDlg) {
	char text[240];
	bool in = n02_wecamp_logged_in();
	if (in)
		wsprintf(text, "Conectado como: %s\nUsuario (nick no Kaillera): %s", n02_wecamp_email(), n02_wecamp_username());
	else
		wsprintf(text, "Nao conectado. Entre com o e-mail e a senha cadastrados no site WE Camp.");
	SetWindowText(GetDlgItem(hDlg, IDC_WECAMP_STATE), text);
	static const int loggedOut[] = { IDC_WECAMP_USER_LBL, IDC_WECAMP_USER, IDC_WECAMP_PASS_LBL, IDC_WECAMP_PASS,
		IDC_WECAMP_HINT, BTN_WECAMP_SIGNUP, BTN_WECAMP_FORGOT, BTN_WECAMP_LOGIN };
	for (int i = 0; i < (int)(sizeof(loggedOut) / sizeof(loggedOut[0])); i++)
		ShowWindow(GetDlgItem(hDlg, loggedOut[i]), in ? SW_HIDE : SW_SHOW);
	ShowWindow(GetDlgItem(hDlg, BTN_WECAMP_LOGOUT), in ? SW_SHOW : SW_HIDE);
	ShowWindow(GetDlgItem(hDlg, CHK_WECAMP_DISCORD), in ? SW_SHOW : SW_HIDE);
	ShowWindow(GetDlgItem(hDlg, IDC_WECAMP_DISCORD_INFO), in ? SW_SHOW : SW_HIDE);
	if (in)
		WeCampDiscordRefresh(hDlg);
	SendMessage(hDlg, DM_SETDEFID, in ? IDCANCEL : BTN_WECAMP_LOGIN, 0);
}

// "Criar conta" / "Esqueci a senha" are static texts drawn as web links:
// blue, underlined, hand cursor.
static HFONT g_wecamp_link_font = NULL;

static bool WeCampIsLink(HWND hDlg, HWND ctl) {
	return ctl == GetDlgItem(hDlg, BTN_WECAMP_SIGNUP) || ctl == GetDlgItem(hDlg, BTN_WECAMP_FORGOT);
}

LRESULT CALLBACK WeCampDialogProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam) {
	switch (uMsg) {
	case WM_SETCURSOR:
		if (WeCampIsLink(hDlg, (HWND)wParam)) {
			SetCursor(LoadCursor(NULL, IDC_HAND));
			SetWindowLongPtr(hDlg, DWLP_MSGRESULT, TRUE);
			return TRUE;
		}
		break;
	case WM_CTLCOLORSTATIC:
		if (WeCampIsLink(hDlg, (HWND)lParam)) {
			HDC dc = (HDC)wParam;
			SetTextColor(dc, RGB(0, 102, 204));
			SetBkMode(dc, TRANSPARENT);
			return (INT_PTR)GetSysColorBrush(COLOR_BTNFACE);
		}
		break;
	case WM_DESTROY:
		if (g_wecamp_link_font) {
			DeleteObject(g_wecamp_link_font);
			g_wecamp_link_font = NULL;
		}
		break;
	case WM_INITDIALOG:
		{
			HFONT base = (HFONT)SendMessage(hDlg, WM_GETFONT, 0, 0);
			LOGFONT lf;
			if (base && GetObject(base, sizeof(lf), &lf)) {
				lf.lfUnderline = TRUE;
				g_wecamp_link_font = CreateFontIndirect(&lf);
				SendMessage(GetDlgItem(hDlg, BTN_WECAMP_SIGNUP), WM_SETFONT, (WPARAM)g_wecamp_link_font, FALSE);
				SendMessage(GetDlgItem(hDlg, BTN_WECAMP_FORGOT), WM_SETFONT, (WPARAM)g_wecamp_link_font, FALSE);
			}
		}
		{
			// Last e-mail used on this PC, for convenience.
			char email[130];
			nSettings::get_str_in((char*)"SC", (char*)"WECAMP_LAST_EMAIL", email, (char*)"");
			email[sizeof(email) - 1] = 0;
			SetWindowText(GetDlgItem(hDlg, IDC_WECAMP_USER), email);
			SendMessage(GetDlgItem(hDlg, IDC_WECAMP_USER), EM_LIMITTEXT, 120, 0);
			SendMessage(GetDlgItem(hDlg, IDC_WECAMP_PASS), EM_LIMITTEXT, 128, 0);
			WeCampDialogRefresh(hDlg);
			n02_wecamp_refresh_discord_async(hDlg, WM_N02_WECAMP_DISCORD);
			if (n02_wecamp_logged_in())
				SetFocus(GetDlgItem(hDlg, BTN_WECAMP_LOGOUT));
			else
				SetFocus(GetDlgItem(hDlg, email[0] ? IDC_WECAMP_PASS : IDC_WECAMP_USER));
		}
		return FALSE;
	case WM_N02_WECAMP_DISCORD:
		if (n02_wecamp_logged_in()) {
			WeCampDiscordRefresh(hDlg);
		} else if (wParam) {
			// The site refused the saved login: back to the logged-out face.
			WeCampDialogRefresh(hDlg);
			WeCampApplyNick(kaillera_ssdlg);
			SetWindowText(GetDlgItem(hDlg, IDC_WECAMP_STATE),
				"Conexao recusada pelo site (desconectada em outro RetroArch ou PC?). Entre de novo.");
		}
		return TRUE;
	case WM_CLOSE:
		EndDialog(hDlg, 0);
		break;
	case WM_COMMAND:
		switch (LOWORD(wParam)) {
		case IDCANCEL:
			EndDialog(hDlg, 0);
			break;
		case CHK_WECAMP_DISCORD:
			if (HIWORD(wParam) == BN_CLICKED) {
				n02_wecamp_set_voice_enabled(IsDlgButtonChecked(hDlg, CHK_WECAMP_DISCORD) == BST_CHECKED);
				WeCampDiscordRefresh(hDlg);
			}
			break;
		case BTN_WECAMP_SIGNUP:
			if (HIWORD(wParam) == STN_CLICKED)
				ShellExecute(NULL, NULL, N02_WECAMP_SIGNUP_URL, NULL, NULL, SW_SHOWNORMAL);
			break;
		case BTN_WECAMP_FORGOT:
			if (HIWORD(wParam) == STN_CLICKED)
				ShellExecute(NULL, NULL, N02_WECAMP_FORGOT_URL, NULL, NULL, SW_SHOWNORMAL);
			break;
		case BTN_WECAMP_LOGOUT:
			n02_wecamp_logout();
			WeCampApplyNick(kaillera_ssdlg); // the Nick field is editable again
			WeCampDialogRefresh(hDlg);
			SetFocus(GetDlgItem(hDlg, IDC_WECAMP_PASS));
			break;
		case BTN_WECAMP_LOGIN:
			{
				char email[130], pass[130], err[300];
				GetWindowText(GetDlgItem(hDlg, IDC_WECAMP_USER), email, sizeof(email));
				GetWindowText(GetDlgItem(hDlg, IDC_WECAMP_PASS), pass, sizeof(pass));
				if (email[0] == 0 || pass[0] == 0) {
					MessageBox(hDlg, "Informe o e-mail e a senha.", "Conta WE Camp", MB_OK | MB_ICONWARNING);
					break;
				}
				HCURSOR old = SetCursor(LoadCursor(NULL, IDC_WAIT));
				bool ok = n02_wecamp_login(email, pass, err, sizeof(err));
				SetCursor(old);
				SecureZeroMemory(pass, sizeof(pass));
				SetWindowText(GetDlgItem(hDlg, IDC_WECAMP_PASS), "");
				if (!ok) {
					MessageBox(hDlg, err, "Conta WE Camp", MB_OK | MB_ICONWARNING);
					WeCampDialogRefresh(hDlg);
					break;
				}
				nSettings::set_str_in((char*)"SC", (char*)"WECAMP_LAST_EMAIL", (char*)n02_wecamp_email());
				WeCampApplyNick(kaillera_ssdlg); // nick = account username, locked
				EndDialog(hDlg, 1);
			}
			break;
		}
		break;
	}
	return 0;
}

static void ShowWeCampDialog(HWND hDlg) {
	DialogBox(hx, (LPCTSTR)WECAMP_LOGIN, hDlg, (DLGPROC)WeCampDialogProc);
	WeCampApplyNick(hDlg);
}

//////////////////////////////////////////
LRESULT CALLBACK MasterSLDialogProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam);
LRESULT CALLBACK MasterWGLDialogProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam);
void ShowMasterSLDialog(HWND hDlg) {
	DialogBox(hx, (LPCTSTR)KAILLERA_MLIST, hDlg, (DLGPROC)MasterSLDialogProc);
}
void ShowMasterWGLDialog(HWND hDlg) {
	DialogBox(hx, (LPCTSTR)KAILLERA_MLIST, hDlg, (DLGPROC)MasterWGLDialogProc);
}

//////////////////////////////////////////

LRESULT CALLBACK KailleraServerSelectDialogProc(HWND hDlg, UINT uMsg, WPARAM wParam, LPARAM lParam) {
	switch (uMsg) {
	case WM_INITDIALOG:
		{
			// Add WS_EX_APPWINDOW and remove WS_EX_TOOLWINDOW to show in Windows taskbar
			LONG_PTR exStyle = GetWindowLongPtr(hDlg, GWL_EXSTYLE);
			exStyle |= WS_EX_APPWINDOW;
			exStyle &= ~WS_EX_TOOLWINDOW;
			SetWindowLongPtr(hDlg, GWL_EXSTYLE, exStyle);

			kaillera_ssdlg = hDlg;

			SetWindowText(hDlg, N02_WINDOW_TITLE);
			
			nSettings::Initialize("SC");
			n02_wecamp_load();
			// A Discord linked on the site since the last run switches the
			// voice call on (once) before the first game - and a saved login
			// the site refuses shows up now, not in the room.
			n02_wecamp_refresh_discord_async(hDlg, WM_N02_WECAMP_DISCORD);

			/*
			
			  SetDlgItemInt(hDlg, IDC_PORT, nSettings::get_int("IDC_PORT", 27886), false);
			  
				nSettings::get_str("IDC_IP", IP,"127.0.0.1:27886");
				SetDlgItemText(hDlg, IDC_IP, IP);
				
				  HWND hxx = GetDlgItem(hDlg, IDC_GAME);
				  if (gamelist != 0) {
				  nSettings::get_str("IDC_GAME", GAME, "");
				  char * xx = gamelist;
				  int p;
				  while ((p=strlen(xx))!= 0){
				  SendMessage(hxx, CB_ADDSTRING, 0, (WPARAM)xx);
				  if (strcmp(GAME, xx)==0) {
				  SetWindowText(hxx, GAME);
				  }
				  xx += p+ 1;
				  }
				  }
			*/
			
				{
					DWORD xxx = 32;
					char USERNAME[32];
					GetUserName(USERNAME, &xxx);
					char un[128];
					nSettings::get_str("USRN", un, USERNAME);
					strncpy(USERNAME, un, 31);
					USERNAME[31] = 0;
					SetWindowText(GetDlgItem(hDlg, IDC_USRNAME), USERNAME);
					// Logged in to WE Camp: the nick is the account's username.
					WeCampApplyNick(hDlg);
				}
			
				{
					// Ping spoof dropdown (0 = auto, 1-9 = target frame delay)
					HWND hFdlyCombo = GetDlgItem(hDlg, IDC_QUITMSG);
					SendMessage(hFdlyCombo, CB_ADDSTRING, 0, (LPARAM)"Auto");
					SendMessage(hFdlyCombo, CB_ADDSTRING, 0, (LPARAM)"1 frame (8ms)");
					SendMessage(hFdlyCombo, CB_ADDSTRING, 0, (LPARAM)"2 frames (24ms)");
					SendMessage(hFdlyCombo, CB_ADDSTRING, 0, (LPARAM)"3 frames (40ms)");
					SendMessage(hFdlyCombo, CB_ADDSTRING, 0, (LPARAM)"4 frames (56ms)");
					SendMessage(hFdlyCombo, CB_ADDSTRING, 0, (LPARAM)"5 frames (72ms)");
					SendMessage(hFdlyCombo, CB_ADDSTRING, 0, (LPARAM)"6 frames (88ms)");
					SendMessage(hFdlyCombo, CB_ADDSTRING, 0, (LPARAM)"7 frames (104ms)");
					SendMessage(hFdlyCombo, CB_ADDSTRING, 0, (LPARAM)"8 frames (120ms)");
					SendMessage(hFdlyCombo, CB_ADDSTRING, 0, (LPARAM)"9 frames (136ms)");
					int saved_fdly = nSettings::get_int("FDLY", 0);
					if (saved_fdly < 0 || saved_fdly > 9) {
						saved_fdly = 0;
					}
					SendMessage(hFdlyCombo, CB_SETCURSEL, saved_fdly, 0);
				}

			
			KLSListLv.handle = GetDlgItem(hDlg, LV_ULIST);
			KLSListLv.AddColumn("Name", 160);
			KLSListLv.AddColumn("IP", 150);
			KLSListLv.AddColumn("Ping", 60);
			KLSListLv.FullRowSelect();
			
				
				KLSListLoad();

				
				UpdateModeRadioButtons(hDlg);
				
			}
			break;
	case WM_N02_WECAMP_DISCORD:
		// wParam 1: the site refused the saved WE Camp login - it's gone now.
		if (wParam && !n02_wecamp_logged_in()) {
			WeCampApplyNick(hDlg); // the Nick field is editable again
			MessageBox(hDlg, N02_WECAMP_REFUSED_NOTICE, "Conta WE Camp", MB_OK | MB_ICONWARNING);
		}
		break;
	case WM_CLOSE:
		{
			char tbuf[128];
			// Save ping spoof setting (combobox index)
			int fdly_index = (int)SendMessage(GetDlgItem(hDlg, IDC_QUITMSG), CB_GETCURSEL, 0, 0);
			if (fdly_index == CB_ERR) fdly_index = 0;
			nSettings::set_int("FDLY", fdly_index);

			GetWindowText(GetDlgItem(hDlg, IDC_USRNAME), tbuf, 128);
			nSettings::set_str("USRN", tbuf);

		}

		KLSListSave();

		{
			EndDialog(hDlg, 0);
			nSettings::Terminate();
			// EndDialog() only *marks* the dialog for termination - the
			// modal DialogBox() loop is what actually calls DestroyWindow(),
			// once it notices that mark on its next message-loop iteration
			// (see MSDN: "EndDialog does not destroy the dialog box"). In
			// this "Watch" mode-switch path that notice never arrives - the
			// enclosing DialogBox(KAILLERA_SSDLG) call in kaillera_GUI()
			// never returns even though this handler runs to completion -
			// so force it here instead of relying on that loop to notice.
			if (IsWindow(hDlg))
				DestroyWindow(hDlg);
		}

		break;
	case WM_COMMAND:
		switch (LOWORD(wParam)) {
			case BTN_ADD:
				KLSListAdd();
				break;
			case BTN_EDIT:
				KLSListEdit();
				break;
			case BTN_DELETE:
				KLSListDelete();
				break;
			case BTN_PING:
				KLSListPING();
				break;
			case BTN_TRACE:
				KLSListTRACE();
				break;
			case BTN_CONNECT:
				KLSListConnect();
				break;
			case BTN_ABOUT:
				ShowAboutDialog(hDlg);
				break;
			case BTN_WECAMP:
				ShowWeCampDialog(hDlg);
				break;
			case BTN_CUSTOM:
				ShowCustomIPDialog(hDlg);
				break;
			case BTN_MLIST:
				ShowMasterSLDialog(hDlg);
				break;
			case BTN_WGAMES:
				ShowMasterWGLDialog(hDlg);
				break;
			case RB_MODE_P2P:
				if (activate_mode(0))
					SendMessage(hDlg, WM_CLOSE, 0, 0);
				break;
			case RB_MODE_CLIENT:
				if (activate_mode(1))
					SendMessage(hDlg, WM_CLOSE, 0, 0);
				break;
			case RB_MODE_PLAYBACK:
				if (activate_mode(2))
					SendMessage(hDlg, WM_CLOSE, 0, 0);
				break;
		};
		break;
		case WM_NOTIFY:

			if(((LPNMHDR)lParam)->code==NM_DBLCLK && ((LPNMHDR)lParam)->hwndFrom==KLSListLv.handle){
				KLSListConnect();
			}
			if(((LPNMHDR)lParam)->code==NM_RCLICK && ((LPNMHDR)lParam)->hwndFrom==KLSListLv.handle){
				KLSListPING();
			}

			
		/*
		NMHDR * nParam = (NMHDR*)lParam;
		if (nParam->hwndFrom == p2p_ui_modeseltab && nParam->code == TCN_SELCHANGE){
		nTab tabb;
		tabb.handle = p2p_ui_modeseltab;
		P2PSelectionDialogProcSetMode(hDlg, tabb.SelectedTab()!=0);	
		}
		if (nParam->hwndFrom == p2p_ui_storedusers.handle){
		if (nParam->code == NM_CLICK) {
		KLSListListSelect(hDlg);
		}
		}
			*/
			break;
		};
		return 0;
}











void kaillera_GUI(){
	INITCOMMONCONTROLSEX icx;
	icx.dwSize = sizeof(icx);
	icx.dwICC = ICC_LISTVIEW_CLASSES | ICC_TAB_CLASSES | ICC_WIN95_CLASSES; // WIN95_CLASSES needed for TOOLTIPS_CLASS
	InitCommonControlsEx(&icx);

	HMODULE p2p_riched_hm = LoadLibrary("riched32.dll");

	DialogBox(hx, (LPCTSTR)KAILLERA_SSDLG, 0, (DLGPROC)KailleraServerSelectDialogProc);

	FreeLibrary(p2p_riched_hm);
}
