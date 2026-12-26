#!/usr/bin/env python3
"""Exercise the actual firmware C routines with fake time, codec and I2C."""
import pathlib
import subprocess
import sys
import tempfile

root = pathlib.Path(__file__).resolve().parents[1]
src = root / 'work/sq1779/components'
rtp = (src / 'raop/rtp.c').read_text()
oled = (src / 'display/SSD1306.c').read_text()
wifi = (src / 'wifi-manager/network_manager_handlers.c').read_text()

def function(text, signature):
    start = text.index(signature)
    return text[start:text.index('\n}', start) + 2] + '\n'

code = r'''
#include "airplay_limits.h"
#include <stddef.h>
#define CHECK(x) if (!(x)) return __LINE__
typedef uint16_t seq_t, u16_t;
typedef int16_t s16_t;
typedef uint32_t u32_t, TickType_t;
typedef int32_t s32_t;
typedef uint8_t u8_t;
static uint32_t ticks;
#define gettime_ms() ticks
#define xTaskGetTickCount() ticks
#define pdMS_TO_TICKS(t) (t)
#define LOG_INFO(...)
#define LOG_WARN(...)
#define LOG_DEBUG(...)
#define LOG_SDEBUG(...)
#define max(x,y) ((x)>(y)?(x):(y))
#define RESEND_TO 100
#define RAOP_SAMPLE_RATE 44100
#define RTP_SYNC 1
#define NTP_SYNC 2
#define RAOP_PLAY 3
#define buffer_frames 32
#define BUFIDX(n) ((seq_t)(n) % buffer_frames)
#define pthread_mutex_lock(m) ++locks
#define pthread_mutex_unlock(m) --locks
static int locks, starts, sounds;
static unsigned first_sound;
extern void *memset(void *,int,size_t);
extern void audio_event(unsigned,unsigned) __attribute__((weak));
typedef struct { int ready, missed, len; unsigned rtptime,last_resend; s16_t data[704]; } abuf_t;
typedef struct {
    int state,first_seqno,latency,frame_size;
    bool paused,wait_record,start_pending,fade_next;
    s16_t tail_pcm[2];
    uint32_t last_control,last_udp;
    seq_t ab_read,ab_write;
    unsigned resent_req,resent_rec,silent_frames,discarded,in_frames,out_frames;
    struct { unsigned time,rtp,status; } synchro;
    abuf_t audio_buffer[buffer_frames];
    void (*cmd_cb)(int,unsigned);
    void (*data_cb)(const u8_t*,unsigned,unsigned);
} rtp_t;
enum { RTP_WAIT, RTP_STREAM, RTP_PLAY };
static void command(int ev,unsigned at){ if(ev==RAOP_PLAY)starts++; }
static void audio(const u8_t *p,unsigned n,unsigned at){
    if (!sounds++) first_sound=at;
}
static void buffer_push_packet(rtp_t *ctx);
static int alac_decode(rtp_t *c,s16_t *dest,char *b,int n){return n;}
static unsigned requests,req_a,req_b;
static bool rtp_request_resend(rtp_t *ctx,seq_t a,seq_t b){requests++;req_a=a;req_b=b;return true;}
'''
code += rtp[rtp.index('// Boot totals'):rtp.index('// End audio metrics')]
code += rtp[rtp.index('// Packet repair.'):rtp.index('// End packet repair')]
for sig in ('static int seq_order(seq_t a, seq_t b) {',
            'static void buffer_reset(abuf_t *audio_buffer) {',
            'bool rtp_flush(rtp_t *ctx, int seqno, unsigned int rtptime, bool exit_locked)\n{',
            'void rtp_control_activity(rtp_t *ctx) {', 'bool rtp_expired(rtp_t *ctx) {',
            'void rtp_pause(rtp_t *ctx) {',
            'void rtp_record(rtp_t *ctx, unsigned short seqno, unsigned rtptime) {',
            'static void buffer_put_packet(rtp_t *ctx, seq_t seqno, unsigned rtptime, bool first, char *data, int len) {',
            'static void buffer_push_packet(rtp_t *ctx) {'):
    code += function(rtp, sig)
code += r'''
static rtp_t receiver(void){
    return (rtp_t){.first_seqno=-1,.frame_size=352,.synchro={1500,0,3},
                   .cmd_cb=command,.data_cb=audio};
}
int packets(void){
    int cases[][3]={{100,103,3},{100,101,1},{65533,0,3},{65534,65535,1},{65535,2,3}};
    for(unsigned i=0;i<sizeof(cases)/sizeof(*cases);i++){
        rtp_t r=receiver();
        ticks=1000;starts=sounds=0;
        rtp_record(&r,0,0);
        for(int p=0;p<3;p++) buffer_put_packet(&r,cases[i][0]+p,p*441,false,0,32);
        CHECK(!starts && !sounds);
        rtp_flush(&r,cases[i][1],123,false);
        buffer_put_packet(&r,cases[i][0]+3,1323,false,0,32);
        CHECK(!locks && starts==1 && sounds && first_sound==1500+10*cases[i][2]);
    }
    rtp_t a=receiver();
    starts=sounds=0;
    a.synchro.status=0;
    rtp_record(&a,345,11);
    buffer_put_packet(&a,345,441,false,0,32);
    CHECK(!starts && !sounds);
    a.synchro.status=3;
    buffer_put_packet(&a,346,882,false,0,32);
    CHECK(starts==1 && sounds==1);
    for(int i=1;i<=200;i++){
        rtp_pause(&a);
        buffer_put_packet(&a,50000,0,false,0,32);
        CHECK(starts==i);
        rtp_record(&a,0,0);
        buffer_put_packet(&a,50001,0,false,0,32);
        CHECK(starts==i+1 && !a.paused && !locks);
    }
    rtp_flush(&a,-1,0,false);
    buffer_put_packet(&a,50002,0,false,0,32);
    CHECK(starts==202 && !locks);
    // A sender may resume with a fresh FLUSH boundary instead of RECORD.
    rtp_pause(&a);
    ticks+=60000;
    a.synchro.time=ticks+500;
    rtp_flush(&a,50005,100,false);
    buffer_put_packet(&a,50004,0,false,0,32);
    CHECK(starts==202);
    buffer_put_packet(&a,50005,100,true,0,32);
    CHECK(starts==203 && !a.paused && !locks);
    rtp_pause(&a);
    rtp_flush(&a,-1,0,false);
    buffer_put_packet(&a,50006,200,true,0,32);
    CHECK(starts==204 && !a.paused && !locks);
    rtp_t d=receiver();
    ticks=1000;
    rtp_record(&d,11,0);
    buffer_put_packet(&d,11,0,false,0,32);
    unsigned gaps=airplay_metric(D_GAPS), recovered=airplay_metric(D_RECOVER);
    buffer_put_packet(&d,13,704,false,0,32);
    CHECK(airplay_metric(D_GAPS)==gaps+1);
    buffer_put_packet(&d,12,352,false,0,32);
    CHECK(airplay_metric(D_RECOVER)==recovered+1);
    sample_queue(&d);
    CHECK(airplay_metric(D_READY)==1 && airplay_metric(D_CAP)==buffer_frames);
    unsigned silence=airplay_metric(D_SILENCE),late=airplay_metric(D_LATE);
    ticks=1480;
    buffer_put_packet(&d,15,1408,false,0,32);
    CHECK(airplay_metric(D_SILENCE)==silence+1);
    buffer_put_packet(&d,14,1056,false,0,32);
    CHECK(airplay_metric(D_LATE)==late+1);
    unsigned drop=airplay_metric(D_DROP);
    ticks=1800;
    buffer_put_packet(&d,16,1760,false,0,32);
    CHECK(airplay_metric(D_DROP)==drop+1 && !locks);
    rtp_t test=receiver();
    test.ab_read=65535;test.ab_write=2;
    test.audio_buffer[31].ready=1;
    requests=0;
    retry_gaps(&test,99);CHECK(!requests);
    retry_gaps(&test,100);CHECK(requests==1 && req_a==0 && req_b==1);
    retry_gaps(&test,101);CHECK(requests==1);
    test.audio_buffer[31].ready=0;
    retry_gaps(&test,200);CHECK(requests==2 && req_a==65535 && req_b==1);
    test.audio_buffer[0].ready=1;
    retry_gaps(&test,300);CHECK(requests==4 && req_a==1 && req_b==1);
    test.ab_read=0;test.ab_write=1;test.audio_buffer[0].ready=0;
    test.audio_buffer[0].last_resend=UINT32_MAX-49;
    retry_gaps(&test,50);CHECK(requests==5 && req_a==0 && req_b==0);
    abuf_t f={.len=1408};
    for(int i=0;i<704;i+=2){f.data[i]=24000;f.data[i+1]=-24000;}
    emit_pcm(&test,&f,0,0);
    CHECK(test.tail_pcm[0]==24000 && test.tail_pcm[1]==-24000);
    emit_pcm(&test,&f,0,1);
    CHECK(f.data[0]==23625 && f.data[1]==-23625 && test.fade_next);
    for(int i=126;i<704;i++)CHECK(!f.data[i]);
    emit_pcm(&test,&f,0,1);
    for(int i=0;i<704;i++)CHECK(!f.data[i]);
    for(int i=0;i<704;i++)f.data[i]=32000;
    emit_pcm(&test,&f,0,0);
    CHECK(f.data[0]==500 && f.data[126]==32000 && f.data[703]==32000 && !test.fade_next);
    CHECK(!locks);
    return 0;
}
int timeout_test(void){
    uint32_t base=0xfffff000u;
    rtp_t a=receiver(); ticks=base;
    rtp_record(&a,1,1);
    ticks=base+29999; CHECK(!rtp_expired(&a));
    ticks++; CHECK(rtp_expired(&a));
    rtp_pause(&a); rtp_control_activity(&a);
    ticks+=45000; CHECK(!rtp_expired(&a));
    ticks+=255000; CHECK(!rtp_expired(&a));
    ticks+=599999; CHECK(!rtp_expired(&a));
    rtp_control_activity(&a); ticks+=899999; CHECK(!rtp_expired(&a));
    ticks++; CHECK(rtp_expired(&a));
    return 0;
}
int synchronization(void){
    struct sync_window window;
    for(int d=-5;d<=5;d+=5){
        sync_reset(&window,1);
        for(int i=0;i<5000;i++) CHECK(sync_correction(&window,d)==0);
        CHECK(window.width==32 && window.sum==32*d);
    }
    sync_reset(&window,1);
    CHECK(sync_correction(&window,20)==20);
    CHECK(sync_correction(&window,0)==0 && sync_correction(&window,0)==0);
    for(int i=0;i<5;i++) CHECK(!sync_correction(&window,-300));
    CHECK(sync_correction(&window,-300)==-225);
    CHECK(audio_deadline(1000,44100,0)==0);
    CHECK(audio_deadline(10,0xfffffff0u,425)==20);
    CHECK(audio_deadline(0xfffffffcu,0,441)==6);
    return 0;
}
struct GDS_Device {
    uintptr_t Private[8]; uint8_t *Framebuffer; int Width,Height;
    bool Dirty;
    bool (*WriteCommand)(struct GDS_Device *,uint8_t);
    bool (*WriteData)(struct GDS_Device *,const uint8_t *,size_t);
    void (*Update)(struct GDS_Device *);
};
extern void *memcpy(void *,const void *,size_t);
static int sent,fail,cmds;
static bool cmd(struct GDS_Device *d,uint8_t v){cmds++;return fail!=1;}
static bool data(struct GDS_Device *d,const uint8_t *v,size_t n){if(fail==2)return false;sent+=n;return true;}
'''
code += oled[oled.index('struct PrivateSpace {'):oled.index('static void SetLayout')]
code += function((src/'display/core/gds.c').read_text(),'void GDS_Update( struct GDS_Device* Device ) {')
code += r'''
int display_test(void){
    uint8_t frame[1024]={0}, saved[1024]={0};
    struct GDS_Device d={.Width=128,.Height=64,.Framebuffer=frame,.WriteCommand=cmd,.WriteData=data,.Update=Update};
    struct PrivateSpace *p=(struct PrivateSpace*)d.Private;
    p->Shadowbuffer=saved;
    for(fail=1;fail<=2;){
        int kind=fail;
        ticks=0xfffffff0u; sent=cmds=0;
        frame[100]++;d.Dirty=true;
        GDS_Update(&d);
        CHECK(d.Dirty && sent==0 && frame[100]!=saved[100]);
        int before=cmds;
        fail=0;ticks+=999;GDS_Update(&d); CHECK(d.Dirty && cmds==before);
        ticks++;GDS_Update(&d); CHECK(sent==1024 && !d.Dirty && saved[100]==frame[100]);
        d.Dirty=true;GDS_Update(&d); CHECK(sent==1024);
        frame[1023]++;d.Dirty=true;GDS_Update(&d); CHECK(sent==1025);
        fail=kind+1;
    }
    return 0;
}
typedef int state_machine_result_t;
typedef struct { int Event,ap_duration_ms; } state_machine_t,network_t;
#define network_handler_entry_print(...)
#define network_handler_print(...)
#define network_status_update_ip_info(...)
#define network_status_update_basic_info(...)
#define ESP_LOGD(...)
#define network_wifi_save_sta_config()
#define NETWORK_EXECUTE_CB(...)
#define HANDLE_GLOBAL_EVENT(...)
#define EVENT_HANDLED 1
#define EVENT_UN_HANDLED 0
#define local_traverse_state(sm,to,fn) (target=*(to))
enum { EN_CONFIGURE,EN_TIMER,EN_LOST_CONNECTION,EN_UPDATE_STATUS,WIFI_CONNECTED_STATE,WIFI_CONFIGURING_STATE };
static int Wifi_Active_State[8]={[WIFI_CONNECTED_STATE]=10},Wifi_Configuring_State[8]={[WIFI_CONFIGURING_STATE]=11};
static int target,deadline,set_count;
static void network_set_timer(unsigned t,const char *label){deadline=ticks+t;set_count++;}
'''
for part in ('entry_handler','handler'):
    code += function(wifi,'static state_machine_result_t WIFI_CONFIGURING_CONNECT_SUCCESS_STATE_'+part+'(state_machine_t* const State_Machine) {')
code += r'''
int setup(void){
    state_machine_t s={.Event=EN_UPDATE_STATUS,.ap_duration_ms=20000};
    ticks=0; WIFI_CONFIGURING_CONNECT_SUCCESS_STATE_entry_handler(&s);
    for(ticks=0;ticks<20000;ticks+=2000) WIFI_CONFIGURING_CONNECT_SUCCESS_STATE_handler(&s);
    CHECK(set_count==1 && deadline==20000 && !target);
    s.Event=EN_TIMER; WIFI_CONFIGURING_CONNECT_SUCCESS_STATE_handler(&s); CHECK(target==10);
    s.Event=EN_LOST_CONNECTION; WIFI_CONFIGURING_CONNECT_SUCCESS_STATE_handler(&s); CHECK(target==11);
    s.Event=EN_CONFIGURE; WIFI_CONFIGURING_CONNECT_SUCCESS_STATE_handler(&s); CHECK(target==10);
    return 0;
}
'''
sink = (src / 'raop/raop_sink.c').read_text()
meter = (src / 'display/stereo_oled.c').read_text()
code += r'''
typedef int nm_state_t,esp_netif_t;
typedef struct {struct {unsigned addr;} ip;} esp_netif_ip_info_t;
struct raop_ctx_s {unsigned ip;};
static struct raop_ctx_s one, *raop;
static struct {int cmd,data;} raop_cbs={1,1};
static bool sink_enabled;
static int attempts,closed,net,cmd_handler_chain;
static unsigned address;
enum {NETWORK_WIFI_ACTIVE_STATE=1,NETWORK_ETH_ACTIVE_STATE,ETH_ACTIVE_CONNECTED_STATE};
#define network_get_active_interface() (&net)
#define esp_netif_get_ip_info(n,i) ((i)->ip.addr=address,0)
#define esp_netif_get_mac(n,m) ((m)[0]=1,0)
#define ESP_OK 0
#define config_alloc_get_default(...) ((char*)"test")
#define free(p) ((void)(p))
#define LOG_ERROR(...)
#define raop_abort(r) closed++
#define raop_set_ip(r,addr) ((r)->ip=(addr))
#define raop_create(ipval,name,m,port,cb,d) (one.ip=(ipval),++attempts==1 || !(m)[0] ? NULL : &one)
extern int strcmp(const char*,const char*);
static const char *airplay_status="waiting";
'''
for sig in ('const char *airplay_state_name(void) {','static void set_state(const char *state) {',
            'static void raop_sink_start(nm_state_t state_id, int sub_state) {',
            'static void raop_offline(nm_state_t state, int sub_state) {',
            'void airplay_recover_if_needed(nm_state_t state, int sub_state) {'):
    code += function(sink,sig)
code += r'''
int reconnect(void){
    address=1;
    raop_sink_start(NETWORK_WIFI_ACTIVE_STATE,WIFI_CONNECTED_STATE);
    CHECK(!attempts && !raop);
    sink_enabled=true;
    airplay_recover_if_needed(NETWORK_WIFI_ACTIVE_STATE,WIFI_CONNECTED_STATE);
    CHECK(attempts==1 && !raop && !strcmp(airplay_status,"error"));
    airplay_recover_if_needed(NETWORK_WIFI_ACTIVE_STATE,WIFI_CONNECTED_STATE);
    CHECK(attempts==2 && raop && raop->ip==1);
    for(int i=1;i<=100;i++){
        raop_offline(NETWORK_WIFI_ACTIVE_STATE,0);
        CHECK(!raop->ip && closed==i);
        address+=i%2;
        raop_sink_start(NETWORK_WIFI_ACTIVE_STATE,WIFI_CONNECTED_STATE);
        airplay_recover_if_needed(NETWORK_WIFI_ACTIVE_STATE,WIFI_CONNECTED_STATE);
        CHECK(attempts==2 && raop==&one && raop->ip==address && !strcmp(airplay_status,"ready"));
    }
    return 0;
}
extern float log10f(float);
static unsigned meter_level(unsigned sample){
    uint64_t energy[2]={sample*sample,0}; int c=0,frames=1;
'''
code += meter[meter.index('unsigned level = 0;'):meter.index('if (bar[c] > 0)')]
code += r'''
    return level;
}
int levels(void){
    unsigned samples[]={0,100,200,1024,16384,32767},expected[]={0,0,2,8,17,20};
    for(int i=0;i<6;i++) CHECK(meter_level(samples[i])==expected[i]);
    return 0;
}
'''
tests = ['reconnect','levels','packets','synchronization','timeout_test','display_test','setup']
with tempfile.TemporaryDirectory() as tmp:
    path = pathlib.Path(tmp)
    (path/'test.c').write_text(code)
    subprocess.run(['gcc','-std=c11','-ffreestanding','-fno-strict-aliasing','-fPIC','-shared','-nostdlib',
                    '-Wall','-Werror','-O2','-I',str(src/'raop'),'test.c','-o','test.so'],cwd=tmp,check=True)
    for name in tests:
        script = 'import ctypes; print(ctypes.CDLL("./test.so").'+name+'())'
        line = int(subprocess.check_output([sys.executable,'-c',script],cwd=tmp,timeout=5))
        if line:
            raise SystemExit(f'{name} failed at line {line}: {code.splitlines()[line-1]}')
        print('PASS', name)
