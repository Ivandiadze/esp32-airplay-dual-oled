#include "stereo_oled.h"

#include <stdint.h>
#include <stdio.h>
#include <math.h>
#include "driver/i2c.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gds.h"
#include "gds_default_if.h"
#include "gds_draw.h"
#include "gds_font.h"
#include "gds_private.h"
#include "stereo_oled_cyrillic.h"

extern GDS_DetectFunc SSD1306_Detect;

static struct GDS_Device meter_screen;
static portMUX_TYPE level_lock = portMUX_INITIALIZER_UNLOCKED;
static uint64_t pending_energy[2];
static size_t pending_frames;
static bool enabled;

void stereo_oled_samples(const void *samples, size_t frames, bool wide)
{
    if (!__atomic_load_n(&enabled, __ATOMIC_RELAXED)) return;
    const int16_t *narrow = samples;
    const int32_t *full = samples;
    uint64_t energy[2] = {0, 0};
    for (size_t i = 0; i < frames; i++) {
        int32_t left = wide ? full[2 * i] / 65536 : narrow[2 * i];
        int32_t right = wide ? full[2 * i + 1] / 65536 : narrow[2 * i + 1];
        energy[0] += (uint32_t)(left * left);
        energy[1] += (uint32_t)(right * right);
    }
    portENTER_CRITICAL(&level_lock);
    pending_energy[0] += energy[0];
    pending_energy[1] += energy[1];
    pending_frames += frames;
    portEXIT_CRITICAL(&level_lock);
}

static bool attach_meter(void);

static void meter_task(void *arg)
{
    struct GDS_Device *screen = arg;
    while (!attach_meter()) vTaskDelay(pdMS_TO_TICKS(5000));
    __atomic_store_n(&enabled, true, __ATOMIC_RELAXED);
    unsigned bar[2] = {0, 0}, hold[2] = {0, 0}, delay[2] = {0, 0};
    TickType_t next = xTaskGetTickCount();
    for (;;) {
        uint64_t energy[2];
        size_t frames;
        portENTER_CRITICAL(&level_lock);
        for (int c = 0; c < 2; c++) {
            energy[c] = pending_energy[c];
            pending_energy[c] = 0;
        }
        frames = pending_frames;
        pending_frames = 0;
        portEXIT_CRITICAL(&level_lock);

        GDS_Clear(screen, GDS_COLOR_BLACK);
        for (int c = 0; c < 2; c++) {
            unsigned level = 0;
            if (frames && energy[c]) {
                float power = (float)energy[c] / ((float)frames * 1073741824.0f);
                float db = 10.0f * log10f(power);
                // Give quiet material room at the bottom and loud tracks headroom.
                if (db > -48.0f) {
                    level = (unsigned)((db + 48.0f) * (19.0f / 47.0f)) + 1;
                    if (level > 20) level = 20;
                }
            }
            if (bar[c] > 0) bar[c]--;
            if (level > bar[c]) bar[c] = level;
            if (bar[c] >= hold[c]) {
                hold[c] = bar[c];
                delay[c] = 6;
            } else if (delay[c]) {
                delay[c]--;
            } else {
                hold[c]--;
            }

            int y = 16 + c * 22;
            GDS_FontDrawChar(screen, c ? 'R' : 'L', 3, y - 6, GDS_COLOR_WHITE);
            for (unsigned segment = 0; segment < 20; segment++) {
                int x = 20 + segment * 5;
                bool lit = segment < bar[c] || (hold[c] && segment + 1 == hold[c]);
                GDS_DrawBox(screen, x, lit ? y : y + 9, x + 3, y + 11, GDS_COLOR_WHITE, true);
            }
        }
        GDS_Update(screen);
        if ((TickType_t)(xTaskGetTickCount() - next) >= pdMS_TO_TICKS(50))
            next = xTaskGetTickCount();
        vTaskDelayUntil(&next, pdMS_TO_TICKS(50));
    }
}

bool stereo_oled_start(void)
{
    return xTaskCreate(meter_task, "stereo_oled", 3072, &meter_screen, 2, NULL) == pdPASS;
}

static bool attach_meter(void)
{
    if (!GDS_I2CInit(I2C_NUM_0, 10, 11, 100000)) {
        ESP_LOGW("stereo_oled", "Could not initialize right OLED bus");
        return false;
    }
    i2c_cmd_handle_t probe = i2c_cmd_link_create();
    if (!probe) {
        i2c_driver_delete(I2C_NUM_0);
        return false;
    }
    esp_err_t result = i2c_master_start(probe);
    if (result == ESP_OK) result = i2c_master_write_byte(probe, 0x3c << 1, true);
    if (result == ESP_OK) result = i2c_master_stop(probe);
    if (result == ESP_OK) result = i2c_master_cmd_begin(I2C_NUM_0, probe, pdMS_TO_TICKS(50));
    i2c_cmd_link_delete(probe);
    if (result != ESP_OK) {
        ESP_LOGW("stereo_oled", "No response from right OLED at 0x3c: %s", esp_err_to_name(result));
        i2c_driver_delete(I2C_NUM_0);
        return false;
    }

    // GDS_AutoDetect reuses the primary display's static device.
    struct GDS_Device *screen = SSD1306_Detect("SSD1306", &meter_screen);
    if (!screen || !GDS_I2CAttachDevice(screen, 128, 64, 0x3c, -1, -1)) {
        i2c_driver_delete(I2C_NUM_0);
        return false;
    }
    GDS_SetFont(screen, &Font_line_2);
    ESP_LOGI("stereo_oled", "Right OLED ready on I2C0 GPIO10/11 at 0x3c");
    return true;
}

static void reel(struct GDS_Device *screen, int x, unsigned frame)
{
    const int y = 39;
    const int rim[8][2] = {{8,0},{6,6},{0,8},{-6,6},{-8,0},{-6,-6},{0,-8},{6,-6}};
    for (unsigned i = 0; i < 8; i++) {
        unsigned next = (i + 1) % 8;
        GDS_DrawLine(screen, x + rim[i][0], y + rim[i][1],
                     x + rim[next][0], y + rim[next][1], GDS_COLOR_WHITE);
    }
    for (unsigned i = 0; i < 3; i++) {
        unsigned spoke = (frame + i * 8 / 3) % 8;
        GDS_DrawLine(screen, x, y, x + rim[spoke][0], y + rim[spoke][1], GDS_COLOR_WHITE);
    }
}

static int cassette_text(struct GDS_Device *screen, int x, int y,
                         const char *text, bool draw)
{
    const unsigned char *p = (const unsigned char *)text;
    int start = x;
    while (*p) {
        unsigned code = *p++;
        if (code >= 0xc2 && code <= 0xdf && (*p & 0xc0) == 0x80) {
            code = ((code & 0x1f) << 6) | (*p++ & 0x3f);
        } else if (code >= 0x80) {
            while ((*p & 0xc0) == 0x80) p++;
            code = '?';
        }

        if (code >= 0x400 && code <= 0x45f) {
            const uint32_t *glyph = cyrillic_columns[code - 0x400];
            int columns = 20;
            while (columns > 0 && !glyph[columns - 1]) columns--;
            for (int col = 0; col < columns; col++, x++) {
                if (draw && x >= 0 && x < 128) {
                    for (int row = 0; row < 24; row++) {
                        if (glyph[col] & (1u << row))
                            GDS_DrawPixel(screen, x, y + row, GDS_COLOR_WHITE);
                    }
                }
            }
            x += 2;
        } else {
            char ch = code >= 32 && code <= 255 ? (char)code : '?';
            int width = GDS_FontGetCharWidth(screen, ch);
            if (draw && x + width > 0 && x < 128)
                GDS_FontDrawChar(screen, ch, x, y, GDS_COLOR_WHITE);
            x += width;
        }
    }
    return x - start;
}

void stereo_oled_cassette(struct GDS_Device *screen, const char *title,
                          unsigned seconds, bool playing, unsigned reel_frame,
                          unsigned title_frame)
{
    char time[16];
    snprintf(time, sizeof(time), "%u:%02u", seconds / 60, seconds % 60);
    GDS_Clear(screen, GDS_COLOR_BLACK);
    GDS_SetFont(screen, &Font_line_2);
    int width = cassette_text(screen, 0, 0, title, false);
    int x = width > 124 ? 2 - (int)((title_frame * 2) % (width + 20)) : 2;
    cassette_text(screen, x, 0, title, true);
    if (x + width < 128 && width > 124)
        cassette_text(screen, x + width + 20, 0, title, true);

    GDS_DrawBox(screen, 3, 26, 70, 61, GDS_COLOR_WHITE, false);
    GDS_DrawBox(screen, 9, 29, 64, 50, GDS_COLOR_WHITE, false);
    reel(screen, 21, reel_frame);
    reel(screen, 52, reel_frame);
    GDS_DrawLine(screen, 20, 59, 27, 52, GDS_COLOR_WHITE);
    GDS_DrawLine(screen, 27, 52, 48, 52, GDS_COLOR_WHITE);
    GDS_DrawLine(screen, 48, 52, 54, 59, GDS_COLOR_WHITE);
    const int center = (71 + GDS_GetWidth(screen)) / 2;
    if (playing) {
        for (int i = 0; i < 7; i++)
            GDS_DrawVLine(screen, center - 3 + i, 27 + i, 14 - 2 * i, GDS_COLOR_WHITE);
    } else {
        GDS_DrawBox(screen, center - 5, 27, center - 2, 40, GDS_COLOR_WHITE, true);
        GDS_DrawBox(screen, center + 2, 27, center + 5, 40, GDS_COLOR_WHITE, true);
    }
    GDS_SetFont(screen, &Font_liberation_mono_9x15);
    int time_x = center - GDS_FontMeasureString(screen, time) / 2;
    GDS_FontDrawString(screen, time_x < 72 ? 72 : time_x, 46, time, GDS_COLOR_WHITE);
    GDS_Update(screen);
}
