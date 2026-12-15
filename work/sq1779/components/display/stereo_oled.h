#pragma once

#include <stdbool.h>
#include <stddef.h>

struct GDS_Device;

bool stereo_oled_start(void);
void stereo_oled_samples(const void *samples, size_t frames, bool wide);
void stereo_oled_cassette(struct GDS_Device *screen, const char *title,
                          unsigned seconds,unsigned duration,unsigned timeout);
void oled_setup_wake(struct GDS_Device *screen);
