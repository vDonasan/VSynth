/*
 * Testes da atualização sem rede: a leitura da resposta do GitHub (nas duas
 * ordens de chaves em que ela pode chegar) e o SHA-256.
 *
 * O caminho completo (baixar, conferir, trocar o programa e os plugins) é
 * testado no CI, nos três sistemas, com --atualizar.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "update.h"

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("  FALHOU: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* como a API manda: dados do arquivo antes da URL, e quem enviou (com o
   próprio html_url) no meio */
static const char *API_ORDER =
    "{\"url\":\"https://api.github.com/x\",\"html_url\":\"https://github.com/o/r/releases/tag/2.3.0\","
    "\"tag_name\":\"2.3.0\",\"name\":\"2.3.0 \\\"teste\\\" {chave} [lista]\","
    "\"assets\":["
    " {\"name\":\"VirtualSynth-Linux.tar.gz\",\"uploader\":{\"login\":\"bot\",\"html_url\":\"https://github.com/bot\"},"
    "  \"size\":111,\"digest\":\"sha256:aaa\",\"browser_download_url\":\"https://github.com/o/r/releases/download/2.3.0/VirtualSynth-Linux.tar.gz\"},"
    " {\"name\":\"VirtualSynth-macOS.zip\",\"uploader\":{\"login\":\"bot\",\"html_url\":\"https://github.com/bot\"},"
    "  \"size\":222,\"digest\":\"sha256:bbb\",\"browser_download_url\":\"https://github.com/o/r/releases/download/2.3.0/VirtualSynth-macOS.zip\"},"
    " {\"name\":\"VirtualSynth-Windows.zip\",\"uploader\":{\"login\":\"bot\",\"html_url\":\"https://github.com/bot\"},"
    "  \"size\":333,\"digest\":null,\"browser_download_url\":\"https://github.com/o/r/releases/download/2.3.0/VirtualSynth-Windows.zip\"}"
    "],\"body\":\"notas com \\\"aspas\\\" e \\u00e9\"}";

/* como sai do gh --jq: chaves em ordem alfabética (assets primeiro, a URL
   antes do digest). Era aqui que o leitor antigo pegava o SHA-256 do
   arquivo anterior. */
static const char *SORTED =
    "{\"assets\":["
    "{\"browser_download_url\":\"https://github.com/o/r/releases/download/2.3.0/VirtualSynth-Linux.tar.gz\","
    "\"digest\":\"sha256:aaa\",\"name\":\"VirtualSynth-Linux.tar.gz\",\"size\":111,"
    "\"uploader\":{\"html_url\":\"https://github.com/bot\",\"login\":\"bot\"}},"
    "{\"browser_download_url\":\"https://github.com/o/r/releases/download/2.3.0/VirtualSynth-macOS.zip\","
    "\"digest\":\"sha256:bbb\",\"name\":\"VirtualSynth-macOS.zip\",\"size\":222,"
    "\"uploader\":{\"html_url\":\"https://github.com/bot\",\"login\":\"bot\"}},"
    "{\"browser_download_url\":\"https://github.com/o/r/releases/download/2.3.0/VirtualSynth-Windows.zip\","
    "\"digest\":\"sha256:ccc\",\"name\":\"VirtualSynth-Windows.zip\",\"size\":333,"
    "\"uploader\":{\"html_url\":\"https://github.com/bot\",\"login\":\"bot\"}}"
    "],\"html_url\":\"https://github.com/o/r/releases/tag/2.3.0\",\"tag_name\":\"2.3.0\"}";

static void check_asset(const char *what, const char *json, const char *asset, const char *want_digest, long long want_size)
{
    char tag[32], url[600], dg[80];
    long long size = -1;
    int r = update_parse_release(json, asset, tag, sizeof tag, url, sizeof url, dg, sizeof dg, &size);
    size_t ul = strlen(url), al = strlen(asset);
    int ok = r == 0 && !strcmp(tag, "2.3.0") && ul >= al && !strcmp(url + ul - al, asset) &&
             !strcmp(dg, want_digest) && size == want_size;
    printf("  %-8s %-26s versão %s, digest \"%s\", %lld bytes %s\n", what, asset, tag, dg, size, ok ? "ok" : "ERRO");
    CHECK(ok, "%s: leitura errada de %s", what, asset);
}

int main(void)
{
    printf("Teste 1: resposta do GitHub\n");
    check_asset("API", API_ORDER, "VirtualSynth-Linux.tar.gz", "sha256:aaa", 111);
    check_asset("API", API_ORDER, "VirtualSynth-macOS.zip", "sha256:bbb", 222);
    check_asset("API", API_ORDER, "VirtualSynth-Windows.zip", "", 333); /* digest null: sem conferência */
    check_asset("gh --jq", SORTED, "VirtualSynth-Linux.tar.gz", "sha256:aaa", 111);
    check_asset("gh --jq", SORTED, "VirtualSynth-macOS.zip", "sha256:bbb", 222);
    check_asset("gh --jq", SORTED, "VirtualSynth-Windows.zip", "sha256:ccc", 333);

    char tag[32], url[600], dg[80];
    long long size;
    int r = update_parse_release("{\"tag_name\":\"2.4.0\",\"assets\":[]}", "VirtualSynth-Windows.zip",
                                 tag, sizeof tag, url, sizeof url, dg, sizeof dg, &size);
    printf("  versão ainda sem arquivos: %s (versão %s) %s\n", r == 1 ? "sem o arquivo" : "?", tag,
           r == 1 && !strcmp(tag, "2.4.0") ? "ok" : "ERRO");
    CHECK(r == 1 && !strcmp(tag, "2.4.0"), "versão sem arquivos");
    r = update_parse_release("{\"tag_name\":\"2.4.0\",\"assets\":[{\"browser_download_url\":", "VirtualSynth-Windows.zip",
                             tag, sizeof tag, url, sizeof url, dg, sizeof dg, &size);
    printf("  resposta cortada: %s %s\n", r < 0 ? "recusada" : "aceita", r < 0 ? "ok" : "ERRO");
    CHECK(r < 0, "resposta cortada aceita");

    printf("Teste 2: SHA-256\n");
    static const struct { const char *data, *hex; } V[] = {
        {"", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"},
        {"abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"},
        {"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq",
         "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"},
    };
    const char *tmp = "test_update_sha.bin";
    for (int i = 0; i < 4; i++) {
        FILE *f = fopen(tmp, "wb");
        if (!f) { CHECK(0, "não criou o arquivo temporário"); break; }
        const char *want;
        if (i < 3) { fwrite(V[i].data, 1, strlen(V[i].data), f); want = V[i].hex; }
        else { /* um milhão de 'a': passa por vários blocos e pela leitura em pedaços */
            for (int k = 0; k < 1000000; k++) fputc('a', f);
            want = "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0";
        }
        fclose(f);
        char hex[65] = "";
        update_sha256_file(tmp, hex);
        int ok = !strcmp(hex, want);
        printf("  vetor %d: %s %s\n", i + 1, hex, ok ? "ok" : "ERRO");
        CHECK(ok, "SHA-256 errado no vetor %d", i + 1);
    }
    remove(tmp);

    printf(failures ? "%d falha(s)\n" : "Todos os testes passaram.\n", failures);
    return failures ? 1 : 0;
}
