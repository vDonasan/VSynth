/*
 * Atualização do app pelo próprio app.
 *
 * Ao abrir, pergunta ao GitHub qual é a última versão publicada. Se houver
 * uma mais nova, a barra de baixo oferece "Atualizar": o app baixa o pacote
 * do seu sistema, confere o SHA-256 que o GitHub informa, troca o próprio
 * programa (e os plugins que achar instalados nas pastas de sempre) e
 * oferece reiniciar. Configurações e presets não são tocados.
 *
 * Tudo roda numa thread à parte; a tela só lê o estado.
 *
 * Para baixar e descompactar usa as ferramentas do sistema: curl e tar
 * (Windows 10/11 já vêm com os dois), curl e ditto (macOS), curl ou wget e
 * tar (Linux).
 *
 * Só atualiza o app "instalado" (VirtualSynth.exe, Virtual Synth.app ou
 * VirtualSynth): uma compilação de desenvolvimento não se troca sozinha.
 */
#ifndef UPDATE_H
#define UPDATE_H

typedef enum {
    UPD_OFF,         /* não se aplica (compilação de desenvolvimento) */
    UPD_IDLE,
    UPD_CHECKING,
    UPD_LATEST,      /* já é a última */
    UPD_AVAILABLE,   /* há versão nova: update_latest() */
    UPD_DOWNLOADING, /* update_progress() */
    UPD_INSTALLING,
    UPD_READY,       /* trocado: vale ao reiniciar */
    UPD_ERROR        /* update_error() */
} UpdState;

/* current: a versão deste programa. Também apaga o que sobrou da última
   atualização (o programa antigo, que não dava para apagar aberto). */
void        update_init(const char *current);
void        update_check(void);   /* em segundo plano */
void        update_install(void); /* em segundo plano, depois de UPD_AVAILABLE */
UpdState    update_state(void);
const char *update_current(void);
const char *update_latest(void);
const char *update_error(void);
const char *update_page(void);    /* página da versão (para abrir no navegador) */
float       update_progress(void); /* 0..1 durante o download */
int         update_plugins_done(void);    /* plugins trocados */
int         update_plugins_skipped(void); /* achados mas sem permissão */
/* abre o programa novo (chame ao fechar, depois de gravar as configurações) */
int         update_relaunch(void);
/* espera (para quem não pode incluir windows.h junto do raylib) */
void        update_sleep_ms(int ms);
/* abre uma página no navegador */
void        update_open_url(const char *url);

/* para os testes (tests/test_update.c): lê a resposta do GitHub (0 = achou
   o arquivo; 1 = a versão sem ele; -1 = resposta quebrada) e o SHA-256 */
#include <stddef.h>
int update_parse_release(const char *json, const char *asset, char *tag, size_t tag_len,
                         char *url, size_t url_len, char *digest, size_t digest_len, long long *size);
int update_sha256_file(const char *path, char hex[65]);

#endif
