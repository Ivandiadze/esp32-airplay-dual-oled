#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <strings.h>
#include <math.h>
#include <stdlib.h>

// Only parse complete RTSP text fields. Invalid or missing volume is not mute.
static inline bool sender_volume(const char *p, size_t n, float *out) {
    while (n) {
        size_t k=0;
        while (k<n && p[k]!='\n') ++k;
        if (k>=7 && k<48 && !strncasecmp(p,"volume:",7)) {
            char value[48], *end;
            memcpy(value,p+7,k-7);
            value[k-7]=0;
            float db=strtof(value,&end);
            if (end!=value && isfinite(db)) {
                while (*end==' ' || *end=='\r' || *end=='\t') ++end;
                if (!*end && db>=-144 && db<=0) {
                    *out=db<=-30 ? 0 : 1+db/30;
                    return true;
                }
            }
        }
        if (k==n) break;
        n-=k+1; p+=k+1;
    }
    return false;
}
static inline uint32_t sender_gain(float v) {
    if (!(v>0)) return 0;
    if (v>=1) return 65536;
    uint32_t q=(uint32_t)(65536.0f*v*v*v);
    return q ? q : 1;
}
#define RAMP_FRAMES 6615u
static inline int32_t resume_scale(int32_t sample, unsigned frame) {
    return frame>=RAMP_FRAMES ? sample :
           (int32_t)(((int64_t)sample * frame)/(int32_t)RAMP_FRAMES);
}
