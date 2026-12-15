#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <stdlib.h>

#include "nvs.h"
#include "esp_netif.h"
#include "esp_log.h"
#include "esp_console.h"
#include "esp_pthread.h"
#include "esp_system.h"
#include "freertos/timers.h"
#include "platform_config.h"
#include "raop.h"
#include "audio_controls.h"
#include "display.h"
#include "accessors.h"
#include "log_util.h"
#include "network_services.h"

#ifndef CONFIG_AIRPLAY_NAME
#define CONFIG_AIRPLAY_NAME		"ESP32-AirPlay"
#endif

static EXT_RAM_ATTR struct raop_cb_s {
	raop_cmd_vcb_t cmd;
	raop_data_cb_t data;
} raop_cbs;

log_level	raop_loglevel = lINFO;
log_level	util_loglevel;

static log_level *loglevel = &raop_loglevel;
static struct raop_ctx_s *raop;
static const char *airplay_status = "waiting";
static bool sink_enabled;


const char *airplay_state_name(void) {
	return __atomic_load_n(&airplay_status, __ATOMIC_ACQUIRE);
}
static void set_state(const char *state) {
	__atomic_store_n(&airplay_status, state, __ATOMIC_RELEASE);
}
extern const char *airplay_end_reason(void);
extern uint32_t airplay_gain(void) __attribute__((weak));
static const char *recent[12];
static unsigned head,connections;
static void record_event(const char *event){
    unsigned index=__atomic_fetch_add(&head,1,__ATOMIC_RELAXED);
    __atomic_store_n(&recent[index%12],event,__ATOMIC_RELEASE);
}
unsigned airplay_reconnects(void){
    unsigned n=__atomic_load_n(&connections,__ATOMIC_RELAXED);
    return n?n-1:0;
}
void airplay_events(char *buf,size_t len){
    *buf=0;
    unsigned end=__atomic_load_n(&head,__ATOMIC_ACQUIRE);
    for(unsigned i=end>12?end-12:0;i<end;i++){
        const char *entry=__atomic_load_n(&recent[i%12],__ATOMIC_ACQUIRE);
        if(!entry) continue;
        if(*buf) strlcat(buf,", ",len);
        strlcat(buf,entry,len);
    }
}
static raop_cmd_vcb_t cmd_handler_chain;

static void raop_volume_up(bool pressed) {
	if (!pressed) return;
	raop_cmd(raop, RAOP_VOLUME_UP, NULL);
	LOG_INFO("AirPlay volume up");
}

static void raop_volume_down(bool pressed) {
	if (!pressed) return;
	raop_cmd(raop, RAOP_VOLUME_DOWN, NULL);
	LOG_INFO("AirPlay volume down");
}

static void raop_toggle(bool pressed) {
	if (!pressed) return;
	raop_cmd(raop, RAOP_TOGGLE, NULL);
	LOG_INFO("AirPlay play/pause");
}

static void raop_pause(bool pressed) {
	if (!pressed) return;
	raop_cmd(raop, RAOP_PAUSE, NULL);
	LOG_INFO("AirPlay pause");
}

static void raop_play(bool pressed) {
	if (!pressed) return;
	raop_cmd(raop, RAOP_PLAY, NULL);
	LOG_INFO("AirPlay play");
}

static void raop_stop(bool pressed) {
	if (!pressed) return;
	raop_cmd(raop, RAOP_STOP, NULL);
	LOG_INFO("AirPlay stop");
}

static void raop_prev(bool pressed) {
	if (!pressed) return;
	raop_cmd(raop, RAOP_PREV, NULL);
	LOG_INFO("AirPlay previous");
}

static void raop_next(bool pressed) {
	if (!pressed) return;
	raop_cmd(raop, RAOP_NEXT, NULL);
	LOG_INFO("AirPlay next");
}

const static actrls_t controls = {
	NULL,								// power
	raop_volume_up, raop_volume_down,	// volume up, volume down
	raop_toggle, raop_play,				// toggle, play
	raop_pause, raop_stop,				// pause, stop
	NULL, NULL,							// rew, fwd
	raop_prev, raop_next,				// prev, next
	NULL, NULL, NULL, NULL, // left, right, up, down
	NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, // pre1-10
	raop_volume_down, raop_volume_up, raop_toggle// knob left, knob_right, knob push
};

/****************************************************************************************
 * Command handler
 */
static bool cmd_handler(raop_event_t event, ...) {
	va_list args;

	va_start(args, event);

	// handle audio event and stop if forbidden
	va_list audio_args;
	va_copy(audio_args, args);
	bool accepted = cmd_handler_chain(event, audio_args);
	va_end(audio_args);
	if (!accepted) {
		va_end(args);
		return false;
	}

	// now handle events for display
	switch(event) {
	case RAOP_VOLUME:
        record_event(airplay_gain && !airplay_gain()?"mute":"volume");
        break;
    case RAOP_SETUP:
        record_event(__atomic_fetch_add(&connections,1,__ATOMIC_RELAXED)?"reconnect":"connect");
		set_state("connected");
		actrls_set(controls, false, NULL, actrls_ir_action);
		displayer_control(DISPLAYER_ACTIVATE, "AIRPLAY", true);
        displayer_artwork(NULL);
		break;
	case RAOP_PLAY:
        record_event(!strcmp(airplay_state_name(),"paused")?"resume":"play");
		set_state("playing");
		displayer_control(DISPLAYER_TIMER_RUN);
		break;
	case RAOP_FLUSH:
        record_event("pause");
		set_state("paused");
		displayer_control(DISPLAYER_TIMER_PAUSE);
		break;
	case RAOP_STALLED:
	case RAOP_STOP:
        record_event(strstr(airplay_end_reason(),"timeout")?"timeout":"disconnect");
		if (strcmp(airplay_state_name(), "offline")) set_state("ready");
		actrls_unset();
		displayer_control(DISPLAYER_SHUTDOWN);
		break;
	case RAOP_METADATA: {
		char *artist = va_arg(args, char*), *album = va_arg(args, char*), *title = va_arg(args, char*);
		displayer_metadata(artist, album, title);
		break;
	}
	case RAOP_ARTWORK: {
		uint8_t *data = va_arg(args, uint8_t*);
		displayer_artwork(data);
		break;
	}
	case RAOP_PROGRESS: {
		int elapsed = va_arg(args, int), duration = va_arg(args, int);
		displayer_timer(DISPLAYER_ELAPSED, elapsed, duration);
		break;
	}
	default:
		break;
	}

	va_end(args);

	return true;
}

/****************************************************************************************
 * Airplay sink de-initialization
 */
void raop_sink_deinit(void) {
	__atomic_store_n(&sink_enabled, false, __ATOMIC_RELEASE);
	struct raop_ctx_s *old = raop;
	raop = NULL;
	raop_delete(old);
	set_state("off");
}

/****************************************************************************************
 * Airplay sink startup
 */
static void raop_sink_start(nm_state_t state_id, int sub_state) {
	esp_netif_t* netif;
	esp_netif_ip_info_t ipInfo = { };
	uint8_t mac[6];
	if (!__atomic_load_n(&sink_enabled, __ATOMIC_ACQUIRE)) return;
	netif = network_get_active_interface();
	if (!netif || esp_netif_get_ip_info(netif, &ipInfo) != ESP_OK || !ipInfo.ip.addr ||
	    esp_netif_get_mac(netif, mac) != ESP_OK || !raop_cbs.cmd) return;
	if (raop) {
		// The listening socket and mDNS service live for the receiver lifetime.
		raop_set_ip(raop, ipInfo.ip.addr);
		if (!strcmp(airplay_state_name(), "offline")) set_state("ready");
		return;
	}
	char *sink_name = config_alloc_get_default(NVS_TYPE_STR, "airplay_name", CONFIG_AIRPLAY_NAME, 0);
	if (!sink_name) { set_state("error"); return; }
	cmd_handler_chain = raop_cbs.cmd;
	struct raop_ctx_s *next = raop_create(ipInfo.ip.addr, sink_name, mac, 0, cmd_handler, raop_cbs.data);
	free(sink_name);
	if (!next) {
		set_state("error");
		LOG_ERROR("AirPlay start failed, will retry while online");
		return;
	}
	raop = next;
	set_state("ready");
}

/****************************************************************************************
 * Airplay sink initialization
 */
static void raop_offline(nm_state_t state, int sub_state) {
	if (!raop) return;
	set_state("offline");
	raop_set_ip(raop, 0);
	raop_abort(raop);
}

// Covers a fast DHCP lease before the sink was registered and transient
// failures during listener or service creation. Never create a second sink.
void airplay_recover_if_needed(nm_state_t state, int sub_state) {
	if (!__atomic_load_n(&sink_enabled, __ATOMIC_ACQUIRE) || raop) return;
	if ((state == NETWORK_WIFI_ACTIVE_STATE && sub_state == WIFI_CONNECTED_STATE) ||
	    (state == NETWORK_ETH_ACTIVE_STATE && sub_state == ETH_ACTIVE_CONNECTED_STATE))
		raop_sink_start(state, sub_state);
}

void raop_sink_init(raop_cmd_vcb_t cmd_cb, raop_data_cb_t data_cb) {
	raop_cbs.cmd = cmd_cb;
	raop_cbs.data = data_cb;
	__atomic_store_n(&sink_enabled, true, __ATOMIC_RELEASE);

	network_register_state_callback(NETWORK_WIFI_ACTIVE_STATE, WIFI_LOST_CONNECTION_STATE, "raop_offline", raop_offline);
	network_register_state_callback(NETWORK_WIFI_CONFIGURING_ACTIVE_STATE, WIFI_CONFIGURING_STATE, "raop_setup", raop_offline);
	network_register_state_callback(NETWORK_WIFI_ACTIVE_STATE, WIFI_CONNECTED_STATE, "raop_sink_start", raop_sink_start);
	network_register_state_callback(NETWORK_ETH_ACTIVE_STATE, ETH_ACTIVE_CONNECTED_STATE, "raop_sink_start", raop_sink_start);
}

/****************************************************************************************
 * Airplay forced disconnection
 */
void raop_disconnect(void) {
	LOG_INFO("forced disconnection");
	// in case we can't communicate with AirPlay controller, abort session
	if (!raop_cmd(raop, RAOP_STOP, NULL)) raop_abort(raop);
    else displayer_control(DISPLAYER_SHUTDOWN);
}
