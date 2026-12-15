#pragma once
#include "panel_font.h"
#include "sprites_xbm.h"
#include "stereo_oled_cyrillic.h"

enum panel_mode { P_IDLE,P_CONNECT,P_PLAY,P_PAUSE,P_END,P_ERROR,P_SLEEP };
static void dot(uint8_t *b,int x,int y){
    if((unsigned)x<128 && (unsigned)y<64) b[128*(y>>3)+x]|=1u<<(y&7);
}
static void box(uint8_t*b,int x,int y,int w,int h,int fill){
    for(int j=0;j<h;j++) for(int i=0;i<w;i++)
        if(fill||!i||!j||i==w-1||j==h-1) dot(b,x+i,y+j);
}
static void sprite(uint8_t*b,int x,int y,int w,int h,const uint8_t*bits){
    for(int j=0;j<h;j++) for(int i=0;i<w;i++)
        if(bits[j*((w+7)/8)+i/8]&(1<<(i%8))) dot(b,x+i,y+j);
}
static int label(uint8_t*b,int x,int y,const char*str,int clip){
    const unsigned char*p=(const unsigned char*)str;
    int start=x;
    while(*p){
        unsigned c=*p++;
        if(c>=194&&c<224&&(*p&192)==128) c=((c&31)<<6)|(*p++&63);
        else if(c>=128){while((*p&192)==128)p++;c='?';}
        if(c>=1024&&c<1120){
            const uint32_t*g=cyrillic_columns[c-1024];
            for(int i=0;i<10;i++,x++) if(b&&x>=clip&&x<(clip==52?126:128))
                for(int j=0;j<12;j++) if(((g[i*2]|g[i*2+1])>>(j*2))&3) dot(b,x,y+j);
            x++;
        }else{
            if(c>127 || (c!=' ' && c!='.' && c!='-' && c!=127 && !font5[c][0]&&!font5[c][2]&&!font5[c][3]&&!font5[c][5])) c='?';
            for(int i=0;i<5;i++,x++) if(b&&x>=clip&&x<(clip==52?126:128))
                for(int j=0;j<7;j++) if(font5[c][j]&(16>>i)) dot(b,x,y+j);
            x++;
        }
    }
    return x-start-1;
}
static void center_text(uint8_t*b,int y,const char*s){label(b,(129-6*(int)strlen(s))/2,y,s,0);}
static void large_tape(uint8_t*b){
    for(int j=0;j<26;j++) for(int i=0;i<42;i++){
        int x=i<21?i:41-i,y=j<13?j:25-j;
        int dx=x-10,dy=j-11;
        int ink=(!y&&x>=1)||(!x&&y>=1)||(x>=2&&(j==2||j==3));
        if(j>=6&&j<=16 && x>=5+(dy*dy==25?2:dy*dy==16?1:0)){
            ink=1;
            if(dx*dx+dy*dy<=10) ink=(!dx && dy*dy<=4)||(!dy && dx*dx<=4);
            if(x>=16 && dy*dy<=4) ink=0;
        }
        if((j==23&&x==3)||(j==19&&x>=9)||(x>=5&&x<=9&&j+x==28)) ink=1;
        if(ink)dot(b,43+i,17+j);
    }
    box(b,5,40,22,1,1);box(b,101,40,22,1,1);
}
static void panel_left(uint8_t*b,int mode,int phase,const char*clockstr,const char*title,unsigned elapsed,unsigned duration,unsigned shift){
    memset(b,0,1024);
    if(mode==P_SLEEP)return;
    if(mode==P_ERROR){
        for(int j=0;j<=22;j++){int dx=(13*j+11)/22;dot(b,64-dx,3+j);dot(b,64+(13*j+10)/22,3+j);}
        box(b,51,25,27,1,1);box(b,63,10,2,8,1);box(b,63,20,2,2,1);
        center_text(b,32,"Audio Error");center_text(b,46,"Try resuming");center_text(b,55,"playback");return;
    }
    label(b,2,3,clockstr,0);
    if(mode==P_PAUSE){
        center_text(b,3,"Paused");
        box(b,112,1,4,11,1);
        box(b,120,1,4,11,1);
    }else center_text(b,3,"AirPlay");
    if(mode!=P_PAUSE) sprite(b,112,-1,15,14,mode==P_END?phone_disconnecting_bits:mode==P_CONNECT&&!phase?phone_connecting_bits:
           mode==P_PLAY?phone_connected_bits:phone_idle_bits);
    if(mode!=P_PLAY&&mode!=P_PAUSE){
        large_tape(b);center_text(b,51,mode==P_END?"Disconnecting...":mode==P_CONNECT?"Connecting...":"Ready to Connect");return;
    }
    sprite(b,3,23,36,23,phase?cassette_1_bits:cassette_0_bits);
    if(mode==P_PLAY){
        const int widths[]={1,2,4,5,4,2,1};
        for(int j=0;j<7;j++)box(b,44,19+j,widths[j],1,1);
    }else{box(b,44,19,2,7,1);box(b,47,19,2,7,1);}
    if(!title||!*title)title="Unknown";
    int width=label(0,0,0,title,0),offset=width>74?shift%(width+18):0;
    label(b,52-offset,19,title,52);
    if(offset)label(b,70+width-offset,19,title,52);
    box(b,44,34,81,6,0);
    if(duration){
        if(elapsed>duration) elapsed=duration;
        box(b,46,36,(uint64_t)elapsed*77/duration,2,1);
    }
    char line[36],end[16]="--:--";
    if(duration) snprintf(end,sizeof end,"%u:%02u",duration/60,duration%60);
    snprintf(line,sizeof line,"%u:%02u%s%s",elapsed/60,elapsed%60,elapsed>=6000||duration>=6000?"/":" / ",end);
    label(b,44,47,line,44);
}
static void panel_right(uint8_t*b,int mode,const unsigned*n,const int*peak){
    memset(b,0,1024);
    if(mode==P_SLEEP)return;
    label(b,2,3,"STEREO",0);
    for(int c=0;c<2;c++){
        int y=20+c*23;
        label(b,2,y+2,c?"R":"L",0);box(b,13,y,113,11,0);
        for(int i=0;i<16;i++){
            int x=14+i*7;
            if(i)box(b,x-1,y+1,1,9,1);
            if(mode==P_PLAY && i<n[c])box(b,x,y+2,5,7,1);
            if(mode==P_PLAY && i==peak[c])box(b,x+2,y+2,1,7,1);
        }

    }
}
