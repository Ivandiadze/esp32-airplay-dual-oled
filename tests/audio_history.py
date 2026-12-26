from pathlib import Path
import tempfile, subprocess, ctypes
s=Path("work/sq1779/components/squeezelite/diagnostic_page.h").read_text()
c="""
#include <stddef.h>
extern int snprintf(char*,size_t,const char*,...);
#define portMUX_TYPE int
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(p) ((void)(p))
#define portEXIT_CRITICAL(p) ((void)(p))
static unsigned ticks;
#define esp_timer_get_time() (ticks+=1000)
"""+s[s.index('struct audio_mark'):s.index('// Included only')]
with tempfile.TemporaryDirectory() as d:
    name=d+"/marks.so"
    subprocess.run(["gcc","-x","c","-std=c11","-shared","-Wall","-Werror","-fPIC","-ffreestanding","-nostdlib","-o",name,"-"],input=c,text=True,check=True)
    lib=ctypes.CDLL(name)
    buf=ctypes.create_string_buffer(1024)
    lib.audio_history(buf,len(buf))
    assert not buf.value
    for i in range(45): lib.audio_event(i%13,i+1)
    lib.audio_history(buf,len(buf))
    rows=buf.value.decode().splitlines()
    assert len(rows)==32 and rows[0]=="0.045 empty x45" and rows[-1]=="0.014 gap x14",rows
    print("PASS audio history, empty state, wrap and ordering")
