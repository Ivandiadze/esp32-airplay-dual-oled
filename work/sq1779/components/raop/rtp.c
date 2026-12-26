
/*
 * HairTunes - RAOP packet handler and slave-clocked replay engine
 * Copyright (c) James Laird 2011
 * All rights reserved.
 *
 * Modularisation: philippe_44@outlook.com, 2019
 *
 * Permission is hereby granted, free of charge, to any person
 * obtaining a copy of this software and associated documentation
 * files (the "Software"), to deal in the Software without
 * restriction, including without limitation the rights to use,
 * copy, modify, merge, publish, distribute, sublicense, and/or
 * sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be
 * included in all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
 * EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES
 * OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
 * NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT
 * HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
 * WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
 * OTHER DEALINGS IN THE SOFTWARE.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <sys/types.h>
#include <pthread.h>
#include <math.h>
#include <errno.h>
#include <sys/stat.h>
#include <stdint.h>
#include <fcntl.h>
#include <assert.h>

#include "platform.h"
#include "rtp.h"
#include "airplay_limits.h"
#include "raop_sink.h"
#include "log_util.h"
#include "util.h"

#ifdef WIN32
#include <openssl/aes.h>
#include "alac_wrapper.h"
#define MSG_DONTWAIT 0
#else
#include "esp_pthread.h"
#include "freertos/semphr.h"
#include "esp_system.h"
#include <mbedtls/version.h>
#include <mbedtls/aes.h>
#include "alac_wrapper.h"
#endif

#define NTP2MS(ntp) ((((ntp) >> 10) * 1000L) >> 22)
#define MS2NTP(ms) (((((u64_t) (ms)) << 22) / 1000) << 10)
#define NTP2TS(ntp, rate) ((((ntp) >> 16) * (rate)) >> 16)
#define TS2NTP(ts, rate)  (((((u64_t) (ts)) << 16) / (rate)) << 16)
#define MS2TS(ms, rate) ((((u64_t) (ms)) * (rate)) / 1000)
#define TS2MS(ts, rate) NTP2MS(TS2NTP(ts,rate))

extern log_level 	raop_loglevel;
static log_level 	*loglevel = &raop_loglevel;

//#define __RTP_STORE

// default buffer size
#define BUFFER_FRAMES_MAX 	((RAOP_SAMPLE_RATE * 10) / 352 )
#define BUFFER_FRAMES_MIN 	( (150 * RAOP_SAMPLE_RATE * 2) / (352 * 100) )
#define MAX_PACKET       1408
#define MIN_LATENCY		11025
#define MAX_LATENCY   	( (120 * RAOP_SAMPLE_RATE * 2) / 100 )

#define RTP_STACK_SIZE	(4*1024)

#define RTP_SYNC	(0x01)
#define NTP_SYNC	(0x02)

#define RESEND_TO 100

enum { DATA = 0, CONTROL, TIMING };


uint32_t buffer_frames = ((150 * RAOP_SAMPLE_RATE * 2) / (352 * 100));

typedef u16_t seq_t;
typedef struct __attribute__((__packed__)) audio_buffer_entry {   // decoded audio packets
	u32_t rtptime, last_resend;
	s16_t *data;
    u16_t len;
    u8_t ready;
    u8_t allocated;
    u8_t missed;
} abuf_t;

typedef struct rtp_s {
#ifdef __RTP_STORE
	FILE *rtpIN, *rtpOUT;
#endif
	bool running;
	unsigned char aesiv[16];
#ifdef WIN32
	AES_KEY aes;
#else
	mbedtls_aes_context aes;
#endif
	bool decrypt;
	u8_t *decrypt_buf;
	u32_t frame_size, frame_duration;
    s16_t tail_pcm[2];
    bool fade_next;
	u32_t in_frames, out_frames;
	struct in_addr host;
	struct sockaddr_in rtp_host;
	struct {
		unsigned short rport, lport;
		int sock;
	} rtp_sockets[3]; 					 // data, control, timing
	struct timing_s {
		u64_t local, remote;
	} timing;
	struct {
		u32_t 	rtp, time;
		u8_t  	status;
	} synchro;
	int latency;			// rtp hold depth in samples
	u32_t resent_req, resent_rec;	// total resent + recovered frames
	u32_t silent_frames;	// total silence frames
	u32_t discarded;
	abuf_t audio_buffer[BUFFER_FRAMES_MAX];
	seq_t ab_read, ab_write;
	pthread_mutex_t ab_mutex;
#ifdef WIN32
	pthread_t thread;
#else
	TaskHandle_t thread;
	SemaphoreHandle_t stopped;
	StaticTask_t *xTaskBuffer;
    StackType_t xStack[RTP_STACK_SIZE] __attribute__ ((aligned (4)));
#endif

	struct alac_codec_s *alac_codec;
	int first_seqno;
	enum { RTP_WAIT, RTP_STREAM, RTP_PLAY } state;
    uint32_t last_udp, last_control;
    bool paused, wait_record, start_pending;
    char *packet;
	raop_data_cb_t data_cb;
	raop_cmd_cb_t cmd_cb;
} rtp_t;

#define BUFIDX(seqno) ((seq_t)(seqno) % buffer_frames)
extern void audio_event(unsigned,unsigned) __attribute__((weak));
// Boot totals survive pauses and reconnects. Never expose a session pointer to HTTP.
enum { D_GAPS, D_LATE, D_SILENCE, D_DROP, D_DECODE, D_RECOVER, D_READY, D_CAP, D_COUNT };
static unsigned diag[D_COUNT];
static void count_audio(unsigned key,unsigned n) {
    __atomic_fetch_add(&diag[key],n,__ATOMIC_RELAXED);
    if(audio_event && key<=D_DECODE)audio_event(key,n);
}
unsigned airplay_metric(unsigned key) {
    return key<D_COUNT?__atomic_load_n(&diag[key],__ATOMIC_RELAXED):0;
}
// Sample decoded packets under the existing audio mutex, about four times a second.
static void sample_queue(rtp_t *ctx) {
    unsigned span=buffered_span(ctx->ab_read,ctx->ab_write,buffer_frames),ready=0;
    for(unsigned i=0;i<span;i++) ready+=!!ctx->audio_buffer[BUFIDX((seq_t)(ctx->ab_read+i))].ready;
    __atomic_store_n(&diag[D_READY],ready,__ATOMIC_RELAXED);
    __atomic_store_n(&diag[D_CAP],buffer_frames,__ATOMIC_RELAXED);
}
// End audio metrics



static void 	buffer_alloc(abuf_t *audio_buffer, int size, uint8_t *buf, size_t buf_size);
static void 	buffer_release(abuf_t *audio_buffer);
static void 	buffer_reset(abuf_t *audio_buffer);
static void 	buffer_push_packet(rtp_t *ctx);
static bool 	rtp_request_resend(rtp_t *ctx, seq_t first, seq_t last);
static bool 	rtp_request_timing(rtp_t *ctx);
static int	  	seq_order(seq_t a, seq_t b);
#ifdef WIN32
static void 	*rtp_thread_func(void *arg);
#else
static void 	rtp_thread_func(void *arg);
#endif

/*---------------------------------------------------------------------------*/
static struct alac_codec_s* alac_init(int fmtp[32]) {
	struct alac_codec_s *alac;
	unsigned sample_rate, block_size;
	unsigned char sample_size, channels;
	struct {
		uint32_t	frameLength;
		uint8_t		compatibleVersion;
		uint8_t		bitDepth;
		uint8_t		pb;
		uint8_t		mb;
		uint8_t		kb;
		uint8_t		numChannels;
		uint16_t	maxRun;
		uint32_t	maxFrameBytes;
		uint32_t	avgBitRate;
		uint32_t	sampleRate;
	} config;

	config.frameLength = htonl(fmtp[1]);
	config.compatibleVersion = fmtp[2];
	config.bitDepth = fmtp[3];
	config.pb = fmtp[4];
	config.mb = fmtp[5];
	config.kb = fmtp[6];
	config.numChannels = fmtp[7];
	config.maxRun = htons(fmtp[8]);
	config.maxFrameBytes = htonl(fmtp[9]);
	config.avgBitRate = htonl(fmtp[10]);
	config.sampleRate = htonl(fmtp[11]);

	alac = alac_create_decoder(sizeof(config), (unsigned char*) &config, &sample_size, &sample_rate, &channels, &block_size);
	if (!alac) {
		LOG_ERROR("cannot create alac codec", NULL);
		return NULL;
	}

	return alac;
}

/*---------------------------------------------------------------------------*/
rtp_resp_t rtp_init(struct in_addr host, int latency, char *aeskey, char *aesiv, char *fmtpstr,
								short unsigned pCtrlPort, short unsigned pTimingPort,
								uint8_t *buffer, size_t size,
								raop_cmd_cb_t cmd_cb, raop_data_cb_t data_cb)
{
	int i = 0;
	char *arg;
	int fmtp[12];
	bool rc = true;
	rtp_t *ctx = calloc(1, sizeof(rtp_t));
	rtp_resp_t resp = { 0, 0, 0, NULL };

	if (!ctx) return resp;

	for (int n = 0; n < 3; n++) ctx->rtp_sockets[n].sock = -1;
	ctx->host = host;
	ctx->decrypt = false;
	ctx->cmd_cb = cmd_cb;
	ctx->data_cb = data_cb;
	ctx->rtp_host.sin_family = AF_INET;
	ctx->rtp_host.sin_addr.s_addr = INADDR_ANY;
	if (pthread_mutex_init(&ctx->ab_mutex, 0)) {
		free(ctx);
		return resp;
	}
	ctx->first_seqno = -1;
	ctx->latency = latency;
	ctx->ab_read = ctx->ab_write;

#ifdef __RTP_STORE
	ctx->rtpIN = fopen("airplay.rtpin", "wb");
	ctx->rtpOUT = fopen("airplay.rtpout", "wb");
#endif

	ctx->rtp_sockets[CONTROL].rport = pCtrlPort;
	ctx->rtp_sockets[TIMING].rport = pTimingPort;

	if (aesiv && aeskey) {
		memcpy(ctx->aesiv, aesiv, 16);
#ifdef WIN32
		AES_set_decrypt_key((unsigned char*) aeskey, 128, &ctx->aes);
#else
		memset(&ctx->aes, 0, sizeof(mbedtls_aes_context));
		mbedtls_aes_setkey_dec(&ctx->aes, (unsigned char*) aeskey, 128);
#endif
		ctx->decrypt = true;
		ctx->decrypt_buf = malloc(MAX_PACKET);
	}

	memset(fmtp, 0, sizeof(fmtp));
	while (i < 12 && (arg = strsep(&fmtpstr, " \t")) != NULL)
		if (*arg) fmtp[i++] = atoi(arg);
	if (i != 12 || fmtp[1] <= 0 || fmtp[1] > MAX_PACKET / 4 ||
	    (ctx->decrypt && !ctx->decrypt_buf)) {
		rtp_end(ctx);
		return resp;
	}

	ctx->frame_size = fmtp[1];
	ctx->frame_duration = (ctx->frame_size * 1000) / RAOP_SAMPLE_RATE;

	// alac decoder
	ctx->alac_codec = alac_init(fmtp);
	rc &= ctx->alac_codec != NULL;

	buffer_alloc(ctx->audio_buffer, ctx->frame_size*4, buffer, size);

	for (unsigned n = 0; n < buffer_frames; ++n)
		if (!ctx->audio_buffer[n].data) rc = false;
	ctx->packet = malloc(MAX_PACKET);
	if (!ctx->packet) rc = false;
	// create rtp ports
	for (i = 0; i < 3; i++) {
		ctx->rtp_sockets[i].sock = bind_socket(&ctx->rtp_sockets[i].lport, SOCK_DGRAM);
		rc &= ctx->rtp_sockets[i].sock > 0;
	}

	// create http port and start listening
	resp.cport = ctx->rtp_sockets[CONTROL].lport;
	resp.tport = ctx->rtp_sockets[TIMING].lport;
	resp.aport = ctx->rtp_sockets[DATA].lport;

	if (!rc) {
		rtp_end(ctx);
		return resp;
	}
	ctx->last_udp = ctx->last_control = gettime_ms();
	ctx->running = true;

#ifdef WIN32
	pthread_create(&ctx->thread, NULL, rtp_thread_func, (void *) ctx);
#else
	ctx->xTaskBuffer = (StaticTask_t*) heap_caps_malloc(sizeof(StaticTask_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
	ctx->stopped = xSemaphoreCreateBinary();
	if (ctx->stopped && ctx->xTaskBuffer) ctx->thread = xTaskCreateStaticPinnedToCore( (TaskFunction_t) rtp_thread_func, "RTP_thread", RTP_STACK_SIZE, ctx,
									 CONFIG_ESP32_PTHREAD_TASK_PRIO_DEFAULT + 1, ctx->xStack, ctx->xTaskBuffer,
									 CONFIG_PTHREAD_TASK_CORE_DEFAULT );
#endif

	#ifndef WIN32
	if (!ctx->thread) {
		ctx->running = false;
		SAFE_PTR_FREE(ctx->xTaskBuffer);
		rc = false;
	}
#endif
	// cleanup everything if we failed
	if (!rc) {
		LOG_ERROR("[%p]: cannot start RTP", ctx);
		rtp_end(ctx);
		ctx = NULL;
	}

	resp.ctx = ctx;
	return resp;
}

/*---------------------------------------------------------------------------*/
void rtp_end(rtp_t *ctx)
{
	int i;

	if (!ctx) return;

	if (ctx->running) {
		__atomic_store_n(&ctx->running, false, __ATOMIC_RELEASE);
#ifdef WIN32
		pthread_join(ctx->thread, NULL);
#else
		xSemaphoreTake(ctx->stopped, portMAX_DELAY);
		vTaskDelete(ctx->thread);
		SAFE_PTR_FREE(ctx->xTaskBuffer);
#endif
	}

	for (i = 0; i < 3; i++)
		if (ctx->rtp_sockets[i].sock >= 0) closesocket(ctx->rtp_sockets[i].sock);
#ifndef WIN32
	if (ctx->stopped) vSemaphoreDelete(ctx->stopped);
#endif
	free(ctx->packet);

	if (ctx->alac_codec) alac_delete_decoder(ctx->alac_codec);
	if (ctx->decrypt_buf) free(ctx->decrypt_buf);

	pthread_mutex_destroy(&ctx->ab_mutex);
	buffer_release(ctx->audio_buffer);

	free(ctx);

#ifdef __RTP_STORE
	fclose(ctx->rtpIN);
	fclose(ctx->rtpOUT);
#endif
}

/*---------------------------------------------------------------------------*/
bool rtp_flush(rtp_t *ctx, int seqno, unsigned int rtptime, bool exit_locked)
{
    pthread_mutex_lock(&ctx->ab_mutex);

    // always store flush seqno as we only want stricly above it, even when equal to RECORD
    ctx->first_seqno = seqno;
    // A FLUSH after PAUSE supplies a new packet boundary, even when
    // RECORD is not repeated. Keep the sequence gate for stale packets.
    ctx->wait_record = false;
    bool flushed = false;

    // Missing sequence means the next packet is eligible, even after wrap.
    if (ctx->state == RTP_PLAY || seqno < 0) {
        buffer_reset(ctx->audio_buffer);
        ctx->state = RTP_WAIT;
        __atomic_store_n(&ctx->paused, true, __ATOMIC_RELEASE);
        flushed = true;
        LOG_INFO("[%p]: FLUSH packets below %d - %u", ctx, seqno, rtptime);
	}

	if (!exit_locked || !flushed) pthread_mutex_unlock(&ctx->ab_mutex);
	return flushed;
}

/*---------------------------------------------------------------------------*/
void rtp_flush_release(rtp_t *ctx) {
	pthread_mutex_unlock(&ctx->ab_mutex);
}


/*---------------------------------------------------------------------------*/
void rtp_control_activity(rtp_t *ctx) {
	if (ctx) ctx->last_control = gettime_ms();
}

// Called by the RTSP owner only. Never tear down the RTP task from itself.
bool rtp_expired(rtp_t *ctx) {
	if (!ctx) return false;
	bool paused = __atomic_load_n(&ctx->paused, __ATOMIC_ACQUIRE);
	uint32_t last = __atomic_load_n(&ctx->last_udp, __ATOMIC_ACQUIRE);
	return session_expired(gettime_ms(), last, ctx->last_control, paused);
}

const char *rtp_timeout_reason(rtp_t *ctx) {
	if (!ctx) return "setup timeout";
	return __atomic_load_n(&ctx->paused, __ATOMIC_ACQUIRE) ? "pause timeout" : "audio timeout";
}

void rtp_pause(rtp_t *ctx) {
	pthread_mutex_lock(&ctx->ab_mutex);
	buffer_reset(ctx->audio_buffer);
	ctx->state = RTP_WAIT;
	ctx->wait_record = true;
	__atomic_store_n(&ctx->paused, true, __ATOMIC_RELEASE);
	pthread_mutex_unlock(&ctx->ab_mutex);
}

void rtp_record(rtp_t *ctx, unsigned short seqno, unsigned rtptime) {
	pthread_mutex_lock(&ctx->ab_mutex);
	bool resume = __atomic_load_n(&ctx->paused, __ATOMIC_ACQUIRE);
	ctx->first_seqno = (seqno || rtptime) ? seqno : -1;
	ctx->wait_record = false;
	ctx->state = RTP_WAIT;
	if (!resume) buffer_reset(ctx->audio_buffer);
	__atomic_store_n(&ctx->last_udp, gettime_ms(), __ATOMIC_RELEASE);
	pthread_mutex_unlock(&ctx->ab_mutex);
	LOG_INFO("[%p]: record %hu - %u", ctx, seqno, rtptime);
}

/*---------------------------------------------------------------------------*/
static void buffer_alloc(abuf_t *audio_buffer, int size, uint8_t *buf, size_t buf_size) {
    for (buffer_frames = 0; buf && buf_size >= size && buffer_frames < BUFFER_FRAMES_MAX; buffer_frames++) {
	audio_buffer[buffer_frames].data = (s16_t*) buf;
		audio_buffer[buffer_frames].allocated = 0;
        audio_buffer[buffer_frames].ready = 0;
        buf += size;
        buf_size -= size;
    }

    LOG_INFO("allocated %d buffers (min=%d) from buffer of %zu bytes", buffer_frames, BUFFER_FRAMES_MIN, buf_size + buffer_frames * size);

    for(; buffer_frames < BUFFER_FRAMES_MIN; buffer_frames++) {
		audio_buffer[buffer_frames].data = malloc(size);
		audio_buffer[buffer_frames].allocated = 1;
		audio_buffer[buffer_frames].ready = 0;
	}
}

/*---------------------------------------------------------------------------*/
static void buffer_release(abuf_t *audio_buffer) {
	int i;
	for (i = 0; i < buffer_frames; i++) {
		if (audio_buffer[i].allocated) free(audio_buffer[i].data);
	}
}

/*---------------------------------------------------------------------------*/
static void buffer_reset(abuf_t *audio_buffer) {
	int i;
	for (i = 0; i < buffer_frames; i++) audio_buffer[i].ready = 0;
}

/*---------------------------------------------------------------------------*/
// the sequence numbers will wrap pretty often.
// this returns true if the second arg is after the first
static int seq_order(seq_t a, seq_t b) {
	s16_t d = b - a;
	return d > 0;
}

/*---------------------------------------------------------------------------*/
static u16_t alac_decode(rtp_t *ctx, s16_t *dest, char *buf, int len) {
	unsigned char iv[16];
	int aeslen;
    unsigned int frames = 0;
	assert(len<=MAX_PACKET);

	if (ctx->decrypt) {
		aeslen = len & ~0xf;
		memcpy(iv, ctx->aesiv, sizeof(iv));
#ifdef WIN32
		AES_cbc_encrypt((unsigned char*)buf, ctx->decrypt_buf, aeslen, &ctx->aes, iv, AES_DECRYPT);
#else
		mbedtls_aes_crypt_cbc(&ctx->aes, MBEDTLS_AES_DECRYPT, aeslen, iv, (unsigned char*) buf, ctx->decrypt_buf);
#endif
		memcpy(ctx->decrypt_buf+aeslen, buf+aeslen, len-aeslen);
		alac_to_pcm(ctx->alac_codec, (unsigned char*) ctx->decrypt_buf, (unsigned char*) dest, 2, &frames);
	} else {
		alac_to_pcm(ctx->alac_codec, (unsigned char*) buf, (unsigned char*) dest, 2, &frames);
	}

	return frames * 4;
}


/*---------------------------------------------------------------------------*/
static void buffer_put_packet(rtp_t *ctx, seq_t seqno, unsigned rtptime, bool first, char *data, int len) {
	abuf_t *abuf = NULL;

	pthread_mutex_lock(&ctx->ab_mutex);

    /* if we have received a RECORD with a seqno, then this is the first allowed rtp sequence number
	 * and we are in RTP_WAIT state. If seqno was 0, then we are waiting for a flush that will tell
	 * us what should be our first allowed packet but we must accept everything, wait and clean when
	 * we the it arrives. This means that first packet moves us to RTP_STREAM state where we accept
	 * frames but wait for the FLUSH. If this was a FLUSH while playing, then we are also in RTP_WAIT
	 * state but we do have an allowed seqno and we should not accept any frame before we have it */

	// if we have a pending first seqno and we are below, always ignore it
	if (ctx->wait_record || (ctx->first_seqno != -1 && seq_order(seqno, ctx->first_seqno))) {
		pthread_mutex_unlock(&ctx->ab_mutex);
		return;
	}

	if (ctx->state == RTP_WAIT) {
		ctx->tail_pcm[0]=ctx->tail_pcm[1]=0;ctx->fade_next=false;
        ctx->ab_write = seqno - 1;
		ctx->ab_read = ctx->ab_write + 1;
        ctx->resent_req = ctx->resent_rec = ctx->silent_frames = ctx->discarded = 0;
		if (ctx->first_seqno != -1 || __atomic_load_n(&ctx->paused, __ATOMIC_ACQUIRE)) {
			__atomic_store_n(&ctx->paused, false, __ATOMIC_RELEASE);
	LOG_INFO("[%p]: 1st accepted packet:%d, now playing", ctx, seqno);
			ctx->state = RTP_PLAY;
			ctx->first_seqno = -1;
			ctx->start_pending = true;
		} else {
            ctx->state = RTP_STREAM;
			LOG_INFO("[%p]: 1st accepted packet:%hu, waiting for FLUSH", ctx, seqno);
		}
	} else if (ctx->state == RTP_STREAM && ctx->first_seqno != -1 && seq_order(ctx->first_seqno, seqno + 1)) {
		// The incoming packet has not been decoded yet. If FLUSH discarded
		// the entire queue, make this packet the first one instead of
		// searching an empty ring while holding ab_mutex.
		unsigned left = buffered_span(ctx->ab_read, ctx->ab_write, buffer_frames);
		while (left && (seq_order(ctx->ab_read, ctx->first_seqno) ||
		                !ctx->audio_buffer[BUFIDX(ctx->ab_read)].ready)) {
			ctx->audio_buffer[BUFIDX(ctx->ab_read)].ready = false;
			ctx->ab_read++;
			left--;
		}
		if (!left) {
			ctx->ab_read = seqno;
			ctx->ab_write = (seq_t)(seqno - 1);
		}
        LOG_INFO("[%p]: done waiting for FLUSH with packet:%d, now playing starting:%hu", ctx, seqno, ctx->ab_read);
		ctx->state = RTP_PLAY;
		ctx->first_seqno = -1;
		ctx->start_pending = true;
	}

    abuf = ctx->audio_buffer + BUFIDX(seqno);

	if (seqno == (u16_t)(ctx->ab_write + 1) &&
	    (seq_t)(seqno - ctx->ab_read) >= buffer_frames) {
		// Do not retain overwritten frames if initial sync is delayed.
		ctx->ab_read = (seq_t)(seqno + 1 - buffer_frames);
	}
	if (seqno == (u16_t) (ctx->ab_write+1)) {
		// expected packet
		ctx->ab_write = seqno;
		LOG_SDEBUG("packet expected seqno:%hu rtptime:%u (W:%hu R:%hu)", seqno, rtptime, ctx->ab_write, ctx->ab_read);
	} else if (seq_order(ctx->ab_write, seqno)) {
        count_audio(D_GAPS,(seq_t)(seqno-ctx->ab_write-1));
		// newer than expected
		if ((seq_t)(seqno - ctx->ab_read) >= buffer_frames ||
		    (ctx->latency && seq_order(ctx->latency / ctx->frame_size, seqno - ctx->ab_write - 1))) {
			// this is a shitstorm, reset buffer
            LOG_WARN("[%p] too many missing frames %hu seq: %hu, (W:%hu R:%hu)", ctx, seqno - ctx->ab_write - 1, seqno, ctx->ab_write, ctx->ab_read);
            ctx->ab_read = seqno;
		} else {
            // request re-send missed frames and evaluate resent date as a whole *after*
            bool requested=ctx->state==RTP_PLAY && rtp_request_resend(ctx,ctx->ab_write+1,seqno-1);

            // resend date is after all requests have been sent
            u32_t now = gettime_ms();

            // set expected timing of missed frames for buffer_push_packet and set last_resend date
            for (seq_t i = ctx->ab_write + 1; seq_order(i, seqno); i++) {
                ctx->audio_buffer[BUFIDX(i)].ready = false;
                ctx->audio_buffer[BUFIDX(i)].missed = 0;
                ctx->audio_buffer[BUFIDX(i)].rtptime = rtptime - (seq_t)(seqno-i)*ctx->frame_size;
                ctx->audio_buffer[BUFIDX(i)].last_resend = requested?now:now-RESEND_TO;
            }
            LOG_DEBUG("[%p]: packet newer seqno:%hu rtptime:%u (W:%hu R:%hu)", ctx, seqno, rtptime, ctx->ab_write, ctx->ab_read);
        }

		ctx->ab_write = seqno;
	} else if (seq_order(ctx->ab_read, seqno + 1)) {
		// recovered packet, not yet sent
		ctx->resent_rec++;
		LOG_DEBUG("[%p]: packet recovered seqno:%hu rtptime:%u (W:%hu R:%hu)", ctx, seqno, rtptime, ctx->ab_write, ctx->ab_read);
	} else {
        // too late
        if (abuf->missed && abuf->rtptime==rtptime) count_audio(D_LATE,1);
		if (abuf->missed) LOG_INFO("[%p]: packet too late seqno:%hu rtptime:%u (W:%hu R:%hu)", ctx, seqno, rtptime, ctx->ab_write, ctx->ab_read);
        abuf = NULL;
	}

	if (ctx->in_frames++ > 1000) {
		LOG_INFO("[%p]: fill [level:%hu rec:%u] [W:%hu R:%hu]", ctx, ctx->ab_write - ctx->ab_read, ctx->resent_rec, ctx->ab_write, ctx->ab_read);
		ctx->in_frames = 0;
	}

	if (abuf) {
		bool recovered = !abuf->ready && seqno!=ctx->ab_write;
        abuf->len = alac_decode(ctx, abuf->data, data, len);
		abuf->ready = abuf->len != 0;
        if(!abuf->ready){abuf->last_resend=gettime_ms()-RESEND_TO;count_audio(D_DECODE,1);}
        else if(recovered) count_audio(D_RECOVER,1);
        abuf->missed = 0;
		// this is the local rtptime when this frame is expected to play
		abuf->rtptime = rtptime;
		buffer_push_packet(ctx);
        if((ctx->in_frames & 31)==1) sample_queue(ctx);

#ifdef __RTP_STORE
		fwrite(data, len, 1, ctx->rtpIN);
		fwrite(abuf->data, abuf->len, 1, ctx->rtpOUT);
#endif
	}

	pthread_mutex_unlock(&ctx->ab_mutex);
}

/*---------------------------------------------------------------------------*/
// Packet repair. Called with ab_mutex held. No allocation or blocking retries.
extern unsigned pcm_queue_ms(void) __attribute__((weak));
static void retry_gaps(rtp_t *ctx,u32_t now){
    // Leave the newest slot alone until a later packet proves a gap.
    unsigned span=(seq_t)(ctx->ab_write-ctx->ab_read);
    if(span>buffer_frames)return;
    if(span>64)span=64;
    unsigned sent=0,limit=buffer_frames/2;
    if(limit>16)limit=16;
    if(!limit)return;
    for(unsigned i=0;i<span && sent<2;){
        unsigned start=i;
        while(i<span && i-start<limit){
            abuf_t *f=&ctx->audio_buffer[BUFIDX((seq_t)(ctx->ab_read+i))];
            if(f->ready || (u32_t)(now-f->last_resend)<RESEND_TO)break;
            f->last_resend=now;
            i++;
        }
        if(i==start){i++;continue;}
        if(!rtp_request_resend(ctx,(seq_t)(ctx->ab_read+start),(seq_t)(ctx->ab_read+i-1)))break;
        sent++;
    }
}
static void emit_pcm(rtp_t *ctx,abuf_t *frame,u32_t at,bool substitute){
    unsigned frames=substitute?ctx->frame_size:frame->len/4;
    s16_t *p=frame->data;
    if(!frames || frames>ctx->frame_size)return;
    unsigned fade=frames<64?frames:64;
    if(substitute){
        // The vacant slot already owns a full PCM block. Preserve its duration.
        memset(p,0,frames*4);
        for(unsigned i=0;i<fade;i++)for(unsigned c=0;c<2;c++)
            p[2*i+c]=(int)ctx->tail_pcm[c]*(int)(fade-i-1)/(int)fade;
    }else if(ctx->fade_next){
        for(unsigned i=0;i<fade;i++)for(unsigned c=0;c<2;c++)
            p[2*i+c]=(int)p[2*i+c]*(int)(i+1)/(int)fade;
    }
    ctx->tail_pcm[0]=p[2*frames-2];ctx->tail_pcm[1]=p[2*frames-1];
    ctx->fade_next=substitute;
    ctx->data_cb((const u8_t*)p,frames*4,at);
}
// End packet repair
// push as many frames as possible through callback
static void buffer_push_packet(rtp_t *ctx) {
	abuf_t *curframe = NULL;
	u32_t now, playtime, hold = max((ctx->latency * 1000) / (8 * RAOP_SAMPLE_RATE), 100);

	// not ready to play yet
	if (ctx->state != RTP_PLAY || ctx->synchro.status != (RTP_SYNC | NTP_SYNC)) return;
    // Leave time for the DMA and a scheduler delay when the PCM queue runs low.
    if(!ctx->start_pending && pcm_queue_ms && pcm_queue_ms()<180 && hold<350)hold=350;

	// there is always at least one frame in the buffer
	do {
		// re-evaluate time in loop in case data callback blocks ...
		now = gettime_ms();

		// try to manage playtime so that we overflow as late as possible if we miss NTP (2^31 / 10 / 44100)
		curframe = ctx->audio_buffer + BUFIDX(ctx->ab_read);
		playtime = audio_deadline(ctx->synchro.time, ctx->synchro.rtp, curframe->rtptime);

		if (ctx->start_pending && curframe->ready && curframe->len && (s32_t)(playtime - now) >= 0) {
			ctx->start_pending = false;
			ctx->cmd_cb(RAOP_PLAY, playtime);
		}
		if ((s32_t)(now - playtime) > 0 || ctx->start_pending) {
			LOG_DEBUG("[%p]: discarded frame now:%u missed by:%d (W:%hu R:%hu)", ctx, now, now - playtime, ctx->ab_write, ctx->ab_read);
			ctx->discarded++;
            if(!ctx->start_pending){ctx->fade_next=true;count_audio(D_DROP,1);}
			curframe->ready = 0;
		} else if (playtime - now <= hold) {
			if (curframe->ready) {
				emit_pcm(ctx,curframe,playtime,false);
				curframe->ready = 0;
			} else {
				LOG_DEBUG("[%p]: created zero frame (W:%hu R:%hu)", ctx, ctx->ab_write, ctx->ab_read);
				emit_pcm(ctx,curframe,playtime,true);
				ctx->silent_frames++;
                count_audio(D_SILENCE,1);
                curframe->missed = 1;
			}
		} else if (curframe->ready) {
			emit_pcm(ctx,curframe,playtime,false);
			curframe->ready = 0;
		} else {
			break;
		}

		ctx->ab_read++;
		ctx->out_frames++;

	} while (seq_order(ctx->ab_read, ctx->ab_write));

	if (ctx->out_frames > 1000) {
		LOG_INFO("[%p]: drain [level:%hd head:%d ms] [W:%hu R:%hu] [req:%u sil:%u dis:%u]",
				ctx, ctx->ab_write - ctx->ab_read, playtime - now, ctx->ab_write, ctx->ab_read,
				ctx->resent_req, ctx->silent_frames, ctx->discarded);
		ctx->out_frames = 0;
	}

	LOG_SDEBUG("playtime %u %d [W:%hu R:%hu] %d", playtime, playtime - now, ctx->ab_write, ctx->ab_read, curframe->ready);

    retry_gaps(ctx,now);
}


/*---------------------------------------------------------------------------*/
#ifdef WIN32
static void *rtp_thread_func(void *arg) {
#else
static void rtp_thread_func(void *arg) {
#endif
	fd_set fds;
	int i, sock = -1;
	int count = 0;
	bool ntp_sent;
	rtp_t *ctx = (rtp_t*) arg;
	char *packet = ctx->packet;

	for (i = 0; i < 3; i++) {
		if (ctx->rtp_sockets[i].sock > sock) sock = ctx->rtp_sockets[i].sock;
		// send synchro request 3 times
		ntp_sent = rtp_request_timing(ctx);
	}

	while (__atomic_load_n(&ctx->running, __ATOMIC_ACQUIRE)) {
		ssize_t plen;
		char type;
		socklen_t rtp_client_len = sizeof(struct sockaddr_in);
		int idx = 0;
		char *pktp = packet;
		struct timeval timeout = {0, 100*1000};

		FD_ZERO(&fds);
		for (i = 0; i < 3; i++)	{ FD_SET(ctx->rtp_sockets[i].sock, &fds); }

		if (select(sock + 1, &fds, NULL, NULL, &timeout) <= 0) {
            // Service a known gap even if the original resend was lost and input stalled.
            pthread_mutex_lock(&ctx->ab_mutex);
            if(ctx->state==RTP_PLAY && !ctx->wait_record && !ctx->start_pending &&
               seq_order(ctx->ab_read,ctx->ab_write) && !ctx->audio_buffer[BUFIDX(ctx->ab_read)].ready)
                buffer_push_packet(ctx);
            pthread_mutex_unlock(&ctx->ab_mutex);
            continue;
        }

		for (i = 0; i < 3; i++)
			if (FD_ISSET(ctx->rtp_sockets[i].sock, &fds)) idx = i;

		plen = recvfrom(ctx->rtp_sockets[idx].sock, packet, MAX_PACKET, MSG_DONTWAIT, (struct sockaddr*) &ctx->rtp_host, &rtp_client_len);

		if (!ntp_sent) {
			LOG_WARN("[%p]: NTP request not send yet", ctx);
			ntp_sent = rtp_request_timing(ctx);
		}

		if (plen < 2) {
			LOG_WARN("Nothing received on a readable socket %d", plen);
			continue;
		}

		assert(plen <= MAX_PACKET);

		type = packet[1] & ~0x80;
		pktp = packet;

		switch (type) {
			seq_t seqno;
			unsigned rtptime;

			// re-sent packet
			case 0x56: {
				if (plen < 4) break;
				pktp += 4;
				plen -= 4;
			}
			// fall through

			// data packet
			case 0x60: {
				if (plen < 28) break;
				__atomic_store_n(&ctx->last_udp, gettime_ms(), __ATOMIC_RELEASE);
				seqno = ntohs(*(u16_t*)(pktp+2));
				rtptime = ntohl(*(u32_t*)(pktp+4));

				// adjust pointer and length
				pktp += 12;
				plen -= 12;

				LOG_SDEBUG("[%p]: seqno:%hu rtp:%u (type: %x, first: %u)", ctx, seqno, rtptime, type, packet[1] & 0x80);

				// check if packet contains enough content to be reasonable
				if (plen < 16) break;

				if ((packet[1] & 0x80) && (type != 0x56)) {
					LOG_INFO("[%p]: 1st audio packet received", ctx);
				}

				buffer_put_packet(ctx, seqno, rtptime, packet[1] & 0x80, pktp, plen);

				break;
			}

			// sync packet
			case 0x54: {
				if (plen < 20) break;
				u32_t rtp_now_latency = ntohl(*(u32_t*)(pktp+4));
				u64_t remote = (((u64_t) ntohl(*(u32_t*)(pktp+8))) << 32) + ntohl(*(u32_t*)(pktp+12));
				u32_t rtp_now = ntohl(*(u32_t*)(pktp+16));
				u16_t flags = ntohs(*(u16_t*)(pktp+2));
				u32_t remote_gap = NTP2MS(remote - ctx->timing.remote);

				// try to get NTP every 3 sec or every time if we are not synced
				if (!count-- || !(ctx->synchro.status & NTP_SYNC)) {
					rtp_request_timing(ctx);
					count = 3;
				}

				// something is wrong, we should not have such gap
				if (remote_gap > 10000) {
					LOG_WARN("discarding remote timing information %u", remote_gap);
					break;
				}

				pthread_mutex_lock(&ctx->ab_mutex);

				// re-align timestamp and expected local playback time (and magic 11025 latency)
				ctx->latency = rtp_now - rtp_now_latency;
				if (flags == 7 || flags == 4) ctx->latency += 11025;
				if (ctx->latency < MIN_LATENCY) ctx->latency = MIN_LATENCY;
				else if (ctx->latency > MAX_LATENCY) ctx->latency = MAX_LATENCY;
				ctx->synchro.rtp = rtp_now - ctx->latency;
				ctx->synchro.time = ctx->timing.local + remote_gap;

				// now we are synced on RTP frames
				ctx->synchro.status |= RTP_SYNC;

				// 1st sync packet received (signals a restart of playback)
				if (packet[0] & 0x10) {
					LOG_INFO("[%p]: 1st sync packet received", ctx);
				}

				pthread_mutex_unlock(&ctx->ab_mutex);

				LOG_DEBUG("[%p]: sync packet latency:%d rtp_latency:%u rtp:%u remote ntp:%llx, local time:%u local rtp:%u (now:%u)",
						  ctx, ctx->latency, rtp_now_latency, rtp_now, remote, ctx->synchro.time, ctx->synchro.rtp, gettime_ms());

				if ((ctx->synchro.status & RTP_SYNC) && (ctx->synchro.status & NTP_SYNC)) ctx->cmd_cb(RAOP_TIMING);

				break;
			}

			// NTP timing packet
			case 0x53: {
				if (plen < 24) break;
				u32_t reference   = ntohl(*(u32_t*)(pktp+12)); // only low 32 bits in our case
				u64_t remote 	  =(((u64_t) ntohl(*(u32_t*)(pktp+16))) << 32) + ntohl(*(u32_t*)(pktp+20));
				u32_t roundtrip   = gettime_ms() - reference;

				// better discard sync packets when roundtrip is suspicious
				if (roundtrip > 100) {
					// ask for another one only if we are not synced already
					if (!(ctx->synchro.status & NTP_SYNC)) rtp_request_timing(ctx);
					LOG_WARN("[%p]: discarding NTP roundtrip of %u ms", ctx, roundtrip);
					break;
				}

				/*
				  The expected elapsed remote time should be exactly the same as
				  elapsed local time between the two request, corrected by the
				  drifting
				u64_t expected = ctx->timing.remote + MS2NTP(reference - ctx->timing.local);
				*/

				ctx->timing.remote = remote;
				ctx->timing.local = reference;

				// now we are synced on NTP (mutex not needed)
				ctx->synchro.status |= NTP_SYNC;

				LOG_DEBUG("[%p]: Timing references local:%llu, remote:%llx (delta:%lld, sum:%lld, adjust:%lld, gaps:%d)",
						  ctx, ctx->timing.local, ctx->timing.remote);

				break;
			}

			default: {
				LOG_WARN("Unknown packet received %x", (int) type);
				break;
			}
		}
	}

	LOG_INFO("[%p]: terminating", ctx);

#ifndef WIN32
	xSemaphoreGive(ctx->stopped);
	vTaskSuspend(NULL);
#else
	return NULL;
#endif
}

/*---------------------------------------------------------------------------*/
static bool rtp_request_timing(rtp_t *ctx) {
	unsigned char req[32];
	u32_t now = gettime_ms();
	int i;
	struct sockaddr_in host;

	LOG_DEBUG("[%p]: timing request now:%u (port: %hu)", ctx, now, ctx->rtp_sockets[TIMING].rport);

	req[0] = 0x80;
	req[1] = 0x52|0x80;
	*(u16_t*)(req+2) = htons(7);
	*(u32_t*)(req+4) = htonl(0);  // dummy
	for (i = 0; i < 16; i++) req[i+8] = 0;
	*(u32_t*)(req+24) = 0;
	*(u32_t*)(req+28) = htonl(now); // this is not a real NTP, but a 32 ms counter in the low part of the NTP

	if (ctx->host.s_addr != INADDR_ANY) {
		host.sin_family = AF_INET;
		host.sin_addr =	ctx->host;
	} else host = ctx->rtp_host;

	// no address from sender, need to wait for 1st packet to be received
	if (host.sin_addr.s_addr == INADDR_ANY) return false;

	host.sin_port = htons(ctx->rtp_sockets[TIMING].rport);

	if (sizeof(req) != sendto(ctx->rtp_sockets[TIMING].sock, req, sizeof(req), MSG_DONTWAIT, (struct sockaddr*) &host, sizeof(host))) {
		LOG_WARN("[%p]: SENDTO failed (%s)", ctx, strerror(errno));
	}

	return true;
}

/*---------------------------------------------------------------------------*/
static bool rtp_request_resend(rtp_t *ctx, seq_t first, seq_t last) {
	unsigned char req[8];    // *not* a standard RTCP NACK

	// do not request silly ranges (happens in case of network large blackouts)
	if (seq_order(last, first) || (seq_t)(last - first) > buffer_frames / 2) return false;

	ctx->resent_req += (seq_t) (last - first) + 1;

	LOG_DEBUG("resend request [W:%hu R:%hu first=%hu last=%hu]", ctx->ab_write, ctx->ab_read, first, last);

	req[0] = 0x80;
	req[1] = 0x55|0x80;  // Apple 'resend'
	*(u16_t*)(req+2) = htons(1);  // our seqnum
	*(u16_t*)(req+4) = htons(first);  // missed seqnum
	*(u16_t*)(req+6) = htons(last-first+1);  // count

	ctx->rtp_host.sin_port = htons(ctx->rtp_sockets[CONTROL].rport);

	if (sizeof(req) != sendto(ctx->rtp_sockets[CONTROL].sock, req, sizeof(req), MSG_DONTWAIT, (struct sockaddr*) &ctx->rtp_host, sizeof(ctx->rtp_host))) {
		LOG_WARN("[%p]: SENDTO failed (%s)", ctx, strerror(errno));
        return false;
	}

	return true;
}
