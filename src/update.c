#if !defined(_WIN32) && !defined(__APPLE__)
#define _XOPEN_SOURCE 700 /* nftw, posix_spawn */
#define _DEFAULT_SOURCE
#endif
#include "update.h"

#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#else
#include <errno.h>
#include <ftw.h>
#include <pthread.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

#define REPO     "vDonasan/VSynth"
#define API_URL  "https://api.github.com/repos/" REPO "/releases/latest"
#define PATH_MAX_U 2048

#if defined(_WIN32)
#define ASSET "VirtualSynth-Windows.zip"
#define PKG   "VirtualSynth-Windows"
#elif defined(__APPLE__)
#define ASSET "VirtualSynth-macOS.zip"
#define PKG   "VirtualSynth-macOS"
#elif defined(__linux__) && defined(__x86_64__)
#define ASSET "VirtualSynth-Linux.tar.gz"
#define PKG   "VirtualSynth-Linux"
#else
#define ASSET NULL
#define PKG   NULL
#endif

/* snprintf para caminhos: corta se não couber (os buffers são grandes) */
static void pathf(char *out, size_t len, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(out, len, fmt, ap);
    va_end(ap);
}

/* ------------------------------------------------------------------ */
/* Estado (a tela lê; a thread escreve os textos antes de mudar o estado) */
/* ------------------------------------------------------------------ */
static atomic_int g_state = UPD_OFF;
static atomic_int g_busy;
static char g_current[32], g_latest[32], g_error[400], g_page[300];
static char g_url[600], g_digest[80];
static long long g_size;
static char g_target[PATH_MAX_U];   /* o programa que roda: .exe, .app ou binário */
static char g_work[PATH_MAX_U];     /* pasta temporária da atualização */
static char g_download[PATH_MAX_U]; /* o pacote baixado (para o progresso) */
static atomic_int g_plugins_done, g_plugins_skipped;

UpdState    update_state(void) { return (UpdState)atomic_load(&g_state); }
const char *update_current(void) { return g_current; }
const char *update_latest(void) { return g_latest; }
const char *update_error(void) { return g_error; }
const char *update_page(void) { return g_page[0] ? g_page : "https://github.com/" REPO "/releases/latest"; }
int         update_plugins_done(void) { return atomic_load(&g_plugins_done); }
int         update_plugins_skipped(void) { return atomic_load(&g_plugins_skipped); }

static void fail(const char *msg)
{
    pathf(g_error, sizeof g_error, "%s", msg);
    atomic_store(&g_state, UPD_ERROR);
}

/* ------------------------------------------------------------------ */
/* Arquivos (caminhos em UTF-8; no Windows viram UTF-16 na hora)       */
/* ------------------------------------------------------------------ */
#ifdef _WIN32
static wchar_t *wide(const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = malloc((size_t)n * sizeof(wchar_t));
    if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}
static void narrow(const wchar_t *w, char *out, int len)
{
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out, len, NULL, NULL);
}
static int path_kind(const char *p) /* 0 não existe, 1 arquivo, 2 pasta */
{
    wchar_t *w = wide(p);
    DWORD a = w ? GetFileAttributesW(w) : INVALID_FILE_ATTRIBUTES;
    free(w);
    if (a == INVALID_FILE_ATTRIBUTES) return 0;
    return (a & FILE_ATTRIBUTE_DIRECTORY) ? 2 : 1;
}
static int make_dir(const char *p)
{
    wchar_t *w = wide(p);
    int ok = w && (CreateDirectoryW(w, NULL) || GetLastError() == ERROR_ALREADY_EXISTS);
    free(w);
    return ok ? 0 : -1;
}
static int move_path(const char *from, const char *to)
{
    wchar_t *a = wide(from), *b = wide(to);
    int ok = a && b && MoveFileExW(a, b, MOVEFILE_WRITE_THROUGH);
    free(a); free(b);
    return ok ? 0 : -1;
}
static int remove_tree(const char *p)
{
    int k = path_kind(p);
    if (!k) return 0;
    wchar_t *w = wide(p);
    if (!w) return -1;
    int ok = 1;
    if (k == 1) {
        SetFileAttributesW(w, FILE_ATTRIBUTE_NORMAL);
        ok = DeleteFileW(w);
    } else {
        size_t n = wcslen(w);
        wchar_t *pat = malloc((n + 3) * sizeof(wchar_t));
        if (pat) {
            wcscpy(pat, w);
            wcscat(pat, L"\\*");
            WIN32_FIND_DATAW fd;
            HANDLE h = FindFirstFileW(pat, &fd);
            if (h != INVALID_HANDLE_VALUE) {
                do {
                    if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
                    char name[1024], child[PATH_MAX_U];
                    narrow(fd.cFileName, name, sizeof name);
                    pathf(child, sizeof child, "%s\\%s", p, name);
                    if (remove_tree(child) < 0) ok = 0;
                } while (FindNextFileW(h, &fd));
                FindClose(h);
            }
            free(pat);
        }
        if (!RemoveDirectoryW(w)) ok = 0;
    }
    free(w);
    return ok ? 0 : -1;
}
static int copy_tree(const char *from, const char *to)
{
    int k = path_kind(from);
    if (k == 1) {
        wchar_t *a = wide(from), *b = wide(to);
        int ok = a && b && CopyFileW(a, b, FALSE);
        free(a); free(b);
        return ok ? 0 : -1;
    }
    if (k != 2 || make_dir(to) < 0) return -1;
    wchar_t *w = wide(from);
    if (!w) return -1;
    size_t n = wcslen(w);
    wchar_t *pat = malloc((n + 3) * sizeof(wchar_t));
    int ok = pat != NULL;
    if (pat) {
        wcscpy(pat, w);
        wcscat(pat, L"\\*");
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(pat, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
                char name[1024], a[PATH_MAX_U], b[PATH_MAX_U];
                narrow(fd.cFileName, name, sizeof name);
                pathf(a, sizeof a, "%s\\%s", from, name);
                pathf(b, sizeof b, "%s\\%s", to, name);
                if (copy_tree(a, b) < 0) ok = 0;
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        free(pat);
    }
    free(w);
    return ok ? 0 : -1;
}
static long long file_size(const char *p)
{
    wchar_t *w = wide(p);
    WIN32_FILE_ATTRIBUTE_DATA d;
    int ok = w && GetFileAttributesExW(w, GetFileExInfoStandard, &d);
    free(w);
    return ok ? ((long long)d.nFileSizeHigh << 32) | d.nFileSizeLow : -1;
}
static FILE *open_file(const char *p, const char *mode)
{
    wchar_t *w = wide(p), m[8];
    MultiByteToWideChar(CP_UTF8, 0, mode, -1, m, 8);
    FILE *f = w ? _wfopen(w, m) : NULL;
    free(w);
    return f;
}
#define SEP "\\"
#else
static int path_kind(const char *p)
{
    struct stat st;
    if (lstat(p, &st) != 0) return 0;
    return S_ISDIR(st.st_mode) ? 2 : 1;
}
static int make_dir(const char *p) { return (mkdir(p, 0755) == 0 || errno == EEXIST) ? 0 : -1; }
static int move_path(const char *from, const char *to) { return rename(from, to); }
static int rm_one(const char *p, const struct stat *st, int flag, struct FTW *ftw)
{
    (void)st; (void)flag; (void)ftw;
    return remove(p);
}
static int remove_tree(const char *p)
{
    if (!path_kind(p)) return 0;
    return nftw(p, rm_one, 16, FTW_DEPTH | FTW_PHYS);
}
static int run(const char *const argv[]);
static int copy_tree(const char *from, const char *to)
{
#ifdef __APPLE__
    /* ditto guarda a assinatura e os atributos dos pacotes */
    const char *argv[] = {"/usr/bin/ditto", from, to, NULL};
#else
    const char *argv[] = {"cp", "-R", "-p", from, to, NULL};
#endif
    return run(argv) == 0 ? 0 : -1;
}
static long long file_size(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0 ? (long long)st.st_size : -1;
}
static FILE *open_file(const char *p, const char *mode) { return fopen(p, mode); }
#define SEP "/"
#endif

/* ------------------------------------------------------------------ */
/* Programas do sistema                                                */
/* ------------------------------------------------------------------ */
#ifdef _WIN32
/* devolve o código de saída, ou -1 se não deu para rodar */
static int run(const char *const argv[])
{
    /* linha de comando com aspas (os caminhos podem ter espaços) */
    char cmd[8192];
    size_t len = 0;
    for (int i = 0; argv[i]; i++) {
        int n = snprintf(cmd + len, sizeof cmd - len, "%s\"%s\"", i ? " " : "", argv[i]);
        if (n < 0 || (size_t)n >= sizeof cmd - len) return -1;
        len += (size_t)n;
    }
    wchar_t *w = wide(cmd);
    if (!w) return -1;
    STARTUPINFOW si;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    PROCESS_INFORMATION pi;
    BOOL ok = CreateProcessW(NULL, w, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    free(w);
    if (!ok) return -1;
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return (int)code;
}
static void sys_tool(const char *name, char *out, size_t len)
{
    /* as ferramentas que vêm com o Windows 10/11, pelo caminho completo */
    wchar_t sys[MAX_PATH];
    char s[MAX_PATH * 3];
    GetSystemDirectoryW(sys, MAX_PATH);
    narrow(sys, s, sizeof s);
    pathf(out, len, "%s\\%s", s, name);
}
#else
static int run(const char *const argv[])
{
    pid_t pid;
    if (posix_spawnp(&pid, argv[0], NULL, NULL, (char *const *)argv, environ) != 0) return -1;
    int st;
    while (waitpid(pid, &st, 0) < 0) if (errno != EINTR) return -1;
    if (!WIFEXITED(st)) return -1;
    return WEXITSTATUS(st) == 127 ? -1 : WEXITSTATUS(st); /* 127: não achou o programa */
}
#endif

static int download(const char *url, const char *out, int api)
{
#ifdef _WIN32
    char curl[MAX_PATH * 3];
    sys_tool("curl.exe", curl, sizeof curl);
    const char *a[] = {curl, "-fsSL", "--retry", "2", "--connect-timeout", "15",
                       "-H", api ? "Accept: application/vnd.github+json" : "Accept: */*",
                       "-H", "User-Agent: VirtualSynth-updater", "-o", out, url, NULL};
    return run(a);
#else
    const char *a[] = {"curl", "-fsSL", "--retry", "2", "--connect-timeout", "15",
                       "-H", api ? "Accept: application/vnd.github+json" : "Accept: */*",
                       "-H", "User-Agent: VirtualSynth-updater", "-o", out, url, NULL};
    int r = run(a);
    if (r != -1) return r;
    const char *b[] = {"wget", "-q", "--header=User-Agent: VirtualSynth-updater", "-O", out, url, NULL};
    return run(b);
#endif
}

static int extract(const char *archive, const char *dir)
{
#if defined(_WIN32)
    char tar[MAX_PATH * 3];
    sys_tool("tar.exe", tar, sizeof tar);
    const char *a[] = {tar, "-xf", archive, "-C", dir, NULL};
#elif defined(__APPLE__)
    const char *a[] = {"/usr/bin/ditto", "-x", "-k", archive, dir, NULL};
#else
    const char *a[] = {"tar", "-xzf", archive, "-C", dir, NULL};
#endif
    return run(a);
}

/* ------------------------------------------------------------------ */
/* SHA-256 (para conferir o pacote com o que o GitHub informa)         */
/* ------------------------------------------------------------------ */
typedef struct { uint32_t h[8]; uint64_t len; uint8_t buf[64]; size_t n; } Sha;
static const uint32_t K256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
static void sha_block(Sha *s, const uint8_t *p)
{
    uint32_t w[64], a[8];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    memcpy(a, s->h, sizeof a);
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = ROR(a[4], 6) ^ ROR(a[4], 11) ^ ROR(a[4], 25), ch = (a[4] & a[5]) ^ (~a[4] & a[6]);
        uint32_t t1 = a[7] + S1 + ch + K256[i] + w[i];
        uint32_t S0 = ROR(a[0], 2) ^ ROR(a[0], 13) ^ ROR(a[0], 22), mj = (a[0] & a[1]) ^ (a[0] & a[2]) ^ (a[1] & a[2]);
        uint32_t t2 = S0 + mj;
        a[7] = a[6]; a[6] = a[5]; a[5] = a[4]; a[4] = a[3] + t1;
        a[3] = a[2]; a[2] = a[1]; a[1] = a[0]; a[0] = t1 + t2;
    }
    for (int i = 0; i < 8; i++) s->h[i] += a[i];
}
static int sha256_file(const char *path, char hex[65])
{
    Sha s = {{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19}, 0, {0}, 0};
    FILE *f = open_file(path, "rb");
    if (!f) return -1;
    uint8_t chunk[65536];
    size_t r;
    while ((r = fread(chunk, 1, sizeof chunk, f)) > 0) {
        for (size_t i = 0; i < r; i++) {
            s.buf[s.n++] = chunk[i];
            if (s.n == 64) { sha_block(&s, s.buf); s.n = 0; }
        }
        s.len += r;
    }
    fclose(f);
    uint64_t bits = s.len * 8;
    s.buf[s.n++] = 0x80;
    if (s.n > 56) { while (s.n < 64) s.buf[s.n++] = 0; sha_block(&s, s.buf); s.n = 0; }
    while (s.n < 56) s.buf[s.n++] = 0;
    for (int i = 7; i >= 0; i--) s.buf[s.n++] = (uint8_t)(bits >> (8 * i));
    sha_block(&s, s.buf);
    for (int i = 0; i < 8; i++) pathf(hex + 8 * i, 9, "%08x", s.h[i]);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Onde está o programa                                                */
/* ------------------------------------------------------------------ */
static int self_path(char *out, size_t len)
{
#if defined(_WIN32)
    wchar_t w[32768];
    DWORD n = GetModuleFileNameW(NULL, w, 32768);
    if (!n || n >= 32768) return -1;
    narrow(w, out, (int)len);
    return 0;
#elif defined(__APPLE__)
    char tmp[PATH_MAX_U];
    uint32_t n = sizeof tmp;
    if (_NSGetExecutablePath(tmp, &n) != 0) return -1;
    return realpath(tmp, out) ? 0 : -1;
#else
    ssize_t n = readlink("/proc/self/exe", out, len - 1);
    if (n <= 0) return -1;
    out[n] = 0;
    return 0;
#endif
}

static const char *base_name(const char *p)
{
    const char *b = p;
    for (const char *c = p; *c; c++) if (*c == '/' || *c == '\\') b = c + 1;
    return b;
}

static void dir_of(const char *p, char *out, size_t len)
{
    pathf(out, len, "%s", p);
    char *b = (char *)base_name(out);
    if (b > out) b[-1] = 0;
}

/* o que será trocado: o .exe, o pacote .app ou o binário. 0 = não é um app
   instalado (compilação de desenvolvimento: não se troca sozinha) */
static int find_target(void)
{
    char exe[PATH_MAX_U];
    if (self_path(exe, sizeof exe) < 0) return 0;
#if defined(_WIN32)
    if (_stricmp(base_name(exe), "VirtualSynth.exe")) return 0;
    pathf(g_target, sizeof g_target, "%s", exe);
#elif defined(__APPLE__)
    char *app = strstr(exe, ".app/Contents/MacOS/");
    if (!app) return 0;
    app[4] = 0;
    pathf(g_target, sizeof g_target, "%s", exe);
#else
    if (strcmp(base_name(exe), "VirtualSynth")) return 0;
    pathf(g_target, sizeof g_target, "%s", exe);
#endif
    return 1;
}

/* Plugins: só troca os que achar (nas pastas que o LEIA-ME indica e na
   pasta Plugins ao lado do app); não instala onde não havia. */
#define MAX_PLUGIN_SPOTS 12
static int plugin_spots(char spots[][PATH_MAX_U], const char *names[])
{
    int n = 0;
    char dir[PATH_MAX_U];
    dir_of(g_target, dir, sizeof dir);
#define ADD(name, ...) do { if (n < MAX_PLUGIN_SPOTS) { pathf(spots[n], PATH_MAX_U, __VA_ARGS__); names[n++] = name; } } while (0)
    ADD("VirtualSynth.clap", "%s" SEP "Plugins" SEP "VirtualSynth.clap", dir);
    ADD("VirtualSynth.vst3", "%s" SEP "Plugins" SEP "VirtualSynth.vst3", dir);
#if defined(_WIN32)
    const char *la = getenv("LOCALAPPDATA"), *cf = getenv("COMMONPROGRAMFILES");
    if (la) {
        ADD("VirtualSynth.clap", "%s\\Programs\\Common\\CLAP\\VirtualSynth.clap", la);
        ADD("VirtualSynth.vst3", "%s\\Programs\\Common\\VST3\\VirtualSynth.vst3", la);
    }
    if (cf) {
        ADD("VirtualSynth.clap", "%s\\CLAP\\VirtualSynth.clap", cf);
        ADD("VirtualSynth.vst3", "%s\\VST3\\VirtualSynth.vst3", cf);
    }
#elif defined(__APPLE__)
    const char *home = getenv("HOME");
    if (home) {
        ADD("VirtualSynth.clap", "%s/Library/Audio/Plug-Ins/CLAP/VirtualSynth.clap", home);
        ADD("VirtualSynth.vst3", "%s/Library/Audio/Plug-Ins/VST3/VirtualSynth.vst3", home);
    }
    ADD("VirtualSynth.clap", "/Library/Audio/Plug-Ins/CLAP/VirtualSynth.clap");
    ADD("VirtualSynth.vst3", "/Library/Audio/Plug-Ins/VST3/VirtualSynth.vst3");
#else
    const char *home = getenv("HOME");
    if (home) {
        ADD("VirtualSynth.clap", "%s/.clap/VirtualSynth.clap", home);
        ADD("VirtualSynth.vst3", "%s/.vst3/VirtualSynth.vst3", home);
    }
    ADD("VirtualSynth.clap", "/usr/lib/clap/VirtualSynth.clap");
    ADD("VirtualSynth.vst3", "/usr/lib/vst3/VirtualSynth.vst3");
    ADD("VirtualSynth.clap", "/usr/local/lib/clap/VirtualSynth.clap");
    ADD("VirtualSynth.vst3", "/usr/local/lib/vst3/VirtualSynth.vst3");
#endif
#undef ADD
    return n;
}

/* Troca dst por uma cópia de src: copia ao lado (dst.novo), põe o atual de
   lado (dst.antigo) e só então o novo no lugar; se algo falha, volta como
   estava. O antigo é apagado agora se der (no Windows, o programa aberto
   não dá: fica para a próxima vez que o app abrir). */
static int swap_in(const char *src, const char *dst)
{
    char fresh[PATH_MAX_U + 8], old[PATH_MAX_U + 8];
    pathf(fresh, sizeof fresh, "%s.novo", dst);
    pathf(old, sizeof old, "%s.antigo", dst);
    remove_tree(fresh);
    if (copy_tree(src, fresh) < 0) { remove_tree(fresh); return -1; }
    remove_tree(old);
    if (path_kind(old) || move_path(dst, old) < 0) { remove_tree(fresh); return -1; }
    if (move_path(fresh, dst) < 0) {
        move_path(old, dst);
        remove_tree(fresh);
        return -1;
    }
    remove_tree(old);
    return 0;
}

static void leftovers(const char *p)
{
    char t[PATH_MAX_U + 8];
    pathf(t, sizeof t, "%s.antigo", p);
    remove_tree(t);
    pathf(t, sizeof t, "%s.novo", p);
    remove_tree(t);
}

/* ------------------------------------------------------------------ */
/* Versões e a resposta do GitHub                                      */
/* ------------------------------------------------------------------ */
static void parse_version(const char *s, int v[3])
{
    v[0] = v[1] = v[2] = 0;
    while (*s && (*s < '0' || *s > '9')) s++; /* "v2.1.0" ou "2.1.0" */
    sscanf(s, "%d.%d.%d", &v[0], &v[1], &v[2]);
}
static int newer(const char *a, const char *b) /* a > b ? */
{
    int x[3], y[3];
    parse_version(a, x);
    parse_version(b, y);
    for (int i = 0; i < 3; i++) if (x[i] != y[i]) return x[i] > y[i];
    return 0;
}

/* Leitor mínimo de JSON: anda pela estrutura (não procura texto solto),
   então não depende da ordem das chaves nem confunde um campo de dentro
   (o "html_url" de quem enviou o arquivo) com o da versão. */
static const char *ws(const char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    return p;
}
/* p no '"': copia o texto (até len) e devolve o que vem depois, ou NULL */
static const char *read_str(const char *p, char *out, size_t len)
{
    if (*p != '"') return NULL;
    p++;
    size_t n = 0;
    while (*p && *p != '"') {
        char c = *p++;
        if (c == '\\' && *p) {
            c = *p++;
            if (c == 'n') c = '\n';
            else if (c == 't') c = '\t';
            else if (c == 'u') { /* \uXXXX: não precisamos do caractere */
                for (int i = 0; i < 4 && *p; i++) p++;
                c = '?';
            }
        }
        if (out && n + 1 < len) out[n++] = c;
    }
    if (out && len) out[n] = 0;
    return *p == '"' ? p + 1 : NULL;
}
static const char *skip_value(const char *p)
{
    p = ws(p);
    if (*p == '"') return read_str(p, NULL, 0);
    if (*p == '{' || *p == '[') {
        int depth = 0;
        while (*p) {
            if (*p == '"') { p = read_str(p, NULL, 0); if (!p) return NULL; continue; }
            if (*p == '{' || *p == '[') depth++;
            else if (*p == '}' || *p == ']') { if (--depth == 0) return p + 1; }
            p++;
        }
        return NULL;
    }
    while (*p && *p != ',' && *p != '}' && *p != ']') p++; /* número, true, null */
    return p;
}
/* Anda pelas chaves do objeto em p ('{'), chamando fn(chave, valor). fn
   devolve o que vem depois do valor (ou NULL para só pular). */
typedef const char *(*KeyFn)(const char *key, const char *val, void *ctx);
static const char *walk_object(const char *p, KeyFn fn, void *ctx)
{
    p = ws(p);
    if (*p != '{') return NULL;
    p = ws(p + 1);
    if (*p == '}') return p + 1;
    for (;;) {
        char key[64];
        p = read_str(ws(p), key, sizeof key);
        if (!p) return NULL;
        p = ws(p);
        if (*p != ':') return NULL;
        p = ws(p + 1);
        const char *next = fn(key, p, ctx);
        p = next ? next : skip_value(p);
        if (!p) return NULL;
        p = ws(p);
        if (*p == ',') { p++; continue; }
        if (*p == '}') return p + 1;
        return NULL;
    }
}

typedef struct { char url[600], digest[80]; long long size; } AssetInfo;
typedef struct { const char *asset; char tag[32], page[300]; AssetInfo mine; int found; } ReleaseInfo;

static const char *asset_key(const char *key, const char *val, void *ctx)
{
    AssetInfo *a = ctx;
    if (!strcmp(key, "browser_download_url")) return read_str(val, a->url, sizeof a->url);
    if (!strcmp(key, "digest") && *val == '"') return read_str(val, a->digest, sizeof a->digest);
    if (!strcmp(key, "size")) { a->size = atoll(val); return NULL; }
    return NULL;
}
static const char *release_key(const char *key, const char *val, void *ctx)
{
    ReleaseInfo *r = ctx;
    if (!strcmp(key, "tag_name")) return read_str(val, r->tag, sizeof r->tag);
    if (!strcmp(key, "html_url")) return read_str(val, r->page, sizeof r->page);
    if (strcmp(key, "assets") || *val != '[') return NULL;
    /* a lista de arquivos: fica com o deste sistema */
    const char *p = ws(val + 1);
    if (*p == ']') return p + 1;
    for (;;) {
        AssetInfo a;
        memset(&a, 0, sizeof a);
        p = walk_object(p, asset_key, &a);
        if (!p) return NULL;
        size_t ul = strlen(a.url), al = strlen(r->asset);
        if (!r->found && ul >= al && !strcmp(a.url + ul - al, r->asset)) { r->mine = a; r->found = 1; }
        p = ws(p);
        if (*p == ',') { p = ws(p + 1); continue; }
        return *p == ']' ? p + 1 : NULL;
    }
}

static char *read_all(const char *path)
{
    FILE *f = open_file(path, "rb");
    if (!f) return NULL;
    size_t cap = 1 << 16, n = 0;
    char *b = malloc(cap + 1);
    size_t r;
    while (b && (r = fread(b + n, 1, cap - n, f)) > 0) {
        n += r;
        if (n == cap) { char *nb = realloc(b, cap * 2 + 1); if (!nb) { free(b); b = NULL; break; } b = nb; cap *= 2; }
    }
    fclose(f);
    if (b) b[n] = 0;
    return b;
}

static void temp_dir(char *out, size_t len)
{
#ifdef _WIN32
    wchar_t w[MAX_PATH + 1];
    char t[MAX_PATH * 3];
    GetTempPathW(MAX_PATH + 1, w);
    narrow(w, t, sizeof t);
    size_t l = strlen(t);
    if (l && (t[l - 1] == '\\' || t[l - 1] == '/')) t[l - 1] = 0;
    pathf(out, len, "%s\\VirtualSynth-atualizacao", t);
#else
    const char *t = getenv("TMPDIR");
    pathf(out, len, "%s/VirtualSynth-atualizacao-%d", t && t[0] ? t : "/tmp", (int)getuid());
#endif
}

int update_parse_release(const char *json, const char *asset, char *tag, size_t tag_len,
                         char *url, size_t url_len, char *digest, size_t digest_len, long long *size)
{
    ReleaseInfo r;
    memset(&r, 0, sizeof r);
    r.asset = asset;
    if (!walk_object(json, release_key, &r)) return -1;
    pathf(tag, tag_len, "%s", r.tag);
    pathf(url, url_len, "%s", r.found ? r.mine.url : "");
    pathf(digest, digest_len, "%s", r.found ? r.mine.digest : "");
    *size = r.found ? r.mine.size : 0;
    return r.found ? 0 : 1;
}

int update_sha256_file(const char *path, char hex[65]) { return sha256_file(path, hex); }

/* ------------------------------------------------------------------ */
/* As duas tarefas                                                     */
/* ------------------------------------------------------------------ */
static void do_check(void)
{
    char json[PATH_MAX_U + 32];
    remove_tree(g_work);
    if (make_dir(g_work) < 0) { fail("Não deu para criar a pasta temporária da atualização."); return; }
    pathf(json, sizeof json, "%s" SEP "ultima.json", g_work);
    /* testes (CI): outra versão publicada, ou a resposta já salva num arquivo
       (file://), sem gastar os pedidos sem login das máquinas compartilhadas */
    const char *api = getenv("VSYNTH_ATUALIZACAO_API");
    if (download(api && api[0] ? api : API_URL, json, 1) != 0) { fail("Sem resposta do GitHub (sem internet?)."); return; }
    char *b = read_all(json);
    remove_tree(g_work);
    if (!b) { fail("Resposta do GitHub vazia."); return; }
    ReleaseInfo r;
    memset(&r, 0, sizeof r);
    r.asset = ASSET;
    walk_object(b, release_key, &r);
    if (!r.tag[0]) { free(b); fail("Resposta do GitHub sem a versão."); return; }
    const char *tag = r.tag;
    pathf(g_page, sizeof g_page, "%s", r.page);
    /* o arquivo deste sistema: a URL de download, o SHA-256 e o tamanho */
    g_url[0] = g_digest[0] = 0;
    g_size = 0;
    if (r.found) {
        pathf(g_url, sizeof g_url, "%s", r.mine.url);
        if (!strncmp(r.mine.digest, "sha256:", 7)) pathf(g_digest, sizeof g_digest, "%s", r.mine.digest + 7);
        g_size = r.mine.size;
    }
    free(b);
    pathf(g_latest, sizeof g_latest, "%s", tag[0] == 'v' ? tag + 1 : tag);
    if (!newer(g_latest, g_current)) { atomic_store(&g_state, UPD_LATEST); return; }
    if (!g_url[0]) { fail("A versão nova ainda não tem o arquivo deste sistema (o GitHub pode estar terminando de publicar)."); return; }
    atomic_store(&g_state, UPD_AVAILABLE);
}

static void do_install(void)
{
    char pkg[PATH_MAX_U + 32], dir[PATH_MAX_U + 32], src[PATH_MAX_U * 2];
    remove_tree(g_work);
    if (make_dir(g_work) < 0) { fail("Não deu para criar a pasta temporária da atualização."); return; }
    pathf(pkg, sizeof pkg, "%s" SEP "%s", g_work, ASSET);
    pathf(g_download, sizeof g_download, "%s", pkg);
    atomic_store(&g_state, UPD_DOWNLOADING);
    if (download(g_url, pkg, 0) != 0) { fail("O download da versão nova falhou (internet caiu?). Tente de novo."); return; }
    atomic_store(&g_state, UPD_INSTALLING);
    if (g_digest[0]) {
        char hex[65];
        if (sha256_file(pkg, hex) < 0 || strcmp(hex, g_digest)) {
            remove_tree(g_work);
            fail("O arquivo baixado não confere com o publicado (SHA-256). Nada foi trocado.");
            return;
        }
    }
    pathf(dir, sizeof dir, "%s" SEP "x", g_work);
    if (make_dir(dir) < 0 || extract(pkg, dir) != 0) {
        remove_tree(g_work);
        fail("Não deu para descompactar a versão nova. Nada foi trocado.");
        return;
    }
#if defined(_WIN32)
    pathf(src, sizeof src, "%s\\" PKG "\\VirtualSynth.exe", dir);
#elif defined(__APPLE__)
    pathf(src, sizeof src, "%s/" PKG "/%s", dir, base_name(g_target));
    if (!path_kind(src)) pathf(src, sizeof src, "%s/" PKG "/Virtual Synth.app", dir);
#else
    pathf(src, sizeof src, "%s/" PKG "/VirtualSynth", dir);
#endif
    if (!path_kind(src)) { remove_tree(g_work); fail("O pacote novo veio sem o programa. Nada foi trocado."); return; }
    if (swap_in(src, g_target) < 0) {
        remove_tree(g_work);
        fail("Sem permissão para trocar o programa nesta pasta. Baixe pela página da versão.");
        return;
    }
    /* plugins encontrados nas pastas de sempre */
    char spots[MAX_PLUGIN_SPOTS][PATH_MAX_U];
    const char *names[MAX_PLUGIN_SPOTS];
    int n = plugin_spots(spots, names);
#ifdef _WIN32
    char elevate[8192] = "";
    int n_elev = 0;
#endif
    for (int i = 0; i < n; i++) {
        if (!path_kind(spots[i])) continue;
        pathf(src, sizeof src, "%s" SEP PKG SEP "Plugins" SEP "%s", dir, names[i]);
        if (!path_kind(src) || path_kind(src) != path_kind(spots[i])) continue;
        if (swap_in(src, spots[i]) == 0) { atomic_fetch_add(&g_plugins_done, 1); continue; }
#ifdef _WIN32
        /* Arquivos de Programas pede administrador: junta numa cópia só,
           pedida ao Windows (aparece o aviso "deseja permitir...") */
        size_t l = strlen(elevate);
        if (path_kind(src) == 1 && l + strlen(src) + strlen(spots[i]) + 40 < sizeof elevate) {
            pathf(elevate + l, sizeof elevate - l, "%scopy /y \"%s\" \"%s\" >nul", l ? " && " : "/c ", src, spots[i]);
            n_elev++;
            continue;
        }
#endif
        atomic_fetch_add(&g_plugins_skipped, 1);
    }
#ifdef _WIN32
    if (n_elev) {
        wchar_t *params = wide(elevate);
        SHELLEXECUTEINFOW se;
        memset(&se, 0, sizeof se);
        se.cbSize = sizeof se;
        se.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
        se.lpVerb = L"runas";
        se.lpFile = L"cmd.exe";
        se.lpParameters = params;
        se.nShow = SW_HIDE;
        DWORD code = 1;
        if (params && ShellExecuteExW(&se) && se.hProcess) {
            WaitForSingleObject(se.hProcess, INFINITE);
            GetExitCodeProcess(se.hProcess, &code);
            CloseHandle(se.hProcess);
        }
        free(params);
        /* recusou o aviso, ou a DAW está com o plugin aberto */
        atomic_fetch_add(code == 0 ? &g_plugins_done : &g_plugins_skipped, n_elev);
    }
#endif
    remove_tree(g_work);
    atomic_store(&g_state, UPD_READY);
}

/* ------------------------------------------------------------------ */
/* Threads e o resto                                                   */
/* ------------------------------------------------------------------ */
static void (*g_job)(void);
#ifdef _WIN32
static DWORD WINAPI job_main(LPVOID arg) { (void)arg; g_job(); atomic_store(&g_busy, 0); return 0; }
#else
static void *job_main(void *arg) { (void)arg; g_job(); atomic_store(&g_busy, 0); return NULL; }
#endif

static void start(void (*job)(void))
{
    if (atomic_exchange(&g_busy, 1)) return;
    g_job = job;
#ifdef _WIN32
    HANDLE h = CreateThread(NULL, 0, job_main, NULL, 0, NULL);
    if (h) CloseHandle(h); else atomic_store(&g_busy, 0);
#else
    pthread_t t;
    if (pthread_create(&t, NULL, job_main, NULL) == 0) pthread_detach(t); else atomic_store(&g_busy, 0);
#endif
}

void update_init(const char *current)
{
    /* VSYNTH_VERSAO_TESTE: finge ser outra versão (testes da atualização) */
    const char *fake = getenv("VSYNTH_VERSAO_TESTE");
    pathf(g_current, sizeof g_current, "%s", fake && fake[0] ? fake : current);
    temp_dir(g_work, sizeof g_work);
    if (!ASSET || !find_target()) { atomic_store(&g_state, UPD_OFF); return; }
    /* o que sobrou da última troca (no Windows, o .exe antigo ainda aberto) */
    leftovers(g_target);
    char spots[MAX_PLUGIN_SPOTS][PATH_MAX_U];
    const char *names[MAX_PLUGIN_SPOTS];
    int n = plugin_spots(spots, names);
    for (int i = 0; i < n; i++) leftovers(spots[i]);
    remove_tree(g_work);
    atomic_store(&g_state, UPD_IDLE);
}

void update_check(void)
{
    UpdState s = update_state();
    if (s == UPD_OFF || s == UPD_DOWNLOADING || s == UPD_INSTALLING || s == UPD_READY) return;
    atomic_store(&g_state, UPD_CHECKING);
    start(do_check);
}

void update_install(void)
{
    if (update_state() != UPD_AVAILABLE) return;
    atomic_store(&g_plugins_done, 0);
    atomic_store(&g_plugins_skipped, 0);
    atomic_store(&g_state, UPD_DOWNLOADING);
    start(do_install);
}

float update_progress(void)
{
    if (update_state() != UPD_DOWNLOADING || g_size <= 0) return 0.0f;
    long long n = file_size(g_download);
    float p = n > 0 ? (float)((double)n / (double)g_size) : 0.0f;
    return p > 1.0f ? 1.0f : p;
}

int update_relaunch(void)
{
    if (update_state() != UPD_READY) return -1;
#if defined(_WIN32)
    wchar_t *w = wide(g_target);
    if (!w) return -1;
    size_t n = wcslen(w) + 3;
    wchar_t *cmd = malloc(n * sizeof(wchar_t));
    if (!cmd) { free(w); return -1; }
    wcscpy(cmd, L"\"");
    wcscat(cmd, w);
    wcscat(cmd, L"\"");
    STARTUPINFOW si;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    PROCESS_INFORMATION pi;
    BOOL ok = CreateProcessW(w, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    free(w);
    free(cmd);
    if (!ok) return -1;
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return 0;
#else
#ifdef __APPLE__
    const char *argv[] = {"/usr/bin/open", "-n", g_target, NULL};
#else
    const char *argv[] = {g_target, NULL};
#endif
    pid_t pid;
    return posix_spawn(&pid, argv[0], NULL, NULL, (char *const *)argv, environ) == 0 ? 0 : -1;
#endif
}

void update_sleep_ms(int ms)
{
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    usleep((useconds_t)ms * 1000u);
#endif
}

void update_open_url(const char *url)
{
#if defined(_WIN32)
    wchar_t *w = wide(url);
    if (w) ShellExecuteW(NULL, L"open", w, NULL, NULL, SW_SHOWNORMAL);
    free(w);
#else
#ifdef __APPLE__
    const char *argv[] = {"/usr/bin/open", url, NULL};
#else
    const char *argv[] = {"xdg-open", url, NULL};
#endif
    pid_t pid;
    posix_spawnp(&pid, argv[0], NULL, NULL, (char *const *)argv, environ);
#endif
}
