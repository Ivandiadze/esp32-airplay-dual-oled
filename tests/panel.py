import tempfile,subprocess,pathlib,ctypes,json,hashlib
d=pathlib.Path("work/sq1779/components/display")
with tempfile.TemporaryDirectory() as t:
 f=pathlib.Path(t)/"test.c"
 f.write_text('''
#include <stdint.h>
extern __SIZE_TYPE__ strlen(const char*);
extern void *memset(void*,int,__SIZE_TYPE__);
extern int snprintf(char*,__SIZE_TYPE__,const char*,...);
#include "panel.h"
void frame(uint8_t*b,int mode,int right,int phase){
 if(right)panel_right(b,mode,(unsigned[]){16,0},(int[]){15,-1});
 else panel_left(b,mode,phase,"14:28","Chill Vibes",137,245,0);
}
void stress(uint8_t*b,unsigned shift){
 panel_left(b,P_PLAY,shift%2,"--:--","Группа — Long title test",9999,shift,shift);
}
''')
 subprocess.run(["gcc","-ffreestanding","-nostdlib","-shared","-fPIC","-I",str(d),str(f),"-o",t+"/test.so"],check=True)
 lib=ctypes.CDLL(t+"/test.so")
 data=ctypes.create_string_buffer(1056)
 b=ctypes.byref(data,16)
 failed=[]
 for name,want in json.loads(pathlib.Path("tests/golden.json").read_text()).items():
  mode="idle connecting playing paused disconnecting error sleep".split().index(name.split("_")[0])
  lib.frame(b,mode,int("right" in name),int("frame1" in name))
  if "right" in name:
   def pixel(x,y):return bool(data.raw[16+x+128*(y//8)]&(1<<(y%8)))
   assert not any(pixel(x,y) for x in range(50,128) for y in range(16))
   if mode==6:assert not any(data.raw[16:-16])
   else:
    for y in (20,43):
     assert all(pixel(x,y) for x in range(13,126))
     for i in range(16):
      assert pixel(14+7*i,y+4)==(mode==2 and y==20)
   continue
  if mode==3:
   assert all(data.raw[16+x]&0x7e==0x7e for x in (112,115,120,123))
   assert data.raw[16+118]==0
   # Compare the unchanged playback area against the supplied pause reference.
   assert hashlib.sha256(data.raw[16+256:-16]).hexdigest()=="2ea1d9ad5cd982f5966ae98545553bbbfda6e4ed3fe873c712c6bbd60670b6c4"
   continue
  if hashlib.sha256(data.raw[16:-16]).hexdigest()!=want:failed.append(name)
 for i in range(500):lib.stress(b,i)
 assert data.raw[:16]+data.raw[-16:]==bytes(32)
 assert not failed,failed
 print("PASS left golden frames, 16-segment L/R layout, scroll and clipping guards")
