/*
 * MPR121 capacitive touch input for ml_scratch
 *
 * Wiring:
 *   - MPR121 on Wire1 (temporary pins 5/14) together with the AS5600
 *   - MPR121 IRQ pin on IO18 (MPR121_IRQ_PIN): status read on IRQ low, 50 ms fallback poll
 *   - address 0x5A, thresholds 20/15, hardware debounce ~2 ms
 *   - pad 11 = play button, pad 1 = jog wheel touch
 *   - pads listed in MPR121_BTN_PADS (config.h) = 6 buttons, button i controls LED i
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
static uint8_t mpr_btn_down = 0;      /* last state of the 6 buttons */
static uint8_t mpr_btn_toggle = 0;    /* one bit per button press since last take */
static uint32_t mpr_irq_last_ms = 0;  /* last time the IRQ pin was seen low */
static uint16_t mpr_touched = 0;      /* accepted touch state */
static uint16_t mpr_prev_raw = 0;     /* previous raw read (2-read confirm) */
static bool mpr_play_pending = false; /* play pad is held, waiting for the hold time */
static uint32_t mpr_play_candidate_ms = 0;
#define MPR121_PLAY_HOLD_MS 25UL /* play pad must be held this long alone before it counts */

/* Jog touch from MPR121 filtered data (pad 1) with software threshold and hysteresis.
   The wheel can couple noise into the pad while it spins, so the raw touch bit is not used. */
static uint16_t mpr_display_touched = 0; /* state for the on-screen sensor circles */
static uint32_t mpr_jog_log_ms = 0;
static uint8_t mpr_jog_base = 0; /* last baseline register value for the jog pad */
static uint16_t mpr_jog_filt = 0; /* last filtered value for the jog pad */
static int mpr_jog_dmin = 0;
static int mpr_jog_dmax = 0;
#define MPR121_JOG_SOFT_TOUCH 45   /* delta needed to start a touch (spin noise measured 6, real touch > 55) */
#define MPR121_JOG_SOFT_RELEASE 20 /* delta under which the touch ends */
#define MPR121_JOG_TOUCH_READS 3   /* about 9 ms above touch level */
#define MPR121_JOG_RELEASE_READS 2 /* about 6 ms below release level */

/* read filtered data and baseline for the jog pad; delta > 0 means touch */
static bool mpr_read_jog_delta(int *delta)
{
    Wire1.beginTransmission(MPR121_ADDR);
    Wire1.write((uint8_t)(0x04 + 2 * MPR121_JOG_PAD)); /* filtered data low byte */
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
    uint16_t filt = ((uint16_t)(hi & 0x03) << 8) | lo;

    Wire1.beginTransmission(MPR121_ADDR);
    Wire1.write((uint8_t)(0x1E + MPR121_JOG_PAD)); /* baseline for jog pad */
    if (Wire1.endTransmission() != 0)
    {
        return false;
    }
    if (Wire1.requestFrom((uint8_t)MPR121_ADDR, (uint8_t)1) != 1)
    {
        return false;
    }
    uint8_t base = Wire1.read();
    mpr_jog_base = base;
    mpr_jog_filt = filt;
    *delta = (int)(((uint16_t)base) << 2) - (int)filt;
    return true;
}

/* physical button order -> MPR121 pad, measured on the board */
static const uint8_t mpr_btn_pads[6] = MPR121_BTN_PADS;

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

    /* IRQ is open-drain, active low: use the internal pull-up on IO18 */
    pinMode(MPR121_IRQ_PIN, INPUT_PULLUP);

    /* run auto-config once (begin() default has it off), then disable ACE and ARE so
       later threshold writes (which stop/start the chip) do not rerun auto-config
       and the baseline does not get reconfigured periodically. */
    mpr_cap.setAutoconfig(true); /* writes AUTOCONFIG0 0x0B (ACE=1, ARE=1) */
    mpr_cap.writeRegister(MPR121_ECR, 0x00); /* stop mode */
    mpr_cap.writeRegister(MPR121_ECR, 0x8C); /* run mode: auto-config runs once */
    delay(20);
    mpr_cap.writeRegister(MPR121_AUTOCONFIG0, 0x08); /* ACE=0, ARE=0 */
    mpr_cap.setThresholds(20, 15);
    /* jog pad (pad 1): high touch threshold (no noise touches) and low release threshold
       (wide hysteresis: releases as soon as the finger is off) */
    mpr_cap.writeRegister(MPR121_TOUCHTH_0 + 2 * MPR121_JOG_PAD, 55);
    mpr_cap.writeRegister(MPR121_RELEASETH_0 + 2 * MPR121_JOG_PAD, 15);
    /* debounce: 0x33 = about 2 ms touch and 2 ms release (Adafruit default 0 = 0.5 ms, too short) */
    mpr_cap.writeRegister(MPR121_DEBOUNCE, 0x33);

    /* same baseline calibration as jc4827w543_cutbox */
    delay(100);
    for (int i = 0; i < 10; i++)
    {
        mpr_cap.touched();
        delay(50);
    }
    delay(500);

    uint16_t touched = mpr_cap.touched();
    mpr_touched = touched & 0x0FFF;
    mpr_prev_raw = mpr_touched;
    mpr_btn_down = 0;
    mpr_btn_toggle = 0;
    mpr_play_down = (touched & (1u << MPR121_PLAY_PAD)) != 0;
    mpr_jog_down = (touched & (1u << MPR121_JOG_PAD)) != 0;
    mpr_display_touched = mpr_touched;
    mpr_play_event = false;
    mpr_play_pending = false;
    mpr_play_candidate_ms = 0;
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
        /* jog touch pad: high touch threshold, low release threshold (wide hysteresis) */
        uint8_t jog_touch = (uint8_t)min((int)touch + 35, 60);
        uint8_t jog_release = 15;
        mpr_cap.writeRegister(MPR121_TOUCHTH_0 + 2 * MPR121_JOG_PAD, jog_touch);
        mpr_cap.writeRegister(MPR121_RELEASETH_0 + 2 * MPR121_JOG_PAD, jog_release);
    }
}

void Mpr_Loop(void)
{
    if (!mpr_ready)
    {
        return;
    }
    uint32_t now = millis();
    if (digitalRead(MPR121_IRQ_PIN) == LOW)
    {
        mpr_irq_last_ms = now;
    }
    /* poll every 3 ms: fast on press and on release, no dependence on the IRQ level */
    if (now - mpr_last_read_ms < 3)
    {
        return;
    }
    mpr_last_read_ms = now;

    uint16_t touched = 0;
    bool touch_ok = mpr_read_touched(&touched);
    if (!touch_ok)
    {
        touched = mpr_touched; /* keep last state on a failed read */
    }
    bool changed = false;
    if (touched == mpr_touched)
    {
        mpr_prev_raw = touched;
    }
    else if (touched != mpr_prev_raw)
    {
        /* wait for a second equal read (filters short glitches) */
        mpr_prev_raw = touched;
    }
    else
    {
        mpr_touched = touched;
        changed = true;
    }

    uint16_t btn_pad_mask = 0;
    for (int i = 0; i < 6; i++)
    {
        btn_pad_mask |= (uint16_t)(1u << mpr_btn_pads[i]);
    }

    if (changed)
    {
        mpr_irq_last_ms = now; /* touch activity: let the on-screen IRQ LED blink */
        mpr_jog_down = (mpr_touched & (1u << MPR121_JOG_PAD)) != 0;

        /* 6 buttons: one toggle event on each new press; button i controls LED i */
        uint8_t btn = 0;
        for (int i = 0; i < 6; i++)
        {
            if (mpr_touched & (1u << mpr_btn_pads[i]))
            {
                btn |= (uint8_t)(1u << i);
            }
        }
        mpr_btn_toggle |= (uint8_t)(btn & ~mpr_btn_down);
        mpr_btn_down = btn;
    }

    /* Jog pad diagnostics: hardware touch bit drives the jog again for now.
       Log the filtered delta range so the software threshold can be set from real data. */
    int jog_delta = 0;
    bool jog_ok = mpr_read_jog_delta(&jog_delta);
    if (jog_ok)
    {
        if (jog_delta < mpr_jog_dmin)
        {
            mpr_jog_dmin = jog_delta;
        }
        if (jog_delta > mpr_jog_dmax)
        {
            mpr_jog_dmax = jog_delta;
        }
    }
    mpr_display_touched = mpr_touched;

    /* Play pad: a button pad press can also show pad 11 for a moment by coupling.
       Accept play only when pad 11 stays touched alone for 25 ms. */
    bool play_candidate = ((mpr_touched & (1u << MPR121_PLAY_PAD)) != 0) &&
                          ((mpr_touched & btn_pad_mask) == 0);
    if (play_candidate)
    {
        if (!mpr_play_pending)
        {
            mpr_play_pending = true;
            mpr_play_candidate_ms = now;
        }
        else if (!mpr_play_down && (now - mpr_play_candidate_ms) >= MPR121_PLAY_HOLD_MS)
        {
            mpr_play_event = true;
            mpr_play_down = true;
        }
    }
    else
    {
        mpr_play_pending = false;
        mpr_play_down = false;
    }
}

#endif /* MPR121_INPUT_H_ */
