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
#include "mpr121_input.h"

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

    ScratchSensor_Setup(); /* AS5600 on Wire1 (pins 18/17) */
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

    /*
     * load static samples from flash assigned to note C (36) ++
     */
    for (uint32_t i = 0; i < sizeof(sample_list) / sizeof(sample_list[0]); i++)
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

    Ui_Setup();

    Scratch_SetPitchAbs(ui_pitch, (uint8_t)ui_selected); /* start playback of the selected sample */
    Scratch_SetVolume(ui_volume, (uint8_t)ui_selected);
}

static bool ui_playing = false; /* play/pause state of the selected sample; start paused */

void loop_4th(void)
{
    ScratchSensor_Loop();
    float sensorPitch = ScratchSensor_GetPitch(4);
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
    Scratch_SetPitchAbs(pitch, (uint8_t)ui_selected);
    Ui_AdvancePlayback(pitch); /* keep waveform play cursor in sync */
    Ui_SetSensorPitch((!ui_playing && !mpr_jog_down) ? 0.0f : sensorPitch);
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
    static int last_vol_idx = -1;
    static float applied_vol = -1.0f;

    Ui_Loop();
    Mpr_Loop();
    Ui_SetJogTouched(mpr_jog_down);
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

    if (ui_selected != last_selected)
    {
        for (uint32_t i = 0; i < sizeof(sample_list) / sizeof(sample_list[0]); i++)
        {
            Scratch_SetPitchAbs(0.0f, (uint8_t)i);
        }
        last_selected = ui_selected;
    }

    /* scratch cross fader: cut the audio channel or let it play at screen volume */
    {
        float target_vol = ui_fader_cut ? 0.0f : ui_volume;
        if (last_vol_idx != ui_selected)
        {
            last_vol_idx = ui_selected;
            applied_vol = target_vol;
            Scratch_SetVolume(applied_vol, (uint8_t)ui_selected);
        }
        else if (applied_vol != target_vol)
        {
            /* short 2-step ramp to avoid a click */
            float step = 0.5f;
            if (applied_vol < target_vol)
            {
                applied_vol = fminf(target_vol, applied_vol + step);
            }
            else
            {
                applied_vol = fmaxf(target_vol, applied_vol - step);
            }
            Scratch_SetVolume(applied_vol, (uint8_t)ui_selected);
        }
    }

    loop_cnt_1hz += SAMPLE_BUFFER_SIZE;

    if (loop_cnt_1hz >= SAMPLE_RATE)
    {
        loop_cnt_1hz -= SAMPLE_RATE;
        loop_1Hz();
    }

    loop_4th();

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
    Scratch_Process(left, right, SAMPLE_BUFFER_SIZE);

    Audio_Output(left, right);
}

