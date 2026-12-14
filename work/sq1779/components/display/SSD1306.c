/**
 * Copyright (c) 2017-2018 Tara Keeling
 *				 2020 Philippe G.
 *
 * This software is released under the MIT License.
 * https://opensource.org/licenses/MIT
 */

#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <string.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <stdbool.h>
#include <esp_heap_caps.h>
#include <esp_log.h>

#include "gds.h"
#include "gds_private.h"

#define SHADOW_BUFFER
#define USE_IRAM

static char TAG[] = "SSD1306";

struct PrivateSpace {
	uint8_t *Shadowbuffer;
	TickType_t failed_at;
	bool retry, force_full;
};

// Commit a page to the shadow only after its transfer succeeds. If the
// controller lost its address pointer, the next frame rewrites every page.
static void Update(struct GDS_Device *Device) {
	struct PrivateSpace *p = (struct PrivateSpace *)Device->Private;
	if (p->retry && (TickType_t)(xTaskGetTickCount() - p->failed_at) < pdMS_TO_TICKS(1000)) {
		Device->Dirty = true;
		return;
	}
	int width = Device->Width;
	for (int page = 0; page < Device->Height / 8; page++) {
		uint8_t *src = Device->Framebuffer + page * width;
		uint8_t *saved = p->Shadowbuffer + page * width;
		int first = 0, last = width - 1;
		if (!p->force_full) {
			while (first < width && src[first] == saved[first]) first++;
			if (first == width) continue;
			while (last > first && src[last] == saved[last]) last--;
		}
		if (!Device->WriteCommand(Device, 0x21) ||
		    !Device->WriteCommand(Device, first) ||
		    !Device->WriteCommand(Device, last) ||
		    !Device->WriteCommand(Device, 0x22) ||
		    !Device->WriteCommand(Device, page) ||
		    !Device->WriteCommand(Device, page) ||
		    !Device->WriteData(Device, src + first, last - first + 1)) {
			p->failed_at = xTaskGetTickCount();
			p->retry = p->force_full = Device->Dirty = true;
			return;
		}
		memcpy(saved + first, src + first, last - first + 1);
	}
	p->retry = p->force_full = false;
}

static void SetLayout( struct GDS_Device* Device, struct GDS_Layout *Layout ) {
	Device->WriteCommand( Device, Layout->HFlip ? 0xA1 : 0xA0 );
	Device->WriteCommand( Device, Layout->VFlip ? 0xC8 : 0xC0 );
	Device->WriteCommand( Device, Layout->Invert ? 0xA7 : 0xA6 );
}

static void DisplayOn( struct GDS_Device* Device ) { Device->WriteCommand( Device, 0xAF ); }
static void DisplayOff( struct GDS_Device* Device ) { Device->WriteCommand( Device, 0xAE ); }

static void SetContrast( struct GDS_Device* Device, uint8_t Contrast ) {
    Device->WriteCommand( Device, 0x81 );
    Device->WriteCommand( Device, Contrast );
}

static bool Init( struct GDS_Device* Device ) {
#ifdef SHADOW_BUFFER
	struct PrivateSpace *Private = (struct PrivateSpace*) Device->Private;
#ifdef USE_IRAM
	if (Device->IF == GDS_IF_SPI) Private->Shadowbuffer = heap_caps_malloc( Device->FramebufferSize, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA );
	else
#endif
	Private->Shadowbuffer = malloc( Device->FramebufferSize );
	NullCheck( Private->Shadowbuffer, return false );
	Private->force_full = true;
#endif

	// need to be off and disable display RAM
	Device->DisplayOff( Device );
    Device->WriteCommand( Device, 0xA5 );

	// charge pump regulator, do direct init
	Device->WriteCommand( Device, 0x8D );
	Device->WriteCommand( Device, 0x14 );

	// COM pins HW config (alternative:EN if 64, DIS if 32, remap:DIS) - some display might need something different
	Device->WriteCommand( Device, 0xDA );
	Device->WriteCommand( Device, ((Device->Height == 64 ? 1 : 0) << 4) | (0 < 5) );

	// MUX Ratio
    Device->WriteCommand( Device, 0xA8 );
    Device->WriteCommand( Device, Device->Height - 1);
	// Display Offset
    Device->WriteCommand( Device, 0xD3 );
    Device->WriteCommand( Device, 0 );
	// Display Start Line
    Device->WriteCommand( Device, 0x40 + 0x00 );
	Device->SetContrast( Device, 0x7F );
	// set flip modes
	struct GDS_Layout Layout = { };
	Device->SetLayout( Device, &Layout );
	// no Display Inversion
    Device->WriteCommand( Device, 0xA6 );
	// set Clocks
    Device->WriteCommand( Device, 0xD5 );
    Device->WriteCommand( Device, ( 0x08 << 4 ) | 0x00 );
	// set Adressing Mode Horizontal
	Device->WriteCommand( Device, 0x20 );
	Device->WriteCommand( Device, 0 );

	// gone with the wind
	Device->WriteCommand( Device, 0xA4 );
	Device->DisplayOn( Device );
	Device->Update( Device );

	return true;
}

static const struct GDS_Device SSD1306 = {
	.DisplayOn = DisplayOn, .DisplayOff = DisplayOff, .SetContrast = SetContrast,
	.SetLayout = SetLayout,
	.Update = Update, .Init = Init,
	.Mode = GDS_MONO, .Depth = 1,
#if !defined SHADOW_BUFFER && defined USE_IRAM
	.Alloc = GDS_ALLOC_IRAM_SPI,
#endif
};

struct GDS_Device* SSD1306_Detect(char *Driver, struct GDS_Device* Device) {
	if (!strcasestr(Driver, "SSD1306")) return NULL;

	if (!Device) Device = calloc(1, sizeof(struct GDS_Device));
	if (!Device) return NULL;
	*Device = SSD1306;

	ESP_LOGI(TAG, "SSD1306 driver");

	return Device;
}