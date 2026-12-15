/* 
 *  Squeezelite for esp32
 *
 *  (c) Sebastien 2019
 *      Philippe G. 2019, philippe_44@outlook.com
 *
 *  This software is released under the MIT License.
 *  https://opensource.org/licenses/MIT
 *
 */

#include "platform_esp32.h"
#include "led.h"
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "driver/gpio.h"
#include "driver/rmt.h"
#include "driver/spi_master.h"
#include "freertos/task.h"
#include "esp_system.h"
#include "esp_spi_flash.h"
#include "esp_wifi.h"
#include <esp_event.h>
#include "nvs_flash.h"
#include "esp_log.h"
#include "freertos/event_groups.h"
#include "mdns.h"
#include "lwip/api.h"
#include "lwip/err.h"
#include "lwip/netdb.h"
#include "nvs_utilities.h"
#include "trace.h"
#include "network_manager.h"
#include "squeezelite-ota.h"
#include <math.h>
#include "audio_controls.h"
#include "platform_config.h"
#include "telnet.h"
#include "messaging.h"
#include "gds.h"
#include "gds_default_if.h"
#include "gds_draw.h"
#include "gds_text.h"
#include "gds_font.h"
#include "led_vu.h"
#include "display.h"
#include "accessors.h"
#include "cmd_system.h"
#include "tools.h"
#include "globdefs.h"

#if CONFIG_IDF_TARGET_ESP32S3
enum wifi_indicator { WIFI_BLUE, WIFI_RED, WIFI_GREEN };
static enum wifi_indicator wifi_color = WIFI_BLUE;
static bool wifi_setup_attempt;

static void wifi_indicator_state(nm_state_t state, int sub_state) {
	bool setup = state == NETWORK_WIFI_CONFIGURING_ACTIVE_STATE;
	enum wifi_indicator color = WIFI_BLUE;
	if (setup) {
		if (sub_state == WIFI_CONFIGURING_STATE && wifi_setup_attempt)
			color = WIFI_RED;
		wifi_setup_attempt = sub_state == WIFI_CONFIGURING_CONNECT_STATE;
		// Stay cyan until setup has actually closed.
	} else if (state == NETWORK_WIFI_ACTIVE_STATE) {
		if (sub_state == WIFI_CONNECTED_STATE) color = WIFI_GREEN;
		if (sub_state == WIFI_LOST_CONNECTION_STATE ||
		    sub_state == WIFI_CONNECTING_NEW_FAILED_STATE ||
		    sub_state == WIFI_USER_DISCONNECTED_STATE) color = WIFI_RED;
	}
	__atomic_store_n(&wifi_color, color, __ATOMIC_RELAXED);
	displayer_wifi_setup(setup && color != WIFI_GREEN);
}

static void wifi_panel_task(void *arg) {
	const gpio_config_t button = {
		.pin_bit_mask = 1ULL << GPIO_NUM_0,
		.mode = GPIO_MODE_INPUT,
		.pull_up_en = GPIO_PULLUP_ENABLE,
	};
	const bool boot_ready = gpio_config(&button) == ESP_OK;

	const rmt_channel_t channel = RMT_NEXT_TX_CHANNEL();
	rmt_config_t rgb = RMT_DEFAULT_CONFIG_TX(GPIO_NUM_48, channel);
	rgb.clk_div = 4;
	const bool rgb_ready = rmt_config(&rgb) == ESP_OK &&
	                       rmt_driver_install(channel, 0, 0) == ESP_OK;
	if (!rgb_ready) ESP_LOGW("wifi_panel", "RGB LED setup failed");

	int shown = -1;
	bool armed = false;
	bool pending = false;
	TickType_t pressed_at = 0;
	for (;;) {
		enum wifi_indicator color = __atomic_load_n(&wifi_color, __ATOMIC_RELAXED);
		if (rgb_ready && shown != (int)color) {
			// WS2812 uses GRB order. Each RMT tick is 50 ns.
			uint32_t grb = color == WIFI_GREEN ? 0x180000 :
			               color == WIFI_RED ? 0x001800 : 0x100020;
			rmt_item32_t bits[24];
			for (int i = 0; i < 24; i++) {
				bool one = grb & (1u << (23 - i));
				bits[i] = (rmt_item32_t){
					.level0 = 1, .duration0 = one ? 14 : 7,
					.level1 = 0, .duration1 = one ? 11 : 18,
				};
			}
			if (rmt_write_items(channel, bits, 24, true) == ESP_OK) shown = color;
		}

		if (boot_ready && gpio_get_level(GPIO_NUM_0)) {
            if(pending){
                TickType_t held=xTaskGetTickCount()-pressed_at;
                if(held>=pdMS_TO_TICKS(12000)){
                    extern void admin_pair_window(void);
                    admin_pair_window();
                }else if(held>=pdMS_TO_TICKS(5000)) network_async_configure();
            }
            armed = true;
            pending = false;
		} else if (boot_ready && armed) {
			TickType_t now = xTaskGetTickCount();
			if (!pending) {
				pending = true;
				pressed_at = now;
			}
		}
		vTaskDelay(pdMS_TO_TICKS(50));
	}
}
#endif

const char unknown_string_placeholder[] = "unknown";
const char null_string_placeholder[] = "null";
EventGroupHandle_t network_event_group;

bool bypass_network_manager=false;
const int CONNECTED_BIT = BIT0;
#define JOIN_TIMEOUT_MS (10000)
#define LOCAL_MAC_SIZE 20
static const char TAG[] = "esp_app_main";
#define DEFAULT_HOST_NAME "squeezelite"
char * fwurl = NULL;
RTC_NOINIT_ATTR uint32_t RebootCounter ;
RTC_NOINIT_ATTR uint32_t RecoveryRebootCounter ;
RTC_NOINIT_ATTR uint16_t ColdBootIndicatorFlag;
bool cold_boot=true;

#ifdef CONFIG_IDF_TARGET_ESP32S3
extern const char _ctype_[];
const char* __ctype_ptr__ = _ctype_;
#endif
typedef struct {
    const char *key;
    const char *value;
} DefaultStringVal;
typedef struct {
    const char *key;
    unsigned int uint_value;
    bool is_signed;
} DefaultNumVal;

const DefaultNumVal defaultNumVals[] = {
    {"ota_erase_blk", OTA_FLASH_ERASE_BLOCK, 0},
    {"ota_stack", OTA_STACK_SIZE, 0},
    {"ota_prio", OTA_TASK_PRIOTITY, 1}
};
const DefaultStringVal defaultStringVals[] = {
    {"equalizer", ""},
    {"loudness", "0"},
    {"actrls_config", ""},
    {"lms_ctrls_raw", "n"},
    {"rotary_config", CONFIG_ROTARY_ENCODER},
	{"volume_rotary", CONFIG_VOLUME_ROTARY_ENCODER},
    {"display_config", "I2C,driver=SSD1306,width=128,height=64,address=60,stereo_oled"},
    {"eth_config", CONFIG_ETH_CONFIG},
    {"i2c_config", "sda=8,scl=9,port=1,speed=100000"},
    {"spi_config", CONFIG_SPI_CONFIG},
    {"set_GPIO", CONFIG_SET_GPIO},
    {"sleep_config", ""},
    {"led_brightness", ""},
    {"spdif_config", ""},
    {"dac_config", "model=I2S,bck=5,ws=6,do=7"},
    {"dac_controlset", ""},
    {"jack_mutes_amp", "n"},
    {"gpio_exp_config", CONFIG_GPIO_EXP_CONFIG},
    {"bat_config", ""},
    {"metadata_config", ""},
    {"telnet_enable", ""},
    {"telnet_buffer", "40000"},
    {"telnet_block", "500"},
    {"stats", "n"},
    {"rel_api", CONFIG_RELEASE_API},
    {"pollmx", "600"},
    {"pollmin", "15"},
    {"ethtmout", "8"},
    {"dhcp_tmout", "8"},
    {"target", CONFIG_TARGET},
    {"led_vu_config", ""},
	{"autoexec", "1"},	
#ifdef CONFIG_BT_SINK
    {"bt_sink_pin", STR(CONFIG_BT_SINK_PIN)},
    {"bt_sink_volume", "127"},
    // Note: register_default_with_mac("bt_name", CONFIG_BT_NAME); is a special case
    {"enable_bt_sink", STR(CONFIG_BT_SINK)},
    {"a2dp_dev_name", CONFIG_A2DP_DEV_NAME},
    {"a2dp_ctmt", STR(CONFIG_A2DP_CONNECT_TIMEOUT_MS)},
    {"a2dp_ctrld", STR(CONFIG_A2DP_CONTROL_DELAY_MS)},
    {"a2dp_sink_name", CONFIG_A2DP_SINK_NAME},
#endif	
#ifdef CONFIG_AIRPLAY_SINK
	{"airplay_port", CONFIG_AIRPLAY_PORT},
	{"enable_airplay", STR(CONFIG_AIRPLAY_SINK)}
#endif	
};
static bool bNetworkConnected=false;

// as an exception _init function don't need include
extern void services_init(void);
extern void services_sleep_init(void);
extern void	display_init(char *welcome);
extern void led_vu_init(void);
extern void target_init(char *target);
const char * str_or_unknown(const char * str) { return (str?str:unknown_string_placeholder); }
const char * str_or_null(const char * str) { return (str?str:null_string_placeholder); }
bool is_recovery_running;
bool is_network_connected(){
	return bNetworkConnected;
}
#include "esp_sntp.h"
#include <time.h>
static int synced;
static void on_clock_sync(struct timeval *tv){__atomic_store_n(&synced,1,__ATOMIC_RELAXED);}
int clock_synced(void){return __atomic_load_n(&synced,__ATOMIC_RELAXED);}
void cb_connection_got_ip(nm_state_t new_state, int sub_state){
    if(!sntp_enabled()){
        char *zone=config_alloc_get(NVS_TYPE_STR,"oled_tz");
        setenv("TZ",zone&&*zone?zone:"CET-1CEST,M3.5.0,M10.5.0/3",1);
        free(zone);
        tzset();
        sntp_setoperatingmode(SNTP_OPMODE_POLL);
        sntp_setservername(0,"pool.ntp.org");
        sntp_set_time_sync_notification_cb(on_clock_sync);
        sntp_init();
    }
	const char *hostname = NULL;
	// The receiver accepts only connections to the current station address.
	// Keep mDNS running across DHCP renewals instead of restarting the board.
	static bool mdns_ready;
	network_get_hostname(&hostname);
	if (!mdns_ready) mdns_ready = mdns_init() == ESP_OK;
	if (mdns_ready && hostname) mdns_hostname_set(hostname);
	
	if (mdns_ready) ESP_LOGI(TAG, "Network connected, mDNS host %s", hostname ? hostname : "(default)");
	else ESP_LOGW(TAG, "Network connected, mDNS initialization failed");

	messaging_post_message(MESSAGING_INFO,MESSAGING_CLASS_SYSTEM,"Network connected");
	xEventGroupSetBits(network_event_group, CONNECTED_BIT);
	bNetworkConnected=true;

	led_unpush(LED_GREEN);
	if(is_recovery_running){
		// when running in recovery, send a LMS discovery message 
		// to find a running instance. This is to enable using 
		// the plugin's proxy mode for FW download and avoid
		// expired certificate issues.
		discover_ota_server(5);
	}
}
void cb_connection_sta_disconnected(nm_state_t new_state, int sub_state){
	led_blink_pushed(LED_GREEN, 250, 250);
	messaging_post_message(MESSAGING_WARNING,MESSAGING_CLASS_SYSTEM,"Wifi disconnected");
	bNetworkConnected=false;
	xEventGroupClearBits(network_event_group, CONNECTED_BIT);
}
bool wait_for_wifi(){
	bool connected=(xEventGroupGetBits(network_event_group) & CONNECTED_BIT)!=0;
	if(!connected){
		ESP_LOGD(TAG,"Waiting for Network...");
	    connected = (xEventGroupWaitBits(network_event_group, CONNECTED_BIT,
	                                   pdFALSE, pdTRUE, JOIN_TIMEOUT_MS / portTICK_PERIOD_MS)& CONNECTED_BIT)!=0;
	    if(!connected){
	    	ESP_LOGW(TAG,"Network timeout.");
	    }
	    else
	    {
	    	ESP_LOGI(TAG,"Network Connected!");
	    }
	}
    return connected;
}

char * process_ota_url(){
    ESP_LOGI(TAG,"Checking for update url");
    char * fwurl=config_alloc_get(NVS_TYPE_STR, "fwurl");
	if(fwurl!=NULL)
	{
		ESP_LOGD(TAG,"Deleting nvs entry for Firmware URL %s", fwurl);
		config_delete_key("fwurl");
	}
	return fwurl;
}

esp_log_level_t  get_log_level_from_char(char * level){
	if(!strcasecmp(level, "NONE"    )) { return ESP_LOG_NONE  ;}
	if(!strcasecmp(level, "ERROR"   )) { return ESP_LOG_ERROR ;}
	if(!strcasecmp(level, "WARN"    )) { return ESP_LOG_WARN  ;}
	if(!strcasecmp(level, "INFO"    )) { return ESP_LOG_INFO  ;}
	if(!strcasecmp(level, "DEBUG"   )) { return ESP_LOG_DEBUG ;}
	if(!strcasecmp(level, "VERBOSE" )) { return ESP_LOG_VERBOSE;}
	return ESP_LOG_WARN;
}

void set_log_level(char * tag, char * level){
	esp_log_level_set(tag, get_log_level_from_char(level));
}

#define DEFAULT_NAME_WITH_MAC(var,defval) char var[strlen(defval)+sizeof(macStr)]; strcpy(var,defval); strcat(var,macStr)
void register_default_string_val(const char * key, const char * value){
	char * existing =(char *)config_alloc_get(NVS_TYPE_STR,key );
	ESP_LOGD(TAG,"Register default called with:  %s= %s",key,value );
	if(!existing) {
		ESP_LOGI(TAG,"Registering default value for key %s, value %s",key,value );
		config_set_default(NVS_TYPE_STR, key,value, 0);
	}
	else {
		ESP_LOGD(TAG,"Value found for %s: %s",key,existing );
	}
	FREE_AND_NULL(existing);
}
void register_single_default_num_val(const DefaultNumVal *entry) {
    char number_buffer[101] = {};
    if (entry->is_signed) {
        snprintf(number_buffer, sizeof(number_buffer) - 1, "%d", entry->uint_value);
    } else {
        snprintf(number_buffer, sizeof(number_buffer) - 1, "%u", entry->uint_value);
    }
    register_default_string_val(entry->key, number_buffer);
}
char * alloc_get_string_with_mac(const char * val) {
    uint8_t mac[6];
    char macStr[LOCAL_MAC_SIZE + 1];
    char* fullvalue = NULL;
    esp_read_mac((uint8_t*)&mac, ESP_MAC_WIFI_STA);
    snprintf(macStr, LOCAL_MAC_SIZE - 1, "-%x%x%x", mac[3], mac[4], mac[5]);
	fullvalue = malloc_init_external(strlen(val)+sizeof(macStr)+1);
	if(fullvalue){
		strcpy(fullvalue, val);
		strcat(fullvalue, macStr);
	}
	else {
		ESP_LOGE(TAG,"Memory allocation failed when getting mac value for %s", val);
	}
	return fullvalue;	
	
}
void register_default_with_mac(const char* key,  char* defval) {
    char * fullvalue=alloc_get_string_with_mac(defval);
	if(fullvalue){
		register_default_string_val(key,fullvalue);
		FREE_AND_NULL(fullvalue);
	}
	else {
		ESP_LOGE(TAG,"Memory allocation failed when registering default value for %s", key);
	}
}

void register_default_nvs(){
#ifdef CONFIG_CSPOT_SINK
	register_default_string_val("enable_cspot", STR(CONFIG_CSPOT_SINK));
	cJSON * cspot_config=config_alloc_get_cjson("cspot_config");
	if(!cspot_config){
		char * name = alloc_get_string_with_mac(DEFAULT_HOST_NAME);
		if(name){
			cjson_update_string(&cspot_config,"deviceName",name);
			cjson_update_number(&cspot_config,"bitrate",160);
			// the call below saves the config and frees the json pointer
			config_set_cjson_str_and_free("cspot_config",cspot_config);
			FREE_AND_NULL(name);
		}
		else {
			register_default_string_val("cspot_config", "");
		}
	}	
#endif
	
#ifdef CONFIG_AIRPLAY_SINK
	register_default_with_mac("airplay_name", CONFIG_AIRPLAY_NAME);
#endif
#ifdef CONFIG_BT_SINK
	register_default_with_mac("bt_name", CONFIG_BT_NAME);
#endif
	register_default_with_mac("host_name", DEFAULT_HOST_NAME);
	register_default_with_mac("ap_ssid", CONFIG_DEFAULT_AP_SSID);
	register_default_with_mac("autoexec1",CONFIG_DEFAULT_COMMAND_LINE " -s -disable -n " DEFAULT_HOST_NAME);
    for (int i = 0; i < sizeof(defaultStringVals) / sizeof(DefaultStringVal); ++i) {
        register_default_string_val(defaultStringVals[i].key, defaultStringVals[i].value);
    }
	for (int i = 0; i < sizeof(defaultNumVals) / sizeof(DefaultNumVal); ++i) {
        register_single_default_num_val(&defaultNumVals[i]);
    }

	wait_for_commit();
	ESP_LOGD(TAG,"Done setting default values in nvs.");
}

uint32_t halSTORAGE_RebootCounterRead(void) { return RebootCounter ; }
uint32_t halSTORAGE_RebootCounterUpdate(int32_t xValue) { 
	if(RebootCounter >100) {
		RebootCounter = 0;
		RecoveryRebootCounter = 0;
	}
	RebootCounter = (xValue != 0) ? (RebootCounter + xValue) : 0;
	RecoveryRebootCounter  = (xValue != 0) && is_recovery_running ? (RecoveryRebootCounter + xValue) : 0;
	return (RebootCounter) ; 
	}

void handle_ap_connect(nm_state_t new_state, int sub_state){
	/* Administration uses the guarded HTTP server or physical serial only. */
}
void handle_network_up(nm_state_t new_state, int sub_state){
	halSTORAGE_RebootCounterUpdate(0);
}
esp_reset_reason_t xReason=ESP_RST_UNKNOWN;

void app_main()
{
	if(ColdBootIndicatorFlag != 0xFACE ){
		ESP_LOGI(TAG, "System is booting from power on.");
		cold_boot = true;
        ColdBootIndicatorFlag = 0xFACE;
    }
	else {
		cold_boot = false;
	}
	const esp_partition_t *running = esp_ota_get_running_partition();
	is_recovery_running = (running->subtype == ESP_PARTITION_SUBTYPE_APP_FACTORY);
	xReason = esp_reset_reason();
	ESP_LOGI(TAG,"Reset reason is: %u", xReason);
	if(!is_recovery_running )  {
		/* unscheduled restart (HW, Watchdog or similar) thus increment dynamic
	 	* counter then log current boot statistics as a warning */
		uint32_t Counter = halSTORAGE_RebootCounterUpdate(1) ;		// increment counter
		ESP_LOGI(TAG,"Reboot counter=%u\n", Counter) ;
		if (Counter == 5) {
			guided_factory();
		}
	}
	else {
		uint32_t Counter = halSTORAGE_RebootCounterUpdate(1) ;		// increment counter
		if(RecoveryRebootCounter==1 && Counter>=5){
			// First time we are rebooting in recovery after crashing
			messaging_post_message(MESSAGING_ERROR,MESSAGING_CLASS_SYSTEM,"System was forced into recovery mode after crash likely caused by some bad configuration\n");
		}
		ESP_LOGI(TAG,"Recovery Reboot counter=%u\n", Counter) ;
			if (RecoveryRebootCounter == 5) {
			ESP_LOGW(TAG,"System rebooted too many times. This could be an indication that configuration is corrupted. Erasing config.");
			erase_settings_partition();
			// reboot one more time
			guided_factory();
			
		}		
		if (RecoveryRebootCounter >5){
			messaging_post_message(MESSAGING_ERROR,MESSAGING_CLASS_SYSTEM,"System was forced into recovery mode after crash likely caused by some bad configuration. Configuration was reset to factory.\n");
		}	
	}

	char * fwurl = NULL;
	MEMTRACE_PRINT_DELTA();
	ESP_LOGI(TAG,"Starting app_main");
	initialize_nvs();
	MEMTRACE_PRINT_DELTA();
	ESP_LOGI(TAG,"Setting up telnet.");
	init_telnet(); // align on 32 bits boundaries
	MEMTRACE_PRINT_DELTA();
	ESP_LOGI(TAG,"Setting up config subsystem.");
	config_init();
	MEMTRACE_PRINT_DELTA();
	ESP_LOGD(TAG,"Creating event group for wifi");
	network_event_group = xEventGroupCreate();
	ESP_LOGD(TAG,"Clearing CONNECTED_BIT from wifi group");
	xEventGroupClearBits(network_event_group, CONNECTED_BIT);

	ESP_LOGI(TAG,"Registering default values");
	register_default_nvs();
	MEMTRACE_PRINT_DELTA();
	ESP_LOGI(TAG,"Configuring services");
	services_init();
	MEMTRACE_PRINT_DELTA();
	ESP_LOGI(TAG,"Initializing display");
	display_init("SqueezeESP32");
	MEMTRACE_PRINT_DELTA();
	char *target = config_alloc_get_str("target", CONFIG_TARGET, NULL);
	if (target) {
		target_init(target);
		free(target);
	}
	ESP_LOGI(TAG,"Initializing led_vu");
	led_vu_init();

	if(is_recovery_running) {
		if (display) {
			GDS_ClearExt(display, true);
			GDS_SetFont(display, &Font_line_2 );
			GDS_TextPos(display, GDS_FONT_DEFAULT, GDS_TEXT_CENTERED, GDS_TEXT_CLEAR | GDS_TEXT_UPDATE, "RECOVERY");
		}
		if(led_display) {
			led_vu_color_yellow(LED_VU_BRIGHT);
		}
	}

	ESP_LOGD(TAG,"Getting firmware OTA URL (if any)");
	fwurl = process_ota_url();

	ESP_LOGD(TAG,"Getting value for WM bypass, nvs 'bypass_wm'");
	char * bypass_wm = config_alloc_get_default(NVS_TYPE_STR, "bypass_wm", "0", 0);
	if(bypass_wm==NULL)
	{
		ESP_LOGE(TAG, "Unable to retrieve the Wifi Manager bypass flag");
		bypass_network_manager = false;
	}
	else {
		bypass_network_manager=(strcmp(bypass_wm,"1")==0 ||strcasecmp(bypass_wm,"y")==0);
	}

	if(!is_recovery_running){
		ESP_LOGD(TAG,"Getting audio control mapping ");
		char *actrls_config = config_alloc_get_default(NVS_TYPE_STR, "actrls_config", "", 0);
		if (actrls_init(actrls_config) == ESP_OK) {
			ESP_LOGD(TAG,"Initializing audio control buttons type %s", actrls_config);	
		} else {
			ESP_LOGD(TAG,"No audio control buttons");
		}
		if (actrls_config) free(actrls_config);
	}

	/* start the wifi manager */
	ESP_LOGD(TAG,"Blinking led");
	led_blink_pushed(LED_GREEN, 250, 250);
	MEMTRACE_PRINT_DELTA();
	if(bypass_network_manager){
		ESP_LOGW(TAG,"Network manager is disabled. Use command line for wifi control.");
	}
	else {
		ESP_LOGI(TAG,"Starting Network Manager");
#if CONFIG_IDF_TARGET_ESP32S3
		network_register_state_callback(NETWORK_WIFI_ACTIVE_STATE, -1, "wifi_panel", wifi_indicator_state);
		network_register_state_callback(NETWORK_WIFI_CONFIGURING_ACTIVE_STATE, -1, "wifi_panel", wifi_indicator_state);
#endif

		MEMTRACE_PRINT_DELTA();
		network_register_state_callback(NETWORK_WIFI_ACTIVE_STATE,WIFI_CONNECTED_STATE, "cb_connection_got_ip", &cb_connection_got_ip);
		network_register_state_callback(NETWORK_ETH_ACTIVE_STATE,ETH_ACTIVE_CONNECTED_STATE, "cb_connection_got_ip",&cb_connection_got_ip);
		network_register_state_callback(NETWORK_WIFI_ACTIVE_STATE,WIFI_LOST_CONNECTION_STATE, "cb_connection_sta_disconnected",&cb_connection_sta_disconnected);

		/* Start the telnet service after we are certain that the network stack has been properly initialized.
		 * This can be either after we're started the AP mode, or after we've started the STA mode  */
		network_register_state_callback(NETWORK_INITIALIZING_STATE,-1, "handle_ap_connect", &handle_ap_connect);
		network_register_state_callback(NETWORK_ETH_ACTIVE_STATE,ETH_ACTIVE_LINKDOWN_STATE, "handle_network_up", &handle_network_up);
		network_register_state_callback(NETWORK_WIFI_ACTIVE_STATE,WIFI_INITIALIZING_STATE, "handle_network_up", &handle_network_up);
		network_start();
#if CONFIG_IDF_TARGET_ESP32S3
		if (xTaskCreate(wifi_panel_task, "wifi_panel", 3072, NULL, 2, NULL) != pdPASS)
			ESP_LOGW("wifi_panel", "Could not start BOOT/RGB task");
#endif
		MEMTRACE_PRINT_DELTA();	
	}
	MEMTRACE_PRINT_DELTA_MESSAGE("Starting Console");
	console_start();
	MEMTRACE_PRINT_DELTA_MESSAGE("Console started");
	if(fwurl && strlen(fwurl)>0){
		if(is_recovery_running){
			while(!bNetworkConnected){
				wait_for_wifi();
				taskYIELD();
			}
			ESP_LOGI(TAG,"Updating firmware from link: %s",fwurl);
			start_ota(fwurl, NULL, 0);
		}
		else {
			ESP_LOGE(TAG,"Restarted to application partition. We're not going to perform OTA!");
		}
		free(fwurl);
	}
    services_sleep_init();
	messaging_post_message(MESSAGING_INFO,MESSAGING_CLASS_SYSTEM,"System started");
}
