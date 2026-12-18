/*
 * MPR121 capacitive touch input for ml_scratch
 *
 * Same wiring and setup as jc4827w543_cutbox:
 *   - MPR121 on Wire1 (pins 18/17) together with the AS5600
 *   - address 0x5A, autoconfig on, thresholds 20/15
 *   - pad 0 = play button, pad 1 = jog wheel touch
 */

#ifndef MPR121_INPUT_H_
#define MPR121_INPUT_H_

#include <Wire.h>
#include <Adafruit_MPR121.h>

static Adafruit_MPR121 mpr_cap;
static bool mpr_play_down = false;
static bool mpr_jog_down = false;
static bool mpr_play_event = false;
static uint32_t mpr_last_read_ms = 0;
static bool mpr_ready = false;

void Mpr_Setup(void)
{
    if (!mpr_cap.begin(MPR121_ADDR, &Wire1))
    {
        Serial.println("MPR121 not found! Check wiring");
        mpr_ready = false;
        return;
    }
    mpr_ready = true;
    Serial.println("MPR121 connected");

    mpr_cap.setAutoconfig(true);
    mpr_cap.setThresholds(20, 15);

    /* same baseline calibration as jc4827w543_cutbox */
    delay(100);
    for (int i = 0; i < 10; i++)
    {
        mpr_cap.touched();
        delay(50);
    }
    delay(500);

    uint16_t touched = mpr_cap.touched();
    mpr_play_down = (touched & (1u << MPR121_PLAY_PAD)) != 0;
    mpr_jog_down = (touched & (1u << MPR121_JOG_PAD)) != 0;
    mpr_play_event = false;
}

/* read touch status directly with I2C error check so a failed read does not look like "all pads pressed" */
static bool mpr_read_touched(uint16_t *out)
{
    Wire1.beginTransmission(MPR121_ADDR);
    Wire1.write((uint8_t)0x00); /* MPR121_TOUCHSTATUS_L */
    if (Wire1.endTransmission() != 0)
    {
        return false;
    }
    if (Wire1.requestFrom((uint8_t)MPR121_ADDR, (uint8_t)2) != 2)
    {
        return false;
    }
    uint8_t lo = Wire1.read();
    uint8_t hi = Wire1.read();
    uint16_t t = ((uint16_t)hi << 8) | lo;
    if (t == 0xFFFF || t == 0x0FFF)
    {
        return false; /* bus error or impossible all-pads state */
    }
    *out = t & 0x0FFF;
    return true;
}

void Mpr_SetThreshold(uint8_t touch)
{
    if (touch < 5)
    {
        touch = 5;
    }
    if (touch > 60)
    {
        touch = 60;
    }
    uint8_t release = (touch > 5) ? (uint8_t)(touch - 5) : touch;
    if (mpr_ready)
    {
        mpr_cap.setThresholds(touch, release);
    }
}

void Mpr_Loop(void)
{
    if (!mpr_ready)
    {
        return;
    }
    uint32_t now = millis();
    if (now - mpr_last_read_ms < 10)
    {
        return;
    }
    mpr_last_read_ms = now;

    uint16_t touched = 0;
    if (!mpr_read_touched(&touched))
    {
        return; /* keep last state on a failed read */
    }
    bool play = (touched & (1u << MPR121_PLAY_PAD)) != 0;
    bool jog = (touched & (1u << MPR121_JOG_PAD)) != 0;

    if (play && !mpr_play_down)
    {
        mpr_play_event = true;
    }
    mpr_play_down = play;
    mpr_jog_down = jog;
}

#endif /* MPR121_INPUT_H_ */
