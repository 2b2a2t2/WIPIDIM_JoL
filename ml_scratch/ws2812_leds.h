/*
 * WS2812B LEDs (7) on GPIO17
 * Chain order measured on the board:
 *   buffer 0 = LED 0 (first LED), buffer 1 = LED 1, buffer 2 = LED 2,
 *   buffer 3 = LED 5, buffer 4 = LED 4, buffer 5 = LED 3, buffer 6 = play LED (LED 6)
 * Button LEDs: dim teal when on, off when toggled off.
 * Play LED: dim when paused, bright green when playing.
 * Turned off in power-off deep sleep.
 * Uses the ESP-IDF RMT driver so it does not touch the audio I2S driver.
 */

#ifndef WS2812_LEDS_H_
#define WS2812_LEDS_H_

#include <Arduino.h>
#include <driver/rmt_tx.h>
#include <driver/rmt_encoder.h>

#define WS2812_PIN 17
#define WS2812_COUNT 7
#define WS2812_DIM_R 0
#define WS2812_DIM_G 12
#define WS2812_DIM_B 12
#define WS2812_BRIGHT_R 0
#define WS2812_BRIGHT_G 140
#define WS2812_BRIGHT_B 0

static bool ws2812_playing = false;
static uint8_t ws2812_led_mask = 0x3F; /* bit i = button LED i on, all on at start */
/* button LED i -> buffer index on the strip */
static const uint8_t ws2812_btn_buf[6] = {0, 1, 2, 5, 4, 3};

static rmt_channel_handle_t ws2812_chan = NULL;
static rmt_encoder_handle_t ws2812_encoder = NULL;
static uint8_t ws2812_buf[WS2812_COUNT * 3];

static void ws2812_send(void)
{
    if (ws2812_chan == NULL || ws2812_encoder == NULL)
    {
        return;
    }
    rmt_transmit_config_t tx_cfg = {};
    tx_cfg.loop_count = 0;
    rmt_transmit(ws2812_chan, ws2812_encoder, ws2812_buf, sizeof(ws2812_buf), &tx_cfg);
    rmt_tx_wait_all_done(ws2812_chan, portMAX_DELAY);
    delayMicroseconds(80); /* reset time, line stays low */
}

static void ws2812_fill(uint8_t r, uint8_t g, uint8_t b)
{
    for (int i = 0; i < WS2812_COUNT; i++)
    {
        ws2812_buf[i * 3 + 0] = g;
        ws2812_buf[i * 3 + 1] = r;
        ws2812_buf[i * 3 + 2] = b;
    }
}

void Ws2812_Setup(void)
{
    if (ws2812_chan != NULL)
    {
        return;
    }

    rmt_tx_channel_config_t chan_cfg = {};
    chan_cfg.gpio_num = (gpio_num_t)WS2812_PIN;
    chan_cfg.clk_src = RMT_CLK_SRC_DEFAULT;
    chan_cfg.resolution_hz = 10000000; /* 0.1 us per tick */
    chan_cfg.mem_block_symbols = 48;
    chan_cfg.trans_queue_depth = 4;
    if (rmt_new_tx_channel(&chan_cfg, &ws2812_chan) != ESP_OK)
    {
        ws2812_chan = NULL;
        return;
    }

    rmt_bytes_encoder_config_t enc_cfg = {};
    enc_cfg.bit0.level0 = 1;
    enc_cfg.bit0.duration0 = 4; /* 0.4 us high */
    enc_cfg.bit0.level1 = 0;
    enc_cfg.bit0.duration1 = 9; /* 0.9 us low */
    enc_cfg.bit1.level0 = 1;
    enc_cfg.bit1.duration0 = 8; /* 0.8 us high */
    enc_cfg.bit1.level1 = 0;
    enc_cfg.bit1.duration1 = 5; /* 0.5 us low */
    enc_cfg.flags.msb_first = 1;
    if (rmt_new_bytes_encoder(&enc_cfg, &ws2812_encoder) != ESP_OK)
    {
        ws2812_encoder = NULL;
        return;
    }

    rmt_enable(ws2812_chan);

    ws2812_fill(WS2812_DIM_R, WS2812_DIM_G, WS2812_DIM_B); /* dim teal */
    ws2812_playing = false;
    ws2812_led_mask = 0x3F;
    ws2812_send();
}

/* button LEDs 0..5 on/off from the 6 MPR121 buttons: bit i = button LED i */
void Ws2812_SetLedMask(uint8_t mask)
{
    if (mask == ws2812_led_mask || ws2812_chan == NULL || ws2812_encoder == NULL)
    {
        return;
    }
    ws2812_led_mask = mask;
    for (int i = 0; i < 6; i++)
    {
        int idx = ws2812_btn_buf[i];
        bool on = (mask & (1u << i)) != 0;
        ws2812_buf[idx * 3 + 0] = on ? WS2812_DIM_G : 0;
        ws2812_buf[idx * 3 + 1] = on ? WS2812_DIM_R : 0;
        ws2812_buf[idx * 3 + 2] = on ? WS2812_DIM_B : 0;
    }
    ws2812_send();
}

/* play LED (buffer index 6, last LED under the play button): dim when paused, bright green when playing */
void Ws2812_SetPlaying(bool playing)
{
    if (playing == ws2812_playing || ws2812_chan == NULL || ws2812_encoder == NULL)
    {
        return;
    }
    ws2812_playing = playing;
    int i = WS2812_COUNT - 1;
    if (playing)
    {
        ws2812_buf[i * 3 + 0] = WS2812_BRIGHT_G;
        ws2812_buf[i * 3 + 1] = WS2812_BRIGHT_R;
        ws2812_buf[i * 3 + 2] = WS2812_BRIGHT_B;
    }
    else
    {
        ws2812_buf[i * 3 + 0] = WS2812_DIM_G;
        ws2812_buf[i * 3 + 1] = WS2812_DIM_R;
        ws2812_buf[i * 3 + 2] = WS2812_DIM_B;
    }
    ws2812_send();
}

void Ws2812_Off(void)
{
    ws2812_fill(0, 0, 0);
    ws2812_send();
}

#endif /* WS2812_LEDS_H_ */
