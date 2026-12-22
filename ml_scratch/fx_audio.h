/*
 * Audio effects for ml_scratch (chorus, delay, reverb)
 *
 * Uses the ML_SynthTools effect modules:
 *   ml_chorus.h, ml_delay.h, ml_reverb.h
 *
 * The effect parameters and on/off switches live in the UI (ui_display.h):
 *   ui_fx_chorus_on / ui_fx_chorus_level
 *   ui_fx_delay_on / ui_fx_delay_time / ui_fx_delay_fb / ui_fx_delay_mix
 *   ui_fx_reverb_on / ui_fx_reverb_level
 *
 * Buffers are allocated in PSRAM (fallback: heap) because the delay lines
 * and the reverb need more than 200 kB.
 */

#ifndef FX_AUDIO_H_
#define FX_AUDIO_H_

#include <Arduino.h>
#include <ml_chorus.h>
#include <ml_delay.h>
#include <ml_reverb.h>
#include <esp_heap_caps.h>

#define FX_DELAY_LEN SAMPLE_RATE /* max delay line length: 1 second */
#define FX_CHORUS_LEN 4096       /* chorus delay line in samples */
#define FX_REVERB_CHUNK 64       /* Reverb_Process has a fixed 96 sample input buffer */

static float *fx_rev_buf = nullptr;
static int16_t *fx_delay_l = nullptr;
static int16_t *fx_delay_r = nullptr;
static int16_t *fx_chorus_buf = nullptr;
static bool fx_ready = false;

static float fx_applied_time = -1.0f;
static float fx_applied_fb = -1.0f;
static float fx_applied_delay_mix = -1.0f;
static float fx_applied_rev = -1.0f;
static float fx_applied_chorus = -1.0f;

static float fx_l[SAMPLE_BUFFER_SIZE];
static float fx_r[SAMPLE_BUFFER_SIZE];
static float fx_mono[SAMPLE_BUFFER_SIZE];
static float fx_rev_in[SAMPLE_BUFFER_SIZE];
static float fx_rev_out[SAMPLE_BUFFER_SIZE];

/*
 * FX buffers go to PSRAM only. They must not take the internal RAM,
 * because the display canvas needs its memory too.
 */
static void *fx_mem_alloc(size_t size)
{
#ifdef ESP32
    if (!psramFound())
    {
        return nullptr;
    }
    return ps_malloc(size);
#else
    return malloc(size);
#endif
}

void Fx_Setup(void)
{
#ifdef ESP32
    size_t need = sizeof(float) * REV_BUFF_SIZE +
                  2 * sizeof(int16_t) * FX_DELAY_LEN +
                  sizeof(int16_t) * FX_CHORUS_LEN;
    size_t free_psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    printf("psram: found %d, size %u, free %u, fx need %u\n",
                  psramFound() ? 1 : 0, (unsigned)ESP.getPsramSize(),
                  (unsigned)free_psram, (unsigned)need);
    if (!psramFound() || free_psram < need)
    {
        fx_ready = false;
        printf("FX disabled: PSRAM missing or too small\n");
        return;
    }
#endif

    fx_rev_buf = (float *)fx_mem_alloc(sizeof(float) * REV_BUFF_SIZE);
    fx_delay_l = (int16_t *)fx_mem_alloc(sizeof(int16_t) * FX_DELAY_LEN);
    fx_delay_r = (int16_t *)fx_mem_alloc(sizeof(int16_t) * FX_DELAY_LEN);
    fx_chorus_buf = (int16_t *)fx_mem_alloc(sizeof(int16_t) * FX_CHORUS_LEN);

    if (fx_rev_buf != nullptr)
    {
        Reverb_Setup(fx_rev_buf);
    }
    if (fx_delay_l != nullptr && fx_delay_r != nullptr)
    {
        Delay_Init2(fx_delay_l, fx_delay_r, FX_DELAY_LEN);
    }
    if (fx_chorus_buf != nullptr)
    {
        Chorus_Init(fx_chorus_buf, FX_CHORUS_LEN);
        Chorus_SetupDefaultPreset(0, 1.0f);
        Chorus_SetDelay(0, 0.25f);
        Chorus_SetDepth(0, 0.5f);
        Chorus_SetSpeed(0, 0.08f); /* about 0.6 Hz */
    }

    fx_ready = (fx_rev_buf != nullptr) && (fx_delay_l != nullptr) &&
               (fx_delay_r != nullptr) && (fx_chorus_buf != nullptr);
    printf("fx ready: %d\n", fx_ready ? 1 : 0);
}

/*
 * Process the stereo audio block (Q1_14) in place:
 * chorus -> delay -> reverb
 */
void Fx_Process(Q1_14 *samples_l, Q1_14 *samples_r, uint32_t len)
{
    if (!fx_ready || len > SAMPLE_BUFFER_SIZE)
    {
        return;
    }
    if (!ui_fx_chorus_on && !ui_fx_delay_on && !ui_fx_reverb_on)
    {
        return;
    }

    for (uint32_t n = 0; n < len; n++)
    {
        fx_l[n] = (float)samples_l[n].s16 * (1.0f / 16384.0f);
        fx_r[n] = (float)samples_r[n].s16 * (1.0f / 16384.0f);
    }

    if (ui_fx_chorus_on)
    {
        for (uint32_t n = 0; n < len; n++)
        {
            fx_mono[n] = 0.5f * (fx_l[n] + fx_r[n]);
        }
        if (fx_applied_chorus != ui_fx_chorus_level)
        {
            fx_applied_chorus = ui_fx_chorus_level;
            Chorus_SetOutputLevel(0, ui_fx_chorus_level);
        }
        Chorus_Process_Buff(fx_mono, fx_l, fx_r, (int)len);
    }

    if (ui_fx_delay_on)
    {
        if (fx_applied_time != ui_fx_delay_time)
        {
            fx_applied_time = ui_fx_delay_time;
            Delay_SetLength(0, ui_fx_delay_time);
        }
        if (fx_applied_fb != ui_fx_delay_fb)
        {
            fx_applied_fb = ui_fx_delay_fb;
            Delay_SetFeedback(0, ui_fx_delay_fb);
        }
        if (fx_applied_delay_mix != ui_fx_delay_mix)
        {
            fx_applied_delay_mix = ui_fx_delay_mix;
            Delay_SetOutputLevel(0, ui_fx_delay_mix);
        }
        /* mono delay input; keep it limited so the int16 delay line cannot overflow */
        for (uint32_t n = 0; n < len; n++)
        {
            float m = 0.5f * (fx_l[n] + fx_r[n]);
            if (m > 0.6f) m = 0.6f;
            if (m < -0.6f) m = -0.6f;
            fx_mono[n] = m;
        }
        Delay_Process_Buff(fx_mono, fx_l, fx_r, (int)len);
    }

    if (ui_fx_reverb_on)
    {
        if (fx_applied_rev != ui_fx_reverb_level)
        {
            fx_applied_rev = ui_fx_reverb_level;
            Reverb_SetLevel(0, ui_fx_reverb_level);
        }
        for (uint32_t n = 0; n < len; n++)
        {
            fx_rev_in[n] = 0.5f * (fx_l[n] + fx_r[n]);
        }
        for (uint32_t off = 0; off < len; off += FX_REVERB_CHUNK)
        {
            uint32_t chunk = len - off;
            if (chunk > FX_REVERB_CHUNK)
            {
                chunk = FX_REVERB_CHUNK;
            }
            Reverb_Process(fx_rev_in + off, fx_rev_out + off, (int)chunk);
        }
        for (uint32_t n = 0; n < len; n++)
        {
            float wet = fx_rev_out[n] - fx_rev_in[n];
            fx_l[n] += wet;
            fx_r[n] += wet;
        }
    }

    for (uint32_t n = 0; n < len; n++)
    {
        float l = fx_l[n];
        float r = fx_r[n];
        if (l > 1.0f) l = 1.0f;
        if (l < -1.0f) l = -1.0f;
        if (r > 1.0f) r = 1.0f;
        if (r < -1.0f) r = -1.0f;
        samples_l[n].s16 = (int16_t)(l * 16384.0f);
        samples_r[n].s16 = (int16_t)(r * 16384.0f);
    }
}

#endif /* FX_AUDIO_H_ */
