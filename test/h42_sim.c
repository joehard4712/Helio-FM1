/* screens.c: draws HELIO's pages with the firmware's own fonts into PPM pictures (screens/NAME.ppm).
 * Build: cc -O2 -Idock/firmware/dock -Idock/firmware/gen -Ihelio -o screens test/screens.c -lm */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <math.h>

#define HB_DESC const hb_module_t hb_module
#include "helio42.c"

typedef struct {
    uint8_t h, pad, first, last;
    const uint8_t *adv, *bw;
    const uint16_t *off;
    const uint8_t *data;
} felucca_font_t;
#include "felucca_font.h"

static uint16_t fb[240 * 240], cv[240 * 96];
static int32_t cw, chh;
static uint32_t now_ms;

static void cv_pset(int32_t x, int32_t y, uint16_t c) { if (x >= 0 && y >= 0 && x < cw && y < chh) cv[y * cw + x] = c; }
static void h_cvb(int32_t w, int32_t h, uint16_t bg) { int32_t i; cw = w; chh = h; for (i = 0; i < w * h; i++) cv[i] = bg; }
static void h_cvr(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t c)
{ int32_t i, j; for (j = y; j < y + h; j++) for (i = x; i < x + w; i++) cv_pset(i, j, c); }
static void h_cvt(int32_t x, int32_t y, uint32_t big, const char *s, uint16_t c)
{
    const felucca_font_t *f = big ? &FONT_L : &FONT_S;
    for (; *s; s++) {
        uint32_t ch = (uint8_t)*s, gi, gx, gy, w, bpr;
        const uint8_t *gd;
        if (ch >= 'a' && ch <= 'z' && f->last < 'a') ch -= 32u;
        if (ch < f->first || ch > f->last) ch = '?';
        gi = ch - f->first;
        w = f->bw[gi]; bpr = (w + 7u) / 8u; gd = f->data + f->off[gi];
        for (gy = 0; gy < f->h; gy++)
            for (gx = 0; gx < w; gx++)
                if (gd[gy * bpr + gx / 8u] >> (7u - (gx & 7u)) & 1u) cv_pset(x - f->pad + (int32_t)gx, y + (int32_t)gy, c);
        x += f->adv[gi];
    }
}
static void h_cvblit(int32_t x, int32_t y)
{ int32_t i, j; for (j = 0; j < chh; j++) for (i = 0; i < cw; i++) if (y + j < 240 && x + i < 240) fb[(y + j) * 240 + x + i] = cv[j * cw + i]; }
static void h_fill(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t c)
{ int32_t i, j; for (j = y; j < y + h; j++) for (i = x; i < x + w; i++) fb[j * 240 + i] = c; }
static void h_text(int32_t x, int32_t y, int32_t w, uint32_t big, const char *s, uint16_t fg, uint32_t c)
{ (void)x; (void)y; (void)w; (void)big; (void)s; (void)fg; (void)c; }
static void h_cvl(int32_t a, int32_t b, int32_t c, int32_t d, uint16_t e) { (void)a; (void)b; (void)c; (void)d; (void)e; }
static uint32_t h_ms(void) { return now_ms; }
static uint32_t h_ticks(void) { return 0; }
static void h_log(const char *s) { (void)s; }
static void h_log_u32(const char *s, uint32_t v) { (void)s; (void)v; }
static void h_led(uint32_t id, uint32_t on) { (void)id; (void)on; }
static uint32_t h_rand(void) { static uint32_t r = 1; r = r * 1664525u + 1013904223u; return r; }
static uint8_t store[256]; static uint32_t store_n;
static int h_load(void *p, uint32_t n) { if (n != store_n) return -1; memcpy(p, store, n); return 0; }
static void h_save(const void *p, uint32_t n) { memcpy(store, p, n); store_n = n; }
static int32_t h_tw(uint32_t big, const char *s) { return (int32_t)strlen(s) * (big ? 16 : 8); }

static hb_host_t host = {
    .abi = HB_ABI, .size = sizeof(hb_host_t), .ms = h_ms, .ticks = h_ticks, .log = h_log, .log_u32 = h_log_u32,
    .fill = h_fill, .text = h_text, .cv_begin = h_cvb, .cv_rect = h_cvr, .cv_line = h_cvl, .cv_text = h_cvt,
    .cv_blit = h_cvblit, .led = h_led, .rand = h_rand, .load = h_load, .save = h_save, .text_w = h_tw,
};

static void shot(const char *name)
{
    char path[64];
    FILE *f;
    int32_t i;
    now_ms += 2000;                             /* any message is over */
    hb_module.draw(1);
    snprintf(path, sizeof path, "screens/%s.ppm", name);
    f = fopen(path, "wb");
    fprintf(f, "P6 240 240 255\n");
    for (i = 0; i < 240 * 240; i++) {
        uint16_t c = fb[i];
        uint8_t rgb[3] = {(uint8_t)((c >> 11) << 3), (uint8_t)(((c >> 5) & 63) << 2), (uint8_t)((c & 31) << 3)};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}
static void tap(uint32_t b) { hb_module.ui(HB_EV_BTN_DOWN | b, 0); hb_module.ui(HB_EV_BTN_UP | b, 0); }
static void key(uint32_t k) { hb_module.ui(HB_EV_KEY_DOWN | k, 0); hb_module.ui(HB_EV_KEY_UP | k, 0); }
static void enc(uint32_t e, int32_t c) { hb_module.ui(HB_EV_ENC | e, c); }
static FILE *wav;
static uint32_t frames, nan_, clip;
static float peak;
static double sumsq;
static void wav_open(const char *p) { wav = fopen(p, "wb"); fwrite("RIFF\0\0\0\0WAVEfmt \x10\0\0\0\x01\0\x02\0\x44\xac\0\0\x10\xb1\x02\0\x04\0\x10\0data\0\0\0\0", 1, 44, wav); }
static void wav_close(void)
{
    uint32_t d = frames * 4u, r = d + 36u;
    fseek(wav, 4, SEEK_SET); fwrite(&r, 4, 1, wav); fseek(wav, 40, SEEK_SET); fwrite(&d, 4, 1, wav); fclose(wav);
}
static double run(float secs, int write)        /* returns CPU seconds */
{
    static int32_t out[512];
    uint32_t b, i, nb = (uint32_t)(secs * 44100.0f / 256.0f);
    clock_t c0 = clock(), used = 0;
    for (b = 0; b < nb; b++) {
        clock_t t;
        memset(out, 0, sizeof out);
        t = clock(); hb_module.render(out, 256); used += clock() - t;
        now_ms += 6;
        for (i = 0; i < 512; i++) {
            float x = (float)out[i] / 32767.0f, a = x < 0 ? -x : x;
            if (a > peak) peak = a;
            if (a > 0.999f) clip++;
            sumsq += (double)x * x;
        }
        if (fl_low[0] != fl_low[0] || fl_band[1] != fl_band[1]) nan_++;
        if (write) { int16_t s16[512]; for (i = 0; i < 512; i++) s16[i] = (int16_t)out[i]; fwrite(s16, 2, 512, wav); frames += 256; }
    }
    (void)c0;
    return (double)used / CLOCKS_PER_SEC;
}
static void report(const char *what, float secs)
{
    printf("%-34s peak %.3f rms %.4f clipped %u NaN %u\n", what, peak, sqrt(sumsq / (secs * 44100.0 * 2.0)), clip, nan_);
    peak = 0; sumsq = 0; clip = 0;
}

int main(int argc, char **argv)
{
    uint32_t i;
    double cpu;
    hb_module.init(&host);
    h_fill(0, 0, 240, 24, HB_RGB(30, 30, 30));
    wav_open("helio42_test.wav");
    cpu = run(20.0f, 1); report("the patch as saved (20 s)", 20.0f);
    printf("  CPU: %.1f%% of real time on this computer\n", cpu / 20.0 * 100.0);
    shot("0_home");
    key(DRONE_KEY[0]); key(BLACK_KEY[0]); key(BLACK_KEY[2]);   /* drone 1 on, oscillators 1 and 3: the sequencer plays it */
    run(15.0f, 1); report("+ drone 1 with the sequencer (15 s)", 15.0f);
    key(DRONE_KEY[2]); ps[0].fm = ps[0].am = 1;               /* drone 3: Papa Srapa, FM + AM */
    run(10.0f, 1); report("+ drone 3 Papa Srapa FM/AM (10 s)", 10.0f);
    hb_module.ui(HB_EV_KEY_DOWN | 19, 0); run(3.0f, 1); hb_module.ui(HB_EV_KEY_UP | 19, 0);   /* VCO A+B */
    run(4.0f, 1); report("+ VCO A and B, a key (7 s)", 7.0f);
    select_drone(0); enc(HB_ENC_ALGORITHM, 70);                /* drone 1 VOLT 88 %: cross-FM */
    for (i = 0; i < NS50; i++) s50[0].act[i] = 1;
    cpu = run(10.0f, 1); report("+ drone 1 all 5 osc, VOLT 88 % FM", 10.0f);
    printf("  CPU now: %.1f%% of real time on this computer\n", cpu / 10.0 * 100.0);
    { uint32_t d; for (d = 0; d < ND; d++) gate[d] = 1; for (d = 0; d < 4; d++) { s50[d].volt = 1.0f; for (i = 0; i < NS50; i++) s50[d].act[i] = 1; }
      f_res[0] = f_res[1] = 1.0f; d_gain = 1.0f; d_blend = 1.0f; rv_decay = 60.0f; ps[1].fm = ps[1].am = 1; ps[1].noise = 1.0f; }
    hb_module.ui(HB_EV_KEY_DOWN | 26, 0); vco[0].sub = vco[1].sub = 1; vco[0].wave = 3; vco[1].wave = 5;
    cpu = run(30.0f, 0); report("stress: everything at maximum (30 s)", 30.0f);
    printf("  worst-case CPU: %.1f%% of real time on this computer\n", cpu / 30.0 * 100.0);
    wav_close();
    /* save / load */
    s50[1].freq[2] = 1.234f; f_freq[0] = 0.4321f; rv_mix = 0.5f; save_sound();
    defaults(); load_sound();
    printf("save/load: %.3f %.4f %.2f (sizeof saved_t %u)\n", s50[1].freq[2], f_freq[0], rv_mix, (unsigned)sizeof(saved_t));
    /* screens */
    hb_module.init(&host);
    for (i = 0; i < 400; i++) { static int32_t o[512]; hb_module.render(o, 256); }
    shot("1_home_drone2"); key(DRONE_KEY[2]); shot("2_home_drone3_papa"); select_drone(1);
    tap(HB_BTN_EDIT); shot("3_edit1"); tap(HB_BTN_EDIT); shot("4_edit2"); tap(HB_BTN_EDIT);
    tap(HB_BTN_FX); shot("5_reverb"); tap(HB_BTN_FX);
    tap(HB_BTN_GLO); shot("6_filters"); tap(HB_BTN_GLO); shot("7_filtermod"); tap(HB_BTN_GLO); shot("8_dist"); tap(HB_BTN_GLO);
    tap(HB_BTN_LFO); shot("9_lfo"); tap(HB_BTN_LFO); shot("a_joy"); tap(HB_BTN_LFO);
    tap(HB_BTN_ENV); shot("b_vcomix"); tap(HB_BTN_ENV);
    tap(HB_BTN_ARP); shot("c_vcoa"); tap(HB_BTN_ARP); shot("d_vcoa_env"); tap(HB_BTN_ARP); tap(HB_BTN_ARP); tap(HB_BTN_ARP);
    tap(HB_BTN_SEQ); shot("e_seq1"); tap(HB_BTN_SEQ); shot("f_seq2"); tap(HB_BTN_SEQ);
    (void)argc; (void)argv;
    return 0;
}
