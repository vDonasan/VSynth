#include "filedlg.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>
#else
#include <pthread.h>
#endif

static atomic_int g_state; /* 0 parado, 1 aberta, 2 escolheu, 3 cancelou */
static char g_path[2048];
static char g_title[256];

#ifdef _WIN32
static DWORD WINAPI dlg_main(LPVOID arg)
{
    (void)arg;
    wchar_t file[1024] = L"", title[256];
    MultiByteToWideChar(CP_UTF8, 0, g_title, -1, title, 256);
    OPENFILENAMEW of;
    memset(&of, 0, sizeof of);
    of.lStructSize = sizeof of;
    of.lpstrFilter = L"WAV (*.wav)\0*.wav;*.WAV\0\0";
    of.lpstrFile = file;
    of.nMaxFile = 1024;
    of.lpstrTitle = title;
    of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&of)) {
        WideCharToMultiByte(CP_UTF8, 0, file, -1, g_path, sizeof g_path, NULL, NULL);
        atomic_store(&g_state, 2);
    } else atomic_store(&g_state, 3);
    return 0;
}
#else
/* roda um comando e pega a 1ª linha da saída; devolve 1 se teve linha */
static int run_line(const char *cmd)
{
    FILE *p = popen(cmd, "r");
    if (!p) return -1;
    char buf[2048] = "";
    char *ok = fgets(buf, sizeof buf, p);
    int st = pclose(p);
    if (!ok) return st == 0 ? 0 : -1;
    buf[strcspn(buf, "\r\n")] = 0;
    if (!buf[0]) return 0;
    snprintf(g_path, sizeof g_path, "%s", buf);
    return 1;
}

static void *dlg_main(void *arg)
{
    (void)arg;
    char cmd[1024];
    int r = -1;
    /* o título vai entre aspas simples: tira as que houver */
    for (char *c = g_title; *c; c++)
        if (*c == '\'' || *c == '"' || *c == '\\') *c = ' ';
#ifdef __APPLE__
    snprintf(cmd, sizeof cmd,
             "osascript -e 'POSIX path of (choose file with prompt \"%s\" of type {\"wav\", \"com.microsoft.waveform-audio\"})' 2>/dev/null",
             g_title);
    r = run_line(cmd);
#else
    if (system("command -v zenity >/dev/null 2>&1") == 0) {
        snprintf(cmd, sizeof cmd, "zenity --file-selection --title='%s' --file-filter='WAV | *.wav *.WAV' 2>/dev/null", g_title);
        r = run_line(cmd);
    } else if (system("command -v kdialog >/dev/null 2>&1") == 0) {
        snprintf(cmd, sizeof cmd, "kdialog --title '%s' --getopenfilename . 'WAV (*.wav *.WAV)' 2>/dev/null", g_title);
        r = run_line(cmd);
    } else if (system("command -v qarma >/dev/null 2>&1") == 0) {
        snprintf(cmd, sizeof cmd, "qarma --file-selection --title='%s' 2>/dev/null", g_title);
        r = run_line(cmd);
    }
#endif
    atomic_store(&g_state, r == 1 ? 2 : 3);
    return NULL;
}
#endif

bool filedlg_open_wav(const char *title)
{
    int z = 0;
    if (!atomic_compare_exchange_strong(&g_state, &z, 1)) return false;
    snprintf(g_title, sizeof g_title, "%s", title ? title : "");
#ifdef _WIN32
    HANDLE h = CreateThread(NULL, 0, dlg_main, NULL, 0, NULL);
    if (!h) { atomic_store(&g_state, 3); return true; }
    CloseHandle(h);
#else
    pthread_t t;
    if (pthread_create(&t, NULL, dlg_main, NULL) == 0) pthread_detach(t);
    else atomic_store(&g_state, 3);
#endif
    return true;
}

int filedlg_poll(char *out, size_t cap)
{
    int s = atomic_load(&g_state);
    if (s == 2) {
        snprintf(out, cap, "%s", g_path);
        atomic_store(&g_state, 0);
        return 1;
    }
    if (s == 3) {
        atomic_store(&g_state, 0);
        return -1;
    }
    return 0;
}

bool filedlg_busy(void) { return atomic_load(&g_state) == 1; }
