/* O desenho do plugin (rlsoft) redesenha só os blocos da tela que mudaram.
   Este teste usa a interface por um tempo (som tocando, mouse andando,
   cliques, troca de abas, em vários tamanhos de janela) e, a cada quadro,
   compara com o quadro desenhado do zero: tem que ser igual, pixel a pixel.
   Compilado com RLS_CHECK. */
#include "raylib.h"
#include "engine.h"
#include "gui.h"
#include "params.h"
#include "i18n.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
long rls_check_bad, rls_check_frames;
static int run(float W, float H, float R)
{
  static Engine e; engine_init(&e, 48000); params_init(); param_set(P_INPUT_MODE, 0);
  RlContext *c = rls_create(); rls_bind(c); rls_set_window(c, (int)W, (int)H, R);
  Gui *g = gui_plugin_create(&e, "test_gui_presets");
  extern void gui_plugin_set_tab(Gui*, int);
  static float out[2*256];
  for (int f = 0; f < 900; f++) {
    static const int tabs[] = {0, 1, 6, 2, 3, 4, 5};
    if (f % 130 == 0) gui_plugin_set_tab(g, tabs[(f / 130) % 7]);
    if (f % 40 == 5) engine_ui_event(&e, EV_NOTE_ON, 48 + (f / 40) % 24, 100);
    if (f % 40 == 30) engine_ui_event(&e, EV_NOTE_OFF, 48 + (f / 40) % 24, 0);
    for (int b = 0; b < 6; b++) engine_process(&e, NULL, 0, out, 256);
    float mx = 640 + 600 * sinf(f * 0.037f), my = 400 + 380 * sinf(f * 0.023f + 1);
    rls_mouse_move(c, mx * W / 1280, my * H / 800);
    if (f % 23 == 3) rls_mouse_button(c, 0, true);
    if (f % 23 == 9) rls_mouse_button(c, 0, false);
    rls_new_frame(c); gui_plugin_frame(g);
  }
  printf("Janela %gx%g (escala %g): %ld quadros conferidos, %ld bytes diferentes do redesenho completo\n", W, H, R, rls_check_frames, rls_check_bad);
  gui_plugin_destroy(g);
  rls_destroy(c);
  engine_free(&e);
  long bad = rls_check_bad;
  rls_check_bad = rls_check_frames = 0;
  return bad != 0;
}

int main(void)
{
  int fails = run(1280, 800, 1) + run(1000, 700, 1) + run(1280, 800, 2) + run(1600, 1000, 1.5f);
  printf(fails ? "FALHOU: o redesenho parcial deu imagem diferente\n" : "Todos os testes passaram.\n");
  return fails != 0;
}
