#ifdef NETWORK_HTTP_SERVER_LOG_LEVEL
#define LOG_LOCAL_LEVEL NETWORK_HTTP_SERVER_LOG_LEVEL
#endif
/*
 *  Squeezelite for esp32
 *
 *  (c) Sebastien 2019
 *      Philippe G. 2019, philippe_44@outlook.com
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
 */

#include "http_server_handlers.h"
#include "esp_log.h"
#include "esp_http_server.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "messaging.h"
#include "platform_esp32.h"
#include "trace.h"
#include "tools.h"
#include "admin.h"
static const char TAG[] = "http_server";

EXT_RAM_ATTR static httpd_handle_t _server;
EXT_RAM_ATTR static int _port;
EXT_RAM_ATTR rest_server_context_t *rest_context;
EXT_RAM_ATTR RingbufHandle_t messaging;

httpd_handle_t http_get_server(int *port) {
	if (port) *port = _port;
	return _server;
}

void register_common_handlers(httpd_handle_t server){
	httpd_uri_t css_get = { .uri = "/css/*", .method = HTTP_GET, .handler = resource_filehandler, .user_ctx = rest_context };
	protect(server, &css_get);
	httpd_uri_t js_get = { .uri = "/js/*", .method = HTTP_GET, .handler = resource_filehandler, .user_ctx = rest_context };
	protect(server, &js_get);
	httpd_uri_t icon_get = { .uri = "/icons*", .method = HTTP_GET, .handler = resource_filehandler, .user_ctx = rest_context };
	protect(server, &icon_get);
	httpd_uri_t png_get = { .uri = "/favicon*", .method = HTTP_GET, .handler = resource_filehandler, .user_ctx = rest_context };
	protect(server, &png_get);
}
void register_regular_handlers(httpd_handle_t server){
	httpd_uri_t root_get = { .uri = "/", .method = HTTP_GET, .handler = root_get_handler, .user_ctx = rest_context };
	protect(server, &root_get);

	httpd_uri_t ap_get = { .uri = "/ap.json", .method = HTTP_GET, .handler = ap_get_handler, .user_ctx = rest_context };
	protect(server, &ap_get);
	httpd_uri_t scan_get = { .uri = "/scan.json", .method = HTTP_GET, .handler = ap_scan_handler, .user_ctx = rest_context };
	protect(server, &scan_get);
	httpd_uri_t config_get = { .uri = "/config.json", .method = HTTP_GET, .handler = config_get_handler, .user_ctx = rest_context };
	protect(server, &config_get);
	httpd_uri_t status_get = { .uri = "/status.json", .method = HTTP_GET, .handler = status_get_handler, .user_ctx = rest_context };
	protect(server, &status_get);
	extern esp_err_t diagnostics_get_handler(httpd_req_t *req);
	httpd_uri_t diag_get = { .uri = "/diagnostics", .method = HTTP_GET, .handler = diagnostics_get_handler, .user_ctx = rest_context };
	protect(server, &diag_get);
    extern esp_err_t oled_test_handler(httpd_req_t *);
    httpd_uri_t blank_post = { .uri="/oled-test", .method=HTTP_POST, .handler=oled_test_handler, .user_ctx=rest_context };
    protect(server,&blank_post);
    extern esp_err_t local_audio_handler(httpd_req_t *);
    httpd_uri_t audio_post={.uri="/audio-test",.method=HTTP_POST,.handler=local_audio_handler,.user_ctx=rest_context};
    protect(server,&audio_post);
	httpd_uri_t messages_get = { .uri = "/messages.json", .method = HTTP_GET, .handler = messages_get_handler, .user_ctx = rest_context };
	protect(server, &messages_get);

	httpd_uri_t commands_get = { .uri = "/commands.json", .method = HTTP_GET, .handler = console_cmd_get_handler, .user_ctx = rest_context };
	protect(server, &commands_get);
	httpd_uri_t commands_post = { .uri = "/commands.json", .method = HTTP_POST, .handler = console_cmd_post_handler, .user_ctx = rest_context };
	protect(server, &commands_post);

	httpd_uri_t config_post = { .uri = "/config.json", .method = HTTP_POST, .handler = config_post_handler, .user_ctx = rest_context };
	protect(server, &config_post);
	httpd_uri_t connect_post = { .uri = "/connect.json", .method = HTTP_POST, .handler = connect_post_handler, .user_ctx = rest_context };
	protect(server, &connect_post);

	httpd_uri_t reboot_ota_post = { .uri = "/reboot_ota.json", .method = HTTP_POST, .handler = reboot_ota_post_handler, .user_ctx = rest_context };
	protect(server, &reboot_ota_post);

	httpd_uri_t reboot_post = { .uri = "/reboot.json", .method = HTTP_POST, .handler = reboot_post_handler, .user_ctx = rest_context };
	protect(server, &reboot_post);

	httpd_uri_t recovery_post = { .uri = "/recovery.json", .method = HTTP_POST, .handler = recovery_post_handler, .user_ctx = rest_context };
	protect(server, &recovery_post);

	httpd_uri_t connect_delete = { .uri = "/connect.json", .method = HTTP_DELETE, .handler = connect_delete_handler, .user_ctx = rest_context };
	protect(server, &connect_delete);

	if(is_recovery_running){
		httpd_uri_t flash_post = { .uri = "/flash.json", .method = HTTP_POST, .handler = flash_post_handler, .user_ctx = rest_context };
		protect(server, &flash_post);
	}
    // OS captive checks receive a fixed redirect only. The landing page
    // and all configuration requests still go through guarded().
    const char *checks[]={"/mobile/status.php","/generate_204","/gen_204",
        "/hotspot-detect.html","/library/test/success.html","/hotspotdetect.html","/success.txt","/ncsi.txt"};
    for(unsigned i=0;i<sizeof checks/sizeof checks[0];i++){
        httpd_uri_t u={.uri=checks[i],.method=HTTP_GET,.handler=portal_redirect};
        protect(server,&u);
    }

}


esp_err_t http_server_start()
{

	ESP_LOGI(TAG, "Initializing HTTP Server");
	MEMTRACE_PRINT_DELTA_MESSAGE("Registering messaging subscriber");
	messaging = messaging_register_subscriber(10, "http_server");
	MEMTRACE_PRINT_DELTA_MESSAGE("Allocating RAM for server context");
    rest_context = malloc_init_external( sizeof(rest_server_context_t));
    if(rest_context==NULL){
	ESP_LOGE(TAG,"No memory for http context");
	return ESP_FAIL;
    }

    strlcpy(rest_context->base_path, "/res/", sizeof(rest_context->base_path));

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_uri_handlers = 40;
    config.stack_size = 8192;
    config.max_open_sockets = 3;
	config.lru_purge_enable = true;
	config.backlog_conn = 1;
    config.uri_match_fn = httpd_uri_match_wildcard;
	config.task_priority = ESP_TASK_PRIO_MIN;
	_port = config.server_port;
    //todo:  use the endpoint below to configure session token?
    // config.open_fn

    MEMTRACE_PRINT_DELTA_MESSAGE( "Starting HTTP Server");
    esp_err_t err= httpd_start(&_server, &config);
    if(err != ESP_OK){
	ESP_LOGE_LOC(TAG,"Start server failed");
    }
    else {
		MEMTRACE_PRINT_DELTA_MESSAGE( "HTTP Server started. Registering common handlers");
	admin_start(_server);
	register_common_handlers(_server);
		MEMTRACE_PRINT_DELTA_MESSAGE("Registering regular handlers");
	register_regular_handlers(_server);
		MEMTRACE_PRINT_DELTA_MESSAGE("HTTP Server regular handlers registered");
    }

    return err;
}


/* Function to free context */
void adder_free_func(void *ctx)
{
    ESP_LOGD(TAG, "/adder Free Context function called");
    free(ctx);
}


void stop_webserver(httpd_handle_t server)
{
    // Stop the httpd server
    httpd_stop(server);
}
