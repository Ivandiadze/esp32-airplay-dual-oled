"""Compile the actual PCM routines for both supported sample widths."""
import ctypes, pathlib, tempfile, subprocess
source=pathlib.Path("work/sq1779/components/squeezelite/output_i2s.c").read_text()
dsp=source.split("// Diagnostic DSP")[1].split("\n",1)[1].split("// End diagnostic DSP")[0]
for bits in (16,32):
    code = "#include <stdint.h>\n#include <stdbool.h>\nextern float sinf(float);\ntypedef int%d_t ISAMPLE_T;\n"%bits + dsp + r"""
#define CHECK(x) if(!(x))return __LINE__
int run(void){
    ISAMPLE_T p[4096];
    CHECK(queue_left(6144,200,44100)==0 && queue_left(6144,10,44100)==5703);
    CHECK(!slide_stereo(p,0,65536,65536,0,44100));
    for(unsigned i=0;i<4096;i++)p[i]=32000;
    CHECK(slide_stereo(p,500,0,0,0,44100));
    CHECK(p[0]<32000 && p[998]>16000);
    CHECK(slide_stereo(p+1000,1500,0,0,0,44100));
    for(unsigned i=2;i<4000;i+=2) CHECK(p[i]==p[i+1] && p[i]<=p[i-2] && p[i-2]-p[i]<32);
    CHECK(!p[2202] && !p[3998]);
    for(unsigned i=0;i<4096;i++)p[i]=32000;
    CHECK(slide_stereo(p,100,65536,65536,0,44100));
    CHECK(slide_stereo(p+200,100,0,0,0,44100));
    CHECK(p[200]<=p[198] && p[200]>=p[198]-4);
    CHECK(!slide_stereo(p,200,3000,4000,0,44100));
    CHECK(!slide_stereo(p,200,3000,3000,1,44100));
    return 0;
}
void render(ISAMPLE_T *p,unsigned n,unsigned r,unsigned k,int tone){local_pcm(p,n,r,k,30*r,tone);}
"""
    with tempfile.TemporaryDirectory() as td:
        so=td+'/audio.so'
        subprocess.run(['gcc','-fPIC','-shared','-ffreestanding','-nostdlib','-O2','-Wall','-Werror','-x','c','-','-o',so],input=code,text=True,check=True)
        lib=ctypes.CDLL(so)
        result=lib.run()
        assert result==0,result
        for rate in (44100,48000):
            pcm=(getattr(ctypes,'c_int'+str(bits))*(2*rate))()
            for k in range(0,rate,2048):
                lib.render(ctypes.byref(pcm,2*k*bits//8),min(2048,rate-k),rate,k,1)
            assert pcm[::2]==pcm[1::2]
            assert sum(a<=0<b for a,b in zip(pcm[::2],pcm[2::2]))==1000
            assert 0<max(pcm)<=2**(bits-6) and pcm[0]==0
            lib.render(pcm,rate,rate,29*rate,1)
            assert pcm[-1]==0
            lib.render(pcm,rate,rate,0,0)
            assert not any(pcm)
        print('PASS',bits,'bit gain glide, queue bounds, 1 kHz, stereo, silence and fades')
