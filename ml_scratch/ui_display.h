/*
 * JC4827W543 touchscreen user interface for ml_scratch
 *
 * Display: NV3041A 480x272 over QSPI (Arduino_GFX), landscape 480x272 (rotation 2)
 * Touch:   GT911 on I2C pins 8/4 (TAMC_GT911, uses global Wire)
 * AS5600:  scratch sensor on Wire1 pins 18/17
 * Fader:   cross fader potentiometer on GPIO16 (cuts the audio channel)
 * Fonts:   NASA fonts from ./fonts (BFF bitmap format, decoded here for Arduino_GFX)
 *
 * The UI is drawn into a PSRAM canvas and pushed to the display in small row bands
 * with fast block transfers, so the audio loop is not blocked by slow pixel writes.
 */

#ifndef UI_DISPLAY_H_
#define UI_DISPLAY_H_

#include <Arduino.h>
#include <Wire.h>
#include <TAMC_GT911.h>
#include <PINS_JC4827W543.h>

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <esp_sleep.h>
#include <driver/gpio.h>
#include <driver/rtc_io.h>

#include "fonts/nasa_fonts.h"

/* ---------- public state ---------- */
static int ui_selected = 0;
static float ui_pitch = 1.0f;     /* manual pitch for the selected sample (-2.0 .. +2.0) */
static float ui_volume = 0.02f;   /* screen volume for the selected sample (0.0 .. 1.0) */
static bool ui_fader_cut = false; /* true = physical cross fader cuts the audio channel */
static bool ui_fader_invert = true;  /* false = low end cuts, true = high end cuts */
static int ui_touch_thresh = 20;  /* MPR121 touch threshold (higher = less sensitive) */
static float ui_jog_sens = 1.0f;  /* jog wheel sensitivity multiplier (0.25 .. 2.00) */
static int ui_jog_smooth = 84;  /* AS5600 pitch smoothing, 0..100 % (84 = old fixed value) */
static bool ui_live_mode = false; /* false = CONFIG (faders + flip/power), true = LIVE */
static bool ui_hotcues_view = false; /* LIVE: true = 4x2 hotcue pad grid instead of faders */
static bool ui_hotcue_trig_pending = false;
static float ui_hotcue_trig_pos = 0.0f;

/* ---------- layout (landscape 480x272, rotated 90 deg left from portrait) ---------- */
#define UI_W 480
#define UI_H 272
#define UI_ROT 2 /* Arduino_GFX rotation: 180 deg (90 deg left from the old rotation 3) */

#define UI_WAVE_H 68
#define UI_WAVE_X0 6
#define UI_WAVE_COLS 438
#define UI_WAVE_CY 34
#define UI_WAVE_AMP 26
#define UI_WAVE_ZOOM_MAX 5 /* 1x, 2x, 4x, 8x, 16x, 32x */
#define UI_WAVE_BTN_W 26
#define UI_WAVE_BTN_H 26
#define UI_WAVE_BTN_X (UI_W - 4 - UI_WAVE_BTN_W)
#define UI_WAVE_BTN_PLUS_Y 6
#define UI_WAVE_BTN_MINUS_Y 36
#define UI_WAVE_FINE 8192 /* fine envelope bins for zoom scrolling */

#define UI_BTN_X 13
#define UI_BTN_Y 74
#define UI_BTN_COLS 5
#define UI_BTN_W 86
#define UI_BTN_H 36
#define UI_BTN_GAP_X 6
#define UI_BTN_GAP_Y 6

#define UI_SL_COUNT 5
#define UI_SL_TOP 132
#define UI_SL_BOT 246
#define UI_SL_W 14
#define UI_SL_VALUE_Y 250
#define UI_TOUCH_MIN 5
#define UI_TOUCH_MAX 60
#define UI_SENS_MIN 0.25f
#define UI_SENS_MAX 2.0f

#define UI_MODE_X 356
#define UI_MODE_Y 134
#define UI_MODE_W 114
#define UI_MODE_H 38
#define UI_FLIP_X 356
#define UI_FLIP_Y 180
#define UI_FLIP_W 114
#define UI_FLIP_H 38
#define UI_SAMPLE_X 356
#define UI_SAMPLE_Y 180
#define UI_SAMPLE_W 55
#define UI_SAMPLE_H 38
#define UI_HOTCUE_X 415
#define UI_HOTCUE_W 55
#define UI_HC_X0 6
#define UI_HC_Y0 136
#define UI_HC_W 81
#define UI_HC_H 56
#define UI_HC_GAP_X 6
#define UI_HC_GAP_Y 8
#define UI_HC_COLS 4
#define UI_HC_ROWS 2
#define UI_PWR_X 356
#define UI_PWR_Y 226
#define UI_PWR_W 114
#define UI_PWR_H 38

#define UI_PITCH_MIN (-2.0f)
#define UI_PITCH_MAX (2.0f)

/* QESSEQ16 palette (ScreenPanel.cpp) */
#define UI_BG 0x0000       /* page: black */
#define UI_CARD 0x18E3     /* card / track: #1C1C1C */
#define UI_GRID 0x2965     /* hairline: #292929 */
#define UI_EDGE 0x4A49     /* chip edge: #4A4A4A */
#define UI_BTN 0x18E3      /* level-bar track: #1C1C1C */
#define UI_DIM 0x8C71      /* dim text: #8C8C8C */
#define UI_CAPTION 0xC618  /* caption: #C6C6C6 */
#define UI_TEXT 0xFFFF     /* value: white */
#define UI_ACCENT 0x07FF   /* live / selected: cyan */
#define UI_TEAL 0x0596     /* written: #00B0B0 */

#define UI_BTN_RADIUS 5    /* QESSEQ16 legend chip radius */
#define UI_BAR_RADIUS 7    /* rounded level bar track */

static const char *ui_sample_names[] = { "ARP", "DRUM", "CHIRP", "BASS", "SOURCE" };
#define UI_SAMPLE_COUNT 5
static bool ui_hotcue_set[UI_SAMPLE_COUNT][4]; /* hotcue stored per sample and pad */
static float ui_hotcue_pos[UI_SAMPLE_COUNT][4]; /* stored playback position in samples */

/* min/max envelope of each sample, built once at start */
static int8_t ui_wave_min[UI_SAMPLE_COUNT][UI_WAVE_COLS];
static int8_t ui_wave_max[UI_SAMPLE_COUNT][UI_WAVE_COLS];
static uint32_t ui_wave_samples[UI_SAMPLE_COUNT]; /* PCM sample count per sample */
static float ui_play_pos_f[UI_SAMPLE_COUNT];     /* tracked playback position (samples) */
static int ui_wave_zoom = 0;                     /* zoom exponent: 1x .. 32x */
static int32_t ui_wave_win_start = 0;            /* first visible sample (can be negative when centered) */
static uint32_t ui_wave_win_len = 1;             /* visible sample count */
static int8_t ui_fine_min[UI_WAVE_FINE];
static int8_t ui_fine_max[UI_WAVE_FINE];
static int ui_cursor_col = -1;                  /* current cursor column, -1 = none */
static uint32_t ui_last_cursor_ms = 0;

/* ---------- BFF bitmap font decoder (for fonts/nasa_fonts.h) ---------- */
struct BffFont
{
    const uint8_t *data = nullptr;
    uint32_t loca_pos = 0;
    uint32_t loca_count = 0;
    uint32_t glyf_pos = 0;
    uint32_t glyf_size = 0;
    uint32_t cmap_range_start = 0;
    uint16_t cmap_range_len = 0;
    uint16_t cmap_gid_off = 0;
    uint8_t cmap_fmt = 0;
    int16_t ascent = 0;
    int16_t descent = 0;
    uint8_t loca_fmt = 0;
    uint8_t adv_fmt = 0;
    uint8_t bpp = 1;
    uint8_t xybits = 0;
    uint8_t whbits = 0;
    uint8_t advbits = 0;
    uint8_t comp = 0;
};

static uint16_t bff_u16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t bff_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool bff_tag_is(const uint8_t *p, const char *tag)
{
    return (p[0] == tag[0]) && (p[1] == tag[1]) && (p[2] == tag[2]) && (p[3] == tag[3]);
}

static bool bff_init(BffFont &f, const uint8_t *data)
{
    memset(&f, 0, sizeof(f));
    f.data = data;

    uint32_t off = 0;
    uint32_t head_off = 0, head_sz = 0;
    uint32_t cmap_off = 0, cmap_sz = 0;
    uint32_t loca_off = 0, loca_sz = 0;
    uint32_t glyf_off = 0, glyf_sz = 0;

    for (int i = 0; i < 8; i++)
    {
        uint32_t rec_sz = bff_u32(data + off);
        if (rec_sz < 8)
        {
            break;
        }
        const uint8_t *tag = data + off + 4;
        if (bff_tag_is(tag, "head")) { head_off = off; head_sz = rec_sz; }
        else if (bff_tag_is(tag, "cmap")) { cmap_off = off; cmap_sz = rec_sz; }
        else if (bff_tag_is(tag, "loca")) { loca_off = off; loca_sz = rec_sz; }
        else if (bff_tag_is(tag, "glyf")) { glyf_off = off; glyf_sz = rec_sz; }
        off += rec_sz;
        if (head_sz && cmap_sz && loca_sz && glyf_sz)
        {
            break;
        }
    }

    if (head_sz < 44 || cmap_sz < 24 || loca_sz < 12 || glyf_sz < 8)
    {
        return false;
    }

    const uint8_t *hp = data + head_off + 8;
    f.ascent = (int16_t)bff_u16(hp + 8);
    f.descent = (int16_t)bff_u16(hp + 10);
    f.loca_fmt = hp[26];
    f.adv_fmt = hp[28];
    f.bpp = hp[29];
    f.xybits = hp[30];
    f.whbits = hp[31];
    f.advbits = hp[32];
    f.comp = hp[33];

    if (f.bpp != 1 || f.comp != 0)
    {
        return false; /* these NASA fonts are 1 bpp, uncompressed */
    }

    const uint8_t *cp = data + cmap_off + 8;
    uint32_t sub_count = bff_u32(cp);
    if (sub_count < 1)
    {
        return false;
    }
    const uint8_t *h = cp + 4;
    f.cmap_range_start = bff_u32(h + 4);
    f.cmap_range_len = bff_u16(h + 8);
    f.cmap_gid_off = bff_u16(h + 10);
    f.cmap_fmt = h[14];
    if (f.cmap_fmt != 2)
    {
        return false; /* format 2 = contiguous tiny range */
    }

    const uint8_t *lp = data + loca_off + 8;
    f.loca_count = bff_u32(lp);
    f.loca_pos = loca_off + 12;

    f.glyf_pos = glyf_off + 8;
    f.glyf_size = glyf_sz - 8;
    return (f.loca_count > 0);
}

static uint16_t bff_gid(const BffFont &f, char c)
{
    uint32_t cp = (uint8_t)c;
    if (cp < f.cmap_range_start || cp >= (uint32_t)(f.cmap_range_start + f.cmap_range_len))
    {
        return 0;
    }
    return (uint16_t)(f.cmap_gid_off + (cp - f.cmap_range_start));
}

static bool bff_glyph_off(const BffFont &f, uint16_t gid, uint32_t &off, uint32_t &len)
{
    if (gid >= f.loca_count)
    {
        return false;
    }
    uint32_t a = f.loca_fmt ? bff_u32(f.data + f.loca_pos + (uint32_t)gid * 4)
                            : bff_u16(f.data + f.loca_pos + (uint32_t)gid * 2);
    uint32_t b = f.glyf_size + 8;
    if ((uint32_t)gid + 1 < f.loca_count)
    {
        b = f.loca_fmt ? bff_u32(f.data + f.loca_pos + (uint32_t)(gid + 1) * 4)
                       : bff_u16(f.data + f.loca_pos + (uint32_t)(gid + 1) * 2);
    }
    a = (a >= 8) ? (a - 8) : 0;
    b = (b >= 8) ? (b - 8) : 0;
    if (a >= f.glyf_size)
    {
        return false;
    }
    if (b <= a || b > f.glyf_size)
    {
        b = f.glyf_size;
    }
    off = a;
    len = b - a;
    return len > 0;
}

struct BffBits
{
    const uint8_t *p;
    uint32_t bits;
    uint32_t pos;

    uint32_t read(uint8_t n)
    {
        uint32_t v = 0;
        while (n--)
        {
            uint32_t b = 0;
            if (pos < bits)
            {
                b = (p[pos >> 3] >> (7 - (pos & 7))) & 1u;
            }
            v = (v << 1) | b;
            pos++;
        }
        return v;
    }

    int32_t read_signed(uint8_t n)
    {
        if (n == 0)
        {
            return 0;
        }
        uint32_t v = read(n);
        uint32_t sign = 1u << (n - 1);
        return (int32_t)((v & sign) ? (v | (~0u << n)) : v);
    }
};

static int bff_line_height(const BffFont &f)
{
    return (int)f.ascent - (int)f.descent;
}

static float bff_advance(const BffFont &f, uint32_t adv_raw)
{
    return f.adv_fmt ? ((float)adv_raw / 16.0f) : (float)adv_raw;
}

static int bff_text_width(const BffFont &f, const char *s)
{
    float cx = 0.0f;
    for (const char *p = s; *p; ++p)
    {
        uint16_t gid = bff_gid(f, *p);
        uint32_t off = 0, len = 0;
        if (gid == 0 || !bff_glyph_off(f, gid, off, len))
        {
            cx += (float)f.ascent * 0.3f;
            continue;
        }
        BffBits br = { f.data + f.glyf_pos + off, len * 8, 0 };
        uint32_t adv_raw = br.read(f.advbits);
        cx += bff_advance(f, adv_raw);
    }
    return (int)(cx + 0.5f);
}

static void bff_draw_text(Arduino_GFX *dst, const BffFont &f, int x, int y, const char *s, uint16_t color)
{
    float cx = (float)x;
    int line_h = bff_line_height(f);
    for (const char *p = s; *p; ++p)
    {
        uint16_t gid = bff_gid(f, *p);
        uint32_t off = 0, len = 0;
        if (gid == 0 || !bff_glyph_off(f, gid, off, len))
        {
            cx += (float)f.ascent * 0.3f;
            continue;
        }
        const uint8_t *g = f.data + f.glyf_pos + off;
        BffBits br = { g, len * 8, 0 };
        uint32_t adv_raw = br.read(f.advbits);
        int32_t bx = br.read_signed(f.xybits);
        int32_t by = br.read_signed(f.xybits);
        uint32_t gw = br.read(f.whbits);
        uint32_t gh = br.read(f.whbits);
        float adv = bff_advance(f, adv_raw);

        if (gw > 0 && gh > 0 && gw < 40 && gh < 40)
        {
            int gx = (int)(cx + 0.5f) + bx;
            int gy = y + ((int)f.ascent - (by + (int)gh));
            for (uint32_t row = 0; row < gh; row++)
            {
                for (uint32_t col = 0; col < gw; col++)
                {
                    if (br.read(1))
                    {
                        int px = gx + (int)col;
                        int py = gy + (int)row;
                        if (px >= 0 && px < UI_W && py >= 0 && py < UI_H)
                        {
                            dst->drawPixel(px, py, color);
                        }
                    }
                }
            }
        }
        cx += adv;
    }
}

/* ---------- PSRAM canvas with fast dirty-band flush ---------- */
class UiCanvas : public Arduino_Canvas
{
public:
    UiCanvas(int16_t w, int16_t h, Arduino_G *output) : Arduino_Canvas(w, h, output) {}

    bool begin(int32_t speed = GFX_NOT_DEFINED) override
    {
        if (speed != GFX_SKIP_OUTPUT_BEGIN && _output)
        {
            _output->begin(speed);
        }
        if (!_framebuffer)
        {
            size_t s = (size_t)_width * (size_t)_height * 2;
#if defined(ESP32)
            _framebuffer = (uint16_t *)ps_malloc(s);
            if (!_framebuffer)
            {
                _framebuffer = (uint16_t *)malloc(s);
            }
#else
            _framebuffer = (uint16_t *)malloc(s);
#endif
        }
        return _framebuffer != nullptr;
    }

    uint16_t *fb(void) { return _framebuffer; }
};

static UiCanvas *ui_canvas = nullptr;
static BffFont ui_font16;
static BffFont ui_font12;
static BffFont ui_font10;
static bool ui_fonts_ok = false;
static bool ui_dirty_rows[UI_H];

TAMC_GT911 ui_touch(TOUCH_SDA, TOUCH_SCL, TOUCH_INT, TOUCH_RES, UI_W, UI_H);

static bool ui_was_touched = false;
static bool ui_jog_led_on = false; /* jog wheel touch indicator (bottom right) */
static int ui_active_slider = -1; /* 0 = pitch, 1 = volume */
static uint32_t ui_last_touch_ms = 0;
static uint32_t ui_last_sensor_draw_ms = 0;
static float ui_shown_sensor_pitch = 0.0f;
static char ui_sensor_text[16] = { 0 };

/* ---------- dirty tracking and fast flush ---------- */
static void ui_mark_rows(int y, int h)
{
    if (y < 0) { h += y; y = 0; }
    if (y + h > UI_H) { h = UI_H - y; }
    for (int i = 0; i < h; i++)
    {
        ui_dirty_rows[y + i] = true;
    }
}

static void ui_flush_band(void)
{
    if (!ui_canvas || !ui_canvas->fb())
    {
        return;
    }
    int y = 0;
    while (y < UI_H && !ui_dirty_rows[y]) y++;
    if (y >= UI_H)
    {
        return;
    }
    int y2 = y;
    while (y2 < UI_H && ui_dirty_rows[y2]) y2++;
    for (int i = y; i < y2; i++)
    {
        ui_dirty_rows[i] = false;
    }
    gfx->setAddrWindow(0, (int16_t)y, UI_W, (uint16_t)(y2 - y));
    gfx->writePixels(ui_canvas->fb() + (uint32_t)y * UI_W, (uint32_t)UI_W * (y2 - y));
}

/* ---------- drawing helpers ---------- */
static void ui_fill(int x, int y, int w, int h, uint16_t color)
{
    if (!ui_canvas)
    {
        return;
    }
    ui_canvas->fillRect(x, y, w, h, color);
    ui_mark_rows(y, h);
}

static void ui_fill_round(int x, int y, int w, int h, int r, uint16_t color)
{
    if (!ui_canvas)
    {
        return;
    }
    ui_canvas->fillRoundRect(x, y, w, h, r, color);
    ui_mark_rows(y, h);
}

static void ui_draw_round(int x, int y, int w, int h, int r, uint16_t color)
{
    if (!ui_canvas)
    {
        return;
    }
    ui_canvas->drawRoundRect(x, y, w, h, r, color);
    ui_mark_rows(y, h);
}

static void ui_text(const BffFont &f, int x, int y, const char *s, uint16_t color)
{
    if (!ui_canvas || !f.data)
    {
        return;
    }
    bff_draw_text(ui_canvas, f, x, y, s, color);
    ui_mark_rows(y - 2, bff_line_height(f) + 6);
}

static void ui_text_centered(const BffFont &f, int x, int y, int w, int h, const char *s, uint16_t color)
{
    int tw = bff_text_width(f, s);
    int th = bff_line_height(f);
    ui_text(f, x + (w - tw) / 2, y + (h - th) / 2, s, color);
}

/* ---------- UI elements ---------- */
static void ui_build_waveforms(void)
{
    memset(ui_wave_min, 0, sizeof(ui_wave_min));
    memset(ui_wave_max, 0, sizeof(ui_wave_max));
    memset(ui_wave_samples, 0, sizeof(ui_wave_samples));
    memset(ui_play_pos_f, 0, sizeof(ui_play_pos_f));
    uint32_t count = sizeof(sample_list) / sizeof(sample_list[0]);
    if (count > UI_SAMPLE_COUNT)
    {
        count = UI_SAMPLE_COUNT;
    }
    for (uint32_t s = 0; s < count; s++)
    {
        const uint8_t *d = sample_list[s].data;
        int len = sample_list[s].len;
        if (len < 44)
        {
            continue;
        }
        /* standard 44-byte WAV header: data size at 40, PCM at 44 */
        uint32_t data_size = (uint32_t)d[40] | ((uint32_t)d[41] << 8) |
                             ((uint32_t)d[42] << 16) | ((uint32_t)d[43] << 24);
        if (data_size > (uint32_t)(len - 44))
        {
            data_size = (uint32_t)(len - 44);
        }
        uint32_t samples = data_size / 2;
        ui_wave_samples[s] = samples;
    }
}

static void ui_build_wave_fine(void)
{
    int s = ui_selected;
    uint32_t cnt = ui_wave_samples[s];
    memset(ui_fine_min, 0, sizeof(ui_fine_min));
    memset(ui_fine_max, 0, sizeof(ui_fine_max));
    if (cnt == 0)
    {
        return;
    }
    const uint8_t *d = sample_list[s].data;
    for (uint32_t f = 0; f < UI_WAVE_FINE; f++)
    {
        uint32_t a = (uint32_t)(((uint64_t)cnt * f) / UI_WAVE_FINE);
        uint32_t b = (uint32_t)(((uint64_t)cnt * (f + 1)) / UI_WAVE_FINE);
        if (a >= cnt)
        {
            continue;
        }
        if (b <= a) b = a + 1;
        if (b > cnt) b = cnt;
        int16_t mn = 0, mx = 0;
        for (uint32_t k = a; k < b; k++)
        {
            int16_t v = (int16_t)((uint16_t)d[44 + k * 2] | ((uint16_t)d[44 + k * 2 + 1] << 8));
            if (v < mn) mn = v;
            if (v > mx) mx = v;
        }
        int vmin = mn / 256;
        int vmax = mx / 256;
        if (vmin < -127) vmin = -127;
        if (vmax > 127) vmax = 127;
        ui_fine_min[f] = (int8_t)vmin;
        ui_fine_max[f] = (int8_t)vmax;
    }
}

static void ui_update_wave_window(void)
{
    uint32_t cnt = ui_wave_samples[ui_selected];
    if (cnt == 0)
    {
        ui_wave_win_start = 0;
        ui_wave_win_len = 1;
        return;
    }
    if (ui_wave_zoom == 0)
    {
        ui_wave_win_start = 0;
        ui_wave_win_len = cnt;
        return;
    }
    uint32_t len = cnt >> ui_wave_zoom;
    if (len < UI_WAVE_COLS)
    {
        len = UI_WAVE_COLS;
    }
    if (len > cnt)
    {
        len = cnt;
    }
    ui_wave_win_len = len;
    if (len >= cnt)
    {
        ui_wave_win_start = 0;
    }
    else
    {
        /* keep the play cursor in the middle while zoomed in */
        ui_wave_win_start = (int32_t)ui_play_pos_f[ui_selected] - (int32_t)(len / 2);
    }
}

static void ui_build_wave_visible(void)
{
    int s = ui_selected;
    uint32_t cnt = ui_wave_samples[s];
    if (cnt == 0)
    {
        memset(ui_wave_min[s], 0, sizeof(ui_wave_min[s]));
        memset(ui_wave_max[s], 0, sizeof(ui_wave_max[s]));
        return;
    }
    int32_t start = ui_wave_win_start;
    uint32_t win = ui_wave_win_len;
    for (int col = 0; col < UI_WAVE_COLS; col++)
    {
        int32_t sa = start + (int32_t)(((uint64_t)win * (uint32_t)col) / UI_WAVE_COLS);
        int32_t sb = start + (int32_t)(((uint64_t)win * (uint32_t)(col + 1)) / UI_WAVE_COLS);
        if (sb <= 0 || sa >= (int32_t)cnt)
        {
            ui_wave_min[s][col] = 0;
            ui_wave_max[s][col] = 0;
            continue;
        }
        if (sa < 0) sa = 0;
        if (sb > (int32_t)cnt) sb = (int32_t)cnt;
        if (sb <= sa)
        {
            ui_wave_min[s][col] = 0;
            ui_wave_max[s][col] = 0;
            continue;
        }
        uint32_t fa = (uint32_t)(((uint64_t)sa * UI_WAVE_FINE) / cnt);
        uint32_t fb = (uint32_t)(((uint64_t)sb * UI_WAVE_FINE) / cnt);
        if (fb <= fa) fb = fa + 1;
        if (fa >= UI_WAVE_FINE) fa = UI_WAVE_FINE - 1;
        if (fb > UI_WAVE_FINE) fb = UI_WAVE_FINE;
        int mn = 0, mx = 0;
        for (uint32_t k = fa; k < fb; k++)
        {
            int vmin = ui_fine_min[k];
            int vmax = ui_fine_max[k];
            if (vmin < mn) mn = vmin;
            if (vmax > mx) mx = vmax;
        }
        ui_wave_min[s][col] = (int8_t)mn;
        ui_wave_max[s][col] = (int8_t)mx;
    }
}

static void ui_wave_draw_col(int col)
{
    if (!ui_canvas || col < 0 || col >= UI_WAVE_COLS)
    {
        return;
    }
    int x = UI_WAVE_X0 + col;
    ui_canvas->fillRect(x, 0, 1, UI_WAVE_H - 2, UI_BG);
    ui_canvas->drawPixel(x, UI_WAVE_CY, UI_GRID);
    int lo = ui_wave_min[ui_selected][col];
    int hi = ui_wave_max[ui_selected][col];
    int y_top = UI_WAVE_CY - (hi * UI_WAVE_AMP) / 127;
    int y_bot = UI_WAVE_CY - (lo * UI_WAVE_AMP) / 127;
    if (y_top > y_bot)
    {
        int t = y_top; y_top = y_bot; y_bot = t;
    }
    if (y_top == y_bot)
    {
        y_bot = y_top + 1;
    }
    if (y_top < 2) y_top = 2;
    if (y_bot > UI_WAVE_H - 4) y_bot = UI_WAVE_H - 4;
    ui_canvas->fillRect(x, y_top, 1, y_bot - y_top + 1, UI_ACCENT);
}

static void ui_draw_waveform(void)
{
    if (!ui_canvas)
    {
        return;
    }
    ui_canvas->fillRect(0, 0, UI_W, UI_WAVE_H, UI_BG);
    for (int col = 0; col < UI_WAVE_COLS; col++)
    {
        ui_wave_draw_col(col);
    }
    ui_fill(0, UI_WAVE_H - 2, UI_W, 1, UI_ACCENT); /* rule under the waveform */
    ui_cursor_col = -1;
    ui_mark_rows(0, UI_WAVE_H);
}

/* copy a small strip of the framebuffer to the display (no dirty-row cost) */
static uint16_t ui_strip_buf[UI_WAVE_H];

static void ui_flush_wave_col(int col)
{
    if (!ui_canvas || !ui_canvas->fb() || !gfx || col < 0 || col >= UI_WAVE_COLS)
    {
        return;
    }
    int x = UI_WAVE_X0 + col;
    const int y = 2;
    const int h = UI_WAVE_H - 6;
    uint16_t *fb = ui_canvas->fb();
    for (int r = 0; r < h; r++)
    {
        ui_strip_buf[r] = fb[(uint32_t)(y + r) * UI_W + (uint32_t)x];
    }
    gfx->setAddrWindow(x, (int16_t)y, 1, (uint16_t)h);
    gfx->writePixels(ui_strip_buf, (uint32_t)h);
}

static int ui_cursor_target_col(void)
{
    uint32_t cnt = ui_wave_samples[ui_selected];
    if (cnt == 0)
    {
        return 0;
    }
    if (ui_wave_zoom > 0 && ui_wave_win_len < cnt)
    {
        return UI_WAVE_COLS / 2; /* zoomed in: cursor stays in the middle */
    }
    float f = ui_play_pos_f[ui_selected] / (float)cnt;
    if (f < 0.0f) f = 0.0f;
    if (f > 1.0f) f = 1.0f;
    int col = (int)(f * (float)(UI_WAVE_COLS - 1) + 0.5f);
    if (col < 0) col = 0;
    if (col > UI_WAVE_COLS - 1) col = UI_WAVE_COLS - 1;
    return col;
}

/* 1-px white play cursor */
static void ui_cursor_draw_into_fb(int col)
{
    if (!ui_canvas || col < 0 || col >= UI_WAVE_COLS)
    {
        return;
    }
    const int y = 2;
    const int h = UI_WAVE_H - 6;
    ui_canvas->fillRect(UI_WAVE_X0 + col, y, 1, h, UI_TEXT);
}

/* redraw waveform under old cursor, draw cursor at current position, flush small strips */
static void ui_update_cursor(bool force)
{
    if (!ui_canvas || !ui_canvas->fb() || !gfx)
    {
        return;
    }
    int col = ui_cursor_target_col();
    if (!force && col == ui_cursor_col)
    {
        return;
    }
    int old = ui_cursor_col;
    if (old >= 0)
    {
        ui_wave_draw_col(old);
    }
    ui_cursor_draw_into_fb(col);
    ui_cursor_col = col;
    if (old >= 0 && old != col)
    {
        ui_flush_wave_col(old);
        ui_flush_wave_col(col);
    }
    else if (old < 0)
    {
        ui_flush_wave_col(col);
    }
}

static void ui_draw_zoom_button(int x, int y, const char *label, bool enabled)
{
    ui_fill(x, y, UI_WAVE_BTN_W, UI_WAVE_BTN_H, UI_BG);
    ui_fill_round(x, y, UI_WAVE_BTN_W, UI_WAVE_BTN_H, UI_BTN_RADIUS, UI_BG);
    ui_draw_round(x, y, UI_WAVE_BTN_W, UI_WAVE_BTN_H, UI_BTN_RADIUS, enabled ? UI_EDGE : UI_GRID);
    ui_text_centered(ui_font16, x, y, UI_WAVE_BTN_W, UI_WAVE_BTN_H, label, enabled ? UI_CAPTION : UI_DIM);
}

static void ui_draw_zoom_buttons(void)
{
    ui_draw_zoom_button(UI_WAVE_BTN_X, UI_WAVE_BTN_PLUS_Y, "+", ui_wave_zoom < UI_WAVE_ZOOM_MAX);
    ui_draw_zoom_button(UI_WAVE_BTN_X, UI_WAVE_BTN_MINUS_Y, "-", ui_wave_zoom > 0);
}

static void ui_zoom_wave(int dir)
{
    int z = ui_wave_zoom + dir;
    if (z < 0) z = 0;
    if (z > UI_WAVE_ZOOM_MAX) z = UI_WAVE_ZOOM_MAX;
    if (z == ui_wave_zoom)
    {
        return;
    }
    ui_wave_zoom = z;
    ui_update_wave_window();
    ui_build_wave_visible();
    ui_draw_waveform();
    ui_update_cursor(true);
    ui_draw_zoom_buttons();
}

/* called from the audio loop with the pitch used for the selected sample */
void Ui_AdvancePlayback(float pitch)
{
    uint32_t cnt = ui_wave_samples[ui_selected];
    if (cnt == 0 || pitch == 0.0f)
    {
        return;
    }
    float pos = ui_play_pos_f[ui_selected] + pitch * (float)SAMPLE_BUFFER_SIZE;
    float fcnt = (float)cnt;
    while (pos >= fcnt)
    {
        pos -= fcnt;
    }
    while (pos < 0.0f)
    {
        pos += fcnt;
    }
    ui_play_pos_f[ui_selected] = pos;
}

static void ui_draw_button(int i)
{
    if (i < 0 || i >= UI_SAMPLE_COUNT)
    {
        return;
    }
    int col = i % UI_BTN_COLS;
    int row = i / UI_BTN_COLS;
    int x = UI_BTN_X + col * (UI_BTN_W + UI_BTN_GAP_X);
    int y = UI_BTN_Y + row * (UI_BTN_H + UI_BTN_GAP_Y);
    bool on = (i == ui_selected);
    uint16_t fill = on ? UI_ACCENT : UI_BG;
    uint16_t edge = on ? UI_ACCENT : UI_EDGE;
    uint16_t fg = on ? UI_BG : UI_CAPTION;
    ui_fill(x, y, UI_BTN_W, UI_BTN_H, UI_BG);
    ui_fill_round(x, y, UI_BTN_W, UI_BTN_H, UI_BTN_RADIUS, fill);
    ui_draw_round(x, y, UI_BTN_W, UI_BTN_H, UI_BTN_RADIUS, edge);
    ui_text_centered(ui_font16, x, y, UI_BTN_W, UI_BTN_H, ui_sample_names[i], fg);
}

/* tiny 4x6 pixel font for the fader labels beside the tracks */
static const uint8_t ui_tiny_font[26][6] = {
    { 0x6, 0x9, 0x9, 0xF, 0x9, 0x9 }, /* A */
    { 0xE, 0x9, 0x9, 0xE, 0x9, 0xE }, /* B */
    { 0x7, 0x8, 0x8, 0x8, 0x8, 0x7 }, /* C */
    { 0xE, 0x9, 0x9, 0x9, 0x9, 0xE }, /* D */
    { 0xF, 0x8, 0x8, 0xE, 0x8, 0xF }, /* E */
    { 0xF, 0x8, 0x8, 0xE, 0x8, 0x8 }, /* F */
    { 0x7, 0x8, 0x8, 0xB, 0x9, 0x7 }, /* G */
    { 0x9, 0x9, 0x9, 0xF, 0x9, 0x9 }, /* H */
    { 0xF, 0x6, 0x6, 0x6, 0x6, 0xF }, /* I */
    { 0x3, 0x1, 0x1, 0x1, 0x9, 0x6 }, /* J */
    { 0x9, 0xA, 0xC, 0xA, 0x9, 0x9 }, /* K */
    { 0x8, 0x8, 0x8, 0x8, 0x8, 0xF }, /* L */
    { 0x9, 0xF, 0xF, 0x9, 0x9, 0x9 }, /* M */
    { 0x9, 0xD, 0xB, 0x9, 0x9, 0x9 }, /* N */
    { 0x6, 0x9, 0x9, 0x9, 0x9, 0x6 }, /* O */
    { 0xF, 0x9, 0x9, 0xF, 0x8, 0x8 }, /* P */
    { 0x6, 0x9, 0x9, 0x9, 0xA, 0x5 }, /* Q */
    { 0xE, 0x9, 0x9, 0xE, 0xA, 0x9 }, /* R */
    { 0x7, 0x8, 0x8, 0x6, 0x1, 0xE }, /* S */
    { 0xF, 0x6, 0x6, 0x6, 0x6, 0x6 }, /* T */
    { 0x9, 0x9, 0x9, 0x9, 0x9, 0x6 }, /* U */
    { 0x9, 0x9, 0x9, 0x9, 0x6, 0x6 }, /* V */
    { 0x9, 0x9, 0x9, 0xF, 0xF, 0x9 }, /* W */
    { 0x9, 0x9, 0x6, 0x6, 0x9, 0x9 }, /* X */
    { 0x9, 0x9, 0x6, 0x6, 0x6, 0x6 }, /* Y */
    { 0xF, 0x1, 0x2, 0x4, 0x8, 0xF }  /* Z */
};

static int ui_tiny_text_width(const char *s)
{
    int n = (int)strlen(s);
    return n > 0 ? n * 5 - 1 : 0;
}

static void ui_tiny_text(int x, int y, const char *s, uint16_t color)
{
    if (!ui_canvas)
    {
        return;
    }
    for (const char *p = s; *p; ++p)
    {
        if (*p >= 'A' && *p <= 'Z')
        {
            const uint8_t *g = ui_tiny_font[*p - 'A'];
            for (int row = 0; row < 6; row++)
            {
                for (int col = 0; col < 4; col++)
                {
                    if (g[row] & (0x8 >> col))
                    {
                        ui_canvas->drawPixel(x + col, y + row, color);
                    }
                }
            }
        }
        x += 5;
    }
    ui_mark_rows(y - 1, 8);
}

static int ui_slider_cx(int which)
{
    static const int cx[UI_SL_COUNT] = { 38, 108, 178, 248, 318 };
    if (which < 0 || which >= UI_SL_COUNT)
    {
        return 48;
    }
    return cx[which];
}

static float ui_slider_t(int which)
{
    switch (which)
    {
    case 0:
        return (ui_pitch - UI_PITCH_MIN) / (UI_PITCH_MAX - UI_PITCH_MIN);
    case 1:
        return ui_volume;
    case 2:
        return (float)(ui_touch_thresh - UI_TOUCH_MIN) / (float)(UI_TOUCH_MAX - UI_TOUCH_MIN);
    case 3:
        return (ui_jog_sens - UI_SENS_MIN) / (UI_SENS_MAX - UI_SENS_MIN);
    default:
        return (float)ui_jog_smooth / 100.0f;
    }
}

static void ui_draw_slider(int which)
{
    int cx = ui_slider_cx(which);
    int h = UI_SL_BOT - UI_SL_TOP;
    float t = ui_slider_t(which);
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;

    ui_fill(cx - 16, UI_SL_TOP - 3, 32, h + 6, UI_BG);
    /* QESSEQ16 vertical level bar: rounded dark track with cyan fill from the bottom */
    ui_fill_round(cx - UI_SL_W / 2, UI_SL_TOP, UI_SL_W, h, UI_BAR_RADIUS, UI_BTN);
    int fill_h = (int)(h * t + 0.5f);
    if (fill_h > 1)
    {
        ui_fill(cx - UI_SL_W / 2 + 1, UI_SL_BOT - fill_h + 1, UI_SL_W - 2, fill_h - 1, UI_ACCENT);
    }
}

static void ui_draw_slider_value(int which)
{
    char buf[16];
    if (which == 0)
    {
        snprintf(buf, sizeof(buf), "%+0.2f", ui_pitch);
    }
    else if (which == 1)
    {
        snprintf(buf, sizeof(buf), "%d%%", (int)(ui_volume * 100.0f + 0.5f));
    }
    else if (which == 2)
    {
        snprintf(buf, sizeof(buf), "%d", ui_touch_thresh);
    }
    else if (which == 3)
    {
        snprintf(buf, sizeof(buf), "%0.2fx", ui_jog_sens);
    }
    else
    {
        snprintf(buf, sizeof(buf), "%d%%", ui_jog_smooth);
    }
    int cx = ui_slider_cx(which);
    int tw = bff_text_width(ui_font12, buf);
    ui_fill(cx - 32, UI_SL_VALUE_Y - 2, 64, 16, UI_BG);
    ui_text(ui_font12, cx - tw / 2, UI_SL_VALUE_Y, buf, UI_TEXT);
}

static void ui_draw_jog_led(void)
{
    if (!ui_canvas)
    {
        return;
    }
    const int cx = 12;
    const int cy = 258;
    const int r = 5;
    ui_canvas->fillCircle(cx, cy, r, ui_jog_led_on ? UI_ACCENT : UI_BG);
    ui_canvas->drawCircle(cx, cy, r, UI_EDGE);
    ui_mark_rows(cy - r - 1, 2 * r + 3);
}

void Ui_SetJogTouched(bool touched)
{
    if (touched == ui_jog_led_on)
    {
        return;
    }
    ui_jog_led_on = touched;
    ui_draw_jog_led();
}

static void ui_draw_fader_state(void)
{
    const char *state = ui_fader_cut ? "FADER CUT" : "FADER ON";
    int ws = bff_text_width(ui_font10, state);
    ui_fill(230, 112, 120, 18, UI_BG);
    ui_text(ui_font10, 348 - ws, 116, state, ui_fader_cut ? UI_DIM : UI_ACCENT);
}

static void ui_draw_flip_button(void)
{
    ui_fill(UI_FLIP_X, UI_FLIP_Y, UI_FLIP_W, UI_FLIP_H, UI_BG);
    ui_fill_round(UI_FLIP_X, UI_FLIP_Y, UI_FLIP_W, UI_FLIP_H, UI_BTN_RADIUS, UI_BG);
    ui_draw_round(UI_FLIP_X, UI_FLIP_Y, UI_FLIP_W, UI_FLIP_H, UI_BTN_RADIUS, UI_EDGE);
    ui_text_centered(ui_font16, UI_FLIP_X, UI_FLIP_Y, UI_FLIP_W, UI_FLIP_H, "FLIP FADER", UI_CAPTION);
}

static void ui_draw_power_button(void)
{
    ui_fill(UI_PWR_X, UI_PWR_Y, UI_PWR_W, UI_PWR_H, UI_BG);
    ui_fill_round(UI_PWR_X, UI_PWR_Y, UI_PWR_W, UI_PWR_H, UI_BTN_RADIUS, UI_BG);
    ui_draw_round(UI_PWR_X, UI_PWR_Y, UI_PWR_W, UI_PWR_H, UI_BTN_RADIUS, UI_EDGE);
    ui_text_centered(ui_font16, UI_PWR_X, UI_PWR_Y, UI_PWR_W, UI_PWR_H, "POWER OFF", UI_CAPTION);
}

static void ui_draw_mode_button(void)
{
    const char *label = ui_live_mode ? "LIVE" : "CONFIG";
    uint16_t edge = ui_live_mode ? UI_ACCENT : UI_EDGE;
    uint16_t fg = ui_live_mode ? UI_ACCENT : UI_CAPTION;
    ui_fill_round(UI_MODE_X, UI_MODE_Y, UI_MODE_W, UI_MODE_H, UI_BTN_RADIUS, UI_BG);
    ui_draw_round(UI_MODE_X, UI_MODE_Y, UI_MODE_W, UI_MODE_H, UI_BTN_RADIUS, edge);
    ui_text_centered(ui_font16, UI_MODE_X, UI_MODE_Y, UI_MODE_W, UI_MODE_H, label, fg);
}

static void ui_draw_live_small_button(int x, int y, int w, const char *label, bool active)
{
    uint16_t fill = active ? UI_ACCENT : UI_BG;
    uint16_t edge = active ? UI_ACCENT : UI_EDGE;
    uint16_t fg = active ? UI_BG : UI_CAPTION;
    ui_fill(x, y, w, UI_SAMPLE_H, UI_BG);
    ui_fill_round(x, y, w, UI_SAMPLE_H, UI_BTN_RADIUS, fill);
    ui_draw_round(x, y, w, UI_SAMPLE_H, UI_BTN_RADIUS, edge);
    ui_text_centered(ui_font10, x, y, w, UI_SAMPLE_H, label, fg);
}

static void ui_draw_hotcue_button(int x, int y, bool set)
{
    ui_fill(x, y, UI_HC_W, UI_HC_H, UI_BG);
    if (set)
    {
        ui_draw_round(x, y, UI_HC_W, UI_HC_H, UI_BTN_RADIUS, UI_TEAL);
        ui_draw_round(x + 1, y + 1, UI_HC_W - 2, UI_HC_H - 2, UI_BTN_RADIUS - 1, UI_TEAL);
        ui_text_centered(ui_font12, x, y, UI_HC_W, UI_HC_H, "TRIG", UI_TEXT);
    }
    else
    {
        ui_draw_round(x, y, UI_HC_W, UI_HC_H, UI_BTN_RADIUS, UI_EDGE);
        ui_text_centered(ui_font12, x, y, UI_HC_W, UI_HC_H, "SET", UI_CAPTION);
    }
}

static void ui_draw_hotcue_delete_button(int x, int y)
{
    ui_fill(x, y, UI_HC_W, UI_HC_H, UI_BG);
    ui_draw_round(x, y, UI_HC_W, UI_HC_H, UI_BTN_RADIUS, UI_EDGE);
    ui_text_centered(ui_font12, x, y, UI_HC_W, UI_HC_H, "DELETE", UI_CAPTION);
}

static void ui_draw_right_buttons(void)
{
    /* clear the full three-row control column before drawing the active mode */
    ui_fill(UI_MODE_X, UI_MODE_Y, UI_MODE_W, UI_PWR_Y + UI_PWR_H - UI_MODE_Y, UI_BG);
    ui_draw_mode_button();
    if (!ui_live_mode)
    {
        ui_draw_flip_button();
        ui_draw_power_button();
    }
    else
    {
        ui_draw_live_small_button(UI_SAMPLE_X, UI_SAMPLE_Y, UI_SAMPLE_W, "SAMPLE", false);
        ui_draw_live_small_button(UI_HOTCUE_X, UI_SAMPLE_Y, UI_HOTCUE_W, "HOTCUES", ui_hotcues_view);
        ui_draw_live_small_button(UI_SAMPLE_X, UI_PWR_Y, UI_SAMPLE_W, "BEAT", false);
        ui_draw_live_small_button(UI_HOTCUE_X, UI_PWR_Y, UI_HOTCUE_W, "MIX", false);
    }
}

static void ui_draw_faders_area(void)
{
    ui_fill(0, UI_SL_TOP - 2, 350, UI_SL_VALUE_Y + 20 - (UI_SL_TOP - 2), UI_BG);
    const char *labels[UI_SL_COUNT] = { "PITCH", "VOLUME", "TOUCH", "JOG SENS", "SMOOTH" };
    for (int i = 0; i < UI_SL_COUNT; i++)
    {
        int cx = ui_slider_cx(i);
        int tw = ui_tiny_text_width(labels[i]);
        int ly = UI_SL_TOP + (UI_SL_BOT - UI_SL_TOP - 6) / 2;
        ui_tiny_text(cx - UI_SL_W / 2 - 4 - tw, ly, labels[i], UI_CAPTION);
        ui_draw_slider_value(i);
        ui_draw_slider(i);
    }
    ui_draw_jog_led();
}

static void ui_draw_hotcues_grid(void)
{
    ui_fill(0, UI_SL_TOP - 2, 350, UI_SL_VALUE_Y + 20 - (UI_SL_TOP - 2), UI_BG);
    for (int col = 0; col < UI_HC_COLS; col++)
    {
        int x = UI_HC_X0 + col * (UI_HC_W + UI_HC_GAP_X);
        ui_draw_hotcue_button(x, UI_HC_Y0, ui_hotcue_set[ui_selected][col]);
        ui_draw_hotcue_delete_button(x, UI_HC_Y0 + UI_HC_H + UI_HC_GAP_Y);
    }
    ui_draw_jog_led();
}

static void ui_hotcue_press(int pad)
{
    if (pad < 0 || pad >= UI_HC_COLS)
    {
        return;
    }
    int s = ui_selected;
    uint32_t cnt = ui_wave_samples[s];
    if (!ui_hotcue_set[s][pad])
    {
        float pos = ui_play_pos_f[s];
        if (cnt > 0)
        {
            while (pos >= (float)cnt) pos -= (float)cnt;
            while (pos < 0.0f) pos += (float)cnt;
        }
        ui_hotcue_pos[s][pad] = pos;
        ui_hotcue_set[s][pad] = true;
    }
    ui_hotcue_trig_pos = ui_hotcue_pos[s][pad];
    ui_hotcue_trig_pending = true;
    if (ui_hotcues_view)
    {
        ui_draw_hotcues_grid();
    }
}

static void ui_hotcue_delete(int pad)
{
    if (pad < 0 || pad >= UI_HC_COLS)
    {
        return;
    }
    int s = ui_selected;
    if (ui_hotcue_set[s][pad])
    {
        ui_hotcue_set[s][pad] = false;
        if (ui_hotcues_view)
        {
            ui_draw_hotcues_grid();
        }
    }
}

bool Ui_TakeHotcueTrigger(float *out_pos)
{
    if (!ui_hotcue_trig_pending)
    {
        return false;
    }
    ui_hotcue_trig_pending = false;
    if (out_pos)
    {
        *out_pos = ui_hotcue_trig_pos;
    }
    return true;
}

static void ui_power_off(void)
{
    digitalWrite(GFX_BL, LOW);
    if (gfx)
    {
        gfx->displayOff();
    }
    /* keep sensor power (IO9 high, IO46 low) and the IRQ pull-up alive during deep sleep,
       otherwise the floating/low IRQ line wakes the board on its own */
    pinMode(TEMP_SENSOR_GND_PIN, OUTPUT);
    digitalWrite(TEMP_SENSOR_GND_PIN, LOW);
    pinMode(TEMP_SENSOR_3V3_PIN, OUTPUT);
    digitalWrite(TEMP_SENSOR_3V3_PIN, HIGH);
    gpio_hold_en((gpio_num_t)TEMP_SENSOR_GND_PIN);
    gpio_hold_en((gpio_num_t)TEMP_SENSOR_3V3_PIN);
    gpio_deep_sleep_hold_en();

    pinMode(MPR121_IRQ_PIN, INPUT_PULLUP);
    rtc_gpio_pullup_en((gpio_num_t)MPR121_IRQ_PIN);
    esp_sleep_enable_ext0_wakeup((gpio_num_t)MPR121_IRQ_PIN, 0);
    delay(50);
    esp_deep_sleep_start();
}

static void ui_redraw_sensor_pitch(void)
{
    char buf[16];
    snprintf(buf, sizeof(buf), "DISC %+0.2f", ui_shown_sensor_pitch);
    if (strcmp(buf, ui_sensor_text) != 0)
    {
        strncpy(ui_sensor_text, buf, sizeof(ui_sensor_text) - 1);
        ui_sensor_text[sizeof(ui_sensor_text) - 1] = 0;
        int tw = bff_text_width(ui_font12, buf);
        ui_fill(360, 112, 110, 18, UI_BG);
        ui_text(ui_font12, 468 - tw, 115, buf, UI_DIM);
    }
}

static void ui_draw_zoom_buttons(void);

static void ui_select_sample(int idx)
{
    if (idx < 0 || idx >= UI_SAMPLE_COUNT || idx == ui_selected)
    {
        return;
    }
    int old = ui_selected;
    ui_selected = idx;
    ui_build_wave_fine();
    ui_update_wave_window();
    ui_build_wave_visible();
    ui_draw_button(old);
    ui_draw_button(idx);
    ui_draw_waveform();
    ui_update_cursor(true);
    ui_draw_zoom_buttons();
    if (ui_hotcues_view)
    {
        ui_draw_hotcues_grid();
    }
}

static void ui_update_from_y(int which, int ty)
{
    float t = (float)(UI_SL_BOT - ty) / (float)(UI_SL_BOT - UI_SL_TOP);
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;

    if (which == 0)
    {
        float p = UI_PITCH_MIN + t * (UI_PITCH_MAX - UI_PITCH_MIN);
        p = roundf(p * 100.0f) / 100.0f;
        if (p != ui_pitch)
        {
            ui_pitch = p;
            ui_draw_slider(0);
            ui_draw_slider_value(0);
        }
    }
    else if (which == 1)
    {
        float v = roundf(t * 100.0f) / 100.0f;
        if (v != ui_volume)
        {
            ui_volume = v;
            ui_draw_slider(1);
            ui_draw_slider_value(1);
        }
    }
    else if (which == 2)
    {
        int th = UI_TOUCH_MIN + (int)(t * (float)(UI_TOUCH_MAX - UI_TOUCH_MIN) + 0.5f);
        if (th != ui_touch_thresh)
        {
            ui_touch_thresh = th;
            ui_draw_slider(2);
            ui_draw_slider_value(2);
        }
    }
    else if (which == 3)
    {
        float s = UI_SENS_MIN + t * (UI_SENS_MAX - UI_SENS_MIN);
        s = roundf(s * 100.0f) / 100.0f;
        if (s != ui_jog_sens)
        {
            ui_jog_sens = s;
            ui_draw_slider(3);
            ui_draw_slider_value(3);
        }
    }
    else
    {
        int sm = (int)(t * 100.0f + 0.5f);
        if (sm != ui_jog_smooth)
        {
            ui_jog_smooth = sm;
            ui_draw_slider(4);
            ui_draw_slider_value(4);
        }
    }
}

static void ui_toggle_fader(void)
{
    ui_fader_invert = !ui_fader_invert;
    ui_draw_flip_button();
    ui_draw_fader_state();
}

static void ui_toggle_mode(void)
{
    ui_live_mode = !ui_live_mode;
    ui_hotcues_view = false;
    ui_draw_right_buttons();
    ui_draw_faders_area();
}

static void ui_toggle_hotcues(void)
{
    if (!ui_live_mode)
    {
        return;
    }
    ui_hotcues_view = !ui_hotcues_view;
    ui_draw_right_buttons();
    if (ui_hotcues_view)
    {
        ui_draw_hotcues_grid();
    }
    else
    {
        ui_draw_faders_area();
    }
}

/* called from the audio loop, redraws at most 10 times per second */
void Ui_SetSensorPitch(float pitch)
{
    float q = roundf(pitch * 100.0f) / 100.0f;
    if (fabsf(q - ui_shown_sensor_pitch) >= 0.01f)
    {
        ui_shown_sensor_pitch = q;
        uint32_t now = millis();
        if (now - ui_last_sensor_draw_ms >= 100)
        {
            ui_last_sensor_draw_ms = now;
            ui_redraw_sensor_pitch();
        }
    }
}

void Ui_Setup(void)
{
    ui_fonts_ok = bff_init(ui_font16, kFontNasa16) &&
                  bff_init(ui_font12, kFontNasa12) &&
                  bff_init(ui_font10, kFontNasa10);
    if (!ui_fonts_ok)
    {
        Serial.println("NASA font load failed");
    }

    /* Same display and touch start sequence as jc4827w543_cutbox, rotated 90 deg left */
    if (!gfx->begin())
    {
        Serial.println("gfx->begin() failed!");
    }
    gfx->setRotation(UI_ROT);
    pinMode(GFX_BL, OUTPUT);
    digitalWrite(GFX_BL, HIGH);

    ui_canvas = new UiCanvas(UI_W, UI_H, gfx);
    if (!ui_canvas->begin(GFX_SKIP_OUTPUT_BEGIN))
    {
        Serial.println("canvas allocation failed!");
    }

    ui_touch.begin();
    ui_touch.setRotation(ROTATION_INVERTED);
    Wire.setClock(400000);

    ui_fill(0, 0, UI_W, UI_H, UI_BG);

    /* header: waveform of the selected sample with play cursor */
    ui_build_waveforms();
    ui_build_wave_fine();
    ui_update_wave_window();
    ui_build_wave_visible();
    ui_draw_waveform();
    ui_update_cursor(true);
    ui_draw_zoom_buttons();
    ui_redraw_sensor_pitch();

    /* sample buttons */
    for (int i = 0; i < UI_SAMPLE_COUNT; i++)
    {
        ui_draw_button(i);
    }

    /* vertical faders: pitch, volume, touch threshold, jog sensitivity, smooth */
    ui_draw_faders_area();

    /* mode toggle + config/live buttons, fader state and jog touch LED */
    ui_draw_right_buttons();
    ui_draw_fader_state();
    ui_draw_jog_led();

    /* push the full screen once before the audio loop starts */
    for (int y = 0; y < UI_H; y += 64)
    {
        ui_mark_rows(y, 64);
    }
    while (true)
    {
        bool any = false;
        for (int i = 0; i < UI_H; i++) { if (ui_dirty_rows[i]) { any = true; break; } }
        if (!any) break;
        ui_flush_band();
    }
}

/* physical scratch cross fader on GPIO16 (same pin as jc4827w543_cutbox) */
void Fader_Setup(void)
{
    pinMode(FADER_PIN, INPUT);
    analogReadResolution(12);
    ui_fader_cut = false;
}

void Fader_Update(void)
{
    /* poll every audio block (~2.9 ms): analogRead is fast and does not touch I2C */
    int raw = analogRead(FADER_PIN);
    bool cut = ui_fader_cut;
    if (!ui_fader_invert)
    {
        /* low half cuts, high half plays */
        if (cut && raw > 2148) cut = false;
        else if (!cut && raw < 1948) cut = true;
    }
    else
    {
        /* high half cuts, low half plays */
        if (cut && raw < 1948) cut = false;
        else if (!cut && raw > 2148) cut = true;
    }
    if (cut != ui_fader_cut)
    {
        ui_fader_cut = cut;
        ui_draw_fader_state();
    }
}

void Ui_Loop(void)
{
    uint32_t now = millis();
    if (now - ui_last_touch_ms >= 20)
    {
        ui_last_touch_ms = now;
        ui_touch.read();
        bool touched = ui_touch.isTouched && (ui_touch.touches > 0);
        int tx = 0;
        int ty = 0;
        if (touched)
        {
            /* GT911 raw coords (display rotation 0, 480x272) -> display rotation 3 (272x480) */
            int raw_x = ui_touch.points[0].x;
            int raw_y = ui_touch.points[0].y;
            tx = 479 - raw_x;
            ty = 271 - raw_y;
            if (tx < 0) tx = 0;
            if (tx >= UI_W) tx = UI_W - 1;
            if (ty < 0) ty = 0;
            if (ty >= UI_H) ty = UI_H - 1;
        }

        if (touched)
        {
            if (!ui_was_touched)
            {
                ui_active_slider = -1;

                /* sample buttons */
                for (int i = 0; i < UI_SAMPLE_COUNT; i++)
                {
                    int col = i % UI_BTN_COLS;
                    int row = i / UI_BTN_COLS;
                    int bx = UI_BTN_X + col * (UI_BTN_W + UI_BTN_GAP_X);
                    int by = UI_BTN_Y + row * (UI_BTN_H + UI_BTN_GAP_Y);
                    if (tx >= bx && tx < bx + UI_BTN_W && ty >= by && ty < by + UI_BTN_H)
                    {
                        ui_select_sample(i);
                        break;
                    }
                }

                /* waveform zoom buttons: + above, - below, both on the right */
                if (tx >= UI_WAVE_BTN_X && tx < UI_WAVE_BTN_X + UI_WAVE_BTN_W &&
                    ty >= UI_WAVE_BTN_PLUS_Y && ty < UI_WAVE_BTN_PLUS_Y + UI_WAVE_BTN_H)
                {
                    ui_zoom_wave(1);
                }
                if (tx >= UI_WAVE_BTN_X && tx < UI_WAVE_BTN_X + UI_WAVE_BTN_W &&
                    ty >= UI_WAVE_BTN_MINUS_Y && ty < UI_WAVE_BTN_MINUS_Y + UI_WAVE_BTN_H)
                {
                    ui_zoom_wave(-1);
                }

                /* CONFIG / LIVE toggle button */
                if (tx >= UI_MODE_X && tx < UI_MODE_X + UI_MODE_W &&
                    ty >= UI_MODE_Y && ty < UI_MODE_Y + UI_MODE_H)
                {
                    ui_toggle_mode();
                }

                if (ui_live_mode)
                {
                    /* HOTCUES button toggles the pad grid in place of the faders */
                    if (tx >= UI_HOTCUE_X && tx < UI_HOTCUE_X + UI_HOTCUE_W &&
                        ty >= UI_SAMPLE_Y && ty < UI_SAMPLE_Y + UI_SAMPLE_H)
                    {
                        ui_toggle_hotcues();
                    }
                }

                if (ui_hotcues_view)
                {
                    /* hotcue grid: top row SET/TRIG, bottom row DELETE */
                    for (int row = 0; row < UI_HC_ROWS; row++)
                    {
                        int y = UI_HC_Y0 + row * (UI_HC_H + UI_HC_GAP_Y);
                        for (int col = 0; col < UI_HC_COLS; col++)
                        {
                            int x = UI_HC_X0 + col * (UI_HC_W + UI_HC_GAP_X);
                            if (tx >= x && tx < x + UI_HC_W && ty >= y && ty < y + UI_HC_H)
                            {
                                if (row == 0)
                                {
                                    ui_hotcue_press(col);
                                }
                                else
                                {
                                    ui_hotcue_delete(col);
                                }
                            }
                        }
                    }
                }

                if (!ui_live_mode)
                {
                    /* flip fader button */
                    if (tx >= UI_FLIP_X && tx < UI_FLIP_X + UI_FLIP_W &&
                        ty >= UI_FLIP_Y && ty < UI_FLIP_Y + UI_FLIP_H)
                    {
                        ui_toggle_fader();
                    }

                    /* power off button: backlight off + deep sleep */
                    if (tx >= UI_PWR_X && tx < UI_PWR_X + UI_PWR_W &&
                        ty >= UI_PWR_Y && ty < UI_PWR_Y + UI_PWR_H)
                    {
                        ui_power_off();
                    }
                }

                /* vertical sliders */
                if (!ui_hotcues_view && ty >= UI_SL_TOP - 4 && ty <= UI_SL_BOT + 18)
                {
                    for (int i = 0; i < UI_SL_COUNT; i++)
                    {
                        int cx = ui_slider_cx(i);
                        if (tx >= cx - 34 && tx < cx + 34)
                        {
                            ui_active_slider = i;
                            break;
                        }
                    }
                }
            }
            if (ui_active_slider >= 0)
            {
                ui_update_from_y(ui_active_slider, ty);
            }
        }
        else
        {
            ui_active_slider = -1;
        }
        ui_was_touched = touched;
    }

    /* play cursor animation, 30 fps max; when zoomed in the waveform scrolls under a fixed center cursor */
    if (now - ui_last_cursor_ms >= 33)
    {
        ui_last_cursor_ms = now;
        if (ui_wave_zoom > 0 && ui_wave_win_len < ui_wave_samples[ui_selected])
        {
            int32_t old_start = ui_wave_win_start;
            ui_update_wave_window();
            if (ui_wave_win_start != old_start)
            {
                ui_build_wave_visible();
                ui_draw_waveform();
                ui_draw_zoom_buttons();
                ui_update_cursor(true);
            }
        }
        else
        {
            ui_update_cursor(false);
        }
    }

    ui_flush_band();
}

/* ---------- AS5600 scratch sensor on Wire1 (pins 18/17) ---------- */

#define SCRATCH_SENSOR_ADDR 0x36
#define SCRATCH_SENSOR_CONF 0x07
#define SCRATCH_SENSOR_RAW_ANGLE 0x0C

static int scratch_sensor_sum_ch = 0;
static float scratch_sensor_last_pitch = 0.0f;

static void scratch_sensor_write_u16(uint8_t reg, uint16_t value)
{
    Wire1.beginTransmission(SCRATCH_SENSOR_ADDR);
    Wire1.write(reg);
    Wire1.write((value >> 8) & 0xFF);
    Wire1.write(value & 0xFF);
    Wire1.endTransmission();
}

static bool scratch_sensor_read_u16(uint8_t reg, uint16_t *out)
{
    Wire1.beginTransmission(SCRATCH_SENSOR_ADDR);
    Wire1.write(reg);
    if (Wire1.endTransmission() != 0)
    {
        return false;
    }
    if (Wire1.requestFrom((uint8_t)SCRATCH_SENSOR_ADDR, (uint8_t)2) != 2)
    {
        return false;
    }
    uint8_t hi = Wire1.read();
    uint8_t lo = Wire1.read();
    uint16_t v = ((uint16_t)hi << 8) | lo;
    if (v > 4095)
    {
        return false; /* 12-bit angle only; reject bus garbage */
    }
    *out = v;
    return true;
}

void ScratchSensor_Setup(void)
{
    /* TEMPORARY sensor power from GPIO pins: IO46 = GND, IO9 = 3.3 V */
    pinMode(TEMP_SENSOR_GND_PIN, OUTPUT);
    digitalWrite(TEMP_SENSOR_GND_PIN, LOW);
    pinMode(TEMP_SENSOR_3V3_PIN, OUTPUT);
    digitalWrite(TEMP_SENSOR_3V3_PIN, HIGH);
    delay(10);

    Wire1.begin(I2C_SDA_PIN, I2C_SCL_PIN);
    Wire1.setClock(I2C_SPEED);
    scratch_sensor_write_u16(SCRATCH_SENSOR_CONF, 0x08); /* hyst to 2 LSB */
}

static void scratch_sensor_read_once(void)
{
    static uint16_t last_val = 0;
    static bool have_last = false;
    uint16_t new_val = 0;
    if (!scratch_sensor_read_u16(SCRATCH_SENSOR_RAW_ANGLE, &new_val))
    {
        return; /* keep last angle on a failed I2C read */
    }
    if (!have_last)
    {
        last_val = new_val;
        have_last = true;
        return;
    }
    int ch = ((int)new_val) - ((int)last_val);
    if (ch > 2048)
    {
        ch -= 4096;
    }
    if (ch < -2048)
    {
        ch += 4096;
    }
    /* 2-LSB deadband: reject single-step sensor jitter, keep slow motion accumulated */
    if (ch >= 2 || ch <= -2)
    {
        last_val = new_val;
        scratch_sensor_sum_ch += ch;
    }
}

void ScratchSensor_Loop(void)
{
    /* one read per audio block at 100 kHz keeps the shared I2C bus stable */
    scratch_sensor_read_once();
}

float ScratchSensor_GetPitch(uint8_t oversample)
{
    float pitch = (float)scratch_sensor_sum_ch;
    scratch_sensor_sum_ch = 0;
    pitch *= 0.25f * ui_jog_sens;
    pitch /= (float)oversample;
    if (pitch > 50.0f)
    {
        pitch = 50.0f;
    }
    if (pitch < -50.0f)
    {
        pitch = -50.0f;
    }
    /* SMOOTH fader: 0 % = fast (alpha 0.26), 100 % = slow (alpha 0.002) */
    float alpha = 0.002f + 0.258f * (1.0f - (float)ui_jog_smooth / 100.0f);
    for (int i = 0; i < oversample; i++)
    {
        scratch_sensor_last_pitch = pitch * alpha + scratch_sensor_last_pitch * (1.0f - alpha);
    }
    return scratch_sensor_last_pitch;
}

#endif /* UI_DISPLAY_H_ */
