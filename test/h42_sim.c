/* h42_sim.c: runs helio42/helio42.c on a computer: a scripted performance into helio42_test.wav, checks
 * (clipping, NaN, CPU against HELIO's numbers), save/load, SWEET, and the screens as PPM pictures.
 * Build: cc -O2 -Idock/firmware/dock -Idock/firmware/gen -Ihelio42 -o h42_sim test/h42_sim.c -lm */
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
    now_ms += 2000;                                 /* any message is over */
    hb_module.draw(1);
    snprintf(path, sizeof path, "screens/%s.ppm", name);
    f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6 240 240 255\n");
    for (i = 0; i < 240 * 240; i++) {
        uint16_t c = fb[i];
        uint8_t rgb[3] = {(uint8_t)((c >> 11) << 3), (uint8_t)(((c >> 5) & 63) << 2), (uint8_t)((c & 31) << 3)};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}
static void key(uint32_t k) { hb_module.ui(HB_EV_KEY_DOWN | k, 0); hb_module.ui(HB_EV_KEY_UP | k, 0); }
static void btn(uint32_t b, int down) { hb_module.ui((down ? HB_EV_BTN_DOWN : HB_EV_BTN_UP) | b, 0); }
static void tap(uint32_t b) { btn(b, 1); btn(b, 0); }
static void enc(uint32_t e, int32_t c) { hb_module.ui(HB_EV_ENC | e, c); }
static void kdown(uint32_t k) { hb_module.ui(HB_EV_KEY_DOWN | k, 0); }
static void kup(uint32_t k) { hb_module.ui(HB_EV_KEY_UP | k, 0); }

static FILE *wav;
static uint32_t frames, clip, nan_;
static float peak;
static double sumsq, cpu_s;
static uint32_t cpu_blocks;
static void wav_open(const char *p) { wav = fopen(p, "wb"); fwrite("RIFF\0\0\0\0WAVEfmt \x10\0\0\0\x01\0\x02\0\x44\xac\0\0\x10\xb1\x02\0\x04\0\x10\0data\0\0\0\0", 1, 44, wav); }
static void wav_close(void)
{
    uint32_t d = frames * 4u, r = d + 36u;
    fseek(wav, 4, SEEK_SET); fwrite(&r, 4, 1, wav); fseek(wav, 40, SEEK_SET); fwrite(&d, 4, 1, wav); fclose(wav);
}
static void run(float secs, int write)
{
    static int32_t out[512];
    uint32_t b, i, nb = (uint32_t)(secs * 44100.0f / 256.0f);
    for (b = 0; b < nb; b++) {
        clock_t t;
        memset(out, 0, sizeof out);
        t = clock(); hb_module.render(out, 256); cpu_s += (double)(clock() - t) / CLOCKS_PER_SEC; cpu_blocks++;
        now_ms += 6;
        if (b % 8u == 0u) hb_module.draw(0);
        for (i = 0; i < 512; i++) {
            float x = (float)out[i] / 32767.0f, a = x < 0 ? -x : x;
            if (a > peak) peak = a;
            if (a > 0.999f) clip++;
            sumsq += (double)x * x;
        }
        if (fl[0].low != fl[0].low || fl[1].band != fl[1].band || rv_lp[0] != rv_lp[0]) nan_++;
        if (write) { int16_t s16[512]; for (i = 0; i < 512; i++) s16[i] = (int16_t)out[i]; fwrite(s16, 2, 512, wav); frames += 256; }
    }
}
static void report(const char *what, float secs)
{
    /* CPU: seconds of render per second of sound here; x 48 is the FM-1's % (measured: HELIO42 0.73 s / 232 s = 35 %) */
    printf("%-38s peak %.3f rms %.4f clipped %u NaN %u  CPU here %.2f %%\n", what, peak,
           sqrt(sumsq / (secs * 44100.0 * 2.0)), clip, nan_, cpu_s / (cpu_blocks * 256.0 / 44100.0) * 100.0);
    peak = 0; sumsq = 0; clip = 0; cpu_s = 0; cpu_blocks = 0;
}

int main(void)
{
    uint32_t d, o;
    hb_module.init(&host);
    wav_open("helio42_test.wav");
    key(DRONE_KEY[0]); run(8.0f, 1); report("drone 1 (HELIO drone)", 8.0f);
    key(DRONE_KEY[2]); run(8.0f, 1); report("+ drone 3 Papa Srapa (FM)", 8.0f);
    enc(HB_ENC_KNOB1, 30); enc(HB_ENC_ALGORITHM, 20); run(6.0f, 1); report("  its rate and depth up", 6.0f);
    key(PAPA_KEY[1]); run(6.0f, 1); report("  + AM", 6.0f);
    key(DRONE_KEY[1]); enc(HB_ENC_ALGORITHM, 50); run(8.0f, 1); report("+ drone 2, SWEET 100 %", 8.0f);
    tap(HB_BTN_GLO); enc(HB_ENC_KNOB2, 38); tap(HB_BTN_GLO); enc(HB_ENC_KNOB1, 1); enc(HB_ENC_KNOB3, 20); enc(HB_ENC_KNOB4, 30); tap(HB_BTN_GLO);
    run(8.0f, 1); report("filter A res 98 %, A band-pass, dist", 8.0f);
    key(DRONE_KEY[5]); key(DRONE_KEY[3]); key(DRONE_KEY[4]); run(10.0f, 1); report("all six drones", 10.0f);
    tap(HB_BTN_PLAY); kdown(19); run(4.0f, 1); kup(19); run(4.0f, 1); report("+ sequencer and a key (the voices)", 8.0f);
    tap(HB_BTN_PLAY); btn(HB_BTN_SEL, 1); tap(HB_BTN_PLAY); btn(HB_BTN_SEL, 0); run(8.0f, 1); report("all off: the tails", 8.0f);
    /* one drone as loud as it goes: saw, every oscillator full, volume 100 % */
    btn(HB_BTN_SEL, 1); tap(HB_BTN_PLAY); btn(HB_BTN_SEL, 0); run(8.0f, 0); report("(all off, tails)", 8.0f);
    key(DRONE_KEY[4]); dr[4].wave = 1.0f; dr[4].vol = 1.0f; dr[4].att_s = 0.1f; for (o = 0; o < NO; o++) dr[4].o[o].level = 1.0f;
    run(6.0f, 1); report("one drone at its loudest", 6.0f);
    wav_close();
    /* stress: everything on, at its worst */
    hb_module.init(&host);
    for (d = 0; d < ND; d++) key(DRONE_KEY[d]);
    for (d = 0; d < ND; d++) { dr[d].wave = 1.0f; dr[d].sweet = 1.0f; for (o = 0; o < NO; o++) dr[d].o[o].ldepth = 1.0f; }
    for (d = 0; d < 2u; d++) { ps[d].fm = ps[d].am = 1; ps[d].noise = 1.0f; ps[d].mod = 1.0f; ps[d].rate = 1.0f; }
    fl[0].res = fl[1].res = 1.0f; d_blend = 1.0f; d_gain = 1.0f; rv_decay = 60.0f; rv_mix = 1.0f;
    dl_feed = 0.95f; dl_mix = 1.0f; v_res = 1.0f; noise_lv = 1.0f; sh_rate = 8.0f; sq_bpm = 300.0f; tap(HB_BTN_PLAY); kdown(26);
    run(30.0f, 0); report("stress: everything at maximum (30 s)", 30.0f);
    /* save / load */
    hb_module.init(&host);
    ps[1].rate = 0.77f; ps[1].am = 1; ps[1].fm = 0; ps[0].noise = 0.25f; fl[1].bp = 1; d_gain = 0.66f; d_blend = 0.41f;
    dr[0].sweet = 0.5f; dr[1].o[2].tune = 3.33f; prog = 2; save_sound();
    defaults(); load_sound();
    printf("save/load: papa6 rate %.2f am %u fm %u, papa3 noise %.2f, B bp %u, dist %.2f/%.2f, sweet1 %.2f, d2o3 %.2f, prog %u, %u bytes\n",
           ps[1].rate, ps[1].am, ps[1].fm, ps[0].noise, fl[1].bp, d_gain, d_blend, dr[0].sweet, dr[1].o[2].tune, prog, store_n);
    /* SWEET */
    prog = 0; sweet_update();
    printf("SWEET DREAM:"); for (d = 0; d < ND; d++) if (!PAPA[d]) printf(" D%u %s%s", d + 1u, NOTE_NAME[dr[d].ch_root], CH[dr[d].ch_type].name); printf("\n");
    /* screens */
    store_n = 0; hb_module.init(&host);
    key(DRONE_KEY[0]); key(DRONE_KEY[1]); key(DRONE_KEY[2]);
    run(3.0f, 0);
    key(DRONE_KEY[0]); key(DRONE_KEY[0]); enc(HB_ENC_ALGORITHM, 35); run(1.0f, 0); shot("0_home_drone1_sweet");
    key(DRONE_KEY[2]); key(DRONE_KEY[2]); run(1.0f, 0); shot("1_home_drone3_papa");
    tap(HB_BTN_EDIT); shot("2_papa_edit"); tap(HB_BTN_EDIT);
    key(DRONE_KEY[1]); key(DRONE_KEY[1]);
    tap(HB_BTN_EDIT); shot("3_edit_levels"); tap(HB_BTN_EDIT);
    tap(HB_BTN_GLO); shot("4_filters"); tap(HB_BTN_GLO); shot("5_type_dist"); tap(HB_BTN_GLO);
    tap(HB_BTN_FX); shot("6_reverb"); tap(HB_BTN_FX); tap(HB_BTN_FX); shot("6b_limiter"); tap(HB_BTN_FX);
    tap(HB_BTN_ENV); shot("7_env"); tap(HB_BTN_ENV);
    tap(HB_BTN_ARP); shot("8_voice"); tap(HB_BTN_ARP); tap(HB_BTN_ARP); tap(HB_BTN_ARP);
    tap(HB_BTN_SEQ); tap(HB_BTN_SEQ); shot("9_steps"); tap(HB_BTN_SEQ);
    return 0;
}
