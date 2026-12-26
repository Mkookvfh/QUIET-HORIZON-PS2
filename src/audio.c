#include <kernel.h>
#include <sifrpc.h>
#include <loadfile.h>
#include <audsrv.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "audio.h"

#define AUDIO_RATE 11025
#define AUDIO_CHUNK 512
#define AUDIO_STACK 4096
#define MUSIC_FADE_SAMPLES (AUDIO_RATE * 3)
#define TWO_PI 6.28318530718f

static ee_thread_t audio_thread_info;
static unsigned char audio_stack[AUDIO_STACK] __attribute__((aligned(16)));
static volatile int audio_running=0;
static volatile int requested_zone=0;
static volatile int requested_surface=AUDIO_SURFACE_GRASS;
static volatile int step_pending=0;
static volatile int world_day=1;
static volatile float world_x=0.0f, world_z=0.0f, world_light=1.0f;
static int audio_thread_id=-1;
static int audio_ready=0;

static const char *music_paths[5]={
    "cdrom0:\\AUDIO\\FOREST.PCM;1",
    "cdrom0:\\AUDIO\\WATERFALL.PCM;1",
    "cdrom0:\\AUDIO\\MOUNTAIN.PCM;1",
    "cdrom0:\\AUDIO\\VILLAGE.PCM;1",
    "cdrom0:\\AUDIO\\SUMMIT.PCM;1"
};

static float phase_music=0.0f, phase_amb=0.0f, phase_wind=0.0f;
static unsigned int noise_seed=0x13579bdu;
static unsigned int animal_clock=0;
static int animal_left=0, animal_kind=0;
static float animal_phase=0.0f;
static int step_left=0, step_kind=0;
static float step_phase=0.0f;
static unsigned int music_sample=0;
static unsigned int fade_pos=MUSIC_FADE_SAMPLES;
static int current_zone=-1, next_zone=-1;
static FILE *music_current=NULL, *music_next=NULL;
static unsigned char old_pcm[AUDIO_CHUNK], new_pcm[AUDIO_CHUNK];

static float wave(float p) { return sinf(p); }
static int clamp_sample(int x) {
    if(x>120) return 120;
    if(x< -120) return -120;
    return x;
}
static unsigned int noise_next(void) {
    noise_seed=noise_seed*1664525u+1013904223u;
    return noise_seed;
}
static FILE *open_music(int zone) {
    if(zone<0 || zone>=5) return NULL;
    FILE *f=fopen(music_paths[zone],"rb");
    return f;
}
static void begin_zone_change(int zone) {
    if(zone==current_zone || zone==next_zone) return;
    if(music_next) fclose(music_next);
    music_next=open_music(zone);
    next_zone=zone;
    fade_pos=0;
    if(current_zone<0) {
        if(music_current) fclose(music_current);
        music_current=music_next;
        current_zone=zone;
        music_next=NULL;
        next_zone=-1;
        fade_pos=MUSIC_FADE_SAMPLES;
    }
}
static int read_music(FILE *f, unsigned char *dst) {
    if(!f) return 0;
    size_t n=fread(dst,1,AUDIO_CHUNK,f);
    if(n<AUDIO_CHUNK) {
        if(feof(f)) {
            clearerr(f);
            rewind(f);
            if(n<AUDIO_CHUNK) {
                size_t more=fread(dst+n,1,AUDIO_CHUNK-n,f);
                n+=more;
            }
        }
    }
    if(n<AUDIO_CHUNK) memset(dst+n,128,AUDIO_CHUNK-n);
    return (int)n;
}
static int synth_music(int zone, unsigned int sample) {
    static const float forest[]={196.00f,246.94f,293.66f,246.94f,220.00f,261.63f,329.63f,261.63f};
    static const float water[]={164.81f,196.00f,246.94f,293.66f,246.94f,196.00f,220.00f,261.63f};
    static const float mountain[]={146.83f,174.61f,220.00f,261.63f,220.00f,174.61f,196.00f,233.08f};
    static const float village[]={174.61f,220.00f,261.63f,293.66f,261.63f,220.00f,196.00f,246.94f};
    static const float summit[]={130.81f,164.81f,196.00f,246.94f,196.00f,164.81f,174.61f,220.00f};
    const float *notes=forest;
    if(zone==1) notes=water; else if(zone==2) notes=mountain;
    else if(zone==3) notes=village; else if(zone==4) notes=summit;
    unsigned int beat=(sample/(AUDIO_RATE/2))%8;
    float f=notes[beat];
    float t=(float)(sample%(AUDIO_RATE/2))/(AUDIO_RATE/2);
    float env=(t<.08f ? t/.08f : (t>.88f ? (1.0f-t)/.12f : 1.0f));
    float tone=wave(phase_music);
    phase_music+=TWO_PI*f/AUDIO_RATE;
    if(phase_music>TWO_PI) phase_music-=TWO_PI;
    return (int)(tone*24.0f*env);
}
static int ambient_sample(int zone) {
    float a=0.0f;
    unsigned int n=noise_next();
    float noise=((int)((n>>24)&255)-128)/128.0f;
    phase_amb+=TWO_PI*(zone==1 ? 74.0f : zone==2 ? 48.0f : 31.0f)/AUDIO_RATE;
    phase_wind+=TWO_PI*(zone==2 ? 83.0f : 39.0f)/AUDIO_RATE;
    if(phase_amb>TWO_PI) phase_amb-=TWO_PI;
    if(phase_wind>TWO_PI) phase_wind-=TWO_PI;
    if(zone==1) a=noise*12.0f+wave(phase_amb)*5.0f;             /* waterfall */
    else if(zone==2) a=noise*8.0f+wave(phase_wind)*10.0f;       /* mountain wind */
    else a=noise*4.0f+wave(phase_amb)*5.0f;                     /* forest / village */
    if(zone==0 && world_day && ((music_sample/7)%22000)<80)
        a+=wave(phase_amb*5.1f)*10.0f;
    if(animal_left>0) {
        float f=animal_kind ? 690.0f : 1120.0f;
        animal_phase+=TWO_PI*f/AUDIO_RATE;
        a+=wave(animal_phase)*(animal_left>1800 ? 18.0f : animal_left/100.0f);
        --animal_left;
    }
    if(step_left>0) {
        float click=((int)((noise_next()>>25)&127)-64);
        float env=(float)step_left/4200.0f;
        a+=click*env*(step_kind==AUDIO_SURFACE_STONE ? .75f : .42f);
        a+=wave(step_phase)*(step_kind==AUDIO_SURFACE_STONE ? 20.0f : 12.0f)*env;
        step_phase+=TWO_PI*(step_kind==AUDIO_SURFACE_STONE ? 92.0f : 58.0f)/AUDIO_RATE;
        --step_left;
    }
    ++animal_clock;
    if(animal_clock>AUDIO_RATE*(world_day ? 17 : 23)) {
        animal_clock=0;
        if(zone==0 || zone==1 || zone==2) {
            animal_kind=world_day ? 0 : 1;
            animal_left=world_day ? 2600 : 4200;
            animal_phase=0.0f;
        }
    }
    return (int)a;
}
static void audio_worker(void *arg) {
    unsigned char out[AUDIO_CHUNK];
    (void)arg;
    while(audio_running) {
        int zone=requested_zone;
        if(zone!=current_zone && zone!=next_zone) begin_zone_change(zone);
        int has_old=read_music(music_current,old_pcm);
        int has_new=read_music(music_next,new_pcm);
        for(int i=0;i<AUDIO_CHUNK;i++) {
            int music=0;
            if(music_current || music_next) {
                int oldv=has_old ? ((int)old_pcm[i]-128) : 0;
                int newv=has_new ? ((int)new_pcm[i]-128) : 0;
                int fade=fade_pos>=MUSIC_FADE_SAMPLES ? 32767 :
                         (int)(fade_pos*32767u/MUSIC_FADE_SAMPLES);
                music=(oldv*(32767-fade)+newv*fade)>>15;
                if(fade_pos<MUSIC_FADE_SAMPLES) ++fade_pos;
            } else {
                music=synth_music(zone,music_sample);
            }
            int mix=music+ambient_sample(zone);
            out[i]=(unsigned char)(128+clamp_sample(mix));
            ++music_sample;
        }
        if(fade_pos>=MUSIC_FADE_SAMPLES && next_zone>=0) {
            if(music_current) fclose(music_current);
            music_current=music_next;
            music_next=NULL;
            current_zone=next_zone;
            next_zone=-1;
        }
        audsrv_wait_audio(AUDIO_CHUNK);
        if(audsrv_play_audio((const char *)out,AUDIO_CHUNK)<0) {
            /* A transient RPC error is not fatal; retry on the next block. */
        }
    }
    ExitThread();
}
int audio_init(void) {
    struct audsrv_fmt_t fmt;
    int ret;
    if(audio_ready) return 1;
    sceSifInitRpc(0);
    SifLoadModule("rom0:LIBSD",0,NULL);
    ret=SifLoadModule("cdrom0:\\AUDSRV.IRX;1",0,NULL);
    if(ret<0) return 0;
    if(audsrv_init()!=0) return 0;
    fmt.freq=AUDIO_RATE; fmt.bits=8; fmt.channels=1;
    if(audsrv_set_format(&fmt)!=0) { audsrv_quit(); return 0; }
    audsrv_set_volume(72);
    audio_running=1;
    audio_thread_info.func=audio_worker;
    audio_thread_info.stack=audio_stack;
    audio_thread_info.stack_size=sizeof(audio_stack);
    audio_thread_info.gp_reg=&_gp;
    audio_thread_info.initial_priority=40;
    audio_thread_info.attr=0;
    audio_thread_info.option=0;
    audio_thread_id=CreateThread(&audio_thread_info);
    if(audio_thread_id<0) { audio_running=0; audsrv_quit(); return 0; }
    if(StartThread(audio_thread_id,NULL)<0) {
        audio_running=0; DeleteThread(audio_thread_id); audio_thread_id=-1;
        audsrv_quit(); return 0;
    }
    audio_ready=1;
    return 1;
}
void audio_set_world(int level,float x,float z,float daylight) {
    int zone=0;
    if(level==2) zone=1;
    else if(level==3) zone=2;
    else if(level==4) zone=3;
    else if(level>=5) zone=4;
    requested_zone=zone;
    world_x=x; world_z=z; world_light=daylight;
    world_day=daylight>.52f;
}
void audio_footstep(int surface) {
    requested_surface=surface;
    step_kind=surface;
    step_left=4200;
}
void audio_shutdown(void) {
    if(!audio_ready) return;
    audio_running=0;
    if(audio_thread_id>=0) {
        TerminateThread(audio_thread_id);
        DeleteThread(audio_thread_id);
        audio_thread_id=-1;
    }
    if(music_current) fclose(music_current);
    if(music_next) fclose(music_next);
    music_current=music_next=NULL;
    audsrv_quit();
    audio_ready=0;
}
