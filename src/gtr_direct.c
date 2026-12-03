/* Modo direto da guitarra: ver gtr_direct.h. */
#include "gtr_direct.h"

#include <math.h>
#include <string.h>

#include "params.h"

#define TWO_PI 6.28318530718f
#define MIN_HZ 55.0f
#define MAX_HZ 1400.0f

static void set_band(Direct *d);

void direct_init(Direct *d, float sr)
{
    memset(d, 0, sizeof *d);
    d->sr = sr;
    direct_reset(d);
}

void direct_reset(Direct *d)
{
    float sr = d->sr;
    memset(d, 0, sizeof *d);
    d->sr     = sr;
    d->state  = -1;
    d->period = sr / 110.0f;
    d->center = 0.0f;
    d->lfo[0].rnd = 12345u; d->lfo[1].rnd = 67890u;
    for (int k = 0; k < UNI_MAX; k++) { /* cópias do uníssono em fases soltas */
        d->uph1[k] = (float)((k * 0.618034f) - (int)(k * 0.618034f));
        d->uph2[k] = (float)((k * 0.414214f) - (int)(k * 0.414214f));
    }
    set_band(d);
    d->aenv.stage = d->fenv.stage = ENV_IDLE;
}

/* presa à nota confirmada pelo detector, ou seguindo os ciclos da corda */
static int locked(const Direct *d) { return d->center > 0.0f && d->note_hz > 0.0f && d->note_gone < 0.03f * d->sr; }
float direct_hz(const Direct *d)
{
    if (!d->gate) return 0.0f;
    if (locked(d)) return d->note_hz;
    return d->have_period ? d->sr / d->period : 0.0f;
}

static float clampf(float x, float a, float b) { return x < a ? a : (x > b ? b : x); }

static void set_band(Direct *d)
{
    float lo = 50.0f, hi = 500.0f; /* banda aberta: logo depois da palhetada */
    if (d->center > 0.0f) {
        lo = 0.7f * d->center;
        hi = 1.5f * d->center;
    }
    if (hi > 1800.0f) hi = 1800.0f;
    d->hp_coef = 1.0f - expf(-TWO_PI * lo / d->sr);
    d->lp_coef = 1.0f - expf(-TWO_PI * hi / d->sr);
}

void direct_process(Direct *d, const Patch *p, const float *in, float *out, float *out_r, int n, unsigned picks,
                    float hint_hz, int note_active)
{
    const float sr = d->sr;
    const float gain = param_get(P_GTR_GAIN);
    const float gate_on  = powf(10.0f, param_get(P_GTR_GATE) / 20.0f) * 1.41f; /* gate em dB eficaz -> pico */
    const float gate_off = gate_on * 0.4f;                                    /* -8 dB de histerese */
    const int   oct = param_geti(P_GTR_OCTAVE);
    const float oct_mul = exp2f((float)oct);
    const float detune_mul = exp2f(p->osc2_detune / 12.0f);
    const int nu = p->uni_voices > 1 ? (p->uni_voices > UNI_MAX ? UNI_MAX : p->uni_voices) : 1;
    float umul[UNI_MAX];
    for (int k = 0; k < nu; k++) umul[k] = exp2f(p->uni_cents * synth_unison_pos(k, nu) / 1200.0f);
    const float ugain = 1.0f / sqrtf((float)nu);
    float pl[UNI_MAX], pr[UNI_MAX];
    const int stereo = out_r && synth_unison_pan(nu, p->uni_width, pl, pr);
    const float lvl_att = 1.0f - expf(-1.0f / (0.0005f * sr));
    const float lvl_rel = expf(-1.0f / (0.060f * sr));
    const float env_rel = expf(-1.0f / (0.030f * sr));
    const float k = 2.0f - 1.95f * p->resonance;
    const float fast_rel = expf(-1.0f / (0.004f * sr));
    const float ref_rel  = expf(-1.0f / (0.080f * sr));
    const float low_coef = 1.0f - expf(-1.0f / (0.020f * sr));
    const float sync_coef = 1.0f - expf(-1.0f / (0.004f * sr));

    /* palhetada nova (vem do detector de agudos da guitarra): abre a banda,
       porque a próxima nota pode ser qualquer uma */
    int picked = picks != d->last_pick;
    d->last_pick = picks;
    if (picked) {
        if (p->lfo_retrig) lfo_restart(&d->lfo[0]);
        if (p->lfo2_retrig) lfo_restart(&d->lfo[1]);
        d->off_time = 0.0f;
        d->acc_P = 0.0f;
        d->center = 0.0f;
        d->note_hz = 0.0f;
        d->note_gone = 0.0f;
        d->closed_hz = 0.0f;
        d->hint_agree = 0;
        d->env_y = 0.0f;
        d->suspect = 0;
    }
    /* O detector de notas diz qual nota está soando: a banda se fecha em
       volta dela e o oscilador fica preso nela (bends e slides vêm junto,
       porque a frequência dele acompanha a corda). */
    if (hint_hz > 0.0f) {
        d->unconfirmed = 0.0f;
        d->note_gone = 0.0f;
        d->note_hz = hint_hz;
        d->off_time = 0.0f;
        d->acc_P = 0.0f;
        if (d->center <= 0.0f || fabsf(12.0f * log2f(hint_hz / d->center)) > 0.3f) d->center = hint_hz;
    } else if (!note_active) d->note_gone += (float)n;
    set_band(d);

    for (int i = 0; i < n; i++) {
        /* ---- análise: volume e ciclos da corda ---- */
        float x = in[i] * gain;
        float y0 = x - d->dc_x1 + 0.995f * d->dc_y1;
        d->dc_x1 = x;
        d->dc_y1 = y0;
        float a = fabsf(y0);
        d->level = a > d->level ? d->level + (a - d->level) * lvl_att : d->level * lvl_rel;
        /* corda abafada: o volume despenca (>18 dB em poucos ms), o que uma
           corda decaindo sozinha nunca faz */
        d->fast = a > d->fast ? a : d->fast * fast_rel;
        d->ref = d->fast > d->ref ? d->fast : d->ref * ref_rel;

        /* banda em volta da nota: sobra praticamente só a fundamental dela,
           sem harmônicos (que o comparador contaria como ciclos) e sem as
           cordas mais graves ressoando */
        d->hp1 += d->hp_coef * (y0 - d->hp1);
        float h1 = y0 - d->hp1;
        d->hp2 += d->hp_coef * (h1 - d->hp2);
        float h2 = h1 - d->hp2;
        d->hp3 += d->hp_coef * (h2 - d->hp3); /* 4 polos: corta forte as cordas mais graves */
        float h3 = h2 - d->hp3;
        d->hp4 += d->hp_coef * (h3 - d->hp4);
        h2 = h3 - d->hp4;
        d->lp1 += d->lp_coef * (h2 - d->lp1);
        d->lp2 += d->lp_coef * (d->lp1 - d->lp2);
        float y = d->lp2;
        float ay = fabsf(y);
        d->env_y = ay > d->env_y ? ay : d->env_y * env_rel;
        float h = 0.25f * d->env_y; /* histerese: ignora ondulações pequenas */

        d->since_edge += 1.0f;
        int edge = 0, rise = 0;
        if (d->state < 0 && y > h) {
            d->state = 1;
            rise = 1;
            /* posição exata da subida (interpolando entre as amostras) */
            float frac = (y - h) / fmaxf(y - d->y_prev, 1e-9f);
            frac = clampf(frac, 0.0f, 1.0f);
            float P = d->since_edge - frac;
            d->since_edge = frac;
            /* com a banda fechada, ciclos fora dela são de outra coisa (ruído,
               outra corda): ignora */
            float fP = sr / P;
            int in_band = d->center <= 0.0f || (fP > 0.7f * d->center && fP < 1.42f * d->center);
            /* Ciclo longe da nota confirmada = outra corda soando (a nota
               acabou). O dobro da frequência não conta: é só o harmônico
               da própria nota cruzando a mais. */
            /* Numa guitarra de verdade a onda filtrada pode cruzar duas vezes
               por ciclo (harmônico forte nas cordas graves): soma as subidas
               até fechar um ciclo da nota antes de julgar. */
            if (d->center > 0.0f && P >= sr / MAX_HZ && P <= sr / MIN_HZ) {
                float Pc = sr / d->center;
                d->acc_P += P;
                float st = 12.0f * log2f(d->acc_P / Pc) * -1.0f;
                if (fabsf(st) <= 0.8f || fabsf(st - 12.0f) <= 0.8f) { d->off_time = 0.0f; d->acc_P = 0.0f; }
                else if (d->acc_P > 1.12f * Pc) { d->off_time += d->acc_P; d->acc_P = 0.0f; }
            } else if (d->center > 0.0f && P > sr / MIN_HZ) d->acc_P = 0.0f;
            if (P >= sr / MAX_HZ && P <= sr / MIN_HZ && d->level > gate_off && in_band) {
                /* ciclo muito mais curto que o anterior pode ser um harmônico
                   passando: só aceita se o próximo confirmar */
                if (d->center <= 0.0f && d->have_period && P < 0.6f * d->period && d->suspect == 0) d->suspect = 1;
                else {
                    d->period = P;
                    d->have_period = 1;
                    d->suspect = 0;
                }
                edge = 1;
                d->edges++;
                /* só sincroniza a fase com subidas que batem com o ciclo da
                   nota (as subidas a mais dos harmônicos ficam de fora) */
                d->edge_ok = d->note_hz > 0.0f && fabsf(12.0f * log2f(fP / d->note_hz)) < 1.0f;
            }
        } else if (d->state > 0 && y < -h) d->state = -1;
        d->y_prev = y;

        /* ---- gate e envelopes ---- */
        /* o som só abre com um ataque (palhetada, ou volume saindo de baixo
           do gate): cordas ressoando e zumbido constantes não abrem */
        /* "saindo do silêncio" só vale se o som estava mesmo baixo nos
           últimos ~20 ms (abaixo do fim do gate); ressonância batendo em
           volta do gate não conta */
        d->low = d->level < d->low ? d->level : d->low + (d->level - d->low) * low_coef;
        int crossed = d->level > gate_on && d->prev_level <= gate_on && d->low < gate_off;
        d->prev_level = d->level;
        if (d->gate) d->unconfirmed += 1.0f;
        /* hammer-on/slide sem palhetada: o detector de notas confirmou uma
           nota diferente da que acabou de fechar */
        int new_note = hint_hz > 0.0f && d->level > gate_off &&
                       (d->closed_hz <= 0.0f || fabsf(12.0f * log2f(hint_hz / d->closed_hz)) > 0.6f);
        if (!d->gate && (new_note || (d->level > gate_on && (picked || crossed)))) {
            d->gate = 1;
            d->unconfirmed = 0.0f;
            if (!new_note) { d->note_hz = 0.0f; d->center = 0.0f; } /* não herda a nota que já acabou */
            d->note_gone = 0.0f;
            d->closed_hz = 0.0f;
            picked = 1;
        } else if (d->gate &&
                   (d->level < gate_off || (d->ref > gate_on && d->fast < 0.12f * d->ref) ||
                    /* o detector de notas acabou a nota */
                    (d->note_hz > 0.0f && d->note_gone > 0.03f * sr) ||
                    /* sem nota confirmada, valem os testes da própria onda */
                    (!locked(d) && ((d->center > 0.0f && d->env_y < 0.5f * gate_off) ||
                                    /* zumbido/ruído acima do gate: abriu mas nenhuma
                                       nota foi reconhecida; não fica tocando o zumbido */
                                    d->unconfirmed > 0.15f * sr || d->off_time > 0.030f * sr)))) {
            /* a nota acabou quando o ciclo medido fica 30 ms longe dela */
            /* com a nota confirmada, conta só o som dentro da banda dela:
               cordas ressoando fora da banda não seguram o som */
            d->gate = 0;
            d->closed_hz = d->note_hz > 0.0f ? d->note_hz : 0.0f;
            d->aenv.stage = d->fenv.stage = ENV_RELEASE;
        }
        if (picked && d->gate) {
            d->aenv.stage = d->fenv.stage = ENV_ATTACK;
            d->peak = d->level;
            picked = 0;
        }
        /* Volume relativo à própria nota, não ao nível absoluto da entrada:
           com uma interface que manda sinal baixo, o modo direto soava muito
           mais baixo que a mesma nota no teclado. A força (velocity) usa a
           mesma conta do modo Notas: dB acima do gate. */
        if (d->level > d->peak) {
            d->peak = d->level;
            float db_above = 20.0f * log10f(fmaxf(d->peak, 1e-9f) / gate_on);
            d->velocity = clampf((40.0f + db_above * 3.0f) / 127.0f, 0.05f, 1.0f);
        }
        float amp_env = synth_adsr_next(&d->aenv, &p->amp_env, sr);
        float fenv    = synth_adsr_next(&d->fenv, &p->filt_env, sr);
        if (d->aenv.stage == ENV_IDLE && amp_env <= 0.0f) continue; /* em silêncio */

        /* ---- modulação (mesma matriz do synth) ---- */
        float lfo  = lfo_step(&d->lfo[0], p->lfo_shape, p->lfo_rate, sr);
        float lfo2 = lfo_step(&d->lfo[1], p->lfo2_shape, p->lfo2_rate, sr);
        float lvl = clampf(d->level * 4.0f, 0.0f, 1.0f);
        float src[MOD_SRC_COUNT] = {1.0f, lfo, fenv, d->velocity, p->mod_wheel, lvl, lfo2};
        float dst[DST_COUNT] = {0};
        for (int m = 0; m < MAX_MOD_SLOTS; m++) {
            const ModSlot *s = &p->mods[m];
            if (s->source == MOD_NONE || s->amount == 0.0f) continue;
            dst[s->dest] += src[s->source] * src[s->via] * s->amount;
        }

        /* ---- OSC1: a própria onda da corda, transformada (atraso zero) ---- */
        if (rise) {
            if (d->since_edge_prev > 2.0f) d->last_gap = d->since_edge_prev;
            d->since_edge_prev = 0.0f;
        }
        d->since_edge_prev += 1.0f;
        float gap = d->last_gap > 2.0f ? d->last_gap : d->period;
        float sq = (float)d->state;
        d->sq_lp += 0.6f * (sq - d->sq_lp); /* tira a quina mais dura (aliasing) */
        float o1_shaped;
        switch (p->osc1_wave) {
        case WAVE_SINE: /* a fundamental isolada pela banda, com volume normalizado */
            o1_shaped = clampf(y / fmaxf(d->env_y, 1e-5f), -1.0f, 1.0f);
            break;
        case WAVE_SAW: /* rampa que recomeça a cada subida da onda */
            o1_shaped = 2.0f * clampf(d->since_edge_prev / gap, 0.0f, 1.0f) - 1.0f;
            break;
        case WAVE_TRIANGLE: /* quadrada integrada */
            d->tri += sq * 4.0f / gap;
            d->tri = clampf(d->tri, -1.0f, 1.0f);
            o1_shaped = d->tri;
            break;
        default:
            o1_shaped = d->sq_lp;
            break;
        }

        /* ---- osciladores medidos (OSC2 e oitavas): presos ao período ---- */
        int lk = locked(d);
        float f1  = (lk ? d->note_hz : sr / d->period) * oct_mul * exp2f(dst[DST_PITCH] / 12.0f);
        float dt1 = fminf(f1 / sr, 0.5f), dt2 = fminf(f1 * detune_mul / sr, 0.5f);
        if (edge && (!lk || d->edge_ok)) {
            /* a cada ciclo da corda, puxa a fase para o começo (com oitavas
               abaixo, a cada 2 ou 4 ciclos); só metade do erro: sem estalos */
            int every = oct >= 0 ? 1 : (1 << -oct);
            if (d->edges % every == 0) {
                float err = -d->ph1;
                if (err < -0.5f) err += 1.0f;
                d->ph1 += 0.5f * err;
                if (d->ph1 < 0.0f) d->ph1 += 1.0f;
            }
        }
        float o1_synced = synth_oscillator(p->osc1_wave, d->ph1, dt1);
        float o2 = synth_oscillator(p->osc2_wave, d->ph2, dt2);
        d->ph1 += dt1; if (d->ph1 >= 1.0f) d->ph1 -= 1.0f;
        d->ph2 += dt2; if (d->ph2 >= 1.0f) d->ph2 -= 1.0f;
        float o1_synced_r = o1_synced, o2r = o2;
        if (nu > 1) { /* uníssono: cópias soltas em volta das presas à corda */
            float e1 = 0.0f, e2 = 0.0f, e1r = 0.0f, e2r = 0.0f;
            for (int k = 1; k < nu; k++) {
                float u1 = fminf(dt1 * umul[k], 0.5f), u2 = fminf(dt2 * umul[k], 0.5f);
                float c1 = synth_oscillator(p->osc1_wave, d->uph1[k], u1);
                float c2 = synth_oscillator(p->osc2_wave, d->uph2[k], u2);
                if (stereo) {
                    e1 += pl[k] * c1; e2 += pl[k] * c2;
                    e1r += pr[k] * c1; e2r += pr[k] * c2;
                } else {
                    e1 += c1; e2 += c2;
                }
                d->uph1[k] += u1; if (d->uph1[k] >= 1.0f) d->uph1[k] -= 1.0f;
                d->uph2[k] += u2; if (d->uph2[k] >= 1.0f) d->uph2[k] -= 1.0f;
            }
            o1_synced_r = (o1_synced + e1r) * ugain;
            o2r = (o2 + e2r) * ugain;
            o1_synced = (o1_synced + e1) * ugain;
            o2 = (o2 + e2) * ugain;
        }
        /* liberados só com a nota confirmada (banda fechada em volta dela) */
        float want_sync = lk ? 1.0f : 0.0f;
        d->synced += (want_sync - d->synced) * sync_coef;
        /* começo da nota: a onda da corda (atraso zero); nota confirmada:
           o oscilador preso a ela (altura sempre certa), em 4 ms */
        float o1 = oct == 0 ? (1.0f - d->synced) * o1_shaped + d->synced * o1_synced : o1_synced * d->synced;
        float mix = clampf(p->osc_mix + dst[DST_OSC_MIX], 0.0f, 1.0f);
        float s = (1.0f - mix) * o1 + mix * o2 * d->synced;
        float sr_in = s;
        if (stereo) {
            float o1r = oct == 0 ? (1.0f - d->synced) * o1_shaped + d->synced * o1_synced_r : o1_synced_r * d->synced;
            sr_in = (1.0f - mix) * o1r + mix * o2r * d->synced;
        }
        /* a onda moldada (triângulo integrado, quadrada com ciclo irregular)
           pode ficar fora do zero */
        float s_dc = s - d->dcs_x + 0.9985f * d->dcs_y;
        d->dcs_x = s;
        d->dcs_y = s_dc;
        s = s_dc;

        /* ---- filtro (o mesmo do synth) ---- */
        float fc = clampf(p->cutoff * exp2f(dst[DST_CUTOFF]), 20.0f, sr * 0.45f);
        float g  = tanf(3.14159265f * fc / sr);
        float a1 = 1.0f / (1.0f + g * (g + k)), a2 = g * a1, a3 = g * a2;
        float v3 = s - d->ic2;
        float v1 = a1 * d->ic1 + a2 * v3;
        float v2 = d->ic2 + a2 * d->ic1 + a3 * v3;
        d->ic1 = 2.0f * v1 - d->ic1;
        d->ic2 = 2.0f * v2 - d->ic2;
        float v2r = v2;
        if (stereo) { /* o mesmo caminho no canal direito */
            float sd = sr_in - d->dcr_x + 0.9985f * d->dcr_y;
            d->dcr_x = sr_in;
            d->dcr_y = sd;
            float w3 = sd - d->ic2r;
            float w1 = a1 * d->ic1r + a2 * w3;
            v2r = d->ic2r + a2 * d->ic1r + a3 * w3;
            d->ic1r = 2.0f * w1 - d->ic1r;
            d->ic2r = 2.0f * v2r - d->ic2r;
        } else { /* acompanha: ligar o estéreo no meio não estala */
            d->ic1r = d->ic1; d->ic2r = d->ic2;
            d->dcr_x = d->dcs_x; d->dcr_y = d->dcs_y;
        }

        /* volume: envelope × dinâmica da corda (comprimida: a corda cai rápido) */
        float dyn = sqrtf(clampf(d->level / fmaxf(d->peak, 1e-9f), 0.0f, 1.0f));
        float gain_out = amp_env * dyn * (0.35f + 0.65f * d->velocity) * clampf(1.0f + dst[DST_AMP], 0.0f, 2.0f);
        float yl = tanhf(v2 * gain_out * p->volume);
        out[i] += yl;
        if (out_r) out_r[i] += stereo ? tanhf(v2r * gain_out * p->volume) : yl;
    }
}
