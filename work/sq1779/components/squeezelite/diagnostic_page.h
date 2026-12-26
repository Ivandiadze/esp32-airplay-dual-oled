#pragma once
#include <stdio.h>
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
// Timestamps are monotonic milliseconds since boot. Audio tasks never format text.
struct audio_mark {unsigned ms,kind,count;};
static portMUX_TYPE mark_lock=portMUX_INITIALIZER_UNLOCKED;
static struct audio_mark marks[32];
static unsigned mark_next,mark_count;
void audio_event(unsigned kind,unsigned count){
    portENTER_CRITICAL(&mark_lock);
    marks[mark_next]=(struct audio_mark){(unsigned)(esp_timer_get_time()/1000),kind,count};
    mark_next=(mark_next+1)%32;
    if(mark_count<32)mark_count++;
    portEXIT_CRITICAL(&mark_lock);
}
void audio_history(char *out,size_t cap){
    static const char *names[]={"gap","late","conceal","drop","decode","empty","short","write","dma","overflow","skip","pause","gain"};
    struct audio_mark copy[32];
    portENTER_CRITICAL(&mark_lock);
    unsigned n=mark_count,start=mark_next;
    for(unsigned i=0;i<n;i++)copy[i]=marks[(start+31-i)%32];
    portEXIT_CRITICAL(&mark_lock);
    size_t pos=0;
    out[0]=0;
    for(unsigned i=0;i<n && pos<cap;i++){
        struct audio_mark m=copy[i];
        if(m.kind>=sizeof(names)/sizeof(*names))continue;
        int written=snprintf(out+pos,cap-pos,"%u.%03u %s x%u\n",m.ms/1000,m.ms%1000,names[m.kind],m.count);
        if(written<0 || (size_t)written>=cap-pos)break;
        pos+=written;
    }
}
// Included only in the audio application. Recovery has no audio task.
const char *audio_diagnostics_page(void){
    static const char page[] =
        "<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
        "<title>AirPlay diagnostics</title><style>body{background:#101820;color:#eef6fa;font:17px system-ui;"
        "max-width:32rem;margin:8vh auto;padding:1rem}pre{line-height:2;color:#65e8ff;white-space:pre-wrap}</style>"
        "<h2>AirPlay diagnostics</h2><a href='/account' style='color:white'>Password / logout</a><p><button onclick='togglePanel(this)' id=panel disabled>OLED test</button></p><p>Disconnect AirPlay first. Turn the amplifier down. Tests stop after 30 s.</p>"
        "<button id=quiet>Digital silence</button> <button id=tone>1 kHz (-30 dBFS)</button> <button id=halt>Stop test</button>"
        "<p id=test></p><pre id=values>Connecting...</pre><a style='color:white' href='/'>Settings</a>"
        "<script>const el=id=>document.getElementById(id);async function audio(action){"
        "if(action==='tone'&&!confirm('Turn the amplifier down. Play a 1 kHz tone for up to 30 seconds?'))return;"
        "try{const r=await fetch('/audio-test',{method:'POST',headers:{'X-OLED':action}});"
        "if(!r.ok)alert(r.status===409?'Disconnect AirPlay and stop other tests first':'Sign in again or retry')}catch(e){alert('Connection lost')}}"
        "el('quiet').onclick=()=>audio('silence');el('tone').onclick=()=>audio('tone');el('halt').onclick=()=>audio('stop');"
        "const btn=document.getElementById('panel');async function togglePanel(b){b.disabled=true;try{"
        "const r=await fetch('/oled-test',{method:'POST',headers:{'X-OLED':b.dataset.action}});"
        "if(!r.ok)throw Error()}catch(e){alert('Sign in again or retry')}finally{b.disabled=false}}const out=document.getElementById('values');async function poll(){try{"
        "const r=await fetch('/status.json',{cache:'no-store',signal:AbortSignal.timeout(6000)});"
        "if(!r.ok)throw Error();const v=await r.json();btn.disabled=v.oled_off_s==null;"
        "el('test').textContent=['Test off','Digital silence','1 kHz'][v.test_mode]+(v.test_mode?' / '+v.test_s+' s':'');"
        "const metric=k=>v[k]+(v[k]?' (last at '+(v[k+'_at']/1000).toFixed(2)+' s)':'');btn.dataset.action=v.oled_off_s?'on':'off';"
        "btn.textContent=v.oled_off_s?'Restore displays ('+v.oled_off_s+' s)':'Turn displays off for 2 minutes';out.textContent="
        "['Firmware  '+v.version,'Uptime  '+v.uptime_s+' s','Last reset  '+v.reset_reason,"
        "'AirPlay  '+(v.airplay_state||'off'),'Last session end  '+(v.airplay_last_end||'-'),"
        "'PCM queue  '+v.pcm_ms+' ms','Empty PCM  '+metric('pcm_empty'),'Short writes  '+metric('tx_short'),"
        "'I2S errors  '+metric('tx_error'),'DMA errors  '+metric('dma_error'),'TX queue overflow  '+metric('tx_overflow'),"
        "'Sync skips  '+metric('sync_skip'),'Sync pauses  '+metric('sync_pause'),'Gain changes  '+metric('gain_changes'),"
        "'RTP ready / capacity  '+(v.airplay_state==='playing'?v.rtp_ready+' / '+v.rtp_capacity:'idle'),"
        "'Since boot (packets / frames)','Sequence gaps  '+v.rtp_gaps+'   Recovered  '+v.rtp_recovered,"
        "'Late after silence  '+v.rtp_late+'   Concealed frames  '+v.rtp_silence,"
        "'Past deadline  '+v.rtp_dropped+'   Decode errors  '+v.rtp_decode,"
        "'Build  '+v.build_date,'IP / RSSI  '+v.ip+' / '+v.rssi,'Free RAM / PSRAM  '+v.internal_free+' / '+v.psram_free,"
        "'Gain Q16 / mute / I2S  '+v.gain_q16+' / '+v.muted+' / '+v.i2s,'NTP / OLED  '+v.ntp_synced+' / '+v.oled,"
        "'Reconnects  '+v.reconnects,'Recent  '+v.events,'Disconnects  '+(v.disconnect_count||0),'Recent audio events (uptime s, newest first)',v.audio_log||'None'].join('\\n')"
        "}catch(e){out.textContent='Receiver unavailable. Retrying...'}finally{setTimeout(poll,2000)}}poll()</script>";
    return page;
}
