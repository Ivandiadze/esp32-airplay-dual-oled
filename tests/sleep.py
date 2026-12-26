"""Run production OLED transitions against virtual ticks and a fake GDS panel."""
from pathlib import Path
import tempfile,subprocess,ctypes,os,time
src=Path('work/sq1779/components/display/stereo_oled.c').read_text()
body=src[src.index('static int current_mode;'):src.index('extern GDS_DetectFunc')]
body+=src[src.index('extern const char *airplay_state_name'): ]
code=r'''
#include <stdint.h>
#include <stdbool.h>
typedef unsigned TickType_t;
typedef long time_t;
struct tm {long padding[20];};
struct GDS_Device {uint8_t *Framebuffer;};
static unsigned ticks,on,off,draws;
static const char *state="ready";
#define pdMS_TO_TICKS(x) (x)
#define pdTICKS_TO_MS(x) (x)
#define configTICK_RATE_HZ 1000
#define xTaskGetTickCount() ticks
#define GDS_DisplayOn(x) on++
#define GDS_DisplayOff(x) off++
#define GDS_SetDirty(x)
#define GDS_Update(x) draws++
#define time(x) 0
#define localtime_r(x,y) 0
#define strftime(a,b,c,d)
#define strlcpy(d,s,n) strcpy(d,s)
extern char *strcpy(char*,const char*);
extern int strcmp(const char*,const char*);
enum {P_IDLE,P_CONNECT,P_PLAY,P_PAUSE,P_END,P_ERROR,P_SLEEP};
static unsigned frame,shown_seconds,scroll;
static char trackname[40];
#define panel_left(b,m,p,t,s,e,l,a) do{frame=p;shown_seconds=e;scroll=a;strcpy(trackname,s);}while(0)
const char *airplay_state_name(void){return state;}
static const char *reason="audio timeout";
const char *airplay_end_reason(void){return reason;}
''' +body+r'''
#define STEP(ms,name,expected) do{ticks=ms;state=name;stereo_oled_cassette(&screen,title,ticks/1000,3000,timeout);if(oled_mode()!=expected)return __LINE__;}while(0)
int test(void){
 struct GDS_Device screen={0};
 const char *title="First";unsigned timeout=180;
 STEP(0,"ready",P_IDLE);STEP(179999,"ready",P_IDLE);
 STEP(180000,"ready",P_SLEEP);STEP(182000,"ready",P_SLEEP);
 if(off!=1)return __LINE__;
 oled_touch();STEP(182010,"ready",P_IDLE);if(on!=1)return __LINE__;
 STEP(362010,"ready",P_SLEEP);STEP(362020,"connected",P_CONNECT);
 STEP(362040,"playing",P_PLAY);STEP(362300,"playing",P_PLAY);
 if(!frame)return __LINE__;
 STEP(362400,"paused",P_PAUSE);
 unsigned saved=scroll;
 title="Other";STEP(366400,"paused",P_PAUSE);
 if(strcmp(trackname,"First")||shown_seconds!=362||scroll!=saved||!frame)return __LINE__;
 STEP(542400,"paused",P_SLEEP);STEP(542500,"playing",P_PLAY);
 STEP(542800,"ready",P_END);STEP(543800,"ready",P_IDLE);
 timeout=0;STEP(999999,"ready",P_IDLE);STEP(1000000,"error",P_ERROR);
 reason="teardown";title="Song";
 STEP(1001000,"playing",P_PLAY);title="";
 STEP(1002000,"ready",P_PAUSE);STEP(1100000,"ready",P_PAUSE);
 if(strcmp(trackname,"Song")||shown_seconds!=1001)return __LINE__;
 STEP(1101000,"connected",P_CONNECT);STEP(1101500,"playing",P_PLAY);
 timeout=180;
 STEP(1102000,"ready",P_PAUSE);
 STEP(1282000,"ready",P_SLEEP);STEP(1283000,"ready",P_SLEEP);
 oled_touch();STEP(1284000,"ready",P_IDLE);
 oled_test_blank(1);
 STEP(1285000,"playing",P_SLEEP);
 if(oled_test_seconds()!=119)return __LINE__;
 STEP(1404000,"playing",P_PLAY);
 oled_test_blank(1);STEP(1405000,"playing",P_SLEEP);
 oled_test_blank(0);STEP(1405100,"playing",P_PLAY);
 return 0;
}
'''
with tempfile.TemporaryDirectory() as d:
 f=Path(d)/'state.c'
 f.write_text(code)
 subprocess.run(['gcc','-ffreestanding','-nostdlib','-fPIC','-shared',str(f),'-o',d+'/state.so'],check=True)
 result=ctypes.CDLL(d+'/state.so').test()
 assert not result,result
os.environ['TZ']='CET-1CEST,M3.5.0,M10.5.0/3'
time.tzset()
assert [time.localtime(x).tm_gmtoff for x in (1767225600,1782864000)]==[3600,7200]
print('PASS sleep, wake, pause freeze, transitions, timeout disabled, Berlin DST')
