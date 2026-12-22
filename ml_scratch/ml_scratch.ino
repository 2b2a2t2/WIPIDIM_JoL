/*
 * Copyright (c) 2024 Marcel Licence
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 * Dieses Programm ist Freie Software: Sie können es unter den Bedingungen
 * der GNU General Public License, wie von der Free Software Foundation,
 * Version 3 der Lizenz oder (nach Ihrer Wahl) jeder neueren
 * veröffentlichten Version, weiter verteilen und/oder modifizieren.
 *
 * Dieses Programm wird in der Hoffnung bereitgestellt, dass es nützlich sein wird, jedoch
 * OHNE JEDE GEWÄHR,; sogar ohne die implizite
 * Gewähr der MARKTFÄHIGKEIT oder EIGNUNG FÜR EINEN BESTIMMTEN ZWECK.
 * Siehe die GNU General Public License für weitere Einzelheiten.
 *
 * Sie sollten eine Kopie der GNU General Public License zusammen mit diesem
 * Programm erhalten haben. Wenn nicht, siehe <https://www.gnu.org/licenses/>.
 */

/**
 * @file ml_scratch.ino
 * @author Marcel Licence
 * @date 20.10.2024
 *
 * @brief This file contains the main project appplication
 *
 * @see YouTube demo of the origin: https://www.youtube.com/watch?v=Ml6VrlV3hvk
 */

#include "config.h"

#include <Wire.h>

#include <ml_utils.h> /*!< required library: ML SynthTools from https://github.com/marcel-licence/ML_SynthTools */
#include <ml_scratch.h> /*!< required library: ML SynthTools from https://github.com/marcel-licence/ML_SynthTools */

#include "samples/all_samples.h"
#include "ui_display.h"
#include "fx_audio.h"
#include "sd_samples.h"
#include "mpr121_input.h"
#include "ws2812_leds.h"

#define ML_SYNTH_INLINE_DECLARATION
#include <ml_inline.h> /*!< required library: ML SynthTools from https://github.com/marcel-licence/ML_SynthTools */
#undef ML_SYNTH_INLINE_DECLARATION


#define ML_SYNTH_INLINE_DEFINITION
#include <ml_inline.h> /*!< required library: ML SynthTools from https://github.com/marcel-licence/ML_SynthTools */
#undef ML_SYNTH_INLINE_DEFINITION


struct app_s
{
    float inputGain;
};


static struct app_s app =
{
    0.0f
};

static void ui_display_task(void *arg);


void setup(void)
{
    /*
     * this code runs once
     */
    delay(1000);
    Serial.begin(SERIAL_BAUDRATE);
    delay(3000);
    Serial.printf("ml_scratch\n");

    /* release deep-sleep pad holds from the power-off state */
    gpio_deep_sleep_hold_dis();
    gpio_hold_dis((gpio_num_t)TEMP_SENSOR_3V3_PIN);
    gpio_hold_dis((gpio_num_t)TEMP_SENSOR_GND_PIN);

    ScratchSensor_Setup(); /* AS5600 on Wire1 (temporary pins 5/14) */
    Mpr_Setup();           /* MPR121 on Wire1: play button + jog wheel touch */
    Fader_Setup();         /* cross fader potentiometer on GPIO16 */

#ifdef ML_BOARD_SETUP
    Board_Setup();
#else
    Audio_Setup();
    Midi_Setup();
#ifdef BLINK_LED_PIN
    Blink_Setup();
#endif
#endif

    Scratch_Init(SAMPLE_RATE);
    Fx_Setup();

    /*
     * load static samples from flash assigned to note C (36) ++
     */
    for (uint32_t i = 0; i < UI_SAMPLE_COUNT; i++)
    {
        if (Scratch_AddSampleStatic((const uint8_t *)sample_list[i].data, sample_list[i].len, 36 + i))
        {
            printf("sample len: %d\n", sample_list[i].len);
        }
        else
        {
            printf("error couldn't add sample!\n");
        }
        Scratch_SetPitchAbs(0, i);
    }

    SdSamples_Load(); /* add WAV files from the SD card to PSRAM (BEAT page) */

    /* all voices start silent; the audio loop sets the two track volumes each pass */
    for (uint32_t i = 0; i < SAMPLE_TOTAL_COUNT; i++)
    {
        Scratch_SetVolume(0.0f, (uint8_t)i);
    }

    Ws2812_Setup();

    Ui_Setup();

    Scratch_SetPitchAbs(ui_pitch * ui_sample_speed(ui_selected), (uint8_t)ui_selected); /* start playback of the selected sample */

    /* display and touch run on core 0 so the audio loop on core 1 is not blocked by SPI writes */
    xTaskCreatePinnedToCore(ui_display_task, "display", 12288, NULL, 1, NULL, 0);
}

static void ui_display_task(void *arg)
{
    (void)arg;
    for (;;)
    {
        Ui_DisplayLoop();
        vTaskDelay(1);
    }
}

static bool ui_playing = false; /* play/pause state of the selected sample; start paused */

/* ramped track volumes and the separate track buses for the MIX routing */
static float mix_vol_sample = 0.0f; /* scratch (sample) track volume */
static float mix_vol_beat = 0.0f;   /* beat loop track volume */
static Q1_14 mix_beat_l[SAMPLE_BUFFER_SIZE], mix_beat_r[SAMPLE_BUFFER_SIZE];
static Q1_14 mix_fx_l[SAMPLE_BUFFER_SIZE], mix_fx_r[SAMPLE_BUFFER_SIZE];
static Q1_14 mix_dry_l[SAMPLE_BUFFER_SIZE], mix_dry_r[SAMPLE_BUFFER_SIZE];

/* update jog pitch and track positions for a chunk of audio samples
   (one chunk of 128, or four chunks of 32 when FINE 32 is on) */
static void loop_4th_chunk(uint32_t chunk)
{
    ScratchSensor_Loop();
    float sensorPitch = ScratchSensor_GetPitch(ui_fine_update ? 1 : 4);
    float pitch = 0.0f;
    if (ui_playing)
    {
        pitch = ui_pitch;
        if (mpr_jog_down)
        {
            /* jog wheel touched: scratch, follow the disc; snap to zero when still */
            if (sensorPitch > -0.05f && sensorPitch < 0.05f)
            {
                pitch = 0.0f;
            }
            else
            {
                pitch = sensorPitch;
            }
        }
        else
        {
            /* jog wheel not touched: bend the tempo while turning, never stop playback */
            float bend = sensorPitch;
            if (bend > -0.05f && bend < 0.05f)
            {
                bend = 0.0f;
            }
            pitch = ui_pitch + bend * 0.5f;
        }
    }
    else
    {
        /* paused: only a touched jogwheel moves the position and makes scratch audio;
           when not touched the AS5600 is ignored so its jitter cannot affect playback */
        if (mpr_jog_down)
        {
            if (sensorPitch > -0.05f && sensorPitch < 0.05f)
            {
                pitch = 0.0f;
            }
            else
            {
                pitch = sensorPitch;
            }
        }
    }
    /* engine position and pitch are in 16-bit sample units; stereo needs double pitch */
    float chan_speed = ui_sample_speed(ui_selected);
    Scratch_SetPitchAbs(pitch * chan_speed, (uint8_t)ui_selected);
    float adv_pitch = pitch * chan_speed;
    /* silence a beat track that was replaced or cleared on the display core */
    static int last_beat_track = -1;
    if (last_beat_track >= 0 && last_beat_track != ui_beat_track && last_beat_track != ui_selected)
    {
        Scratch_SetPitchAbs(0.0f, (uint8_t)last_beat_track);
        Scratch_SetVolume(0.0f, (uint8_t)last_beat_track);
    }
    last_beat_track = ui_beat_track;
    if (ui_beat_track >= 0)
    {
        if (ui_beat_restart)
        {
            ui_beat_restart = false;
            ui_beat_pos_f = 0.0f;
            Scratch_SetPosition(0.0f, (uint8_t)ui_beat_track);
        }
        if (ui_beat_playing)
        {
            /* beat loop track: normal speed, own position, independent of the scratch track */
            float beat_pitch = ui_sample_speed(ui_beat_track);
            uint32_t beat_cnt = ui_wave_samples[ui_beat_track];
            ui_beat_pos_f += beat_pitch * (float)chunk;
            if (beat_cnt > 0)
            {
                while (ui_beat_pos_f >= (float)beat_cnt)
                {
                    ui_beat_pos_f -= (float)beat_cnt;
                }
            }
            if (ui_beat_pos_f < 0.0f)
            {
                ui_beat_pos_f = 0.0f;
            }
            Scratch_SetPitchAbs(beat_pitch, (uint8_t)ui_beat_track);
            Scratch_SetPosition(ui_beat_pos_f, (uint8_t)ui_beat_track);
            if (ui_beat_track == ui_selected)
            {
                adv_pitch = beat_pitch;
            }
        }
        else if (ui_beat_track != ui_selected)
        {
            Scratch_SetPitchAbs(0.0f, (uint8_t)ui_beat_track);
        }
    }
    Ui_AdvancePlayback(adv_pitch, chunk); /* keep waveform play cursor in sync */
    /* force the engine scratch position to the tracked position so cursor and audio stay in sync
       (the engine wraps stereo samples at the wrong point) */
    if (pitch != 0.0f && !(ui_beat_track == ui_selected && ui_beat_playing))
    {
        Scratch_SetPosition(ui_play_pos_f[ui_selected], (uint8_t)ui_selected);
    }
    ui_in_sensor_pitch = (!ui_playing && !mpr_jog_down) ? 0.0f : sensorPitch;
}

/**
    @brief This function will be called every second.
        In case of an overload the function will not called so often
  */
void loop_1Hz(void)
{
#ifdef BLINK_LED_PIN
    Blink_Process();
#endif
}

void loop(void)
{
    static int loop_cnt_1hz = 0; /*!< counter to allow 1Hz loop cycle */
    static int last_selected = -1;

    Mpr_Loop();
    ui_in_jog_down = mpr_jog_down;
    ui_in_sensor_mask = mpr_display_touched; /* lower row: all 12 sensor states */
    {
        static int applied_touch_thresh = 0;
        if (ui_touch_thresh != applied_touch_thresh)
        {
            applied_touch_thresh = ui_touch_thresh;
            Mpr_SetThreshold((uint8_t)ui_touch_thresh);
        }
    }
    Fader_Update();

    if (mpr_play_event)
    {
        /* play button: toggle play / pause of the selected sample */
        mpr_play_event = false;
        ui_playing = !ui_playing;
    }

    {
        float hc_pos = 0.0f;
        if (Ui_TakeHotcueTrigger(&hc_pos))
        {
            ui_playing = true;
            ui_play_pos_f[ui_selected] = hc_pos;
            Scratch_SetPosition(hc_pos, (uint8_t)ui_selected);
        }
    }

    Ws2812_SetPlaying(ui_playing); /* 7th LED under the play button */
    ui_in_playing = ui_playing;     /* play state LED on screen */
    ui_in_irq_active = (millis() - mpr_irq_last_ms) < 60; /* on-screen IRQ LED next to touch LED */

    /* 6 MPR121 buttons: toggle WS2812 LEDs 0..5 and their screen status LEDs */
    {
        static uint8_t led_mask = 0x3F; /* all 6 LEDs on at start */
        if (mpr_btn_toggle)
        {
            led_mask ^= mpr_btn_toggle;
            mpr_btn_toggle = 0;
            Ws2812_SetLedMask(led_mask);
            ui_in_btn_led_mask = led_mask;
        }
    }

    if (ui_selected != last_selected)
    {
        for (uint32_t i = 0; i < sizeof(sample_list) / sizeof(sample_list[0]); i++)
        {
            Scratch_SetPitchAbs(0.0f, (uint8_t)i);
        }
        last_selected = ui_selected;
    }

    /* track volumes: the cross fader cuts the sample track only, the beat loop keeps its own level */
    {
        /* LIVE page volume is the master volume for both tracks */
        float target_sample = ui_fader_cut ? 0.0f : ui_volume * ui_sample_volume;
        float target_beat = ui_fader_beat_cut ? 0.0f : ui_volume * ui_beat_volume;
        const float step = 0.08f;
        if (mix_vol_sample < target_sample)
        {
            mix_vol_sample = fminf(target_sample, mix_vol_sample + step);
        }
        else if (mix_vol_sample > target_sample)
        {
            mix_vol_sample = fmaxf(target_sample, mix_vol_sample - step);
        }
        if (mix_vol_beat < target_beat)
        {
            mix_vol_beat = fminf(target_beat, mix_vol_beat + step);
        }
        else if (mix_vol_beat > target_beat)
        {
            mix_vol_beat = fmaxf(target_beat, mix_vol_beat - step);
        }
    }

    loop_cnt_1hz += SAMPLE_BUFFER_SIZE;

    if (loop_cnt_1hz >= SAMPLE_RATE)
    {
        loop_cnt_1hz -= SAMPLE_RATE;
        loop_1Hz();
    }

    /*
     * MIDI processing
     */
    Midi_Process();

    /*
      * And finally the audio stuff
      */
    Q1_14 left[SAMPLE_BUFFER_SIZE], right[SAMPLE_BUFFER_SIZE];

    memset(left, 0, sizeof(left));
    memset(right, 0, sizeof(right));

#ifdef ESP32
    Audio_Input(left, right);
#endif

    mul(left, app.inputGain, left, SAMPLE_BUFFER_SIZE);
    mul(right, app.inputGain, right, SAMPLE_BUFFER_SIZE);

    /* two track buses: scratch (sample) track in left/right, beat loop track in mix_beat_l/r */
    memset(mix_beat_l, 0, sizeof(mix_beat_l));
    memset(mix_beat_r, 0, sizeof(mix_beat_r));
    int bs = ui_beat_track;
    bool split = (bs >= 0 && bs != ui_selected);
    float vs = mix_vol_sample;
    float vb = ui_beat_playing ? mix_vol_beat : 0.0f;
    if (bs == ui_selected && ui_beat_playing)
    {
        vs = vb; /* same voice: the beat loop controls it */
    }
    if (!split)
    {
        vb = 0.0f; /* one voice only: no separate beat bus */
    }
    Scratch_SetVolume(vs, (uint8_t)ui_selected);
    if (split)
    {
        Scratch_SetVolume(0.0f, (uint8_t)bs);
    }
    if (ui_fine_update)
    {
        /* FINE 32: update jog pitch and position every 32 samples for a smoother slow scratch */
        for (uint32_t off = 0; off < SAMPLE_BUFFER_SIZE; off += 32)
        {
            loop_4th_chunk(32);
            Scratch_Process(left + off, right + off, 32);
            if (split)
            {
                Scratch_SetVolume(0.0f, (uint8_t)ui_selected);
                Scratch_SetVolume(vb, (uint8_t)bs);
                Scratch_Process(mix_beat_l + off, mix_beat_r + off, 32);
                Scratch_SetVolume(vs, (uint8_t)ui_selected);
                Scratch_SetVolume(0.0f, (uint8_t)bs);
            }
        }
    }
    else
    {
        loop_4th_chunk(SAMPLE_BUFFER_SIZE);
        Scratch_Process(left, right, SAMPLE_BUFFER_SIZE);
        if (split)
        {
            Scratch_SetVolume(0.0f, (uint8_t)ui_selected);
            Scratch_SetVolume(vb, (uint8_t)bs);
            Scratch_Process(mix_beat_l, mix_beat_r, SAMPLE_BUFFER_SIZE);
        }
    }

    /* MIX page FX routing: routed tracks share the chorus -> delay -> reverb chain, other tracks stay dry */
    bool route_s = ui_fx_route_sample;
    bool route_b = ui_fx_route_beat && split;
    for (uint32_t n = 0; n < SAMPLE_BUFFER_SIZE; n++)
    {
        int32_t s_l = 0;
        int32_t s_r = 0;
        int32_t d_l = 0;
        int32_t d_r = 0;
        if (route_s)
        {
            s_l += left[n].s16;
            s_r += right[n].s16;
        }
        else
        {
            d_l += left[n].s16;
            d_r += right[n].s16;
        }
        if (route_b)
        {
            s_l += mix_beat_l[n].s16;
            s_r += mix_beat_r[n].s16;
        }
        else
        {
            d_l += mix_beat_l[n].s16;
            d_r += mix_beat_r[n].s16;
        }
        mix_fx_l[n].s16 = (int16_t)s_l;
        mix_fx_r[n].s16 = (int16_t)s_r;
        mix_dry_l[n].s16 = (int16_t)d_l;
        mix_dry_r[n].s16 = (int16_t)d_r;
    }
    Fx_Process(mix_fx_l, mix_fx_r, SAMPLE_BUFFER_SIZE);
    for (uint32_t n = 0; n < SAMPLE_BUFFER_SIZE; n++)
    {
        int32_t o_l = (int32_t)mix_fx_l[n].s16 + (int32_t)mix_dry_l[n].s16;
        int32_t o_r = (int32_t)mix_fx_r[n].s16 + (int32_t)mix_dry_r[n].s16;
        if (o_l > 16384) o_l = 16384;
        if (o_l < -16384) o_l = -16384;
        if (o_r > 16384) o_r = 16384;
        if (o_r < -16384) o_r = -16384;
        left[n].s16 = (int16_t)o_l;
        right[n].s16 = (int16_t)o_r;
    }

    Audio_Output(left, right);
}

