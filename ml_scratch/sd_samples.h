/*
 * SD card sample loader for ml_scratch
 *
 * At boot, WAV files in the root folder of the microSD card are copied into
 * PSRAM and added as extra samples after the 5 flash samples. They are shown
 * and selected in the BEAT page. Only 16-bit PCM WAV files are used (mono or
 * stereo). When no card is present, or no file fits, only the flash samples
 * are available.
 */

#ifndef SD_SAMPLES_H_
#define SD_SAMPLES_H_

#include <Arduino.h>
#include <SD.h>
#include <SPI.h>
#include <string.h>
#include <ctype.h>
#include <esp_heap_caps.h>

#define SD_SAMPLE_PSRAM_RESERVE (400u * 1024u) /* left free for the screen canvas */
#define SD_NAME_CHARS 11 /* max letters shown on a BEAT button */

struct sd_wav_info_s
{
    uint32_t data_off;
    uint32_t data_size;
    uint32_t rate;
    uint16_t channels;
    uint16_t bits;
};

static uint16_t sd_u16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t sd_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void sd_put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)(v >> 8);
}

static void sd_put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

/* read the WAV chunks: find the "fmt " format and the "data" payload */
static bool sd_wav_parse(File &f, struct sd_wav_info_s *info)
{
    uint8_t h[12];
    f.seek(0);
    if (f.read(h, 12) != 12)
    {
        return false;
    }
    if (memcmp(h, "RIFF", 4) != 0 || memcmp(h + 8, "WAVE", 4) != 0)
    {
        return false;
    }

    bool have_fmt = false;
    bool have_data = false;
    uint32_t file_size = (uint32_t)f.size();

    while (f.available() >= 8)
    {
        uint8_t ch[8];
        if (f.read(ch, 8) != 8)
        {
            break;
        }
        uint32_t sz = sd_u32(ch + 4);
        uint32_t pos = (uint32_t)f.position();

        if (memcmp(ch, "fmt ", 4) == 0)
        {
            uint8_t fmt[16];
            uint32_t n = sz < 16 ? sz : 16;
            if (f.read(fmt, n) != (int)n)
            {
                return false;
            }
            uint16_t audio_format = sd_u16(fmt + 0);
            if (audio_format != 1)
            {
                return false; /* only uncompressed PCM */
            }
            info->channels = sd_u16(fmt + 2);
            info->rate = sd_u32(fmt + 4);
            info->bits = sd_u16(fmt + 14);
            have_fmt = true;
        }
        if (memcmp(ch, "data", 4) == 0)
        {
            info->data_off = pos;
            info->data_size = sz;
            if (info->data_off >= file_size)
            {
                return false;
            }
            if (info->data_size > file_size - info->data_off)
            {
                info->data_size = file_size - info->data_off;
            }
            have_data = true;
            break;
        }
        if (!have_data)
        {
            f.seek(pos + sz + (sz & 1));
        }
    }

    return have_fmt && have_data &&
           info->rate > 0 && info->bits == 16 &&
           info->channels >= 1 && info->channels <= 2 &&
           info->data_size > 0;
}

static bool sd_is_wav_name(const char *name)
{
    size_t l = strlen(name);
    if (l < 5)
    {
        return false;
    }
    return tolower((unsigned char)name[l - 4]) == '.' &&
           tolower((unsigned char)name[l - 3]) == 'w' &&
           tolower((unsigned char)name[l - 2]) == 'a' &&
           tolower((unsigned char)name[l - 1]) == 'v';
}

static int sd_collect_wav_names(char names[][64], int max, int *found_total)
{
    File dir = SD.open("/");
    if (!dir)
    {
        return 0;
    }
    int n = 0;
    int total = 0;
    while (true)
    {
        File e = dir.openNextFile();
        if (!e)
        {
            break;
        }
        if (!e.isDirectory())
        {
            const char *fn = e.name();
            if (fn != nullptr)
            {
                if (fn[0] == '/')
                {
                    fn++;
                }
                if (sd_is_wav_name(fn))
                {
                    total++;
                    if (n < max)
                    {
                        strncpy(names[n], fn, 63);
                        names[n][63] = 0;
                        n++;
                    }
                }
            }
        }
        e.close();
    }
    dir.close();

    /* sort by name (simple insertion sort) */
    for (int i = 1; i < n; i++)
    {
        char tmp[64];
        strcpy(tmp, names[i]);
        int j = i - 1;
        while (j >= 0 && strcasecmp(names[j], tmp) > 0)
        {
            strcpy(names[j + 1], names[j]);
            j--;
        }
        strcpy(names[j + 1], tmp);
    }
    if (found_total)
    {
        *found_total = total;
    }
    return n;
}

/* button label: file name without extension, upper case, '_' shown as space */
static void sd_set_sd_name(int idx, const char *base)
{
    int n = 0;
    for (const char *p = base; *p && *p != '.' && n < SD_NAME_CHARS; ++p)
    {
        char c = *p;
        if (c == '_')
        {
            c = ' ';
        }
        ui_sd_names[idx][n++] = (char)toupper((unsigned char)c);
    }
    ui_sd_names[idx][n] = 0;
}

/* copy SD WAV files into PSRAM and add them as extra samples */
void SdSamples_Load(void)
{
    SPI.begin(SD_SCK_PIN, SD_MISO_PIN, SD_MOSI_PIN, SD_CS_PIN);
    if (!SD.begin(SD_CS_PIN, SPI, 20000000))
    {
        printf("SD: no card, using flash samples\n");
        return;
    }

    char names[UI_SD_MAX][64];
    int found_total = 0;
    int count = sd_collect_wav_names(names, UI_SD_MAX, &found_total);
    if (count <= 0)
    {
        printf("SD: no WAV file in root\n");
        return;
    }

    size_t budget = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    if (budget > SD_SAMPLE_PSRAM_RESERVE)
    {
        budget -= SD_SAMPLE_PSRAM_RESERVE;
    }
    else
    {
        budget = 0;
    }

    int loaded = 0;
    for (int i = 0; i < count; i++)
    {
        char path[66];
        path[0] = '/';
        strcpy(path + 1, names[i]);
        File f = SD.open(path, FILE_READ);
        if (!f)
        {
            printf("SD: cannot open %s\n", names[i]);
            continue;
        }
        struct sd_wav_info_s info;
        memset(&info, 0, sizeof(info));
        if (!sd_wav_parse(f, &info))
        {
            printf("SD: skip %s (16-bit PCM WAV only)\n", names[i]);
            f.close();
            continue;
        }
        uint32_t total = 44 + info.data_size;
        if (total > budget)
        {
            printf("SD: skip %s (no PSRAM left, needs %u bytes)\n",
                   names[i], (unsigned)total);
            f.close();
            continue;
        }
        uint8_t *buf = (uint8_t *)ps_malloc(total);
        if (buf == nullptr)
        {
            printf("SD: skip %s (PSRAM allocation failed)\n", names[i]);
            f.close();
            continue;
        }

        /* write a clean 44 byte WAV header before the PCM data */
        uint16_t block_align = (uint16_t)(info.channels * 2);
        memcpy(buf + 0, "RIFF", 4);
        sd_put_u32(buf + 4, 36 + info.data_size);
        memcpy(buf + 8, "WAVEfmt ", 8);
        sd_put_u32(buf + 16, 16);
        sd_put_u16(buf + 20, 1);
        sd_put_u16(buf + 22, info.channels);
        sd_put_u32(buf + 24, info.rate);
        sd_put_u32(buf + 28, info.rate * block_align);
        sd_put_u16(buf + 32, block_align);
        sd_put_u16(buf + 34, 16);
        memcpy(buf + 36, "data", 4);
        sd_put_u32(buf + 40, info.data_size);

        f.seek(info.data_off);
        size_t got = 0;
        while (got < info.data_size)
        {
            int r = f.read(buf + 44 + got, (size_t)(info.data_size - got));
            if (r <= 0)
            {
                break;
            }
            got += (size_t)r;
        }
        f.close();
        if (got != info.data_size)
        {
            heap_caps_free(buf);
            printf("SD: read error %s\n", names[i]);
            continue;
        }

        int slot = UI_SAMPLE_COUNT + loaded;
        if (!Scratch_AddSampleStatic((const uint8_t *)buf, total, (uint8_t)(36 + slot)))
        {
            heap_caps_free(buf);
            printf("SD: skip %s (engine is full)\n", names[i]);
            continue;
        }
        sample_list[slot].data = buf;
        sample_list[slot].len = (int)total;
        sd_set_sd_name(loaded, names[i]);
        budget -= total;
        loaded++;

        uint32_t ms = (uint32_t)(((uint64_t)info.data_size * 1000ULL) /
                                 ((uint64_t)info.rate * block_align));
        printf("SD: loaded %s, %u ms, %u Hz, %u ch, %u bytes\n",
               names[i], (unsigned)ms, (unsigned)info.rate,
               (unsigned)info.channels, (unsigned)total);
        if (info.rate != SAMPLE_RATE)
        {
            printf("SD: note: %s is %u Hz, engine plays at %u Hz\n",
                   names[i], (unsigned)info.rate, (unsigned)SAMPLE_RATE);
        }
    }
    ui_sd_count = loaded;
    if (found_total > UI_SD_MAX)
    {
        printf("SD: %d extra WAV file(s) ignored (max %d)\n",
               found_total - UI_SD_MAX, UI_SD_MAX);
    }
    printf("SD: %d sample(s) loaded to PSRAM\n", loaded);
}

#endif /* SD_SAMPLES_H_ */
