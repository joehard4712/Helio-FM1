/* SPDX-License-Identifier: GPL-3.0-only */
/* HELIO42: the SOLAR 42F as built in VCV Rack from AmbientModules (Neil Baumberger, GPL-3.0-or-later), on the
 * M-VAVE FM-1 under fm1-dock. Its sound engines are ported from AmbientModules' DSP; its starting sound is the
 * patch "Solar421spooky".
 *
 *   drones 1 2 4 5   Classic Solar 50: 5 sawtooth oscillators, VOLT (detune down, then cross-FM), swell/fade
 *   drones 3 6       Papa Srapa: a square modulator cross-modulating (FM/AM) a square oscillator, plus noise
 *   VCO A, VCO B     AS3340-style oscillators with ADSR, played from the upper keys
 *   LFO A -> drone 1's VOLT, LFO B -> filter L; the 3..5 step sequencer -> drone 1's pitch
 *   a 9-channel mixer -> two Polivoks filters (LP/BP) -> distortion -> master -> the Long reverb
 *
 * Panel (HB_F_PANEL; HOME held 1.5 s opens the module list, a short press goes back to the drone)
 *   white keys F3 G3 A3 B3 C4 D4   drone 1..6 on/off (latched pads), and select it
 *   black keys F#3 G#3 A#3 C#4 D#4 Solar 50: oscillator 1..5 on/off (SEL held: follows the sequencer)
 *                                  Papa Srapa: FM, AM, noise solo
 *   E4                             the selected drone's HOLD (always on)
 *   F4 .. G5                       VCO A and B (OCT- / OCT+: the keyboard's octave)
 *   SELECT / ALGORITHM / PRESETS   select a drone / its VOLT (Papa Srapa: pitch) / its level
 *   KNOB1..4                       the page's four rows; PLAY runs or stops the sequencer; SAVE keeps the sound
 *   EDIT  the drone's other controls (2 pages)  FX  reverb  GLO  filters, filter mod, distortion (3)
 *   LFO   LFO A and B, the joystick (2)          ENV VCO levels and pans  ARP VCO A, A env, VCO B, B env (4)
 *   SEQ   the 5 steps, pulser rate, stages (2)
 *
 * Floats with the chip's FPU (module.cfg: -mcpu=r3 -mfprev1 -ffp-contract=off); no libm. */
#include "hb_module.h"

static const hb_host_t *H;

#define SR 44100.0f
#define SUB 16u                     /* frames per control step (filter coefficients) */
/* ------------------------------------------------------------------ small maths, no libm */

typedef union { float f; uint32_t u; } fu_t;

static float clampf(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }

static float exp2f_(float x)                    /* 2^x, ~1e-6 relative, for |x| < 60 */
{
    fu_t s;
    int32_t n;
    float a, p;
    x = clampf(x, -60.0f, 60.0f);
    n = (int32_t)(x + (x < 0.0f ? -0.5f : 0.5f));
    a = (x - (float)n) * 0.69314718f;
    p = 1.0f + a * (1.0f + a * (0.5f + a * (0.16666667f + a * (0.041666668f + a * (0.0083333338f + a * 0.0013888889f)))));
    s.u = (uint32_t)(n + 127) << 23;
    return p * s.f;
}

static float log2f_(float x)                    /* log2(x), x > 0, ~1e-5 */
{
    fu_t u;
    int32_t e;
    float m, z, q;
    if (x < 1e-30f) x = 1e-30f;
    u.f = x;
    e = (int32_t)(u.u >> 23) - 127;
    u.u = (u.u & 0x7FFFFFu) | 0x3F800000u;
    m = u.f;
    if (m > 1.41421356f) { m *= 0.5f; e++; }
    z = (m - 1.0f) / (m + 1.0f);
    q = z * z;
    return (float)e + 2.8853901f * z * (1.0f + q * (0.33333333f + q * (0.2f + q * (0.14285714f + q * 0.11111111f))));
}

static float sin_q(float a)                     /* sin(a) for 0 <= a <= pi/2 */
{
    float q = a * a;
    return a * (1.0f + q * (-0.16666667f + q * (0.0083333338f + q * (-0.00019841270f + q * 2.7557319e-6f))));
}

static float tan_w(float w)                     /* tan(w), 0 <= w < pi/2 */
{
    float c = sin_q(1.5707964f - w);
    return sin_q(w) / (c < 1e-6f ? 1e-6f : c);
}

static float soft_clip(float x)                 /* a tanh-like curve */
{
    float x2;
    if (x > 3.0f) return 1.0f;
    if (x < -3.0f) return -1.0f;
    x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

static float sine_ph(uint32_t ph)               /* one cycle over 2^32, -1..1 (refined parabola) */
{
    float x = (float)((int32_t)ph >> 8) * (1.0f / 8388608.0f);
    float ax = x < 0.0f ? -x : x;
    float y = 4.0f * x * (1.0f - ax);
    float ay = y < 0.0f ? -y : y;
    return y + 0.225f * (y * ay - y);
}

static uint32_t rng = 0x2545F491u;
static float rand01(void)
{
    rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
    return (float)(int32_t)(rng >> 8) * (1.0f / 16777216.0f);
}

/* ------------------------------------------------------------------ the reverb: a big hall
 * Pre-delay -> 4 series allpass diffusers -> an 8-line feedback delay network (orthonormal
 * Hadamard mixing, a low-pass in every line, slow modulation of every line's length against
 * metallic ringing). Decay is set as a time (T60, up to 60 s); the input is scaled with the
 * loop gain so long tails do not build up louder than short ones. About 190 KB of float memory. */

#define RV_N 8u
#define RV_MOD 24u                                  /* max modulation, samples */
static const uint16_t RV_LEN[RV_N] = {3011, 3527, 4129, 4813, 5501, 6143, 6959, 7907};   /* at SIZE 100 % */
static const uint16_t RV_AP[4] = {211, 157, 563, 409};
static const float RV_APG[4] = {0.75f, 0.75f, 0.625f, 0.625f};
#define RV_PRE 3000u                                /* max pre-delay, 68 ms */
#define RV_LINE_TOTAL (3011u + 3527u + 4129u + 4813u + 5501u + 6143u + 6959u + 7907u + RV_N * (RV_MOD + 4u))
#define RV_AP_TOTAL (211u + 157u + 563u + 409u)

static float rv_line[RV_LINE_TOTAL], rv_ap[RV_AP_TOTAL], rv_pre[RV_PRE];
static uint32_t rv_base[RV_N], rv_cap[RV_N], rv_w[RV_N], rv_apbase[4], rv_api[4], rv_prew;
static float rv_lp[RV_N], rv_ph[RV_N];
static volatile float rv_decay = 7.6f, rv_size = 0.77f, rv_tone = 0.48f, rv_mix = 1.0f;   /* Surge Reverb 1 "Long 1" as in the patch */

static float sqrt_(float x)                         /* x >= 0 */
{
    fu_t u;
    uint32_t i;
    float y;
    if (x <= 0.0f) return 0.0f;
    u.f = x;
    u.u = (u.u >> 1) + 0x1FC00000u;
    y = u.f;
    for (i = 0; i < 3u; i++) y = 0.5f * (y + x / y);
    return y;
}

static void rv_init(void)
{
    uint32_t i, at = 0;
    for (i = 0; i < RV_N; i++) {
        rv_base[i] = at;
        rv_cap[i] = RV_LEN[i] + RV_MOD + 4u;
        at += rv_cap[i];
        rv_w[i] = 0;
        rv_lp[i] = 0.0f;
        rv_ph[i] = (float)i * 0.137f;               /* spread the modulation phases */
    }
    for (i = 0; i < RV_LINE_TOTAL; i++) rv_line[i] = 0.0f;
    for (i = 0, at = 0; i < 4u; i++) { rv_apbase[i] = at; rv_api[i] = 0; at += RV_AP[i]; }
    for (i = 0; i < RV_AP_TOTAL; i++) rv_ap[i] = 0.0f;
    for (i = 0; i < RV_PRE; i++) rv_pre[i] = 0.0f;
    rv_prew = 0;
}

/* in: dry stereo, n frames (interleaved floats); adds the wet signal into it */
/* the reverb runs at half the sample rate (its damping keeps the tail far below 11 kHz): pairs of frames in,
 * one step of the network, then the two output frames interpolated */
static float rv_ol, rv_or;
static void rv_process(float *lr, uint32_t n)
{
    float g[RV_N], dlen[RV_N], rfr[RV_N], dmp, mix = rv_mix, inj, gsum = 0.0f, size = clampf(rv_size, 0.5f, 1.0f);
    float t60 = clampf(rv_decay, 0.3f, 60.0f);
    uint32_t i, k, roff[RV_N], pre = (uint32_t)(size * (float)(RV_PRE / 2u - 1u));
    static uint32_t tick;
    if (mix <= 0.0f) return;

    dmp = 1.0f - exp2f_(-6.2831853f * 1000.0f * exp2f_(clampf(rv_tone, 0.0f, 1.0f) * 4.0f) / (0.5f * SR) * 1.442695f);
    for (k = 0; k < RV_N; k++) {
        float len = (float)RV_LEN[k] * size * 0.5f, ph = rv_ph[k];  /* in half-rate samples */
        g[k] = exp2f_(-9.9657843f * len / (t60 * 0.5f * SR));   /* 10^(-3 len / (T60 fs)) */
        gsum += g[k] * g[k];
        ph += (0.07f + 0.023f * (float)k) * (float)n / SR;       /* 0.07 .. 0.23 Hz */
        if (ph >= 1.0f) ph -= 1.0f;
        rv_ph[k] = ph;
        dlen[k] = len + (float)(RV_MOD / 4u) * (1.0f + sine_ph((uint32_t)(int32_t)(ph * 4294967296.0f - 2147483648.0f) + 0x80000000u));
        roff[k] = (uint32_t)dlen[k] + 1u;                       /* the read point, w - dlen = (w - roff) + rfr: */
        rfr[k] = (float)roff[k] - dlen[k];                      /* the whole block reads at the same fraction */
    }
    inj = 0.35f * sqrt_(1.0f - gsum * (1.0f / (float)RV_N));     /* equal loudness at any decay */

    for (i = 0; i + 1u < n; i += 2u) {
        float x = (lr[2u * i] + lr[2u * i + 1u] + lr[2u * i + 2u] + lr[2u * i + 3u]) * 0.25f, y[RV_N], a, b, c, d2, wl, wr;
        uint32_t r;
        /* pre-delay */
        rv_pre[rv_prew] = x;
        r = rv_prew + RV_PRE / 2u - pre; if (r >= RV_PRE / 2u) r -= RV_PRE / 2u;
        x = rv_pre[r];
        if (++rv_prew >= RV_PRE / 2u) rv_prew = 0;
        /* diffusion: 4 allpasses */
        for (k = 0; k < 4u; k++) {
            float *buf = &rv_ap[rv_apbase[k]], dd = buf[rv_api[k]], w = x - RV_APG[k] * dd;
            buf[rv_api[k]] = w;
            x = dd + RV_APG[k] * w;
            if (++rv_api[k] >= RV_AP[k] / 2u) rv_api[k] = 0;
        }
        x *= inj;
        x += (tick++ & 1u) ? 1e-15f : -1e-15f;                    /* keeps the tail out of denormals */
        /* read the 8 lines (interpolated), damp */
        for (k = 0; k < RV_N; k++) {
            float *buf = &rv_line[rv_base[k]], s0, s1;
            uint32_t ip = rv_w[k] >= roff[k] ? rv_w[k] - roff[k] : rv_w[k] + rv_cap[k] - roff[k];
            s0 = buf[ip];
            s1 = buf[ip + 1u < rv_cap[k] ? ip + 1u : 0u];
            s0 += rfr[k] * (s1 - s0);
            rv_lp[k] += (s0 - rv_lp[k]) * dmp;
            y[k] = rv_lp[k];
        }
        /* the stereo outputs: two orthogonal sign patterns */
        wl = y[0] - y[1] + y[2] - y[3] + y[4] - y[5] + y[6] - y[7];
        wr = y[0] + y[1] - y[2] - y[3] + y[4] + y[5] - y[6] - y[7];
        /* feedback: gains, then the 8x8 Hadamard (3 butterfly stages), normalised */
        for (k = 0; k < RV_N; k++) y[k] *= g[k];
        for (k = 0; k < RV_N; k += 2u) { a = y[k]; b = y[k + 1u]; y[k] = a + b; y[k + 1u] = a - b; }
        for (k = 0; k < RV_N; k += 4u) {
            a = y[k]; b = y[k + 1u]; c = y[k + 2u]; d2 = y[k + 3u];
            y[k] = a + c; y[k + 1u] = b + d2; y[k + 2u] = a - c; y[k + 3u] = b - d2;
        }
        for (k = 0; k < 4u; k++) { a = y[k]; b = y[k + 4u]; y[k] = a + b; y[k + 4u] = a - b; }
        for (k = 0; k < RV_N; k++) {
            float *buf = &rv_line[rv_base[k]];
            buf[rv_w[k]] = y[k] * 0.35355339f + ((k & 1u) ? -x : x);
            if (++rv_w[k] >= rv_cap[k]) rv_w[k] = 0;
        }
        wl *= 0.7f * mix; wr *= 0.7f * mix;                        /* MIX crossfades, as Surge's */
        lr[2u * i] = lr[2u * i] * (1.0f - mix) + 0.5f * (rv_ol + wl);
        lr[2u * i + 1u] = lr[2u * i + 1u] * (1.0f - mix) + 0.5f * (rv_or + wr);
        lr[2u * i + 2u] = lr[2u * i + 2u] * (1.0f - mix) + wl;
        lr[2u * i + 3u] = lr[2u * i + 3u] * (1.0f - mix) + wr;
        rv_ol = wl; rv_or = wr;
    }
}

static int32_t roundi(float x) { return (int32_t)(x + (x < 0.0f ? -0.5f : 0.5f)); }

static float fast_tanh(float x) { x = clampf(x, -3.0f, 3.0f); return x * (27.0f + x * x) / (27.0f + 9.0f * x * x); }
static float env_lambda(float k) { return 1.0f / (0.001f * exp2f_(13.872675f * clampf(k, 0.0f, 1.0f))); }   /* 1 ms .. 15 s */
static float pow06(float x) { return x <= 0.0f ? 0.0f : exp2f_(0.6f * log2f_(x)); }
static float blep(float t, float dt)            /* polyBLEP for a step at t = 0 */
{
    float u;
    if (t < dt) { u = t / dt; return u + u - u * u - 1.0f; }
    if (t > 1.0f - dt) { u = (t - 1.0f) / dt; return u * u + u + u + 1.0f; }
    return 0.0f;
}
static float frac(float x) { return x - (float)(int32_t)x; }    /* x >= 0 */
static uint32_t ph32(float p) { return (uint32_t)(int32_t)(p * 4294967296.0f - 2147483648.0f) + 0x80000000u; }   /* 0..1 -> 2^32 */
#define OUT_GAIN 1.25f
static float exp2_fm(float x)                  /* 2^x for |x| <= 2, cheap (FM): a cubic on x/2, squared, ~1e-4 */
{
    float h = 0.5f * x, y = 1.0f + h * (0.6931472f + h * (0.2402265f + h * 0.0555041f));
    return y * y;
}
static float exp2_fm1(float x)                 /* 2^x for |x| <= 1, cheaper still: one cubic, ~0.3 % (FM depth) */
{
    return 1.0f + x * (0.6954976f + x * (0.2468074f + x * 0.0523843f));
}
#define FREQ_C4 261.62558f

/* ------------------------------------------------------------------ the voices (from AmbientModules, GPL-3.0) */

/* Classic Solar 50 drone: 5 saws, VOLT: 0..50 % detunes all down (to 2 octaves), 50..100 % adds cross-FM */
#define NS50 5u
typedef struct {
    volatile float freq[NS50];      /* octaves from C4 (-8..4) */
    volatile uint8_t act[NS50], mod[NS50], hold;
    volatile float atten, att, rel, volt;   /* atten -1..1, att/rel knob 0..1, volt 0..1 */
    float ph[NS50], prev[NS50], held[NS50], env;
} s50_t;

/* Papa Srapa: a square modulator (1 Hz .. C4, divided) cross-modulating a square oscillator, plus noise */
typedef struct {
    volatile float rate, pitch, mod, div, noise, att, rel;   /* rate 0..1, pitch octaves from C4 (-4..3.33) */
    volatile uint8_t fm, am, nonly, hold;
    float mph, mfast, mslow, msm, aph, afast, aslow, asm_, env;
    uint32_t ns;
} ps_t;

/* AS3340-style VCO with ADSR */
typedef struct {
    volatile int32_t wave;          /* 0 sine 1 triangle 2 inverted saw 3 square 4 saw morph 5 sine-saw morph */
    volatile float tune, shape, a, d, s, r;
    volatile uint8_t sub, oct3;
    float ph, subv, env;
    uint32_t stage;                 /* 0 idle 1 attack 2 decay/sustain 3 release */
} vco_t;

/* the drones as the SOLAR 42F numbers them: 1 2 4 5 Solar 50, 3 6 Papa Srapa */
#define ND 6u
static const uint8_t KIND[ND] = {0, 0, 1, 0, 0, 1};     /* 0: Solar 50, 1: Papa Srapa */
static const uint8_t IDX[ND] = {0, 1, 0, 2, 3, 1};      /* which s50/ps */
static s50_t s50[4];
static ps_t ps[2];
static vco_t vco[2];
static volatile uint8_t gate[ND];               /* the drone keys (latched pads) */
static volatile int32_t kb_note = -1, kb_oct;   /* the VCOs' key (MIDI note), keyboard octave */
static volatile uint32_t kb_gate;
/* LFOs, sequencer, joystick */
static volatile float lfo_rate[2] = {-8.0f, -2.227f}, lfo_wave[2] = {0.0f, 0.472f};   /* rate: octaves from 1 Hz */
static float lfo_ph[2];
static volatile float sq_cv[5] = {0.557f, 0.5f, 0.55f, 0.677f, 0.8f}, sq_rate = 1.87f;
static volatile int32_t sq_stages = 5;
static volatile uint32_t sq_run = 1, sq_pos;
static float sq_ph;
static volatile float joy_x, joy_y;             /* -1..1 (+-5 V) */
/* the 9-channel mixer: D1 D2 D3 VCOA (EXT) VCOB D4 D5 D6 */
#define NMIX 9u
static volatile float mx_vol[NMIX] = {0.8f, 0.8f, 0.521f, 0.8f, 0.821f, 0.87f, 0.341f, 0.8f, 0.8f};
static volatile float mx_pan[NMIX] = {0.331f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, -0.43f, 0.0f, 0.0f};
static const uint8_t MIX_CH[ND] = {0, 1, 2, 6, 7, 8};   /* drone -> mixer channel */
/* the dual Polivoks filter, distortion, master */
static volatile float f_freq[2] = {0.769f, 0.509f}, f_res[2] = {0.75f, 0.897f}, f_mod[2] = {0.955f, 0.472f};
static volatile uint8_t f_bp[2], f_link;
static volatile float d_gain = 0.0f, d_blend = 0.367f, f_master = 0.519f;
static float fl_low[2], fl_band[2];
static volatile uint32_t load_pct;

static void s50_defaults(s50_t *v)
{
    uint32_t i;
    for (i = 0; i < NS50; i++) { v->freq[i] = -1.0f; v->act[i] = i == 0u; v->mod[i] = i == 0u; }
    v->atten = 1.0f; v->att = 0.4f; v->rel = 0.6f; v->volt = 0.0f; v->hold = 0;
}

/* one block of a Solar 50 drone, added (mono) into out; cv in octaves, voltcv 0..1.
 * ph[] runs half a cycle ahead of the original's phase, so the saw's edge (at 0.5 there) is the wrap here.
 * The polyBLEP is applied at the wrap only: the output runs one sample late (held[]), so the sample before
 * the edge gets its share (-t^2) then. The cross-FM rate is updated every second sample. */
static uint32_t s50_block(s50_t *v, uint32_t g, float cv, float voltcv, float *out, uint32_t n)
{
    float volt = clampf(v->volt + voltcv, 0.0f, 1.0f);
    float det = -2.0f * clampf(volt * 2.0f, 0.0f, 1.0f), fma = clampf((volt - 0.5f) * 2.0f, 0.0f, 1.0f);
    float al = env_lambda(v->att) / SR, rl = env_lambda(v->rel) / SR, env = v->env;
    float base[NS50], dt[NS50], ph[NS50], prev[NS50], hd[NS50], inv;
    uint32_t i, j, on = g || v->hold, idx[NS50], na = 0;
    if (!on && env <= 0.0f) return 0;
    for (i = 0; i < NS50; i++) {
        if (!v->act[i]) continue;                               /* an oscillator that is off costs nothing */
        base[na] = clampf(FREQ_C4 * exp2f_(v->freq[i] + (v->mod[i] ? cv * v->atten : 0.0f) + det), 0.0f, 19800.0f) / SR;
        dt[na] = base[na];
        ph[na] = v->ph[i];
        prev[na] = v->prev[i];
        hd[na] = v->held[i];
        idx[na++] = i;
    }
    inv = na > 1u ? fma / (float)(na - 1u) : 0.0f;              /* cross-FM: the average of the other active saws */
    for (j = 0; j < n; j++) {
        float tgt = on ? 1.01f : -0.01f, y, mix = 0.0f;
        y = env + (tgt - env) * (tgt > env ? al : rl);
        env = clampf(y == env ? tgt : y, 0.0f, 1.0f);
        if (inv > 0.0f && !(j & 1u)) {
            float tot = 0.0f;
            for (i = 0; i < na; i++) tot += prev[i];
            for (i = 0; i < na; i++) { float d = base[i] * exp2_fm1(inv * (tot - prev[i])); dt[i] = d > 0.45f ? 0.45f : d; }
        }
        for (i = 0; i < na; i++) {
            float q = ph[i] + dt[i], saw;
            if (q >= 1.0f) {
                float t;
                q -= 1.0f;
                t = q / dt[i];                                  /* 0..1: how far past the edge */
                saw = 2.0f * q - 1.0f;
                mix += hd[i] - t * t;
                hd[i] = saw - (t + t - t * t - 1.0f);
            } else {
                saw = 2.0f * q - 1.0f;
                mix += hd[i];
                hd[i] = saw;
            }
            ph[i] = q;
            prev[i] = saw;
        }
        out[j] += mix * 0.2f * env;                             /* "fixed sum / 5" */
    }
    for (i = 0; i < na; i++) { v->ph[idx[i]] = ph[i]; v->prev[idx[i]] = prev[i]; v->held[idx[i]] = hd[i]; }
    v->env = env;
    return 1;
}

static float ps_noise(uint32_t *s) { uint32_t x = *s; x ^= x << 13; x ^= x >> 17; x ^= x << 5; *s = x; return (float)(int32_t)x / 2147483648.0f; }

/* the Papa Srapa square: a rounded, asymmetric, level-falling square (PapaSrapaRamp::shape) */
static float ps_shape(float *fast, float *slow, float *sm, float ph, float lvl, float dt, float duty, float slowc)
{
    const float FASTC = 0.27757f, SMC = 0.67740f;           /* 1 - exp(-1/(SR tau)), tau 70 us, 20 us */
    float target = ph < duty ? (1.0f - duty) * 2.0f : duty * -2.0f, fall = ph - duty, b;
    if (fall < 0.0f) fall += 1.0f;
    target += blep(ph, dt) - blep(fall, dt);
    *fast += (target - *fast) * FASTC;
    *slow += (target - *slow) * slowc;
    b = clampf((0.3f * *fast + 0.7f * *slow) * 2.0f, -1.0f, 1.0f);
    *sm += (b - *sm) * SMC;
    return *sm * lvl;                                       /* 235 / (235 + hz) */
}
static float ps_duty(float hz) { return 0.5f + 0.32f * exp2f_(-1.442695f * hz / 720.0f); }
static float ps_slowc(float hz) { return 1.0f - exp2f_(-1.442695f * clampf(hz, 1e-3f, 2e4f) / (1.5f * SR)); }

static uint32_t ps_block(ps_t *v, uint32_t g, float *out, uint32_t n)
{
    float al = env_lambda(v->att) / SR, rl = env_lambda(v->rel) / SR, env = v->env;
    float mhz = exp2f_(8.0314f * pow06(clampf(v->rate, 0.0f, 1.0f))) / (1.0f + clampf(v->div, 0.0f, 1.0f) * 7.0f);
    float md = clampf(v->mod, 0.0f, 1.0f), fmd = md * md * md, nz = v->noise;
    float mduty = ps_duty(mhz), mslowc = ps_slowc(mhz), mdt = mhz / SR, mlvl = 235.0f / (235.0f + mhz);
    float ahz0 = FREQ_C4 * exp2f_(clampf(v->pitch, -4.0f, 3.3334f)), aduty = ps_duty(ahz0), aslowc = ps_slowc(ahz0), alvl = 235.0f / (235.0f + ahz0), flvl = alvl;
    uint32_t j, on = g || v->hold, fm = v->fm, am = v->am, no = v->nonly;
    if (!on && env <= 0.0f) return 0;
    for (j = 0; j < n; j++) {
        float tgt = on ? 1.01f : -0.01f, y, m, x, ahz, adt;
        y = env + (tgt - env) * (tgt > env ? al : rl);
        env = clampf(y == env ? tgt : y, 0.0f, 1.0f);
        v->mph += mdt;
        if (v->mph >= 1.0f) v->mph -= 1.0f;
        m = ps_shape(&v->mfast, &v->mslow, &v->msm, v->mph, mlvl, mdt, mduty, mslowc);
        if (no) x = ps_noise(&v->ns);
        else {
            ahz = fm ? clampf(ahz0 * exp2_fm(m * fmd * 2.0f), 0.0f, 19800.0f) : ahz0;
            adt = ahz * (1.0f / SR);
            v->aph += adt;
            if (v->aph >= 1.0f) v->aph -= 1.0f;
            if (fm) flvl *= 2.0f - (1.0f + ahz * (1.0f / 235.0f)) * flvl;   /* 235 / (235 + hz): a Newton step a sample */
            x = ps_shape(&v->afast, &v->aslow, &v->asm_, v->aph, fm ? flvl : alvl, adt, aduty, aslowc);
            if (am) x *= 1.0f - md * 0.5f * (1.0f - m);
            if (nz > 0.0f) x += ps_noise(&v->ns) * nz;
        }
        out[j] += x * env;
    }
    v->env = env;
    return 1;
}

static float vco_wave(const vco_t *v, float p, float dt, float sh)
{
    switch (v->wave) {
    case 0: return sine_ph(ph32(p));
    case 1: return p < 0.5f ? 4.0f * p - 1.0f : 3.0f - 4.0f * p;
    case 2: return 1.0f - 2.0f * p + blep(p, dt);                  /* inverted saw: a step up at the wrap */
    case 3: {
        float duty = clampf(sh, 0.0f, 1.0f), e, sq;
        e = clampf((duty > 0.5f ? duty - 0.98f : 0.02f - duty) / 0.02f, 0.0f, 1.0f);
        sq = (p < duty ? 1.0f : -1.0f) + blep(p, dt) - blep(frac(p - duty + 1.0f), dt);
        return sq - e * e * (3.0f - 2.0f * e) * (2.0f * duty - 1.0f);
    }
    case 4: {
        float bp = clampf(1.0f - sh, 0.001f, 0.999f);
        return p < bp ? -1.0f + 2.0f * p / bp : 1.0f - 2.0f * (p - bp) / (1.0f - bp);
    }
    default: {
        float sp = frac(p + 0.25f), sine = sine_ph(ph32(p));
        float saw = 2.0f * sp - 1.0f - blep(sp, dt);
        return (1.0f - sh) * sine + sh * saw;
    }
    }
}

static uint32_t vco_block(vco_t *v, float *out, uint32_t n)
{
    float al = env_lambda(v->a) / SR, dl = env_lambda(v->d) / SR, rl = env_lambda(v->r) / SR;
    float sus = clampf(v->s, 0.0f, 1.0f), env = v->env, hz, dt, sh = v->shape;
    uint32_t j, g = kb_gate, sub = v->sub;
    if (g && v->stage == 0u) v->stage = 1u;
    if (!g && (v->stage == 1u || v->stage == 2u)) v->stage = 3u;
    if (!v->stage) return 0;
    hz = FREQ_C4 * exp2f_((float)(kb_note - 60) * (1.0f / 12.0f) + v->tune);
    if (v->oct3) hz *= 8.0f;
    dt = clampf(hz, 0.0f, 19800.0f) / SR;
    for (j = 0; j < n; j++) {
        float x;
        if (v->stage == 1u) { env += (1.01f - env) * al; if (env >= 1.0f) { env = 1.0f; v->stage = 2u; } }
        else if (v->stage == 2u) env += (sus - env) * dl;
        else { env += (-0.01f - env) * rl; if (env <= 0.0f) { env = 0.0f; v->stage = 0u; } }
        v->ph += dt;
        if (v->ph >= 1.0f) { v->ph -= 1.0f; v->subv = -v->subv; if (v->subv == 0.0f) v->subv = 1.0f; }
        x = vco_wave(v, v->ph, dt, sh);
        if (sub) x = 0.5f * (x + v->subv);
        out[j] += x * env;
    }
    v->env = env;
    return 1;
}

/* the Polivoks filter: a saturating state-variable filter, self-oscillating near the top */
static float pv_f[2], pv_damp[2];
static void pv_coef(uint32_t k, float hz, float res)
{
    float d = 2.0f + (-0.1f - 2.0f) * clampf(res, 0.0f, 1.0f), fmax, fc, x, x2, f;
    fmax = 0.5f * (sqrt_(d * d + 8.0f) - d);
    if (fmax > 1.0f) fmax = 1.0f;
    fc = clampf(hz, 5.0f, SR / 6.0f);
    x = 3.14159265f * fc / SR; x2 = x * x;
    f = 2.0f * x * (1.0f - x2 / 6.0f * (1.0f - x2 / 20.0f * (1.0f - x2 / 42.0f)));
    pv_f[k] = f < fmax ? f : fmax;
    pv_damp[k] = d;
}
static float pv_tick(uint32_t k, float in)
{
    float fb, high;
    if (pv_damp[k] < 0.0f && fl_band[k] == 0.0f && fl_low[k] == 0.0f) fl_band[k] = 1e-4f;
    fb = fast_tanh(fl_band[k]);
    fl_low[k] += pv_f[k] * fl_band[k];
    high = in - fl_low[k] - pv_damp[k] * fb - 0.5f * (fl_band[k] - fb);
    fl_band[k] += pv_f[k] * high;
    if (!(fl_low[k] + fl_band[k] < 1e6f && fl_low[k] + fl_band[k] > -1e6f)) { fl_low[k] = 0.0f; fl_band[k] = 0.0f; }
    return f_bp[k] ? fl_band[k] : fl_low[k];
}

static float lfo_val(uint32_t k, uint32_t n)    /* 0..1, triangle..square */
{
    float p = lfo_ph[k] + exp2f_(clampf(lfo_rate[k], -8.0f, 10.0f)) * (float)n / SR, tri, sq;
    p -= (float)(int32_t)p;
    lfo_ph[k] = p;
    sq = p < 0.5f ? 1.0f : 0.0f;
    tri = 1.0f - (2.0f * p - 1.0f < 0.0f ? 1.0f - 2.0f * p : 2.0f * p - 1.0f);
    return lfo_wave[k] * sq + (1.0f - lfo_wave[k]) * tri;
}

static void render(int32_t *out, uint32_t n)
{
    static float bus[NMIX][256], lr[512];
    static uint32_t sq_hi;
    uint32_t t0 = H->ticks(), d, i, j, k, len;
    float la, lb, seqcv, gl[NMIX], gr[NMIX], drive = 1.0f + d_gain * 19.0f, dist = d_blend;
    if (n > 256u) n = 256u;
    uint32_t used[NMIX], live[NMIX], nl = 0;
    for (k = 0; k < NMIX; k++) used[k] = 0;

    la = lfo_val(0, n) * 5.0f;                              /* the LFOs: 0..5 V */
    lb = lfo_val(1, n) * 5.0f;
    len = sq_stages < 3 ? 3u : sq_stages > 5 ? 5u : (uint32_t)sq_stages;
    if (sq_run) {                                           /* the sequencer: a 50 % square pulser */
        uint32_t hi;
        sq_ph += exp2f_(clampf(sq_rate, -4.3219f, 6.0f)) * (float)n / SR;
        sq_ph -= (float)(int32_t)sq_ph;
        hi = sq_ph < 0.5f;
        if (hi && !sq_hi) sq_pos = sq_pos + 1u >= len ? 0u : sq_pos + 1u;
        sq_hi = hi;
    }
    if (sq_pos >= len) sq_pos = 0;
    seqcv = clampf(sq_cv[sq_pos], 0.0f, 1.0f) * 5.0f;       /* 0..5 V, 1 V/octave */

    for (d = 0; d < ND; d++) {                              /* the patch: seq CV and LFO A on drone 1, joystick Y on VOLT */
        float *b = bus[MIX_CH[d]];
        for (i = 0; i < n; i++) b[i] = 0.0f;
        if (KIND[d]) used[MIX_CH[d]] = ps_block(&ps[IDX[d]], gate[d], b, n);
        else used[MIX_CH[d]] = s50_block(&s50[IDX[d]], gate[d], d == 0u ? seqcv : 0.0f, (d == 0u ? la * 0.1f : 0.0f) + joy_y * 0.5f, b, n);
    }
    for (i = 0; i < n; i++) bus[3][i] = bus[5][i] = 0.0f;
    used[3] = vco_block(&vco[0], bus[3], n);
    used[5] = vco_block(&vco[1], bus[5], n);
    for (k = 0; k < NMIX; k++) if (used[k] && mx_vol[k] > 0.0f) live[nl++] = k;

    for (k = 0; k < NMIX; k++) {                            /* constant-power pan */
        float a = (clampf(mx_pan[k], -1.0f, 1.0f) + 1.0f) * 0.78539816f, vol = clampf(mx_vol[k], 0.0f, 1.0f);
        uint32_t ph = (uint32_t)(int32_t)(a * (4294967296.0f / 6.2831853f));
        gl[k] = vol * sine_ph(ph + 0x40000000u);
        gr[k] = vol * sine_ph(ph);
    }
    for (i = 0; i < n; i += SUB) {                          /* the filters: LFO B on L, joystick X on both */
        float ml = f_mod[0] * 5.0f * lb * 0.1f + joy_x * 2.5f, mr = joy_x * 2.5f, fl, fr;
        fl = 20.0f * exp2f_(9.965784f * f_freq[0] + ml);
        fr = f_link ? fl : 20.0f * exp2f_(9.965784f * f_freq[1] + mr);
        pv_coef(0, fl, f_res[0]);
        pv_coef(1, fr, f_res[1]);
        for (j = i; j < i + SUB && j < n; j++) {
            float sl = 0.0f, sr = 0.0f, yl, yr;
            for (k = 0; k < nl; k++) { float x = bus[live[k]][j]; sl += x * gl[live[k]]; sr += x * gr[live[k]]; }
            yl = pv_tick(0, sl);
            yr = pv_tick(1, sr);
            yl = yl * (1.0f - dist) + fast_tanh(yl * drive) * dist;
            yr = yr * (1.0f - dist) + fast_tanh(yr * drive) * dist;
            lr[2u * j] = yl * f_master;
            lr[2u * j + 1u] = yr * f_master;
        }
    }
    rv_process(lr, n);                                      /* the Long reverb on the insert */
    for (j = 0; j < 2u * n; j++) {
        int32_t s = out[j] + (int32_t)(soft_clip(lr[j] * OUT_GAIN) * 30000.0f);
        out[j] = s > 32767 ? 32767 : s < -32767 ? -32767 : s;
    }
    load_pct = (H->ticks() - t0) * 100u / (5805u * 24u);
}
static char *put_s(char *p, const char *s) { while (*s) *p++ = *s++; *p = 0; return p; }
static char *put_u(char *p, uint32_t v)
{
    char t[10];
    uint32_t n = 0;
    do { t[n++] = (char)('0' + v % 10u); v /= 10u; } while (v);
    while (n) *p++ = t[--n];
    *p = 0;
    return p;
}
static char *put_i(char *p, int32_t v)          /* with its sign: "+3", "-1", "0" */
{
    if (v > 0) *p++ = '+';
    if (v < 0) { *p++ = '-'; v = -v; }
    return put_u(p, (uint32_t)v);
}
static const char *const NOTE_NAME[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
static char *put_note(char *p, int32_t n)
{
    if (n < 0) n = 0;
    p = put_s(p, NOTE_NAME[(uint32_t)n % 12u]);
    return put_u(p, (uint32_t)(n / 12 - 1));
}
static char *put_cents(char *p, float semis)     /* +7.02 st -> "+7.02" */
{
    int32_t c = roundi(semis * 100.0f), a = c < 0 ? -c : c;
    *p++ = c < 0 ? '-' : '+';
    p = put_u(p, (uint32_t)(a / 100));
    *p++ = '.';
    *p++ = (char)('0' + a / 10 % 10);
    *p++ = (char)('0' + a % 10);
    *p = 0;
    return p;
}
static char *put_fix(char *p, float v, uint32_t dec)   /* v with dec decimals (0..2) */
{
    uint32_t sc = dec == 2u ? 100u : dec == 1u ? 10u : 1u, a;
    int32_t r = roundi(v * (float)sc);
    if (r < 0) { *p++ = '-'; r = -r; }
    a = (uint32_t)r;
    p = put_u(p, a / sc);
    if (dec) {
        *p++ = '.';
        if (dec == 2u) *p++ = (char)('0' + a / 10u % 10u);
        *p++ = (char)('0' + a % 10u);
        *p = 0;
    }
    return p;
}
static int32_t slen(const char *s) { int32_t n = 0; while (s[n]) n++; return n; }

#define C_BLK  HB_RGB(0, 0, 0)
#define C_WHT  HB_RGB(255, 255, 255)
#define C_UNIT HB_RGB(190, 190, 190)
#define C_TRK  HB_RGB(55, 55, 55)
#define C_DIM  HB_RGB(90, 90, 90)
#define C_SUN  HB_RGB(255, 170, 40)
#define C_REC  HB_RGB(255, 50, 50)
#define FW_S 8                                  /* the fonts are fixed width: 8 and 16 px */
#define FW_L 16

static int32_t cy, ch;                          /* the strip being drawn: its top (screen y) and height */
static void R(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t c)   /* a rectangle, clipped to the strip */
{
    int32_t y0 = y < cy ? cy : y, y1 = y + h > cy + ch ? cy + ch : y + h;
    if (w > 0 && y1 > y0) H->cv_rect(x, y0 - cy, w, y1 - y0, c);
}
static void T(int32_t x, int32_t y, uint32_t big, const char *s, uint16_t c)   /* text, if it is in the strip */
{
    if (y >= cy && y + (big ? 32 : 16) <= cy + ch) H->cv_text(x, y - cy, big, s, c);
}


/* ------------------------------------------------------------------ the sound as saved (main loop) */

typedef struct {
    uint32_t magic;
    int16_t s50f[4][NS50];          /* oscillator pitch, 1/1000 octave */
    int16_t psp[2];                 /* Papa Srapa pitch, 1/1000 octave */
    uint16_t ffreq[2];              /* filter knob, 1/65535 */
    uint8_t s50b[4][7];             /* active bits, mod bits, hold, atten, attack, release, volt */
    uint8_t psb[2][10];             /* rate, depth, divider, noise, attack, release, fm, am, noise only, hold */
    uint8_t vcb[2][9];              /* wave, tune, shape, a, d, s, r, sub, oct+3 */
    int8_t lfor[2];                 /* LFO rates, 1/10 octave */
    uint8_t lfow[2];
    uint8_t sqcv[5], sqst, sqrun;
    int8_t sqr;                     /* pulser rate, 1/10 octave */
    int8_t joy[2];
    uint8_t mvol[NMIX];
    int8_t mpan[NMIX];
    uint8_t fres[2], fmod[2], fbp[2], flink, dgain, dblend, fmaster;
    uint8_t rv[4];                  /* decay (1/4 s), size, tone, mix */
    int8_t kboct;
    uint8_t gates;
} saved_t;
#define MAGIC 0x48343231u           /* "H421" */
typedef char saved_fits[sizeof(saved_t) <= 240u ? 1 : -1];

static uint8_t u8f(float x) { return (uint8_t)roundi(clampf(x, 0.0f, 1.0f) * 255.0f); }
static float fu8(uint8_t x) { return (float)x * (1.0f / 255.0f); }
static int8_t s8f(float x) { return (int8_t)roundi(clampf(x, -1.0f, 1.0f) * 127.0f); }
static float fs8(int8_t x) { return (float)x * (1.0f / 127.0f); }

static void defaults(void)                      /* the patch "Solar421spooky" */
{
    static const float F1[NS50] = {-1.216f, 3.602f, 3.407f, 2.381f, 1.953f};
    uint32_t i, k;
    for (k = 0; k < 4u; k++) s50_defaults(&s50[k]);
    for (i = 0; i < NS50; i++) { s50[0].freq[i] = F1[i]; s50[0].act[i] = 0; s50[0].mod[i] = 1; }
    s50[0].atten = 0.999f; s50[0].att = 0.249f; s50[0].rel = 0.758f; s50[0].volt = 0.183f;
    s50[1].volt = 0.405f;
    s50[2].freq[0] = -3.077f; s50[2].freq[1] = -0.439f; s50[2].mod[0] = 0; s50[2].hold = 1;
    s50[3].freq[0] = 1.208f; s50[3].act[0] = 0;
    for (k = 0; k < 2u; k++) {
        ps[k].rate = 0.099f; ps[k].pitch = k ? 0.0f : 0.559f; ps[k].mod = k ? 0.5f : 0.46f;
        ps[k].div = k ? 0.0f : 0.378f; ps[k].noise = k ? 0.0f : 0.091f; ps[k].att = 0.4f; ps[k].rel = 0.6f;
        ps[k].fm = ps[k].am = ps[k].nonly = ps[k].hold = 0;
        vco[k].wave = 0; vco[k].tune = 0.0f; vco[k].shape = 0.5f; vco[k].d = 0.2f; vco[k].s = 0.7f;
        vco[k].a = k ? 0.4f : 0.489f; vco[k].r = k ? 0.6f : 0.438f; vco[k].sub = vco[k].oct3 = 0;
    }
    for (k = 0; k < ND; k++) gate[k] = k == 1u || k == 4u;  /* pads 2 and 5 latched */
}

static void save_sound(void)
{
    saved_t s;
    uint32_t i, k;
    uint8_t *p = (uint8_t *)&s;
    for (i = 0; i < sizeof s; i++) p[i] = 0;
    s.magic = MAGIC;
    for (k = 0; k < 4u; k++) {
        s50_t *v = &s50[k];
        uint8_t a = 0, m = 0;
        for (i = 0; i < NS50; i++) {
            s.s50f[k][i] = (int16_t)roundi(v->freq[i] * 1000.0f);
            a |= (uint8_t)((v->act[i] ? 1u : 0u) << i);
            m |= (uint8_t)((v->mod[i] ? 1u : 0u) << i);
        }
        s.s50b[k][0] = a; s.s50b[k][1] = m; s.s50b[k][2] = v->hold;
        s.s50b[k][3] = u8f((v->atten + 1.0f) * 0.5f); s.s50b[k][4] = u8f(v->att); s.s50b[k][5] = u8f(v->rel);
        s.s50b[k][6] = u8f(v->volt);
    }
    for (k = 0; k < 2u; k++) {
        ps_t *v = &ps[k];
        vco_t *o = &vco[k];
        s.psp[k] = (int16_t)roundi(v->pitch * 1000.0f);
        s.psb[k][0] = u8f(v->rate); s.psb[k][1] = u8f(v->mod); s.psb[k][2] = u8f(v->div); s.psb[k][3] = u8f(v->noise);
        s.psb[k][4] = u8f(v->att); s.psb[k][5] = u8f(v->rel);
        s.psb[k][6] = v->fm; s.psb[k][7] = v->am; s.psb[k][8] = v->nonly; s.psb[k][9] = v->hold;
        s.vcb[k][0] = (uint8_t)o->wave; s.vcb[k][1] = u8f(o->tune + 0.5f); s.vcb[k][2] = u8f(o->shape);
        s.vcb[k][3] = u8f(o->a); s.vcb[k][4] = u8f(o->d); s.vcb[k][5] = u8f(o->s); s.vcb[k][6] = u8f(o->r);
        s.vcb[k][7] = o->sub; s.vcb[k][8] = o->oct3;
        s.lfor[k] = (int8_t)roundi(lfo_rate[k] * 10.0f); s.lfow[k] = u8f(lfo_wave[k]);
        s.ffreq[k] = (uint16_t)roundi(clampf(f_freq[k], 0.0f, 1.0f) * 65535.0f);
        s.fres[k] = u8f(f_res[k]); s.fmod[k] = u8f(f_mod[k]); s.fbp[k] = f_bp[k];
    }
    for (i = 0; i < 5u; i++) s.sqcv[i] = u8f(sq_cv[i]);
    s.sqst = (uint8_t)sq_stages; s.sqrun = (uint8_t)sq_run; s.sqr = (int8_t)roundi(sq_rate * 10.0f);
    s.joy[0] = s8f(joy_x); s.joy[1] = s8f(joy_y);
    for (i = 0; i < NMIX; i++) { s.mvol[i] = u8f(mx_vol[i]); s.mpan[i] = s8f(mx_pan[i]); }
    s.flink = f_link; s.dgain = u8f(d_gain); s.dblend = u8f(d_blend); s.fmaster = u8f(f_master);
    s.rv[0] = (uint8_t)roundi(clampf(rv_decay, 0.5f, 60.0f) * 4.0f); s.rv[1] = u8f(rv_size); s.rv[2] = u8f(rv_tone); s.rv[3] = u8f(rv_mix);
    s.kboct = (int8_t)kb_oct;
    for (k = 0; k < ND; k++) s.gates |= (uint8_t)((gate[k] ? 1u : 0u) << k);
    H->save(&s, sizeof s);
}

static void load_sound(void)
{
    saved_t s;
    uint32_t i, k;
    if (H->load(&s, sizeof s) != 0 || s.magic != MAGIC) return;   /* nothing saved: the patch */
    for (k = 0; k < 4u; k++) {
        s50_t *v = &s50[k];
        for (i = 0; i < NS50; i++) {
            v->freq[i] = clampf((float)s.s50f[k][i] * 0.001f, -8.0f, 4.0f);
            v->act[i] = (s.s50b[k][0] >> i) & 1u;
            v->mod[i] = (s.s50b[k][1] >> i) & 1u;
        }
        v->hold = s.s50b[k][2] & 1u; v->atten = fu8(s.s50b[k][3]) * 2.0f - 1.0f;
        v->att = fu8(s.s50b[k][4]); v->rel = fu8(s.s50b[k][5]); v->volt = fu8(s.s50b[k][6]);
    }
    for (k = 0; k < 2u; k++) {
        ps_t *v = &ps[k];
        vco_t *o = &vco[k];
        v->pitch = clampf((float)s.psp[k] * 0.001f, -4.0f, 3.3334f);
        v->rate = fu8(s.psb[k][0]); v->mod = fu8(s.psb[k][1]); v->div = fu8(s.psb[k][2]); v->noise = fu8(s.psb[k][3]);
        v->att = fu8(s.psb[k][4]); v->rel = fu8(s.psb[k][5]);
        v->fm = s.psb[k][6] & 1u; v->am = s.psb[k][7] & 1u; v->nonly = s.psb[k][8] & 1u; v->hold = s.psb[k][9] & 1u;
        o->wave = s.vcb[k][0] > 5u ? 0 : s.vcb[k][0]; o->tune = fu8(s.vcb[k][1]) - 0.5f; o->shape = fu8(s.vcb[k][2]);
        o->a = fu8(s.vcb[k][3]); o->d = fu8(s.vcb[k][4]); o->s = fu8(s.vcb[k][5]); o->r = fu8(s.vcb[k][6]);
        o->sub = s.vcb[k][7] & 1u; o->oct3 = s.vcb[k][8] & 1u;
        lfo_rate[k] = clampf((float)s.lfor[k] * 0.1f, -8.0f, 10.0f); lfo_wave[k] = fu8(s.lfow[k]);
        f_freq[k] = (float)s.ffreq[k] * (1.0f / 65535.0f);
        f_res[k] = fu8(s.fres[k]); f_mod[k] = fu8(s.fmod[k]); f_bp[k] = s.fbp[k] & 1u;
    }
    for (i = 0; i < 5u; i++) sq_cv[i] = fu8(s.sqcv[i]);
    sq_stages = s.sqst < 3u || s.sqst > 5u ? 5 : s.sqst; sq_run = s.sqrun & 1u;
    sq_rate = clampf((float)s.sqr * 0.1f, -4.3219f, 6.0f);
    joy_x = fs8(s.joy[0]); joy_y = fs8(s.joy[1]);
    for (i = 0; i < NMIX; i++) { mx_vol[i] = fu8(s.mvol[i]); mx_pan[i] = fs8(s.mpan[i]); }
    f_link = s.flink & 1u; d_gain = fu8(s.dgain); d_blend = fu8(s.dblend); f_master = fu8(s.fmaster);
    rv_decay = clampf((float)s.rv[0] * 0.25f, 0.5f, 60.0f); rv_size = fu8(s.rv[1]); rv_tone = fu8(s.rv[2]); rv_mix = fu8(s.rv[3]);
    kb_oct = s.kboct < -3 ? -3 : s.kboct > 3 ? 3 : s.kboct;
    for (k = 0; k < ND; k++) gate[k] = (s.gates >> k) & 1u;
}

/* ------------------------------------------------------------------ the controls: one table for knobs and screen */

enum { T_F, T_U8, T_I32 };                      /* what the pointer points at */
enum { F_PCT, F_BIP, F_NOTE, F_ENV, F_LFOHZ, F_FHZ, F_PSHZ, F_DIV, F_PITCH, F_VOLT, F_SQHZ, F_VWAVE, F_TUNE,
       F_INT, F_ONOFF, F_LPBP, F_SEC, F_WAVE };
typedef struct {
    const char *name;
    void *p;
    uint8_t type, fmt;
    float lo, hi, step;                         /* step: one knob click (exponential for F_SEC: per2 clicks) */
} prm_t;

static uint32_t sel, held, page, lsub, dirty = 1, msg_until, home_ms;
static const char *msg = "";
static uint32_t key_mask;                       /* the upper keys held */
#define SEL_HELD (held & (1u << HB_BTN_SEL))
#define PAGE_BTNS ((1u << HB_BTN_EDIT) | (1u << HB_BTN_FX) | (1u << HB_BTN_GLO) | (1u << HB_BTN_LFO) | \
                   (1u << HB_BTN_ENV) | (1u << HB_BTN_ARP) | (1u << HB_BTN_SEQ))
static const uint8_t DRONE_KEY[ND] = {0, 2, 4, 6, 7, 9};   /* F3 G3 A3 B3 C4 D4 */
static const uint8_t BLACK_KEY[5] = {1, 3, 5, 8, 10};      /* F#3 G#3 A#3 C#4 D#4 */
#define HOLD_KEY 11u                                        /* E4 */

static uint32_t nsub(uint32_t pg)
{
    return pg == HB_BTN_EDIT ? 2u : pg == HB_BTN_GLO ? 3u : pg == HB_BTN_LFO ? 2u : pg == HB_BTN_ARP ? 4u :
           pg == HB_BTN_SEQ ? 2u : 1u;
}

#define P(nm, ptr, ty, fm, l, h, st) do { r[n].name = (nm); r[n].p = (void *)(ptr); r[n].type = (ty); r[n].fmt = (fm); \
                                          r[n].lo = (l); r[n].hi = (h); r[n].step = (st); n++; } while (0)

/* the 4 knobs of the page that is open; returns how many, and the title */
static uint32_t page_prms(prm_t *r, const char **title)
{
    static const char *const OSC[NS50] = {"OSC1", "OSC2", "OSC3", "OSC4", "OSC5"};
    static char t[12];
    uint32_t n = 0, k, ch = MIX_CH[sel];
    float fine = SEL_HELD ? 1.0f / 12.0f : 1.0f / 120.0f;
    if (page == 0u || page == HB_BTN_EDIT) {
        put_u(put_s(t, "DRONE "), sel + 1u);
        *title = t;
        if (!KIND[sel]) {
            s50_t *v = &s50[IDX[sel]];
            if (page == 0u) for (k = 0; k < 4u; k++) P(OSC[k], &v->freq[k], T_F, F_NOTE, -8.0f, 4.0f, fine);
            else if (lsub == 0u) {
                P("OSC5", &v->freq[4], T_F, F_NOTE, -8.0f, 4.0f, fine);
                P("VOLT", &v->volt, T_F, F_PCT, 0.0f, 1.0f, 0.01f);
                P("SWELL", &v->att, T_F, F_ENV, 0.0f, 1.0f, 0.01f);
                P("FADE", &v->rel, T_F, F_ENV, 0.0f, 1.0f, 0.01f);
            } else {
                P("CV", &v->atten, T_F, F_BIP, -1.0f, 1.0f, 0.02f);
                P("LEVEL", &mx_vol[ch], T_F, F_PCT, 0.0f, 1.0f, 0.01f);
                P("PAN", &mx_pan[ch], T_F, F_BIP, -1.0f, 1.0f, 0.02f);
            }
        } else {
            ps_t *v = &ps[IDX[sel]];
            if (page == 0u) {
                P("LFO", &v->rate, T_F, F_PSHZ, 0.0f, 1.0f, 0.005f);
                P("DEPTH", &v->mod, T_F, F_PCT, 0.0f, 1.0f, 0.01f);
                P("DIV", &v->div, T_F, F_DIV, 0.0f, 1.0f, 1.0f / 70.0f);
                P("PITCH", &v->pitch, T_F, F_PITCH, -4.0f, 3.3334f, fine);
            } else if (lsub == 0u) {
                P("NOISE", &v->noise, T_F, F_PCT, 0.0f, 1.0f, 0.01f);
                P("SWELL", &v->att, T_F, F_ENV, 0.0f, 1.0f, 0.01f);
                P("FADE", &v->rel, T_F, F_ENV, 0.0f, 1.0f, 0.01f);
                P("LEVEL", &mx_vol[ch], T_F, F_PCT, 0.0f, 1.0f, 0.01f);
            } else P("PAN", &mx_pan[ch], T_F, F_BIP, -1.0f, 1.0f, 0.02f);
        }
    } else if (page == HB_BTN_FX) {
        *title = "REVERB";
        P("DECAY", &rv_decay, T_F, F_SEC, 0.5f, 60.0f, 8.0f);
        P("SIZE", &rv_size, T_F, F_PCT, 0.5f, 1.0f, 0.01f);
        P("TONE", &rv_tone, T_F, F_PCT, 0.0f, 1.0f, 0.01f);
        P("MIX", &rv_mix, T_F, F_PCT, 0.0f, 1.0f, 0.01f);
    } else if (page == HB_BTN_GLO && lsub == 0u) {
        *title = "FILTERS";
        P("CUT L", &f_freq[0], T_F, F_FHZ, 0.0f, 1.0f, 1.0f / 240.0f);
        P("RES L", &f_res[0], T_F, F_PCT, 0.0f, 1.0f, 0.01f);
        P("CUT R", &f_freq[1], T_F, F_FHZ, 0.0f, 1.0f, 1.0f / 240.0f);
        P("RES R", &f_res[1], T_F, F_PCT, 0.0f, 1.0f, 0.01f);
    } else if (page == HB_BTN_GLO && lsub == 1u) {
        *title = "FILTER MOD";
        P("LFO>L", &f_mod[0], T_F, F_PCT, 0.0f, 1.0f, 0.01f);
        P("TYPE L", &f_bp[0], T_U8, F_LPBP, 0.0f, 1.0f, 1.0f);
        P("TYPE R", &f_bp[1], T_U8, F_LPBP, 0.0f, 1.0f, 1.0f);
        P("LINK", &f_link, T_U8, F_ONOFF, 0.0f, 1.0f, 1.0f);
    } else if (page == HB_BTN_GLO) {
        *title = "DISTORTION";
        P("GAIN", &d_gain, T_F, F_PCT, 0.0f, 1.0f, 0.01f);
        P("BLEND", &d_blend, T_F, F_PCT, 0.0f, 1.0f, 0.01f);
        P("MASTR", &f_master, T_F, F_PCT, 0.0f, 1.0f, 0.01f);
    } else if (page == HB_BTN_LFO && lsub == 0u) {
        *title = "LFO A B";
        P("RATE A", &lfo_rate[0], T_F, F_LFOHZ, -8.0f, 10.0f, 0.1f);
        P("WAVE A", &lfo_wave[0], T_F, F_WAVE, 0.0f, 1.0f, 0.02f);
        P("RATE B", &lfo_rate[1], T_F, F_LFOHZ, -8.0f, 10.0f, 0.1f);
        P("WAVE B", &lfo_wave[1], T_F, F_WAVE, 0.0f, 1.0f, 0.02f);
    } else if (page == HB_BTN_LFO) {
        *title = "JOYSTICK";
        P("X CUT", &joy_x, T_F, F_BIP, -1.0f, 1.0f, 0.02f);
        P("Y VOLT", &joy_y, T_F, F_BIP, -1.0f, 1.0f, 0.02f);
    } else if (page == HB_BTN_ENV) {
        *title = "VCO MIX";
        P("A LVL", &mx_vol[3], T_F, F_PCT, 0.0f, 1.0f, 0.01f);
        P("A PAN", &mx_pan[3], T_F, F_BIP, -1.0f, 1.0f, 0.02f);
        P("B LVL", &mx_vol[5], T_F, F_PCT, 0.0f, 1.0f, 0.01f);
        P("B PAN", &mx_pan[5], T_F, F_BIP, -1.0f, 1.0f, 0.02f);
    } else if (page == HB_BTN_ARP) {
        vco_t *o = &vco[lsub >> 1];
        *title = lsub == 0u ? "VCO A" : lsub == 1u ? "VCO A ENV" : lsub == 2u ? "VCO B" : "VCO B ENV";
        if (!(lsub & 1u)) {
            P("WAVE", &o->wave, T_I32, F_VWAVE, 0.0f, 5.0f, 1.0f);
            P("SHAPE", &o->shape, T_F, F_PCT, 0.0f, 1.0f, 0.01f);
            P("TUNE", &o->tune, T_F, F_TUNE, -0.5f, 0.5f, 1.0f / 1200.0f * (SEL_HELD ? 100.0f : 5.0f));
            P("SUB", &o->sub, T_U8, F_ONOFF, 0.0f, 1.0f, 1.0f);
        } else {
            P("ATT", &o->a, T_F, F_ENV, 0.0f, 1.0f, 0.01f);
            P("DEC", &o->d, T_F, F_ENV, 0.0f, 1.0f, 0.01f);
            P("SUS", &o->s, T_F, F_PCT, 0.0f, 1.0f, 0.01f);
            P("REL", &o->r, T_F, F_ENV, 0.0f, 1.0f, 0.01f);
        }
    } else {
        static const char *const ST[5] = {"STEP1", "STEP2", "STEP3", "STEP4", "STEP5"};
        *title = "SEQUENCER";
        if (lsub == 0u) for (k = 0; k < 4u; k++) P(ST[k], &sq_cv[k], T_F, F_VOLT, 0.0f, 1.0f, 0.002f * (SEL_HELD ? 10.0f : 1.0f));
        else {
            P(ST[4], &sq_cv[4], T_F, F_VOLT, 0.0f, 1.0f, 0.002f * (SEL_HELD ? 10.0f : 1.0f));
            P("RATE", &sq_rate, T_F, F_SQHZ, -4.3219f, 6.0f, 0.1f);
            P("STAGE", &sq_stages, T_I32, F_INT, 3.0f, 5.0f, 1.0f);
        }
    }
    return n;
}

static float prm_get(const prm_t *r)
{
    return r->type == T_F ? *(volatile float *)r->p : r->type == T_U8 ? (float)*(volatile uint8_t *)r->p
                                                                        : (float)*(volatile int32_t *)r->p;
}
static void prm_turn(const prm_t *r, int32_t c)
{
    float x = prm_get(r);
    if (r->fmt == F_SEC) x = x * exp2f_((float)c / r->step);
    else x += (float)c * r->step;
    x = clampf(x, r->lo, r->hi);
    if (r->type == T_F) *(volatile float *)r->p = x;
    else if (r->type == T_U8) *(volatile uint8_t *)r->p = (uint8_t)roundi(x);
    else *(volatile int32_t *)r->p = roundi(x);
}

static void say(const char *s) { msg = s; msg_until = H->ms() + 1500u; dirty = 1; }

static void leds(void)
{
    uint32_t d, b;
    for (d = 0; d < ND; d++) H->led(HB_LED_KEY(DRONE_KEY[d]), gate[d] ? 1u : d == sel ? 2u : 0u);
    for (b = 0; b < 5u; b++) {
        uint32_t on = 0;
        if (!KIND[sel]) on = s50[IDX[sel]].act[b];
        else on = b == 0u ? ps[IDX[sel]].fm : b == 1u ? ps[IDX[sel]].am : b == 2u ? ps[IDX[sel]].nonly : 0u;
        H->led(HB_LED_KEY(BLACK_KEY[b]), on ? 1u : (KIND[sel] && b > 2u) ? 0u : 2u);
    }
    H->led(HB_LED_KEY(HOLD_KEY), (KIND[sel] ? ps[IDX[sel]].hold : s50[IDX[sel]].hold) ? 1u : 2u);
    for (d = 0; d < 14u; d++)
        if (PAGE_BTNS & (1u << d)) H->led(d, page == d ? 1u : 2u);
    H->led(HB_BTN_PLAY, sq_run ? 1u : 2u);
}

static void select_drone(uint32_t d) { sel = d % ND; dirty = 1; leds(); }

static void kb_update(void)                     /* the VCOs play the highest key held */
{
    int32_t k;
    for (k = 26; k >= 12; k--)
        if (key_mask & (1u << k)) { kb_note = 65 + (k - 12) + 12 * kb_oct; kb_gate = 1; return; }
    kb_gate = 0;
}

static void ui(uint32_t ev, int32_t arg)
{
    uint32_t id = HB_EV_ID(ev), d, b;
    switch (HB_EV_KIND(ev)) {
    case HB_EV_KEY_DOWN:
        for (d = 0; d < ND; d++)
            if (DRONE_KEY[d] == id) { gate[d] = !gate[d]; select_drone(d); return; }
        for (b = 0; b < 5u; b++)
            if (BLACK_KEY[b] == id) {
                if (!KIND[sel]) {
                    s50_t *v = &s50[IDX[sel]];
                    if (SEL_HELD) { v->mod[b] = !v->mod[b]; say(v->mod[b] ? "SEQ ON" : "SEQ OFF"); }
                    else v->act[b] = !v->act[b];
                } else {
                    ps_t *v = &ps[IDX[sel]];
                    if (b == 0u) { v->fm = !v->fm; say(v->fm ? "FM ON" : "FM OFF"); }
                    else if (b == 1u) { v->am = !v->am; say(v->am ? "AM ON" : "AM OFF"); }
                    else if (b == 2u) { v->nonly = !v->nonly; say(v->nonly ? "NOISE SOLO" : "NOISE MIX"); }
                }
                leds(); dirty = 1; return;
            }
        if (id == HOLD_KEY) {
            volatile uint8_t *h = KIND[sel] ? &ps[IDX[sel]].hold : &s50[IDX[sel]].hold;
            *h = !*h;
            say(*h ? "HOLD ON" : "HOLD OFF");
            leds();
            return;
        }
        if (id >= 12u && id <= 26u) { key_mask |= 1u << id; kb_update(); }
        break;
    case HB_EV_KEY_UP:
        if (id >= 12u && id <= 26u) { key_mask &= ~(1u << id); kb_update(); }
        break;
    case HB_EV_BTN_DOWN:
        if (id < 32u) held |= 1u << id;
        if (id == HB_BTN_HOME) home_ms = H->ms();
        else if (id == HB_BTN_OCT_DOWN && kb_oct > -3) { kb_oct--; say(kb_oct == -3 ? "OCT -3" : kb_oct == -2 ? "OCT -2" : kb_oct == -1 ? "OCT -1" : kb_oct ? "OCT +1" : "OCT 0"); }
        else if (id == HB_BTN_OCT_UP && kb_oct < 3) { kb_oct++; say(kb_oct == 3 ? "OCT +3" : kb_oct == 2 ? "OCT +2" : kb_oct == 1 ? "OCT +1" : kb_oct ? "OCT -1" : "OCT 0"); }
        else if (id == HB_BTN_PLAY) { sq_run = !sq_run; say(sq_run ? "SEQ RUN" : "SEQ STOP"); leds(); }
        else if (id == HB_BTN_SAVE) { save_sound(); say("SAVED"); }
        else if (id < 14u && (PAGE_BTNS & (1u << id))) {
            if (page == id) { if (++lsub >= nsub(id)) { lsub = 0; page = 0; } }
            else { page = id; lsub = 0; }
            leds();
        }
        dirty = 1;
        break;
    case HB_EV_BTN_UP:
        if (id < 32u) held &= ~(1u << id);
        if (id == HB_BTN_HOME && H->ms() - home_ms < 1000u && page) { page = 0; lsub = 0; leds(); }
        dirty = 1;
        break;
    case HB_EV_ENC:
        if (id >= HB_ENC_KNOB1 && id <= HB_ENC_KNOB4) {
            prm_t r[4];
            const char *t;
            uint32_t n = page_prms(r, &t);
            if (id - HB_ENC_KNOB1 < n) prm_turn(&r[id - HB_ENC_KNOB1], arg);
        } else if (id == HB_ENC_SELECT) select_drone((sel + ND + (arg > 0 ? 1u : ND - 1u)) % ND);
        else if (id == HB_ENC_ALGORITHM) {               /* VOLT (Solar 50) or PITCH (Papa Srapa) */
            if (!KIND[sel]) s50[IDX[sel]].volt = clampf(s50[IDX[sel]].volt + (float)arg * 0.01f, 0.0f, 1.0f);
            else ps[IDX[sel]].pitch = clampf(ps[IDX[sel]].pitch + (float)arg / 12.0f, -4.0f, 3.3334f);
        } else if (id == HB_ENC_PRESETS) {
            volatile float *l = &mx_vol[MIX_CH[sel]];
            *l = clampf(*l + (float)arg * 0.01f, 0.0f, 1.0f);
        }
        dirty = 1;
        break;
    default:
        break;
    }
}

static void note(uint32_t ch, uint32_t key, uint32_t vel)   /* MIDI: C3..F3 the drones, the rest the VCOs */
{
    (void)ch;
    if (key >= 48u && key < 48u + ND) { if (vel) { gate[key - 48u] = !gate[key - 48u]; select_drone(key - 48u); } return; }
    if (vel) { kb_note = (int32_t)key; kb_gate = 1; }
    else if ((int32_t)key == kb_note) kb_gate = 0;
}

static void cc(uint32_t ch, uint32_t num, uint32_t val)
{
    uint32_t d;
    (void)ch; (void)val;
    if (num == 123u) { for (d = 0; d < ND; d++) gate[d] = 0; kb_gate = 0; leds(); dirty = 1; }
}

/* ------------------------------------------------------------------ the screen: HELIO's big list */

static uint16_t drone_col(uint32_t d)
{
    static const uint16_t C[ND] = {HB_RGB(255, 70, 70), HB_RGB(255, 150, 30), HB_RGB(255, 230, 40),
                                   HB_RGB(60, 230, 90), HB_RGB(60, 170, 255), HB_RGB(200, 110, 255)};
    return C[d < ND ? d : 0];
}
static uint16_t page_col(uint32_t pg)
{
    switch (pg) {
    case HB_BTN_EDIT: return HB_RGB(255, 255, 255);
    case HB_BTN_FX:   return HB_RGB(0, 215, 255);
    case HB_BTN_GLO:  return HB_RGB(255, 80, 215);
    case HB_BTN_LFO:  return HB_RGB(90, 255, 90);
    case HB_BTN_ENV:  return HB_RGB(255, 120, 60);
    case HB_BTN_ARP:  return HB_RGB(175, 135, 255);
    case HB_BTN_SEQ:  return HB_RGB(255, 225, 0);
    default:          return drone_col(sel);
    }
}

typedef struct {
    const char *name, *unit;
    char val[12];
    float bar;
    uint16_t ncol, ucol;
} row_t;

static float lg(float x, float lo, float oct) { return log2f_(x / lo) / oct; }

static char *put_ms(char *p, float s, const char **unit)   /* a time: "850" MS or "2.4" S */
{
    if (s < 1.0f) { *unit = "MS"; return put_fix(p, s * 1000.0f, 0); }
    *unit = "S";
    return put_fix(p, s, s < 10.0f ? 1 : 0);
}
static char *put_hz(char *p, float hz, const char **unit)
{
    *unit = "HZ";
    if (hz >= 1000.0f) { *unit = "KHZ"; return put_fix(p, hz * 0.001f, hz < 10000.0f ? 2 : 1); }
    return put_fix(p, hz, hz < 10.0f ? (hz < 0.1f ? 2 : 2) : hz < 100.0f ? 1 : 0);
}

static void prm_row(const prm_t *r, row_t *o)   /* a control, as a row of the big list */
{
    static char ub[4][10];
    static uint32_t ui_;
    float x = prm_get(r), b = (x - r->lo) / (r->hi - r->lo);
    char *u = ub[ui_++ & 3u];
    o->name = r->name; o->unit = ""; o->ncol = C_WHT; o->ucol = 0; o->bar = b;
    switch (r->fmt) {
    case F_PCT:  put_fix(o->val, x * 100.0f, 0); o->unit = "%"; break;
    case F_BIP:  put_i(o->val, roundi(x * 100.0f)); o->unit = "%"; break;
    case F_NOTE: case F_PITCH: {                         /* octaves from C4 -> note and cents */
        float nn = 60.0f + 12.0f * x;
        int32_t ni = roundi(nn), c = roundi((nn - (float)ni) * 100.0f);
        put_note(o->val, ni);
        put_i(u, c);
        o->unit = u;
        break;
    }
    case F_ENV:  put_ms(o->val, 0.001f * exp2f_(13.872675f * x), &o->unit); break;
    case F_SEC:  put_fix(o->val, x, x < 10.0f ? 1 : 0); o->unit = "S"; o->bar = lg(x, 0.5f, 6.9069f); break;
    case F_LFOHZ: case F_SQHZ: {
        float hz = exp2f_(x);
        if (hz < 0.1f) { put_fix(o->val, 1.0f / hz, 0); o->unit = "S"; }    /* a slow one: its period */
        else put_hz(o->val, hz, &o->unit);
        break;
    }
    case F_FHZ:  put_hz(o->val, 20.0f * exp2f_(9.965784f * x), &o->unit); break;
    case F_PSHZ: put_hz(o->val, exp2f_(8.0314f * pow06(x)), &o->unit); break;
    case F_DIV:  o->val[0] = '/'; put_fix(o->val + 1, 1.0f + x * 7.0f, 1); break;
    case F_VOLT: put_fix(o->val, x * 5.0f, 2); o->unit = "V"; break;
    case F_TUNE: put_i(o->val, roundi(x * 1200.0f)); o->unit = "CT"; break;
    case F_INT:  put_u(o->val, (uint32_t)roundi(x)); break;
    case F_ONOFF: put_s(o->val, x > 0.5f ? "ON" : "OFF"); break;
    case F_LPBP: put_s(o->val, x > 0.5f ? "BP" : "LP"); break;
    case F_WAVE: put_s(o->val, x < 0.05f ? "TRI" : x > 0.95f ? "SQR" : ""); if (!o->val[0]) { put_fix(o->val, x * 100.0f, 0); o->unit = "%SQ"; } break;
    default: {
        static const char *const W[6] = {"SINE", "TRI", "ISAW", "SQR", "SAW~", "SIN~"};
        int32_t w = roundi(x);
        put_s(o->val, W[w < 0 ? 0 : w > 5 ? 5 : w]);
        break;
    }
    }
}

static void draw_row(uint32_t k, const row_t *r, uint16_t col)
{
    int32_t y = 56 + 46 * (int32_t)k, uw = slen(r->unit) * FW_S, vw = slen(r->val) * FW_L;
    char num[2];
    int32_t w = roundi(clampf(r->bar, 0.0f, 1.0f) * 232.0f);
    num[0] = (char)('1' + k); num[1] = 0;
    T(4, y, 1, num, col);
    T(26, y, 1, r->name, r->ncol);
    T(236 - uw - (uw ? 4 : 0) - vw, y, 1, r->val, C_WHT);
    if (uw) T(236 - uw, y + 14, 0, r->unit, r->ucol ? r->ucol : C_UNIT);
    R(4, y + 35, 232, 8, C_TRK);
    R(4, y + 35, w, 8, col);
}

static void draw(uint32_t full)
{
    static uint32_t last_ms;
    static const int32_t SY[3] = {24, 102, 194}, SH[3] = {78, 92, 46};
    prm_t pr[4];
    row_t rows[4];
    const char *title = "";
    char sub[8], tb[16], *p;
    uint32_t s, k, n, home = page == 0u, any = 0;
    uint16_t col = page_col(page), dc = drone_col(sel);
    if (full) dirty = 1;
    if (msg_until && H->ms() > msg_until) { msg_until = 0; msg = ""; dirty = 1; }
    for (k = 0; k < ND; k++) {                              /* swelling, fading: the boxes move */
        float e = KIND[k] ? ps[IDX[k]].env : s50[IDX[k]].env;
        if (e > 0.0f && e < 1.0f) any = 1;
    }
    if (home && any && H->ms() - last_ms > 120u) dirty = 1;
    if (!dirty || H->ms() - last_ms < 30u) return;
    dirty = 0;
    last_ms = H->ms();

    n = page_prms(pr, &title);
    for (k = 0; k < n; k++) prm_row(&pr[k], &rows[k]);
    if (!KIND[sel] && (page == 0u || (page == HB_BTN_EDIT && lsub == 0u))) {   /* the oscillators' state */
        s50_t *v = &s50[IDX[sel]];
        for (k = 0; k < n && k < 4u; k++) {
            uint32_t o = page == 0u ? k : 4u;
            if (page != 0u && k) break;
            rows[k].ncol = v->act[o] ? C_WHT : C_DIM;       /* name: white when it sounds */
            rows[k].ucol = v->mod[o] ? C_WHT : C_DIM;       /* cents: white when the sequencer moves it */
        }
    }
    sub[0] = 0;
    if (!home && nsub(page) > 1u) { p = put_u(sub, lsub + 1u); p = put_s(p, "/"); put_u(p, nsub(page)); }
    if (home) {                                             /* the title: "2 SOLAR" or "3 PAPA" */
        p = put_u(tb, sel + 1u);
        put_s(p, KIND[sel] ? " PAPA" : " SOLAR");
        title = tb;
    }
    if (*msg) { title = msg; sub[0] = 0; }

    for (s = 0; s < 3u; s++) {
        cy = SY[s]; ch = SH[s];
        H->cv_begin(240, ch, C_BLK);
        if (home) {
            T(4, 24, 1, title, dc);
            if (!*msg)
                for (k = 0; k < ND; k++) {                  /* the six drones in their colours */
                    float e = KIND[k] ? ps[IDX[k]].env : s50[IDX[k]].env;
                    int32_t x = 136 + 17 * (int32_t)k, h = roundi(e * 20.0f);
                    uint16_t c = drone_col(k);
                    R(x, 27, 15, 28, k == sel ? C_WHT : C_BLK);
                    R(x + 2, 29, 11, 24, c);
                    R(x + 4, 31, 7, 20, C_BLK);
                    if (h > 0) R(x + 4, 51 - h, 7, h, c);
                }
        } else {
            R(0, 24, 240, 32, col);
            T(6, 24, 1, title, C_BLK);
            if (sub[0]) T(236 - slen(sub) * FW_L, 24, 1, sub, C_BLK);
        }
        for (k = 0; k < n; k++)                             /* the drone's own pages: in its colour */
            draw_row(k, &rows[k], (home || page == HB_BTN_EDIT) ? dc : col);
        H->cv_blit(0, cy);
    }
}

/* ------------------------------------------------------------------ the descriptor */

static int init(const hb_host_t *h)
{
    uint32_t k, i;
    H = h;
    rng ^= H->rand() | 1u;
    defaults();
    load_sound();
    for (k = 0; k < 4u; k++) { s50[k].env = 0.0f; for (i = 0; i < NS50; i++) { s50[k].ph[i] = rand01(); s50[k].prev[i] = s50[k].held[i] = 0.0f; } }
    for (k = 0; k < 2u; k++) {
        ps[k].env = 0.0f; ps[k].ns = H->rand() | 1u;
        ps[k].mph = ps[k].aph = ps[k].mfast = ps[k].mslow = ps[k].msm = ps[k].afast = ps[k].aslow = ps[k].asm_ = 0.0f;
        vco[k].env = 0.0f; vco[k].stage = 0; vco[k].ph = 0.0f; vco[k].subv = 1.0f;
    }
    fl_low[0] = fl_low[1] = fl_band[0] = fl_band[1] = 0.0f;
    lfo_ph[0] = lfo_ph[1] = 0.0f; sq_ph = 0.0f; sq_pos = 0;
    kb_gate = 0; key_mask = 0;
    rv_init();
    sel = 1; held = 0; page = 0; lsub = 0; dirty = 1; msg = ""; msg_until = 0;
    leds();
    H->log("helio42: ready");
    return 0;
}

static void release(void)
{
    uint32_t d;
    for (d = 0; d < ND; d++) gate[d] = 0;
    kb_gate = 0; held = 0; page = 0; lsub = 0;
}

HB_DESC = {HB_ABI, "HELIO42", init, release, note, cc, render, ui, draw, 0, 0, HB_F_PANEL, 0, 0};
