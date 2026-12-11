/* Pasta de dados do usuário compartilhada pelo app e pelos plugins
   (Windows: %APPDATA%\VirtualSynth; macOS: ~/Library/Application Support/
   Virtual Synth; Linux: $XDG_DATA_HOME/VirtualSynth ou ~/.local/share/
   VirtualSynth). Cria a pasta se faltar. Devolve 0 ou -1. */
#ifndef USERDIR_H
#define USERDIR_H
#include <stddef.h>
int user_data_dir(char *buf, size_t cap);
/* caminho da IR de caixa do usuário ("sua-ir.wav" nessa pasta) */
int user_ir_path(char *buf, size_t cap);
#endif
