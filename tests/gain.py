from pathlib import Path
import tempfile, subprocess, ctypes
root=Path(__file__).resolve().parents[1]/'work/sq1779/components'
decoder=(root/'squeezelite/decode_external.c').read_text()
restore=decoder[decoder.index('if (event == RAOP_PLAY &&'):decoder.index('if (event != RAOP_VOLUME) LOCK_O')]
volume=decoder[decoder.index('uint32_t q=sender_gain'):decoder.index('break;',decoder.index('uint32_t q=sender_gain'))]
with tempfile.TemporaryDirectory() as temp:
    inc=(root/'raop/sender_gain.h').read_text().replace('#include <stdlib.h>','extern float strtof(const char *,char **);').replace('#include <math.h>','#define isfinite(x) __builtin_isfinite(x)').replace('#include <string.h>','#include <stddef.h>\nextern void *memcpy(void*,const void*,size_t);').replace('#include <strings.h>','extern int strncasecmp(const char *,const char *,size_t);').replace('#pragma once','')
    code=inc+'\n'+decoder[decoder.index('static uint32_t last_sender_gain'):decoder.index('void airplay_ramp')]+r'''
static unsigned gain;
#define set_volume(l,r) gain=(l)
void receive(float volume){''' + volume + r'''}
void resume(void){ int event=1, RAOP_PLAY=1, raop_state=0; gain=0; '''+restore+r'''}
#define check(x) if(!(x))return __LINE__
#define parse(x) sender_volume(x,sizeof(x)-1,&v)
int run(void){
 float v;
 check(parse("progress: 1/2/3\r\nvolume: -15.0\r\n") && v==0.5f);
 receive(v);
 for(int i=0;i<200;i++){resume();check(gain==8192);}
 check(!parse("volume: rubbish\r\n") && !parse("volume: nan") && !parse("volume: "));
 check(parse("volume: -144.00\r\n")); receive(v); resume(); check(!gain);
 check(parse("volume: 0.0")); receive(v); resume(); check(gain==65536);
 check(parse("volume: -12")); receive(v); resume(); check(gain>8192 && gain<65536);
 for(unsigned i=1;i<=6615;i++)check(resume_scale(32000,i)>=resume_scale(32000,i-1));
 check(resume_scale(-32768,0)==0 && resume_scale(-32768,6615)==-32768);
 return 0;
}
'''
    so=Path(temp)/'gain.so'
    subprocess.run(['gcc','-std=c11','-ffreestanding','-fPIC','-shared','-nostdlib','-O2','-x','c','-','-o',str(so)],input=code,text=True,check=True)
    line=ctypes.CDLL(str(so)).run()
    if line: raise RuntimeError(code.splitlines()[line-1])
    print("PASS gain restore x200, mute, new volume, malformed and multi-line parameters, ramp")
