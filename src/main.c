#include <gsKit.h>
#include <dmaKit.h>
#include <kernel.h>
#include <sifrpc.h>
#include <loadfile.h>
#include <libpad.h>
#include <math.h>
#include <string.h>
#include <stdio.h>
#include <libcdvd.h>
#include "ground_texture.h"

typedef struct { float x,y,z; } V;
typedef struct { float x,y; } P;
typedef struct { float x,z; int type; } Object;
static GSGLOBAL *gs;
static GSTEXTURE ground;
static u32 ground_pixels[32*32] __attribute__((aligned(128)));
static void init_ground(void) {
    memset(&ground,0,sizeof(ground));
    for(int i=0;i<32*32;i++) {
        int idx=(i&1) ? (ground_packed[i/2]&15) : (ground_packed[i/2]>>4);
        const unsigned char *c=&ground_palette[idx*3];
        ground_pixels[i]=(u32)GS_SETREG_RGBAQ(c[0],c[1],c[2],0x80,0);
    }
    ground.Width=32; ground.Height=32; ground.PSM=GS_PSM_CT32;
    ground.Mem=ground_pixels; ground.Filter=GS_FILTER_NEAREST;
    ground.Vram=gsKit_vram_alloc(gs,gsKit_texture_size(32,32,GS_PSM_CT32),GSKIT_ALLOC_USERBUFFER);
    gsKit_texture_upload(gs,&ground);
}
static float px=0, pz=0;
static int facing=0, moving=0; /* 0 down, 1 left, 2 up, 3 right */
static float walk_phase=0, idle_phase=0;
static unsigned char padbuf[256] __attribute__((aligned(64)));
static int padready=0, analog_requested=0, padstate=0, padreadok=0, pressed=0;
static float traveled=0;
static int near_door=0, door_open=0, action_pressed=0;
static int level=1;
static const float item_x[3]={-1.0f,1.0f,-1.0f};
static const float item_z[3]={-5.0f,0.5f,4.0f};
static int collected[3]={0,0,0}, item_count=0, near_item=-1, mission_done=0;
static unsigned int previous_buttons=0;
static int analog_attempted=0;
static int read_result=-1, sio_result=-1, padmod_result=-1, init_result=-1;
static u64 color(int r,int g,int b) { return GS_SETREG_RGBAQ(r,g,b,0x80,0); }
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
    {1,2,2,4,8,8,16}         /* / */
};
static void hud_text(int x,int y,const char *s,int scale,u64 ink) {
    const char *alphabet="MONSICPLET3/";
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
static P project(V v) {
    float x=v.x-px, z=v.z-pz;
    P p={320+(x-z)*24, 282+(x+z)*12-v.y*34};
    return p;
}
static void tri(V a,V b,V c,u64 col) {
    P p=project(a),q=project(b),r=project(c);
    gsKit_prim_triangle(gs,p.x,p.y,q.x,q.y,r.x,r.y,1,col);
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
/* Collision geometry matches the visible scene. */
static int blocked(float x,float z) {
    const float radius=.28f;
    if(level==2) {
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
static Object objects[64]; static int count;
static void add(float x,float z,int type) { objects[count++]=(Object){x,z,type}; }
static void ground_tile(float x,float z) {
    P a=project(v(x,0,z)), b=project(v(x+2,0,z));
    P c=project(v(x+2,0,z+2)), d=project(v(x,0,z+2));
    u64 white=GS_SETREG_RGBAQ(128,128,128,128,0);
    gsKit_prim_triangle_texture(gs,&ground,a.x,a.y,0,0,b.x,b.y,32,0,c.x,c.y,32,32,1,white);
    gsKit_prim_triangle_texture(gs,&ground,a.x,a.y,0,0,c.x,c.y,32,32,d.x,d.y,0,32,1,white);
}
/* Level 2: 4x4 chunks, 6 world units per chunk. */
#define CHUNK_SIZE 6
#define CHUNK_GRID 4
#define CHUNK_CACHE 9
typedef struct { float x,z; int type; } MapObject;
typedef struct { int valid,cx,cz,age,n; MapObject obj[4]; } Chunk;
static Chunk cache[CHUNK_CACHE];
static int tick;
static FILE *mapfile;
static void open_map(void) {
    mapfile=fopen("cdrom0:\\CHUNKS.BIN;1","rb");
    if(!mapfile) mapfile=fopen("host:CHUNKS.BIN","rb");
    if(!mapfile) mapfile=fopen("CHUNKS.BIN","rb");
}
static int chunk_visible(float x,float z) {
    P p=project(v(x+3,0,z+3));
    return p.x>-180 && p.x<820 && p.y>-120 && p.y<600;
}
/* Fixed-size records: 16 chunks, each with up to 4 objects. */
static int chunk_touch(int cx,int cz) {
    int oldest=0;
    for(int i=0;i<CHUNK_CACHE;i++) {
        if(cache[i].valid && cache[i].cx==cx && cache[i].cz==cz) {
            cache[i].age=tick; return i;
        }
        if(!cache[i].valid || (cache[oldest].valid && cache[i].age<cache[oldest].age)) oldest=i;
    }
    Chunk *c=&cache[oldest];
    memset(c,0,sizeof(*c)); c->cx=cx; c->cz=cz; c->age=tick;
    if(!mapfile) open_map();
    int n=0;
    if(mapfile && fseek(mapfile,(cz*CHUNK_GRID+cx)*sizeof(int)*13,SEEK_SET)==0 &&
       fread(&n,sizeof(int),1,mapfile)==1 && n>=0 && n<=4 &&
       fread(c->obj,sizeof(MapObject),4,mapfile)==4) {
        c->n=n; c->valid=1;
    }
    return oldest;
}
/* Distance tint approximates atmospheric haze on low-poly objects. */
static u64 fog_color(float dist,int r,int g,int b) {
    float t=(dist-8.0f)/12.0f;
    if(t<0) t=0; if(t>0.85f) t=0.85f;
    return color((int)(r+(150-r)*t),(int)(g+(190-g)*t),(int)(b+(190-b)*t));
}
static void scene_two(void) {
    ++tick;
    int pcx=(int)floorf((px+12)/CHUNK_SIZE), pcz=(int)floorf((pz+12)/CHUNK_SIZE);
    /* Preload immediate neighbors; no scene transition or loading screen. */
    for(int cx=pcx-1;cx<=pcx+1;cx++) for(int cz=pcz-1;cz<=pcz+1;cz++)
        if(cx>=0 && cx<CHUNK_GRID && cz>=0 && cz<CHUNK_GRID) chunk_touch(cx,cz);
    u64 path=color(204,185,143);
    int visible[CHUNK_GRID][CHUNK_GRID]={0};
    for(int cx=0;cx<CHUNK_GRID;cx++) for(int cz=0;cz<CHUNK_GRID;cz++) {
        float x=-12+cx*CHUNK_SIZE,z=-12+cz*CHUNK_SIZE;
        if(!chunk_visible(x,z)) continue;
        visible[cx][cz]=1;
        chunk_touch(cx,cz);
        for(int dx=0;dx<CHUNK_SIZE;dx+=2) for(int dz=0;dz<CHUNK_SIZE;dz+=2) {
            P p=project(v(x+dx+1,0,z+dz+1));
            if(p.x>-50 && p.x<690 && p.y>-40 && p.y<520)
                ground_tile(x+dx,z+dz);
        }
    }
    quad(v(-1.5f,.01f,-12),v(1.5f,.01f,-12),v(1.5f,.01f,12),v(-1.5f,.01f,12),path);
    count=0;
    for(int i=0;i<CHUNK_CACHE;i++) {
        Chunk *c=&cache[i];
        if(!c->valid || !visible[c->cx][c->cz]) continue;
        for(int j=0;j<c->n;j++) add(c->obj[j].x,c->obj[j].z,c->obj[j].type);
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
            if(dist<10) {
                cube(x,0,z,.32f,1,.32f,fog_color(dist,130,92,60),fog_color(dist,96,67,45),fog_color(dist,115,78,48));
                pyramid(x,.8f,z,1.8f,1.8f,fog_color(dist,53,120,72),fog_color(dist,82,153,83));
                pyramid(x,1.7f,z,1.3f,1.3f,fog_color(dist,64,135,77),fog_color(dist,98,169,91));
            } else {
                pyramid(x,.5f,z,1.8f,2.4f,
                    dist>16 ? fog_color(dist,91,143,116) : fog_color(dist,53,120,72),
                    dist>16 ? fog_color(dist,119,163,130) : fog_color(dist,82,153,83));
            }
        } else if(objects[i].type==2) {
            cube(x,0,z,1.8f,.35f,1.8f,fog_color(dist,172,183,180),fog_color(dist,95,112,113),fog_color(dist,130,146,145));
            cube(x,.35f,z,.8f,1.4f,.8f,fog_color(dist,184,193,188),fog_color(dist,103,123,125),fog_color(dist,143,159,157));
            pyramid(x,1.75f,z,1.1f,.5f,fog_color(dist,94,135,140),fog_color(dist,144,181,182));
        } else character(x,z);
    }
}
static void scene(void) {
    if(level==2) { scene_two(); return; }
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
        } else if(objects[i].type>=3) {
            float bob=.12f*sinf(idle_phase*2);
            cube(x,.08f+bob,z,.34f,.38f,.34f,color(255,226,116),color(185,116,39),color(236,173,62));
            pyramid(x,.46f+bob,z,.34f,.18f,color(211,142,42),color(255,216,91));
        } else {
            character(x,z);
        }
    }
}
static void input(void) {
    struct padButtonStatus s;
    moving=0; idle_phase+=.045f;
    padreadok=0; pressed=0; action_pressed=0; read_result=-1;
    if(!padready) return;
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
    if(read_result<=0) return;
    padreadok=1;
    unsigned int b=0xffff ^ s.btns;
    action_pressed=(b & PAD_CROSS) && !(previous_buttons & PAD_CROSS);
    previous_buttons=b;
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
        traveled+=sqrtf((px-oldx)*(px-oldx)+(pz-oldz)*(pz-oldz)); if(traveled>10) traveled=0;
        if(px>12) px=12; if(px< -12) px=-12;
        if(pz>12) pz=12; if(pz< -12) pz=-12;
    }
    near_door=at_door(px,pz);
    near_item=-1;
    for(int i=0;i<3;i++) {
        float dx=px-item_x[i], dz=pz-item_z[i];
        if(!collected[i] && dx*dx+dz*dz<1.0f) { near_item=i; break; }
    }
    if(action_pressed && near_item>=0) {
        collected[near_item]=1; item_count++; near_item=-1;
    } else if(action_pressed && near_door) {
        if(mission_done) {
            level=2; px=0; pz=8; facing=2;
            near_door=0; near_item=-1; door_open=0; mission_done=0;
            moving=0; traveled=0;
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
    gs=gsKit_init_global();
    if(!gs) return 1;
    gs->Mode=GS_MODE_NTSC; gs->Interlace=GS_INTERLACED; gs->Field=GS_FIELD;
    gs->DoubleBuffering=GS_SETTING_ON; gs->ZBuffering=GS_SETTING_OFF;
    dmaKit_init(D_CTRL_RELE_OFF,D_CTRL_MFD_OFF,D_CTRL_STS_UNSPEC,
                D_CTRL_STD_OFF,D_CTRL_RCYC_8,1 << DMA_CHANNEL_GIF);
    dmaKit_chan_init(DMA_CHANNEL_GIF);
    gsKit_init_screen(gs); init_ground(); gsKit_mode_switch(gs,GS_ONESHOT);
    while(1) {
        input();
        gsKit_clear(gs,color(110,175,210));
        scene();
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
        if(near_door || near_item>=0) {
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
        gsKit_queue_exec(gs); gsKit_sync_flip(gs);
    }
    return 0;
}
