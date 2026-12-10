// "Emulador" falso para o teste da folga do broadcaster: carrega o
// kailleraclient.dll de teste (WECAMP_BROADCASTER + N02_STREAM_LOCAL_TEST,
// que le o Watch Live do fake_live.py em 127.0.0.1), entra no Watch Live sem
// janela como o RetroArch do broadcaster e pede um quadro por vez a 60 fps,
// como o limitador de quadros do RetroArch (atrasou: segue dali, sem correr
// atras). Grava em <saida.csv> cada chamada que demorou mais de 20 ms: o
// quadro atrasou (a 60 fps sao 16,7 ms), e no YouTube isso e um quadro repetido
// e um corte no audio (o underrun do record_wecamp).
//
//   fake_emu.exe <kailleraclient.dll> <saida.csv> <folga em s>
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct {
	char* appName;
	char* gameList;
	int(__stdcall* gameCallback)(char* game, int player, int numplayers);
	void(__stdcall* chatReceivedCallback)(char* nick, char* text);
	void(__stdcall* clientDroppedCallback)(char* nick, int playernb);
	void(__stdcall* moreInfosCallback)(char* gamename);
	int(__stdcall* findOrBrowseGameCallback)(char* wantedGame);
} kailleraInfos;

typedef int(__stdcall* InitFn)();
typedef int(__stdcall* SetInfosFn)(kailleraInfos*);
typedef void(__stdcall* SelectFn)(void*);
typedef int(__stdcall* MpvFn)(void*, int);

static MpvFn g_mpv;
static FILE* g_out;

static double Now() {
	FILETIME ft;
	GetSystemTimePreciseAsFileTime(&ft);
	ULARGE_INTEGER u;
	u.LowPart = ft.dwLowDateTime;
	u.HighPart = ft.dwHighDateTime;
	return (double)(u.QuadPart - 116444736000000000ULL) / 1e7; // epoca Unix
}

static void PreciseSleep(double s) {
	if (s > 0.002)
		Sleep((DWORD)((s - 0.001) * 1000.0));
}

static int __stdcall GameCallback(char* game, int player, int numplayers) {
	char values[256];
	int frames = 0, stalls = 0;
	double stallTotal = 0;
	double next = Now();
	printf("jogo \"%s\", jogador %d de %d\n", game, player, numplayers);
	fflush(stdout);
	for (;;) {
		double t0 = Now();
		int r = g_mpv(values, 2);
		double t1 = Now();
		if (r < 0)
			break;
		frames++;
		if (t1 - t0 > 0.020) {
			stalls++;
			stallTotal += t1 - t0;
			fprintf(g_out, "%.3f,%d,%.3f\n", t0, frames, t1 - t0);
			fflush(g_out);
		}
		next += 1.0 / 60;
		if (next < t1)
			next = t1;
		else
			PreciseSleep(next - t1);
	}
	printf("fim: %d quadros, %d travadas (>20 ms), %.1f s parado\n", frames, stalls, stallTotal);
	fflush(stdout);
	fclose(g_out);
	ExitProcess(0);
	return 0;
}

static void __stdcall Chat(char*, char*) {}
static void __stdcall Dropped(char*, int) {}
static void __stdcall MoreInfos(char*) {}

int main(int argc, char** argv) {
	if (argc < 4) {
		printf("uso: fake_emu.exe <kailleraclient.dll> <saida.csv> <folga em s>\n");
		return 2;
	}
	timeBeginPeriod(1);
	SetEnvironmentVariableA("WECAMP_BROADCASTER", "1");
	SetEnvironmentVariableA("WECAMP_WATCH_SESSION_ID", "teste-folga");
	SetEnvironmentVariableA("WECAMP_WATCH_ROOM", "teste");
	SetEnvironmentVariableA("WECAMP_WATCH_BUFFER_S", argv[3]);
	CreateDirectoryA("logs", NULL);

	g_out = fopen(argv[2], "w");
	if (g_out == NULL)
		return 1;
	fprintf(g_out, "epoca,quadro,travada_s\n");

	HMODULE dll = LoadLibraryA(argv[1]);
	if (dll == NULL) {
		printf("nao carregou %s (erro %lu)\n", argv[1], GetLastError());
		return 1;
	}
	InitFn init = (InitFn)GetProcAddress(dll, "kailleraInit");
	SetInfosFn setInfos = (SetInfosFn)GetProcAddress(dll, "kailleraSetInfos");
	SelectFn select = (SelectFn)GetProcAddress(dll, "kailleraSelectServerDialog");
	g_mpv = (MpvFn)GetProcAddress(dll, "kailleraModifyPlayValues");
	if (!init || !setInfos || !select || !g_mpv) {
		printf("faltam exports no DLL\n");
		return 1;
	}

	static char gameList[] = "Jogo de teste da folga\0";
	kailleraInfos infos;
	memset(&infos, 0, sizeof(infos));
	infos.appName = (char*)"RetroArch teste";
	infos.gameList = gameList;
	infos.gameCallback = GameCallback;
	infos.chatReceivedCallback = Chat;
	infos.clientDroppedCallback = Dropped;
	infos.moreInfosCallback = MoreInfos;
	init();
	setInfos(&infos);
	select(NULL); // so volta se o jogo nao abrir
	printf("kailleraSelectServerDialog voltou sem o jogo\n");
	return 1;
}
