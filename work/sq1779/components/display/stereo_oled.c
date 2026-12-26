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
#include <string.h>
#include <time.h>
#include "panel.h"
static int current_mode;
static unsigned blank_start;
void oled_test_blank(int off){
    __atomic_store_n(&blank_start,off?(unsigned)xTaskGetTickCount()|1U:0,__ATOMIC_RELAXED);
}
int oled_test_seconds(void){
    unsigned start=__atomic_load_n(&blank_start,__ATOMIC_RELAXED);
    if(!start) return 0;
    unsigned elapsed=((unsigned)xTaskGetTickCount()|1U)-start;
    if(elapsed>=pdMS_TO_TICKS(120000)){
        __atomic_compare_exchange_n(&blank_start,&start,0,false,__ATOMIC_RELAXED,__ATOMIC_RELAXED);
        return 0;
    }
    return 120-elapsed/configTICK_RATE_HZ;
}
static unsigned touched;
void oled_touch(void){ __atomic_add_fetch(&touched,1,__ATOMIC_RELAXED); }
int oled_mode(void){return __atomic_load_n(&current_mode,__ATOMIC_RELAXED);}
static void show_panel(struct GDS_Device *screen,int mode,int *previous){
    if(mode==P_SLEEP){
        if(*previous!=P_SLEEP) GDS_DisplayOff(screen);
    }else{
        GDS_SetDirty(screen);
        GDS_Update(screen);
        if(*previous==P_SLEEP) GDS_DisplayOn(screen);
    }
    *previous=mode;
}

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

        static int previous=-1;
        int mode=oled_mode(),peak[2];
        unsigned bars[2];
        if(mode!=P_PLAY) frames=0;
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

            if(mode!=P_PLAY) bar[c]=hold[c]=delay[c]=0;
            bars[c]=(bar[c]*16+19)/20;
            peak[c]=(int)((hold[c]*16+19)/20)-1;
        }
        if(mode==P_PLAY || previous!=mode){
            panel_right(screen->Framebuffer,mode,bars,peak);
            show_panel(screen,mode,&previous);
        }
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

extern const char *airplay_state_name(void) __attribute__((weak));
extern const char *airplay_end_reason(void) __attribute__((weak));
static int prior=-1;
void oled_setup_wake(struct GDS_Device *screen){
    oled_test_blank(0);
    oled_touch();
    if(prior==P_SLEEP) GDS_DisplayOn(screen);
    prior=-1;
    __atomic_store_n(&current_mode,P_IDLE,__ATOMIC_RELAXED);
}
void stereo_oled_cassette(struct GDS_Device *screen,const char *title,unsigned elapsed,unsigned duration,unsigned timeout){
    static unsigned seen,position,limit,animation;
    static char track[385];
    static TickType_t last,ended,prev_tick,hold_start;
    static bool hold_pause;
    static int old=P_IDLE;
    TickType_t now=xTaskGetTickCount();
    const char *s=airplay_state_name?airplay_state_name():"off";
    int mode=!strcmp(s,"playing")?P_PLAY:!strcmp(s,"paused")?P_PAUSE:
        !strcmp(s,"connected")?P_CONNECT:!strcmp(s,"error")?P_ERROR:P_IDLE;
    // Some senders close RTSP on pause. Keep only the screen snapshot,
    // never claim ownership of the session or keep the audio path open.
    if(!strcmp(s,"ready") && (old==P_PLAY || old==P_PAUSE) &&
       !hold_pause && airplay_end_reason && !strcmp(airplay_end_reason(),"teardown") &&
       (!limit || position<limit || old==P_PAUSE) && prior!=P_SLEEP){
        hold_pause=true;
        hold_start=now;
    }
    if(strcmp(s,"ready") || prior==P_SLEEP) hold_pause=false;
    if(hold_pause){
        if(timeout || (now-hold_start)/configTICK_RATE_HZ<180) mode=P_PAUSE;
        else hold_pause=false;
    }
    if(mode==P_IDLE && prior==P_SLEEP && old==P_PAUSE) old=P_IDLE;
    if(mode==P_IDLE && old>=P_CONNECT && old<=P_PAUSE) ended=now;
    if(mode==P_IDLE && ended && now-ended<pdMS_TO_TICKS(1000)) mode=P_END;
    else if(mode!=P_END) ended=0;
    unsigned stamp=__atomic_load_n(&touched,__ATOMIC_RELAXED);
    if(prior<0 || mode==P_PLAY || stamp!=seen || mode!=old) last=now;
    seen=stamp;
    if(mode==P_PLAY || (mode==P_PAUSE && old!=P_PAUSE && !hold_pause)){
        position=elapsed;limit=duration;
        if(strcmp(track,title)){strlcpy(track,title,sizeof track);animation=0;}
        if(mode==P_PLAY && old==P_PLAY) animation+=pdTICKS_TO_MS(now-prev_tick);
    }else if(mode!=P_PAUSE) animation=0;
    prev_tick=now;
    old=mode;
    if(oled_test_seconds()){
        __atomic_store_n(&current_mode,P_SLEEP,__ATOMIC_RELAXED);
        show_panel(screen,P_SLEEP,&prior);
        return;
    }
    if(timeout && (now-last)/configTICK_RATE_HZ>=timeout) mode=P_SLEEP;
    if(mode==P_SLEEP && hold_pause){
        hold_pause=false;
        old=P_IDLE;
    }
    __atomic_store_n(&current_mode,mode,__ATOMIC_RELAXED);
    if(mode==P_SLEEP && prior==mode)return;
    time_t t=time(NULL);
    char clockstr[6]="--:--";
    struct tm tm;
    if(t>1700000000 && localtime_r(&t,&tm))strftime(clockstr,sizeof clockstr,"%H:%M",&tm);
    panel_left(screen->Framebuffer,mode,(mode==P_CONNECT?now/pdMS_TO_TICKS(500):animation/250)%2,
               clockstr,track,position,limit,animation/75);
    show_panel(screen,mode,&prior);
}
