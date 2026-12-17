/*
 * Janela do sistema para escolher um arquivo .wav (app e plugins).
 * Roda numa thread própria, para a tela (e a DAW) não travar:
 * filedlg_open_wav() abre; filedlg_poll() diz quando o usuário escolheu.
 *   Windows: GetOpenFileName; macOS: AppleScript "choose file" (osascript);
 *   Linux: zenity, kdialog ou qarma, o que existir.
 */
#ifndef FILEDLG_H
#define FILEDLG_H
#include <stdbool.h>
#include <stddef.h>

/* false se já há uma janela aberta */
bool filedlg_open_wav(const char *title);
/* 1 = escolheu (caminho em out), -1 = cancelou ou sem janela no sistema,
   0 = ainda esperando ou nada aberto */
int  filedlg_poll(char *out, size_t cap);
bool filedlg_busy(void);

#endif
