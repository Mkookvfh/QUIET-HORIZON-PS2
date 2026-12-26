#include <gsKit.h>
#include <dmaKit.h>
#include <kernel.h>
#include <sifrpc.h>
#include <loadfile.h>
#include <libpad.h>
#include <libmc.h>
#include <fcntl.h>
#include <math.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <libcdvd.h>
#include "ground_texture.h"
typedef struct { int type,map,target,text; } Mission;
#include "dialogue_text.h"
#include "story_data.h"
#include "audio.h"
#include "photo.h"

typedef struct { float x,y,z; } V;
typedef struct { float x,y; } P;
typedef struct { float x,z; int type; } Object;
static GSGLOBAL *gs;
static GSTEXTURE ground;
/* Feature switches for A/B profiling (0 = off). */
#define FX_SKY 1
#define FX_WATER 1
#define FX_BILLBOARDS 1
#define FX_VERTEX_LIGHT 1
#define FX_DAY_NIGHT 1
#define FX_GRASS 1
static u8 ground_pixels[512] __attribute__((aligned(128)));
static u32 ground_clut[16] __attribute__((aligned(128)));
static u8 water_pixels[512] __attribute__((aligned(128)));
static u32 water_clut[16] __attribute__((aligned(128)));
static GSTEXTURE water;
static unsigned int frame_no;
static float daylight=1.0f, wind;
static void init_indexed(GSTEXTURE *t, u8 *pixels, u32 *clut) {
    memset(t,0,sizeof(*t));
    t->Width=32; t->Height=32; t->PSM=GS_PSM_T4;
    t->ClutPSM=GS_PSM_CT32; t->Mem=(u32 *)pixels; t->Clut=clut;
    t->Filter=GS_FILTER_NEAREST;
    t->Vram=gsKit_vram_alloc(gs,gsKit_texture_size(32,32,GS_PSM_T4),GSKIT_ALLOC_USERBUFFER);
    t->VramClut=gsKit_vram_alloc(gs,gsKit_texture_size(8,2,GS_PSM_CT32),GSKIT_ALLOC_USERBUFFER);
    gsKit_texture_upload(gs,t);
}
static void init_ground(void) {
    for(int i=0;i<512;i++) ground_pixels[i]=(ground_packed[i]<<4)|(ground_packed[i]>>4);
    for(int i=0;i<16;i++) {
        const unsigned char *c=&ground_palette[i*3];
        ground_clut[i]=(u32)GS_SETREG_RGBAQ(c[0],c[1],c[2],0x80,0);
        water_clut[i]=(u32)GS_SETREG_RGBAQ(42+i*3,105+i*4,137+i*4,0x80,0);
    }
    for(int y=0;y<32;y++) for(int x=0;x<32;x+=2) {
        int a=(int)(7+5*sinf((y*2+x)*.1963495f));
        int b=(int)(7+5*sinf((y*2+x+1)*.1963495f));
        water_pixels[y*16+x/2]=(a&15)|((b&15)<<4);
    }
    init_indexed(&ground,ground_pixels,ground_clut);
#if FX_WATER
    init_indexed(&water,water_pixels,water_clut);
#endif
}
static float px=0, pz=0;
static int facing=0, moving=0; /* 0 down, 1 left, 2 up, 3 right */
static float walk_phase=0, idle_phase=0;
static unsigned char padbuf[256] __attribute__((aligned(64)));
static int padready=0, analog_requested=0, padstate=0, padreadok=0, pressed=0;
static float traveled=0, footstep_distance=0;
static int near_door=0, door_open=0, action_pressed=0;
static int level=1;
static int camera_mode=0, camera_target_id=-1, camera_score=0;
static int album_count=0, album_last_score=0, album_last_target=-1;
static float camera_zoom=1.0f;
static int arrival_frames=0;
static int journal=0, mission_index=0, photo_taken=0, delivered=0, notice=0, notice_frames=0;
static int mc_ready=0, flash_frames=0, audio_status=0;
static int photo_request=0, photo_request_score=0, photo_request_target=-1;
static int album_view_index=0;
static const float item_x[3]={-1.0f,1.0f,-1.0f};
static const float item_z[3]={-5.0f,0.5f,4.0f};
static int collected[3]={0,0,0}, item_count=0, near_item=-1, mission_done=0;
static unsigned int previous_buttons=0;
static int analog_attempted=0;
static int read_result=-1, sio_result=-1, padmod_result=-1, init_result=-1;
static u64 color(int r,int g,int b) { return GS_SETREG_RGBAQ(r,g,b,0x80,0); }
static u64 lit(int r,int g,int b) {
#if FX_DAY_NIGHT
    return color((int)(r*(.42f+.58f*daylight)),(int)(g*(.50f+.50f*daylight)),(int)(b*(.68f+.32f*daylight)));
#else
    return color(r,g,b);
#endif
}
static void screen_tri(float ax,float ay,float bx,float by,float cx,float cy,u64 a,u64 b,u64 c) {
#if FX_VERTEX_LIGHT
    gsKit_prim_triangle_gouraud(gs,ax,ay,bx,by,cx,cy,1,a,b,c);
#else
    gsKit_prim_triangle(gs,ax,ay,bx,by,cx,cy,1,a);
#endif
}
static void sky(void) {
#if FX_SKY
    u64 top=lit(55,115,180), horizon=lit(174,215,220);
    screen_tri(0,0,640,0,640,300,top,top,horizon);
    screen_tri(0,0,640,300,0,300,top,horizon,horizon);
    u64 sun=daylight>.45f ? color(255,225,145) : color(200,218,244);
    gsKit_prim_sprite(gs,510,38,534,62,1,sun);
#endif
}
/* Small 5x7 HUD font, drawn with GS sprites (no external assets). */
static const unsigned char hud_glyphs[][7] = {
    {17,27,21,21,17,17,17}, /* M */
    {14,17,17,17,17,17,14}, /* O */
    {17,25,25,21,19,19,17}, /* N */
    {15,16,16,14,1,1,30},   /* S */
    {31,4,4,4,4,4,31},       /* I */
    {14,17,16,16,16,17,14}, /* C */
    {30,17,17,30,16,16,16}, /* P */
    {16,16,16,16,16,16,31}, /* L */
    {31,16,16,30,16,16,31}, /* E */
    {31,4,4,4,4,4,4},        /* T */
    {30,1,1,14,1,1,30},      /* 3 */
    {1,2,2,4,8,8,16},        /* / */
    {31,16,16,30,16,16,16}  /* F */
};
static void hud_text(int x,int y,const char *s,int scale,u64 ink) {
    const char *alphabet="MONSICPLET3/F";
    for(;*s;s++,x+=6*scale) {
        const char *g=strchr(alphabet,*s);
        if(!g) continue;
        int n=(int)(g-alphabet);
        for(int row=0;row<7;row++) for(int col=0;col<5;col++)
            if(hud_glyphs[n][row] & (1 << (4-col)))
                gsKit_prim_sprite(gs,x+col*scale,y+row*scale,
                    x+(col+1)*scale,y+(row+1)*scale,1,ink);
    }
}
/* FPS estimate from elapsed clock time; updated once per second. */
static clock_t fps_start;
static unsigned int fps_frames, fps_value;
static void fps_sample(void) {
    clock_t now=clock();
    if(!fps_start) fps_start=now;
    ++fps_frames;
    clock_t elapsed=now-fps_start;
    if(elapsed>=CLOCKS_PER_SEC) {
        fps_value=(unsigned int)((double)fps_frames*CLOCKS_PER_SEC/elapsed+.5);
        fps_frames=0; fps_start=now;
    }
}
static void fps_digit(int x,int y,int digit,u64 ink) {
    static const unsigned char digits[10][5]={
        {7,5,5,5,7},{2,6,2,2,7},{7,1,7,4,7},{7,1,7,1,7},
        {5,5,7,1,1},{7,4,7,1,7},{7,4,7,5,7},{7,1,2,2,2},
        {7,5,7,5,7},{7,5,7,1,7}
    };
    if(digit<0 || digit>9) return;
    for(int row=0;row<5;row++) for(int col=0;col<3;col++)
        if(digits[digit][row] & (1<<(2-col)))
            gsKit_prim_sprite(gs,x+col*3,y+row*3,x+col*3+3,y+row*3+3,1,ink);
}
static void fps_hud(void) {
    u64 ink=fps_value>=30 ? color(80,240,120) : color(255,190,70);
    gsKit_prim_sprite(gs,530,52,628,78,1,color(28,35,45));
    hud_text(536,58,"FPS",2,color(235,235,235));
    unsigned int n=fps_value>99 ? 99 : fps_value;
    fps_digit(588,58,n/10,ink); fps_digit(606,58,n%10,ink);
}
static P project(V v) {
    float x=v.x-px, z=v.z-pz;
    if(camera_mode) {
        static const float fx[4]={.7071f,-.7071f,-.7071f,.7071f};
        static const float fz[4]={.7071f,.7071f,-.7071f,-.7071f};
        float depth=x*fx[facing]+z*fz[facing];
        float side=x*fz[facing]-z*fx[facing];
        if(depth<.35f) { P hidden={-10000.0f,-10000.0f}; return hidden; }
        float scale=105.0f*camera_zoom/(depth+1.2f);
        P p={320.0f+side*scale,205.0f+(depth-3.5f)*13.0f-(v.y-1.2f)*scale};
        return p;
    }
    P p={320+(x-z)*24, 282+(x+z)*12-v.y*34};
    return p;
}
typedef struct { V p; float u,v; } ClipVertex;
static float camera_depth(V p) {
    static const float fx[4]={.7071f,-.7071f,-.7071f,.7071f};
    static const float fz[4]={.7071f,.7071f,-.7071f,-.7071f};
    return (p.x-px)*fx[facing]+(p.z-pz)*fz[facing];
}
/* Clip polygons against the camera near plane instead of dropping whole tiles. */
static int clip_near(const ClipVertex *in,int count,ClipVertex *out) {
    int n=0;
    for(int i=0;i<count;i++) {
        ClipVertex a=in[i], b=in[(i+1)%count];
        float da=camera_depth(a.p), db=camera_depth(b.p);
        int ia=da>=.35f, ib=db>=.35f;
        if(ia) out[n++]=a;
        if(ia!=ib) {
            float t=(.35f-da)/(db-da);
            ClipVertex q;
            q.p.x=a.p.x+(b.p.x-a.p.x)*t;
            q.p.y=a.p.y+(b.p.y-a.p.y)*t;
            q.p.z=a.p.z+(b.p.z-a.p.z)*t;
            q.u=a.u+(b.u-a.u)*t;
            q.v=a.v+(b.v-a.v)*t;
            out[n++]=q;
        }
    }
    return n;
}
static void tri(V a,V b,V c,u64 col) {
    if(!camera_mode) {
        P p=project(a),q=project(b),r=project(c);
        gsKit_prim_triangle(gs,p.x,p.y,q.x,q.y,r.x,r.y,1,col);
        return;
    }
    ClipVertex in[3]={{{a.x,a.y,a.z},0,0},{{b.x,b.y,b.z},0,0},{{c.x,c.y,c.z},0,0}};
    ClipVertex out[6];
    int n=clip_near(in,3,out);
    if(n<3) return;
    P p=project(out[0].p);
    for(int i=1;i<n-1;i++) {
        P q=project(out[i].p),r=project(out[i+1].p);
        gsKit_prim_triangle(gs,p.x,p.y,q.x,q.y,r.x,r.y,1,col);
    }
}
static void textured_tri(GSTEXTURE *tex,V a,float au,float av,V b,float bu,float bv,V c,float cu,float cv,u64 col) {
    if(!camera_mode) {
        P p=project(a),q=project(b),r=project(c);
        gsKit_prim_triangle_texture(gs,tex,p.x,p.y,au,av,q.x,q.y,bu,bv,r.x,r.y,cu,cv,1,col);
        return;
    }
    ClipVertex in[3]={{{a.x,a.y,a.z},au,av},{{b.x,b.y,b.z},bu,bv},{{c.x,c.y,c.z},cu,cv}};
    ClipVertex out[6];
    int n=clip_near(in,3,out);
    if(n<3) return;
    P p=project(out[0].p);
    for(int i=1;i<n-1;i++) {
        P q=project(out[i].p),r=project(out[i+1].p);
        gsKit_prim_triangle_texture(gs,tex,p.x,p.y,out[0].u,out[0].v,
            q.x,q.y,out[i].u,out[i].v,r.x,r.y,out[i+1].u,out[i+1].v,1,col);
    }
}
static V v(float x,float y,float z) { V a={x,y,z}; return a; }
static void quad(V a,V b,V c,V d,u64 col) {
    tri(a,b,c,col); tri(a,c,d,col);
}
static void cube(float x,float y,float z,float w,float h,float d,u64 top,u64 side,u64 front) {
    float a=x-w/2,b=x+w/2,c=z-d/2,e=z+d/2,t=y+h;
    quad(v(a,t,c),v(b,t,c),v(b,t,e),v(a,t,e),top);
    quad(v(b,y,c),v(b,y,e),v(b,t,e),v(b,t,c),side);
    quad(v(a,y,e),v(b,y,e),v(b,t,e),v(a,t,e),front);
}
static void pyramid(float x,float y,float z,float w,float h,u64 s,u64 f) {
    float a=x-w/2,b=x+w/2,c=z-w/2,d=z+w/2;
    V tip=v(x,y+h,z);
    tri(v(b,y,c),v(b,y,d),tip,s);
    tri(v(a,y,d),v(b,y,d),tip,f);
}
/* Procedural 4-direction animation in world space. */
static void character(float x,float z) {
    static const float fx[4]={.7071f,-.7071f,-.7071f,.7071f};
    static const float fz[4]={.7071f,.7071f,-.7071f,-.7071f};
    float f=fx[facing], g=fz[facing], rx=g, rz=-f;
    float swing=moving ? sinf(walk_phase)*.16f : 0;
    float bob=moving ? fabsf(sinf(walk_phase))*.055f : (sinf(idle_phase)*.018f);
    /* Shadow, legs, torso, arms and head. */
    quad(v(x-.35f,.025f,z-.25f),v(x+.35f,.025f,z-.25f),
         v(x+.35f,.025f,z+.25f),v(x-.35f,.025f,z+.25f),color(92,96,66));
    for(int i=0;i<2;i++) {
        float side=i ? 1.f : -1.f;
        float lx=x+rx*side*.15f+f*swing*side;
        float lz=z+rz*side*.15f+g*swing*side;
        float lift=moving ? fmaxf(0,swing*side)*.45f : 0;
        cube(lx,lift,lz,.22f,.38f,.22f,color(60,82,108),color(37,55,77),color(48,69,93));
    }
    cube(x,.37f+bob,z,.52f,.46f,.38f,color(88,146,179),color(48,93,132),color(68,120,157));
    for(int i=0;i<2;i++) {
        float side=i ? 1.f : -1.f;
        float ax=x+rx*side*.33f-f*swing*side;
        float az=z+rz*side*.33f-g*swing*side;
        cube(ax,.39f+bob,az,.16f,.39f,.16f,color(88,146,179),color(48,93,132),color(68,120,157));
        cube(ax,.30f+bob,az,.15f,.12f,.15f,color(246,204,157),color(192,146,106),color(227,176,130));
    }
    cube(x,.83f+bob,z,.48f,.40f,.48f,color(246,204,157),color(192,146,106),color(227,176,130));
    cube(x,1.23f+bob,z,.52f,.14f,.52f,color(101,72,49),color(77,54,37),color(94,64,43));
    /* Face marker distinguishes front from back. */
    cube(x+f*.25f,.98f+bob,z+g*.25f,.12f,.10f,.12f,
         color(246,204,157),color(192,146,106),color(227,176,130));
}
/* A wandering guide in the first level. Dialogue is baked from UTF-8 data. */
static float npc_x=2.5f, npc_z=-1.0f;
static int npc_near=0, dialogue_open=0, dialogue_choice=0, dialogue_reply=0;
static int active_npc=0, near_npc=-1;
static int npc_talk_count[8]={0};
static float npc_world_x[8], npc_world_z[8];
static int npc_schedule_ready=0;
static int quest_status[8]={0}, quest_progress[8]={0}, near_quest=-1;
static int quest_rewarded[8]={0}, inventory[8]={0};
static int ending_choice=0, ending_finalized=0;
/* Per-quest state: unique pickups, parcel custody and camera evidence. */
static int quest_items[8][3]={{0}};
static int quest_carry[8]={0};
static int quest_photo[8]={0};
static int near_quest_slot=-1;
static int blocked(float x,float z);
/* NPCs follow three daily route legs: home -> morning stop -> afternoon stop -> home. */
static void npc_schedule_update(void) {
    const unsigned int day_frames=18000;
    unsigned int phase=frame_no%day_frames;
    int leg=(int)(phase/6000);
    float t=(float)(phase%6000)/6000.0f;
    for(int i=0;i<8;i++) {
        const StoryNpc *n=&story_npcs[i];
        float ax,az,bx,bz;
        if(leg==0) { ax=n->home_x; az=n->home_z; bx=n->morning_x; bz=n->morning_z; }
        else if(leg==1) { ax=n->morning_x; az=n->morning_z; bx=n->afternoon_x; bz=n->afternoon_z; }
        else { ax=n->afternoon_x; az=n->afternoon_z; bx=n->evening_x; bz=n->evening_z; }
        npc_world_x[i]=ax+(bx-ax)*t;
        npc_world_z[i]=az+(bz-az)*t;
    }
    npc_schedule_ready=1;
}
static void quest_target(int i,float *x,float *z) {
    static const float ox[8]={2.5f,-2.5f,0,0,1.8f,-1.8f,1.8f,-1.8f};
    static const float oz[8]={0,0,2.5f,-2.5f,1.8f,1.8f,-1.8f,-1.8f};
    *x=npc_world_x[i]+ox[0]; *z=npc_world_z[i]+oz[0];
    for(int k=0;k<8;k++) {
        float tx=npc_world_x[i]+ox[k], tz=npc_world_z[i]+oz[k];
        if(!blocked(tx,tz)) { *x=tx; *z=tz; return; }
    }
}
static int camera_find_target(float *tx,float *tz) {
    for(int i=0;i<8;i++) {
        if(story_npcs[i].map_id==level && quest_status[i]==1 &&
           side_quests[i].type==1 && !quest_photo[i]) {
            quest_target(i,tx,tz); return i;
        }
    }
    if(level>=2 && !mission_done) { *tx=0.0f; *tz=-8.0f; return 100+level; }
    for(int i=0;i<8;i++) if(story_npcs[i].map_id==level) {
        *tx=npc_world_x[i]; *tz=npc_world_z[i]; return i;
    }
    *tx=0.0f; *tz=-6.0f; return -1;
}
static int camera_measure(void) {
    float tx,tz;
    camera_target_id=camera_find_target(&tx,&tz);
    if(camera_target_id<0) return 0;
    float dx=tx-px, dz=tz-pz;
    static const float fx[4]={.7071f,-.7071f,-.7071f,.7071f};
    static const float fz[4]={.7071f,.7071f,-.7071f,-.7071f};
    float depth=dx*fx[facing]+dz*fz[facing];
    float side=dx*fz[facing]-dz*fx[facing];
    float dist=sqrtf(dx*dx+dz*dz);
    float half_frame=depth*(.48f/camera_zoom);
    if(depth<1.0f || dist>13.0f || dist<1.4f || fabsf(side)>half_frame) return 0;
    float center=1.0f-fabsf(side)/half_frame;
    float distance_fit=1.0f-fabsf(dist-5.5f)/7.0f;
    int score=(int)(center*65.0f+distance_fit*35.0f);
    if(score<0) score=0; if(score>100) score=100;
    return score;
}
static void camera_hud(void) {
    if(!camera_mode) return;
    int score=camera_measure();
    int valid=score>=55;
    u64 frame=valid ? color(90,235,145) : color(245,205,95);
    /* Viewfinder uses GS primitives only: no render target or extra texture VRAM. */
    gsKit_prim_sprite(gs,42,42,598,46,1,color(20,28,34));
    gsKit_prim_sprite(gs,42,434,598,438,1,color(20,28,34));
    gsKit_prim_sprite(gs,42,42,46,438,1,color(20,28,34));
    gsKit_prim_sprite(gs,594,42,598,438,1,color(20,28,34));
    gsKit_prim_sprite(gs,304,232,336,236,1,frame);
    gsKit_prim_sprite(gs,318,218,322,250,1,frame);
    gsKit_prim_sprite(gs,280,195,360,199,1,frame);
    gsKit_prim_sprite(gs,280,195,284,215,1,frame);
    gsKit_prim_sprite(gs,356,195,360,215,1,frame);
    gsKit_prim_sprite(gs,280,270,360,274,1,frame);
    gsKit_prim_sprite(gs,280,254,284,274,1,frame);
    gsKit_prim_sprite(gs,356,254,360,274,1,frame);
    gsKit_prim_sprite(gs,54,56,150,84,1,color(22,34,42));
    fps_digit(62,64,score/100,color(255,220,130));
    fps_digit(76,64,(score/10)%10,color(255,220,130));
    fps_digit(90,64,score%10,color(255,220,130));
    gsKit_prim_sprite(gs,490,56,580,84,1,color(22,34,42));
    fps_digit(510,64,(int)camera_zoom,color(120,220,255));
    fps_digit(528,64,album_count%10,color(120,235,160));
    gsKit_prim_sprite(gs,210,444,430,470,1,color(22,34,42));
    gsKit_prim_sprite(gs,valid ? 245:225,451,valid ? 395:415,463,1,frame);
}
static void quest_point(int i,int slot,float *x,float *z) {
    static const float ox[3]={2.5f,-2.5f,0.0f};
    static const float oz[3]={0.0f,0.0f,2.5f};
    *x=npc_world_x[i]+ox[slot%3];
    *z=npc_world_z[i]+oz[slot%3];
}
static int quest_photo_facing(int i) {
    float dx=npc_world_x[i]-px, dz=npc_world_z[i]-pz;
    float len=sqrtf(dx*dx+dz*dz);
    if(len<0.01f) return 0;
    static const float fx[4]={1.0f,-1.0f,-1.0f,1.0f};
    static const float fz[4]={1.0f,1.0f,-1.0f,-1.0f};
    return (fx[facing]*dx+fz[facing]*dz)/(len*1.41421356f)>0.45f;
}
static void npc_update(void) {
    near_npc=-1; near_quest=-1; near_quest_slot=-1;
    for(int i=0;i<8;i++) {
        if(story_npcs[i].map_id!=level) continue;
        float dx=px-npc_world_x[i], dz=pz-npc_world_z[i];
        if(dx*dx+dz*dz<2.0f) near_npc=i;
        if(quest_status[i]==1) {
            int type=side_quests[i].type;
            if(type==0) {
                for(int k=0;k<side_quests[i].target && k<3;k++) if(!quest_items[i][k]) {
                    float qx,qz; quest_point(i,k,&qx,&qz);
                    dx=px-qx; dz=pz-qz;
                    if(dx*dx+dz*dz<1.0f) { near_quest=i; near_quest_slot=k; break; }
                }
            } else if(type==1 && !quest_photo[i]) {
                float qx,qz; quest_target(i,&qx,&qz);
                dx=px-qx; dz=pz-qz;
                if(dx*dx+dz*dz<1.0f) { near_quest=i; near_quest_slot=0; }
            } else if(type==2) {
                if(!quest_carry[i]) {
                    float qx,qz; quest_point(i,0,&qx,&qz);
                    dx=px-qx; dz=pz-qz;
                    if(dx*dx+dz*dz<1.0f) { near_quest=i; near_quest_slot=0; }
                } else {
                    dx=px-npc_world_x[i]; dz=pz-npc_world_z[i];
                    if(dx*dx+dz*dz<1.0f) { near_quest=i; near_quest_slot=1; }
                }
            }
        }
    }
    npc_near=near_npc>=0;
}
static void quest_marker_draw(void) {
    for(int i=0;i<8;i++) {
        if(story_npcs[i].map_id!=level || quest_status[i]!=1) continue;
        int type=side_quests[i].type;
        int count=type==0 ? side_quests[i].target : 1;
        for(int k=0;k<count && k<3;k++) {
            if(type==0 && quest_items[i][k]) continue;
            if(type==2 && quest_carry[i]) continue;
            float qx,qz;
            if(type==0 || type==2) quest_point(i,k,&qx,&qz);
            else quest_target(i,&qx,&qz);
            P p=project(v(qx,1.45f,qz));
            if(p.x>-20 && p.x<660 && p.y>20 && p.y<450) {
                u64 gold=color(255,205,70);
                gsKit_prim_sprite(gs,p.x-7,p.y-7,p.x+7,p.y+7,1,gold);
                gsKit_prim_sprite(gs,p.x-3,p.y-12,p.x+3,p.y+12,1,color(255,245,190));
            }
        }
        if(type==2 && quest_carry[i]) {
            P p=project(v(npc_world_x[i],1.5f,npc_world_z[i]));
            gsKit_prim_sprite(gs,p.x-6,p.y-6,p.x+6,p.y+6,1,color(100,235,150));
        }
        break;
    }
}
static void npc_draw(float x,float z) {
    /* Reuse the four-direction rig; restore player state immediately. */
    int old_facing=facing, old_moving=moving;
    facing=cosf(frame_no*.012f)>0 ? 0 : 2;
    moving=!dialogue_open;
    character(x,z);
    cube(x,1.34f,z,.68f,.12f,.65f,color(218,183,105),color(157,112,61),color(191,145,77));
    facing=old_facing; moving=old_moving;
}
static void dialogue_text(int id,int x,int y,u64 ink) {
    if(id<0 || id>=STORY_TEXT_COUNT) return;
    for(unsigned int i=text_offsets[id];i<text_offsets[id+1];i++) {
        TextRun r=text_runs[i];
        gsKit_prim_sprite(gs,x+r.x,y+r.y,x+r.x+r.w,y+r.y+1,1,ink);
    }
}
static void dialogue_hud(void) {
    u64 white=color(242,245,238), gold=color(255,211,105);
    if(!dialogue_open) {
        if(npc_near) {
            gsKit_prim_sprite(gs,200,395,440,438,1,color(30,43,52));
            dialogue_text(8,220,400,white);
        }
        return;
    }
    gsKit_prim_sprite(gs,35,280,605,465,1,color(26,38,50));
    gsKit_prim_sprite(gs,40,285,600,288,1,gold);
    dialogue_text(story_npcs[active_npc].name,58,292,gold);
    if(dialogue_reply) {
        int line=quest_status[active_npc]==2 ? side_quests[active_npc].completion :
                 side_quests[active_npc].objective;
        dialogue_text(line,58,333,white);
        dialogue_text(10,58,410,gold);
    } else {
        int line=quest_status[active_npc]==0 ? story_npcs[active_npc].first :
                 quest_status[active_npc]==1 ? side_quests[active_npc].title :
                 story_npcs[active_npc].after_quest;
        dialogue_text(line,58,327,white);
        for(int i=0;i<2;i++) {
            if(i==dialogue_choice) gsKit_prim_sprite(gs,54,366+i*40,586,404+i*40,1,color(60,78,91));
            dialogue_text(dlg_choices[i],72,369+i*40,i==dialogue_choice ? gold : white);
        }
    }
}
/* Collision geometry matches the visible scene. */
static int blocked(float x,float z) {
    const float radius=.28f;
    if(level>=2) {
#if FX_WATER
        if(x>7.8f) return 1;
#endif
        for(int i=-4;i<=4;i++) {
            float tz=i*2.5f;
            if(fabsf(z-tz)<.16f+radius &&
               (fabsf(x-5)<.16f+radius || fabsf(x+5)<.16f+radius)) return 1;
        }
        return 0;
    }
    if(fabsf(x+2)<1+radius && fabsf(z-7)<1+radius) return 1;
    for(int i=-5;i<=5;i++) {
        float tz=i*2.5f, tx=4+(i*i%3);
        if(fabsf(z-tz)<.16f+radius &&
           (fabsf(x-tx)<.16f+radius || fabsf(x+tx)<.16f+radius)) return 1;
    }
    return 0;
}
static int at_door(float x,float z) {
    if(level!=1) return 0;
    float dx=x+2, dz=z-8.35f;
    return dx*dx+dz*dz < 1.25f*1.25f;
}
static Object objects[80]; static int count;
static void add(float x,float z,int type) { objects[count++]=(Object){x,z,type}; }
static void ground_tile(float x,float z) {
    V a=v(x,0,z), b=v(x+2,0,z), c=v(x+2,0,z+2), d=v(x,0,z+2);
    u64 white=lit(128,128,128);
    textured_tri(&ground,a,0,0,b,32,0,c,32,32,white);
    textured_tri(&ground,a,0,0,c,32,32,d,0,32,white);
}
/* Level 2: 4x4 chunks, 6 world units per chunk. */
#define CHUNK_SIZE 6
#define CHUNK_GRID 4
#define CHUNK_CACHE (CHUNK_GRID * CHUNK_GRID)
typedef struct { float x,z; int type; } MapObject;
typedef struct { int valid,cx,cz,age,n; MapObject obj[4]; } Chunk;
static Chunk cache[CHUNK_CACHE];
static int map_loaded=0, map_attempted=0;
static void load_map(void) {
    map_attempted=1;
    FILE *f=fopen("cdrom0:\\CHUNKS.BIN;1","rb");
    if(!f) f=fopen("host:CHUNKS.BIN","rb");
    if(!f) f=fopen("CHUNKS.BIN","rb");
    if(!f) return;
    for(int cz=0;cz<CHUNK_GRID;cz++) for(int cx=0;cx<CHUNK_GRID;cx++) {
        Chunk *c=&cache[cz*CHUNK_GRID+cx];
        int n=0;
        memset(c,0,sizeof(*c)); c->cx=cx; c->cz=cz;
        if(fread(&n,sizeof(int),1,f)!=1 || n<0 || n>4 ||
           fread(c->obj,sizeof(MapObject),4,f)!=4) {
            fclose(f); memset(cache,0,sizeof(cache)); return;
        }
        c->n=n; c->valid=1;
    }
    fclose(f); map_loaded=1;
}
static int chunk_visible(float x,float z) {
    P p=project(v(x+3,0,z+3));
    return p.x>-180 && p.x<820 && p.y>-120 && p.y<600;
}
/* Distance tint approximates atmospheric haze on low-poly objects. */
/* Camera-facing foliage silhouettes: screen-space billboards, no alpha overdraw. */
static void billboard_tree(float x,float z,float dist) {
    P p=project(v(x,0,z));
    float sway=wind*(dist<10 ? 4.f : 2.f);
    float h=dist<10 ? 94.f : 76.f, w=dist<10 ? 43.f : 33.f;
    gsKit_prim_sprite(gs,p.x-4,p.y-30,p.x+4,p.y,1,lit(105,75,48));
    u64 dark=lit(42,99,62), mid=lit(64,140,76), light=lit(112,177,92);
    screen_tri(p.x-w,p.y-22,p.x+w,p.y-22,p.x+sway,p.y-h,dark,mid,light);
    if(dist<10) screen_tri(p.x-w*.8f,p.y-44,p.x+w*.8f,p.y-44,p.x+sway*1.4f,p.y-h-12,mid,dark,light);
}
static void grass_patch(float x,float z) {
#if FX_GRASS
    P p=project(v(x,0,z));
    if(p.x< -15 || p.x>655 || p.y<0 || p.y>480) return;
    float w=wind*3;
    u64 base=lit(70,116,60), tip=lit(142,180,85);
    screen_tri(p.x-8,p.y,p.x-2,p.y,p.x-6+w,p.y-13,base,base,tip);
    screen_tri(p.x-2,p.y,p.x+4,p.y,p.x+3+w,p.y-17,base,base,tip);
    screen_tri(p.x+3,p.y,p.x+9,p.y,p.x+10+w,p.y-11,base,base,tip);
#endif
}
static void water_tile(float x,float z) {
#if FX_WATER
    V a=v(x,.035f,z), b=v(x+2,.035f,z);
    V c=v(x+2,.035f,z+2), d=v(x,.035f,z+2);
    float u=(frame_no/3)%32;
    u64 tint=lit(128,128,128);
    textured_tri(&water,a,u,0,b,u+32,0,c,u+32,32,tint);
    textured_tri(&water,a,u,0,c,u+32,32,d,u,32,tint);
#endif
}
static u64 fog_color(float dist,int r,int g,int b) {
    float t=(dist-8.0f)/12.0f;
    if(t<0) t=0; if(t>0.85f) t=0.85f;
    return lit((int)(r+(150-r)*t),(int)(g+(190-g)*t),(int)(b+(190-b)*t));
}
static void scene_two(void) {
    /* Small map: load all 16 records once, never seek during walking. */
    if(!map_attempted) load_map();
    u64 path=level==3 ? color(177,151,108) : color(204,185,143);
    int visible[CHUNK_GRID][CHUNK_GRID]={0};
    for(int cx=0;cx<CHUNK_GRID;cx++) for(int cz=0;cz<CHUNK_GRID;cz++) {
        float x=-12+cx*CHUNK_SIZE,z=-12+cz*CHUNK_SIZE;
        if(!chunk_visible(x,z)) continue;
        visible[cx][cz]=1;
        for(int dx=0;dx<CHUNK_SIZE;dx+=2) for(int dz=0;dz<CHUNK_SIZE;dz+=2) {
            P p=project(v(x+dx+1,0,z+dz+1));
            if(p.x>-50 && p.x<690 && p.y>-40 && p.y<520)
                ground_tile(x+dx,z+dz);
        }
    }
    quad(v(-1.5f,.01f,-12),v(1.5f,.01f,-12),v(1.5f,.01f,12),v(-1.5f,.01f,12),path);
#if FX_WATER
    for(int x=8;x<12;x+=2) for(int z=-12;z<12;z+=2) {
        P p=project(v(x+1,0,z+1));
        if(p.x>-50 && p.x<690 && p.y>-40 && p.y<520) water_tile(x,z);
    }
#endif
#if FX_GRASS
    for(int x=-10;x<8;x+=3) for(int z=-10;z<12;z+=3) {
        if(fabsf(x-px)+fabsf(z-pz)<7 && fabsf(x)>2) grass_patch(x,z);
    }
#endif
    count=0;
    for(int i=0;i<8;i++)
        if(story_npcs[i].map_id==level) add(npc_world_x[i],npc_world_z[i],9+i);
    for(int i=0;i<CHUNK_CACHE;i++) {
        Chunk *c=&cache[i];
        if(!c->valid || !visible[c->cx][c->cz]) continue;
        for(int j=0;j<c->n;j++) {
            MapObject o=c->obj[j];
            if(level==3 && o.type==2) { o.x=0; o.z=-8; }
            add(o.x,o.z,o.type);
        }
    }
    add(px,pz,0);
    for(int i=1;i<count;i++) {
        Object a=objects[i]; int j=i-1;
        while(j>=0 && objects[j].x+objects[j].z>a.x+a.z) { objects[j+1]=objects[j]; j--; }
        objects[j+1]=a;
    }
    for(int i=0;i<count;i++) {
        float x=objects[i].x,z=objects[i].z;
        float dist=fabsf(x-px)+fabsf(z-pz);
        P p=project(v(x,0,z));
        if(objects[i].type && (p.x< -90 || p.x>730 || p.y< -90 || p.y>570)) continue;
        if(objects[i].type==1) {
#if FX_BILLBOARDS
            billboard_tree(x,z,dist);
#else
            if(dist<7) {
                cube(x,0,z,.32f,1,.32f,fog_color(dist,130,92,60),fog_color(dist,96,67,45),fog_color(dist,115,78,48));
                pyramid(x,.8f,z,1.8f,1.8f,fog_color(dist,53,120,72),fog_color(dist,82,153,83));
                pyramid(x,1.7f,z,1.3f,1.3f,fog_color(dist,64,135,77),fog_color(dist,98,169,91));
            } else {
                pyramid(x,.5f,z,1.8f,2.4f,
                    dist>12 ? fog_color(dist,91,143,116) : fog_color(dist,53,120,72),
                    dist>16 ? fog_color(dist,119,163,130) : fog_color(dist,82,153,83));
            }
#endif
        } else if(objects[i].type==2) {
            cube(x,0,z,1.8f,.35f,1.8f,fog_color(dist,172,183,180),fog_color(dist,95,112,113),fog_color(dist,130,146,145));
            cube(x,.35f,z,.8f,1.4f,.8f,fog_color(dist,184,193,188),fog_color(dist,103,123,125),fog_color(dist,143,159,157));
            pyramid(x,1.75f,z,1.1f,.5f,fog_color(dist,94,135,140),fog_color(dist,144,181,182));
        } else if(objects[i].type>=9 && objects[i].type<17) npc_draw(x,z);
        else character(x,z);
    }
}
static void scene(void) {
    if(level>=2) { scene_two(); return; }
    u64 grass=color(111,174,104), path=color(211,184,130);
    for(int x=-24;x<24;x+=2) for(int z=-24;z<24;z+=2) {
        P p=project(v(x+1,0,z+1));
        if(p.x > -50 && p.x < 690 && p.y > -40 && p.y < 520)
            ground_tile(x,z);
    }
    quad(v(-1.4f,0.01f,-15),v(1.4f,0.01f,-15),v(1.4f,0.01f,15),v(-1.4f,0.01f,15),path);
    count=0;
    for(int i=-5;i<=5;i++) {
        add(-4-(i*i%3),i*2.5f,1);
        add(4+(i*i%3),i*2.5f,1);
    }
    add(-2,7,2);
    for(int i=0;i<8;i++)
        if(story_npcs[i].map_id==1) add(npc_world_x[i],npc_world_z[i],9+i);
    for(int i=0;i<3;i++) if(!collected[i]) add(item_x[i],item_z[i],3+i);
    add(px,pz,0);
    for(int i=1;i<count;i++) {
        Object a=objects[i]; int j=i-1;
        while(j>=0 && objects[j].x+objects[j].z>a.x+a.z) { objects[j+1]=objects[j]; j--; }
        objects[j+1]=a;
    }
    for(int i=0;i<count;i++) {
        float x=objects[i].x,z=objects[i].z;
        if(objects[i].type==1) {
            cube(x,0,z,.32f,1,.32f,color(130,92,60),color(96,67,45),color(115,78,48));
            pyramid(x,.8f,z,1.8f,1.8f,color(53,120,72),color(82,153,83));
            pyramid(x,1.7f,z,1.3f,1.3f,color(64,135,77),color(98,169,91));
        } else if(objects[i].type==2) {
            cube(x,0,z,2,1.5f,2,color(238,205,154),color(181,144,104),color(221,179,129));
            pyramid(x,1.5f,z,2.5f,1,color(151,74,53),color(195,99,66));
            cube(x,0,z+1.02f,.55f,1,.06f,door_open ? color(44,38,32) : color(107,76,54),color(90,60,43),door_open ? color(44,38,32) : color(116,80,51));
        } else if(objects[i].type>=9 && objects[i].type<17) {
            npc_draw(x,z);
        } else if(objects[i].type>=3) {
            float bob=.12f*sinf(idle_phase*2);
            cube(x,.08f+bob,z,.34f,.38f,.34f,color(255,226,116),color(185,116,39),color(236,173,62));
            pyramid(x,.46f+bob,z,.34f,.18f,color(211,142,42),color(255,216,91));
        } else {
            character(x,z);
        }
    }
}

/* Memory Card save: one versioned record, validated before restoring. */
typedef struct {
    unsigned int magic, version;
    int level, mission, count, items[3], photo, delivery, done;
    int quest_status[8], quest_progress[8], quest_items[8][3], quest_carry[8], quest_photo[8];
    float x,z;
    int album_count, album_last_score, album_last_target;
    int inventory[8], quest_rewarded[8], ending_choice, ending_finalized;
} SaveData;
static void notify(int id) { notice=id; notice_frames=150; }
static int mc_wait(void) { int cmd=0,result=-1; mcSync(0,&cmd,&result); return result; }
static void init_card(void) {
    SifLoadModule("rom0:MCMAN",0,NULL);
    SifLoadModule("rom0:MCSERV",0,NULL);
    mc_ready=mcInit(MC_TYPE_MC)>=0;
}
static int card_present(void) {
    if(!mc_ready) return 0;
    int type=0,freeb=0,format=0;
    if(mcGetInfo(0,0,&type,&freeb,&format)<0) return 0;
    int res=mc_wait();
    if(res==-1) {
        if(mcGetInfo(0,0,&type,&freeb,&format)<0) return 0;
        res=mc_wait();
    }
    return res>=0 && type==2 && format==1;
}
static void save_game(void) {
    if(!card_present()) { notify(5); return; }
    int r=mcMkDir(0,0,"/BESLES-00000QH");
    if(r>=0) mc_wait();
    int fd=mcOpen(0,0,"/BESLES-00000QH/PROGRESS",O_WRONLY|O_CREAT|O_TRUNC);
    if(fd<0) { notify(5); return; }
    fd=mc_wait();
    if(fd<0) { notify(5); return; }
    SaveData s={0};
    s.magic=0x51485331; s.version=5; s.level=level; s.mission=mission_index;
    s.count=item_count; for(int i=0;i<3;i++) s.items[i]=collected[i];
    s.photo=photo_taken; s.delivery=delivered; s.done=mission_done; s.x=px; s.z=pz;
    s.album_count=album_count; s.album_last_score=album_last_score; s.album_last_target=album_last_target;
    s.ending_choice=ending_choice; s.ending_finalized=ending_finalized;
    for(int i=0;i<8;i++) {
        s.inventory[i]=inventory[i]; s.quest_rewarded[i]=quest_rewarded[i];
        s.quest_status[i]=quest_status[i]; s.quest_progress[i]=quest_progress[i];
        s.quest_carry[i]=quest_carry[i]; s.quest_photo[i]=quest_photo[i];
        for(int k=0;k<3;k++) s.quest_items[i][k]=quest_items[i][k];
    }
    int ok=0;
    if(mcWrite(fd,&s,sizeof(s))>=0) ok=mc_wait()==sizeof(s);
    if(mcClose(fd)>=0) { if(mc_wait()<0) ok=0; } else ok=0;
    notify(ok ? 4 : 5);
}
static void load_game(void) {
    if(!card_present()) { notify(5); return; }
    int fd=mcOpen(0,0,"/BESLES-00000QH/PROGRESS",O_RDONLY);
    if(fd<0) { notify(5); return; }
    fd=mc_wait();
    if(fd<0) { notify(5); return; }
    SaveData s={0}; int ok=0, bytes=-1;
    if(mcRead(fd,&s,sizeof(s))>=0) bytes=mc_wait();
    if(mcClose(fd)>=0) mc_wait();
    /* Accept old v2 saves (without album metadata) as well as the new v3 layout. */
    if(bytes==(int)offsetof(SaveData,album_count) && s.version==2) ok=1;
    else if(bytes==(int)offsetof(SaveData,inventory) && s.version==3) ok=1;
    else if(bytes==(int)sizeof(s) && (s.version==4 || s.version==5)) ok=1;
    if(!ok || s.magic!=0x51485331 || (s.version<2 || s.version>4) || s.level<1 || s.level>5 ||
       s.mission<0 || s.mission>3 || s.count<0 || s.count>3 ||
       !isfinite(s.x) || !isfinite(s.z) || fabsf(s.x)>12 || fabsf(s.z)>12) { notify(5); return; }
    level=s.level; mission_index=s.mission; item_count=s.count;
    for(int i=0;i<3;i++) collected[i]=s.items[i]!=0;
    photo_taken=s.photo!=0; delivered=s.delivery!=0; mission_done=s.done!=0;
    for(int i=0;i<8;i++) {
        quest_status[i]=s.quest_status[i]>=0 && s.quest_status[i]<=2 ? s.quest_status[i] : 0;
        quest_progress[i]=s.quest_progress[i]>=0 && s.quest_progress[i]<=3 ? s.quest_progress[i] : 0;
        quest_carry[i]=s.quest_carry[i]!=0; quest_photo[i]=s.quest_photo[i]!=0;
        for(int k=0;k<3;k++) quest_items[i][k]=s.quest_items[i][k]!=0;
    }
    album_count=s.version>=3 ? s.album_count : 0;
    album_last_score=s.version>=3 ? s.album_last_score : 0;
    album_last_target=s.version>=3 ? s.album_last_target : -1;
    if(album_count<0 || album_count>4) album_count=0;
    if(album_last_target< -1 || album_last_target>107) album_last_target=-1;
    if(album_last_score<0 || album_last_score>100) album_last_score=0;
    for(int i=0;i<8;i++) {
        inventory[i]=s.version>=4 && s.inventory[i]>=0 && s.inventory[i]<=99 ? s.inventory[i] : 0;
        quest_rewarded[i]=s.version>=4 ? (s.quest_rewarded[i]!=0) : 0;
    }
    ending_choice=s.version>=4 && s.ending_choice>=0 && s.ending_choice<2 ? s.ending_choice : 0;
    ending_finalized=s.version>=4 ? (s.ending_finalized!=0) : 0;
    px=s.x; pz=s.z; near_item=-1; near_door=0; dialogue_open=0; journal=0; camera_mode=0;
    notify(6);
}
static int at_objective(void) {
    if(level<2) return 0;
    float dx=px, dz=pz+8;
    return dx*dx+dz*dz<2.25f;
}
static void next_map(void) {
    if(level>=5) return;
    level++;
    mission_index=level<=3 ? level-1 : 3;
    px=0; pz=8; facing=2; moving=0; traveled=0;
    mission_done=0; near_door=0; near_item=-1; npc_near=0;
    dialogue_open=0; arrival_frames=180;
}
static void journal_hud(void) {
    u64 white=color(242,245,238), gold=color(255,211,105);
    if(notice_frames>0) {
        gsKit_prim_sprite(gs,185,125,455,170,1,color(26,38,50));
        dialogue_text(UI_TEXT_START+notice,205,130,gold);
        --notice_frames;
    }
    if(!journal) return;
    gsKit_prim_sprite(gs,60,80,580,405,1,color(26,38,50));
    gsKit_prim_sprite(gs,65,85,575,89,1,gold);
    dialogue_text(UI_TEXT_START+journal-1,85,100,gold);
    if(journal==1) {
        for(int i=0;i<5;i++) {
            dialogue_text(story_chapters[i].title,105,135+i*48,
                          i+1>level ? color(105,110,115) : i+1==level ? gold : white);
            if(i+1<level || (i+1==level && mission_done))
                gsKit_prim_sprite(gs,520,139+i*48,535,151+i*48,1,color(70,195,110));
        }
        dialogue_text(story_chapters[level-1].clue,85,350,gold);
    } else if(journal==2) {
        /* Schematic map of the current 24x24 area. */
        gsKit_prim_sprite(gs,170,150,470,360,1,color(62,105,75));
        gsKit_prim_sprite(gs,300,150,340,360,1,color(190,166,115));
        int tx=320+(int)(px*12), ty=255+(int)(pz*8);
        gsKit_prim_sprite(gs,tx-5,ty-5,tx+5,ty+5,1,gold);
        gsKit_prim_sprite(gs,315,183,325,193,1,color(245,100,70));
    } else if(journal==3) {
        dialogue_text(missions[0].text,105,160,white);
        fps_digit(365,165,item_count, gold);
        if(photo_taken) dialogue_text(missions[1].text,105,220,white);
        if(delivered) dialogue_text(missions[2].text,105,280,white);
    } else if(journal==4) {
        for(int i=0;i<8;i++) {
            int y=125+i*29;
            int unlocked=side_quests[i].chapter_unlock<=level;
            dialogue_text(side_quests[i].title,88,y,
                !unlocked ? color(105,110,115) : quest_status[i]==2 ? color(115,220,145) : white);
            fps_digit(535,y+3,quest_progress[i]%10,gold);
            gsKit_prim_sprite(gs,548,y+2,561,y+14,1,
                quest_status[i]==2 ? color(70,195,110) :
                quest_status[i]==1 ? gold : color(75,85,95));
        }
        /* Compact photo album summary; saved as lightweight metadata, not VRAM images. */
        gsKit_prim_sprite(gs,82,365,558,378,1,color(65,82,92));
        fps_digit(96,365,album_count/10,color(120,235,160));
        fps_digit(110,365,album_count%10,color(120,235,160));
        fps_digit(150,365,album_last_score/100,color(255,220,130));
        fps_digit(164,365,(album_last_score/10)%10,color(255,220,130));
        fps_digit(178,365,album_last_score%10,color(255,220,130));
    } else if(journal==5) {
        for(int i=0;i<8;i++) {
            int y=125+i*30;
            dialogue_text(side_quests[i].reward_name,95,y,white);
            fps_digit(520,y+2,inventory[i]/10,gold);
            fps_digit(535,y+2,inventory[i]%10,gold);
        }
    } else if(journal==6) {
        dialogue_text(ending_choice_text[0],105,155,ending_choice==0 ? gold : white);
        dialogue_text(ending_choice_text[1],105,215,ending_choice==1 ? gold : white);
    } else if(journal==7) {
        dialogue_text(ending_result_text[ending_choice],90,165,gold);
    } else if(journal==8) {
        photo_album_draw(gs);
    }
    dialogue_text(UI_TEXT_START+9,85,385,white);
}

static void input(void) {
    struct padButtonStatus s;
    moving=0; idle_phase+=.045f;
    padreadok=0; pressed=0; action_pressed=0; read_result=-1;
    if(!padready) { npc_update(); return; }
    int state=padGetState(0,0);
    padstate=state;
    if(state==PAD_STATE_DISCONN) { analog_attempted=0; previous_buttons=0; }
    if(state!=PAD_STATE_STABLE && state!=PAD_STATE_FINDCTP1) return;
    if(state==PAD_STATE_STABLE && !analog_attempted) {
        int modes=padInfoMode(0,0,PAD_MODETABLE,-1);
        for(int i=0;i<modes;i++) {
            if(padInfoMode(0,0,PAD_MODETABLE,i)==PAD_TYPE_DUALSHOCK) {
                padSetMainMode(0,0,PAD_MMODE_DUALSHOCK,PAD_MMODE_UNLOCK);
                break;
            }
        }
        analog_attempted=1;
    }
    /* Read digital input first; do not block on analog mode negotiation. */
    memset(&s,0,sizeof(s));
    read_result=padRead(0,0,&s);
    if(read_result<=0) { npc_update(); return; }
    padreadok=1;
    unsigned int b=0xffff ^ s.btns;
    action_pressed=(b & PAD_CROSS) && !(previous_buttons & PAD_CROSS);
    unsigned int just=b & ~previous_buttons;
    previous_buttons=b;
    if(camera_mode) {
        if(just & PAD_CIRCLE) { camera_mode=0; return; }
        if(just & PAD_LEFT) facing=(facing+1)&3;
        if(just & PAD_RIGHT) facing=(facing+3)&3;
        if(just & PAD_L1) { camera_zoom-=.25f; if(camera_zoom<1.0f) camera_zoom=1.0f; }
        if(just & PAD_R1) { camera_zoom+=.25f; if(camera_zoom>3.0f) camera_zoom=3.0f; }
        if(just & PAD_CROSS) {
            int score=camera_measure();
            if(score>=55 && album_count<4 && !photo_request) {
                photo_request=1;
                photo_request_score=score;
                photo_request_target=camera_target_id;
            } else notify(7);
        }
        return;
    }
    if(just & PAD_R2) { camera_mode=1; camera_zoom=1.0f; journal=0; camera_measure(); return; }
    if(just & PAD_START) { journal=journal ? 0 : 1; return; }
    if(just & PAD_TRIANGLE) { journal=journal==2 ? 0 : 2; return; }
    if(just & PAD_SQUARE) { journal=journal==3 ? 0 : 3; return; }
    if(just & PAD_L2) { journal=journal==4 ? 5 : journal==5 ? 0 : 4; return; }
    if(journal) {
        if(journal==8) {
            if(just & PAD_CIRCLE) journal=4;
            else if((just & PAD_L1) && album_count>0) {
                album_view_index=(album_view_index+album_count-1)%album_count;
                if(!photo_album_load(gs,album_view_index)) notify(5);
            } else if((just & PAD_R1) && album_count>0) {
                album_view_index=(album_view_index+1)%album_count;
                if(!photo_album_load(gs,album_view_index)) notify(5);
            }
            return;
        }
        if(journal==6) {
            if(just & (PAD_LEFT|PAD_RIGHT|PAD_UP|PAD_DOWN)) ending_choice=1-ending_choice;
            else if(just & PAD_CROSS) { ending_finalized=1; journal=7; }
            else if(just & PAD_CIRCLE) journal=0;
            return;
        }
        if(journal==7) { if(just & PAD_CIRCLE) journal=0; return; }
        if(just & PAD_CIRCLE) journal=0;
        else if(just & PAD_L1) save_game();
        else if(just & PAD_R1) load_game();
        else if(just & PAD_CROSS && journal==4 && album_count>0) {
            album_view_index=0;
            if(photo_album_load(gs,album_view_index)) journal=8;
            else notify(5);
        }
        return;
    }
    if(dialogue_open) {
        if(dialogue_reply) {
            if(just & (PAD_CROSS|PAD_CIRCLE)) { dialogue_open=0; dialogue_reply=0; }
        } else {
            if(just & (PAD_UP|PAD_DOWN)) dialogue_choice=1-dialogue_choice;
            if(just & PAD_CIRCLE) dialogue_open=0;
            else if(just & PAD_CROSS) {
                if(dialogue_choice==1) dialogue_open=0;
                else {
                    if(quest_status[active_npc]==0) quest_status[active_npc]=1;
                    else if(quest_status[active_npc]==1 &&
                            quest_progress[active_npc]>=side_quests[active_npc].target) {
                        quest_status[active_npc]=2;
                        if(!quest_rewarded[active_npc]) {
                            int reward=side_quests[active_npc].reward_item;
                            if(reward>=0 && reward<8 && inventory[reward]<99) inventory[reward]++;
                            quest_rewarded[active_npc]=1;
                        }
                    }
                    npc_talk_count[active_npc]++;
                    dialogue_reply=1;
                }
            }
        }
        return;
    }
    pressed=(b & (PAD_UP|PAD_DOWN|PAD_LEFT|PAD_RIGHT)) != 0;
    float dx=0,dz=0;
    if(b & PAD_UP) { dx-=1; dz-=1; }
    if(b & PAD_DOWN) { dx+=1; dz+=1; }
    if(b & PAD_RIGHT) { dx+=1; dz-=1; }
    if(b & PAD_LEFT) { dx-=1; dz+=1; }
    float ax=(int)s.ljoy_h-128, ay=(int)s.ljoy_v-128;
    if(((s.mode >> 4)==7 || s.mode==7) && (fabsf(ax)>24 || fabsf(ay)>24)) { dx+=(ax+ay)/100; dz+=(-ax+ay)/100; }
    float len=sqrtf(dx*dx+dz*dz);
    if(len>0) {
        pressed=1;
        moving=1;
        walk_phase+=.22f;
        float screen_x=dx-dz, screen_y=dx+dz;
        if(fabsf(screen_x)>fabsf(screen_y)) facing=screen_x>0 ? 3 : 1;
        else facing=screen_y>0 ? 0 : 2;
        float oldx=px, oldz=pz;
        float nx=px+dx/len*.07f, nz=pz+dz/len*.07f;
        if(!blocked(nx,pz)) px=nx;
        if(!blocked(px,nz)) pz=nz;
        moving=(px!=oldx || pz!=oldz);
        float moved=sqrtf((px-oldx)*(px-oldx)+(pz-oldz)*(pz-oldz));
        traveled+=moved; if(traveled>10) traveled=0;
        footstep_distance+=moved;
        if(footstep_distance>=1.25f) {
            int surface=(level==3 || level>=4) ? AUDIO_SURFACE_STONE :
                        (fabsf(px)<1.8f ? AUDIO_SURFACE_DIRT : AUDIO_SURFACE_GRASS);
            audio_footstep(surface);
            footstep_distance=0;
        }
        if(px>12) px=12; if(px< -12) px=-12;
        if(pz>12) pz=12; if(pz< -12) pz=-12;
    }
    near_door=at_door(px,pz);
    near_item=-1;
    for(int i=0;level==1 && i<3;i++) {
        float dx=px-item_x[i], dz=pz-item_z[i];
        if(!collected[i] && dx*dx+dz*dz<1.0f) { near_item=i; break; }
    }
    npc_update();
    if(action_pressed && near_quest>=0 && side_quests[near_quest].type==2 && near_quest_slot==1) {
        int qi=near_quest;
        quest_carry[qi]=0; quest_progress[qi]=side_quests[qi].target;
        notify(3); near_quest=-1;
    } else if(action_pressed && near_quest>=0 && side_quests[near_quest].type==0) {
        int qi=near_quest, slot=near_quest_slot;
        if(slot>=0 && slot<3 && !quest_items[qi][slot]) {
            quest_items[qi][slot]=1; quest_progress[qi]++;
            if(quest_progress[qi]>=side_quests[qi].target) notify(3);
        }
        near_quest=-1;
    } else if(action_pressed && near_quest>=0 && side_quests[near_quest].type==1) {
        /* Photo quests must be completed through the dedicated camera mode. */
        near_quest=-1;
    } else if(action_pressed && near_quest>=0 && side_quests[near_quest].type==2 && near_quest_slot==0) {
        int qi=near_quest;
        quest_carry[qi]=1; notify(8); near_quest=-1;
    } else if(action_pressed && npc_near) {
        active_npc=near_npc;
        dialogue_open=1; dialogue_choice=0; dialogue_reply=0; moving=0;
    } else if(action_pressed && near_item>=0) {
        collected[near_item]=1; item_count++; near_item=-1;
    } else if(action_pressed && level>=2 && !mission_done && at_objective()) {
        if(level==2) { notify(8); } /* Level 2 requires a scored camera capture. */
        else { delivered=1; mission_done=1; }
    } else if(action_pressed && level==5 && mission_done && !ending_finalized) {
        journal=6; ending_choice=0;
    } else if(action_pressed && level>=2 && mission_done) {
        next_map();
    } else if(action_pressed && near_door) {
        if(mission_done) {
            next_map(); door_open=0;
        } else {
            door_open=!door_open;
            if(item_count==3) mission_done=1;
        }
    }
}
int main(void) {
    SifInitRpc(0);
    sio_result=SifLoadModule("rom0:SIO2MAN",0,NULL);
    padmod_result=SifLoadModule("rom0:PADMAN",0,NULL);
    init_result=padInit(0);
    padready=padPortOpen(0,0,padbuf);
    cdInit(CDVD_INIT_INIT);
    load_map(); /* Read map data before the music thread starts using the disc. */
    audio_status=audio_init(); /* Audio failure is non-fatal; gameplay remains available. */
    init_card();
    gs=gsKit_init_global();
    if(!gs) return 1;
    gs->Mode=GS_MODE_NTSC; gs->Interlace=GS_INTERLACED; gs->Field=GS_FIELD;
    gs->DoubleBuffering=GS_SETTING_ON; gs->ZBuffering=GS_SETTING_OFF;
    dmaKit_init(D_CTRL_RELE_OFF,D_CTRL_MFD_OFF,D_CTRL_STS_UNSPEC,
                D_CTRL_STD_OFF,D_CTRL_RCYC_8,1 << DMA_CHANNEL_GIF);
    dmaKit_chan_init(DMA_CHANNEL_GIF);
    gsKit_init_screen(gs); init_ground(); gsKit_mode_switch(gs,GS_ONESHOT);
    while(1) {
        fps_sample();
        ++frame_no;
        wind=sinf(frame_no*.035f);
#if FX_DAY_NIGHT
        daylight=.5f+.5f*cosf(frame_no*.000349066f);
#endif
        audio_set_world(level,px,pz,daylight);
        npc_schedule_update();
        input();
        gsKit_clear(gs,lit(110,175,210));
        sky();
        scene();
        /* Flush only the world scene, then read the actual GS framebuffer before HUD overlays. */
        if(photo_request) {
            photo_request=0;
            gsKit_queue_exec(gs);
            if(photo_capture_to_mc(gs,album_count)) {
                album_count++;
                album_last_score=photo_request_score;
                album_last_target=photo_request_target;
                if(photo_request_target>=0 && photo_request_target<8 &&
                   side_quests[photo_request_target].type==1) {
                    int qi=photo_request_target;
                    if(quest_progress[qi]<side_quests[qi].target) quest_progress[qi]++;
                    quest_photo[qi]=quest_progress[qi]>=side_quests[qi].target;
                } else if(photo_request_target==102 && level==2) {
                    photo_taken=1; mission_done=1;
                }
                flash_frames=5;
                save_game();
            } else {
                notify(5);
            }
        }
        quest_marker_draw();
        camera_hud();
        /* Debug HUD: red = no pad, yellow = waiting, green = readable;
           white = movement input, blue bar = accumulated movement. */
        u64 status= !padready ? color(220,50,50) :
                    !padreadok ? color(240,190,40) : color(50,210,90);
        gsKit_prim_sprite(gs,12,12,42,42,1,status);
        gsKit_prim_sprite(gs,48,12,78,42,1,pressed ? color(255,255,255) : color(55,65,75));
        gsKit_prim_sprite(gs,12,48,212,58,1,color(45,55,65));
        if(traveled>0) gsKit_prim_sprite(gs,12,48,12+traveled*20,58,1,color(70,155,255));
        /* Four bits, left to right (1,2,4,8): pad state.
           Second row: padRead result (positive only).
           Third row: module/init success indicators. */
        for(int i=0;i<4;i++) {
            gsKit_prim_sprite(gs,12+i*18,64,26+i*18,78,1,
                (padstate & (1<<i)) ? color(255,255,255) : color(55,65,75));
            gsKit_prim_sprite(gs,12+i*18,84,26+i*18,98,1,
                (read_result>0 && (read_result & (1<<i))) ? color(255,255,255) : color(55,65,75));
        }
        gsKit_prim_sprite(gs,12,104,26,118,1,sio_result>=0 ? color(50,210,90) : color(220,50,50));
        gsKit_prim_sprite(gs,30,104,44,118,1,padmod_result>=0 ? color(50,210,90) : color(220,50,50));
        gsKit_prim_sprite(gs,48,104,62,118,1,init_result>0 ? color(50,210,90) : color(220,50,50));
        gsKit_prim_sprite(gs,66,104,80,118,1,audio_status ? color(50,210,90) : color(220,50,50));
        gsKit_prim_sprite(gs,84,104,98,118,1,mc_ready ? color(50,210,90) : color(220,50,50));
        /* Door interaction HUD: white cross button and proximity indicator. */
        /* Mission progress: three gold slots, green on completion. */
        if(level==1) {
        gsKit_prim_sprite(gs,430,12,628,48,1,color(35,45,54));
        for(int i=0;i<3;i++) {
            gsKit_prim_sprite(gs,444+i*48,19,480+i*48,41,1,
                collected[i] ? color(245,188,62) : color(75,85,95));
        }
        if(mission_done) {
            gsKit_prim_sprite(gs,195,58,445,120,1,color(25,82,57));
            gsKit_prim_sprite(gs,199,62,441,116,1,color(35,135,75));
            hud_text(215,68,"MISSION COMPLETE",2,color(235,255,235));
            hud_text(302,90,"3/3",2,color(255,222,115));
        }
        }
        if(near_door || near_item>=0 || npc_near || near_quest>=0) {
            gsKit_prim_sprite(gs,225,400,415,442,1,color(35,45,54));
            gsKit_prim_sprite(gs,237,407,267,435,1,color(75,145,225));
            u64 white=color(255,255,255);
            gsKit_prim_sprite(gs,243,413,247,417,1,white);
            gsKit_prim_sprite(gs,247,417,251,421,1,white);
            gsKit_prim_sprite(gs,251,421,255,425,1,white);
            gsKit_prim_sprite(gs,255,425,259,429,1,white);
            gsKit_prim_sprite(gs,255,413,259,417,1,white);
            gsKit_prim_sprite(gs,251,417,255,421,1,white);
            gsKit_prim_sprite(gs,247,421,251,425,1,white);
            gsKit_prim_sprite(gs,243,425,247,429,1,white);
            gsKit_prim_sprite(gs,282,411,397,431,1,near_item>=0 ? color(245,188,62) : door_open ? color(70,195,110) : color(220,170,80));
        }
        dialogue_hud();
        if(near_quest>=0 && quest_status[near_quest]==1 && !dialogue_open && !journal) {
            gsKit_prim_sprite(gs,75,350,565,445,1,color(26,38,50));
            dialogue_text(side_quests[near_quest].objective,92,360,color(245,245,235));
            int qt=side_quests[near_quest].type;
            if(qt==0) dialogue_text(UI_TEXT_START+7,92,390,color(255,211,105));
            else if(qt==1) dialogue_text(UI_TEXT_START+7,92,390,quest_photo_facing(near_quest) ? color(120,240,160) : color(255,211,105));
            else dialogue_text(UI_TEXT_START+7,92,390,quest_carry[near_quest] ? color(120,240,160) : color(255,211,105));
            fps_digit(510,408,quest_progress[near_quest]%10,color(255,211,105));
        }
        if(level>=2 && arrival_frames>0) {
            gsKit_prim_sprite(gs,180,58,460,100,1,color(25,48,57));
            hud_text(232,72,"LEVEL",2,color(235,245,235));
            fps_digit(310,72,level,color(255,220,120));
            --arrival_frames;
        }
        if(flash_frames>0) { gsKit_prim_sprite(gs,0,0,640,480,1,color(255,255,255)); --flash_frames; }
        if(level>=2 && mission_done && !journal) {
            gsKit_prim_sprite(gs,195,58,445,120,1,color(35,135,75));
            hud_text(215,68,"MISSION COMPLETE",2,color(235,255,235));
        }
        if(level>=2 && at_objective() && !mission_done && !journal) {
            gsKit_prim_sprite(gs,180,400,460,445,1,color(26,38,50));
            dialogue_text(UI_TEXT_START+7,205,405,color(255,211,105));
        }
        journal_hud();
        fps_hud();
        gsKit_queue_exec(gs); gsKit_sync_flip(gs);
    }
    return 0;
}
