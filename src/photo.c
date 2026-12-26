#include "photo.h"

#include <kernel.h>
#include <libmc.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>

#define PHOTO_WIDTH 320
#define PHOTO_HEIGHT 224
#define SOURCE_WIDTH 640
#define SOURCE_HEIGHT 448
#define PHOTO_PATH "/BESLES-00000QH/PHOTO%02d.TGA"
#define PHOTO_HEADER_SIZE 18
#define PHOTO_DATA_SIZE (PHOTO_WIDTH * PHOTO_HEIGHT * 3)
#define PHOTO_FILE_SIZE (PHOTO_HEADER_SIZE + PHOTO_DATA_SIZE)

#define PHOTO_GIF_AD 0x0e
#define PHOTO_GIFTAG(NLOOP,EOP,PRE,PRIM,FLG,NREG) \
    (((u64)(NLOOP) << 0) | ((u64)(EOP) << 15) | ((u64)(PRE) << 46) | \
     ((u64)(PRIM) << 47) | ((u64)(FLG) << 58) | ((u64)(NREG) << 60))
#define PHOTO_BITBLTBUF(sbp,sbw,spsm,dbp,dbw,dpsm) \
    ((u64)(sbp) | ((u64)(sbw) << 16) | ((u64)(spsm) << 24) | \
     ((u64)(dbp) << 32) | ((u64)(dbw) << 48) | ((u64)(dpsm) << 56))
#define PHOTO_TRXPOS(ssax,ssay,dsax,dsay,dir) \
    ((u64)(ssax) | ((u64)(ssay) << 16) | ((u64)(dsax) << 32) | \
     ((u64)(dsay) << 48) | ((u64)(dir) << 59))
#define PHOTO_TRXREG(w,h) ((u64)(w) | ((u64)(h) << 32))

#define PHOTO_DMA1_CHCR ((volatile u32 *)0x10009000)
#define PHOTO_DMA1_MADR ((volatile u32 *)0x10009010)
#define PHOTO_DMA1_QWC  ((volatile u32 *)0x10009020)
#define PHOTO_GS_CSR    ((volatile u64 *)0x12001000)
#define PHOTO_GS_BUSDIR ((volatile u64 *)0x12001040)
#define PHOTO_VIF1_STAT ((volatile u32 *)0x10003c00)
#define PHOTO_VIF1_FIFO ((volatile u128 *)0x10005000)
#define PHOTO_VIF1_FDR  (1u << 23)
#define PHOTO_CSR_FINISH (1u << 1)
#define PHOTO_VIF1_MSKPATH3(mask) ((u32)(mask) | (0x06u << 24))
#define PHOTO_VIF1_NOP 0u
#define PHOTO_VIF1_FLUSHA (0x13u << 24)
#define PHOTO_VIF1_DIRECT(count) ((u32)(count) | (0x50u << 24))

static u32 capture_rows[SOURCE_WIDTH * 2] __attribute__((aligned(128)));
static u8 photo_file[PHOTO_FILE_SIZE] __attribute__((aligned(128)));
static u32 album_pixels[PHOTO_WIDTH * PHOTO_HEIGHT] __attribute__((aligned(128)));
static GSTEXTURE album_texture;
static int album_texture_ready = 0;
static int album_loaded = 0;
static int album_loaded_slot = -1;

static int mc_wait_result(void) {
    int command = 0, result = -1;
    mcSync(0, &command, &result);
    return result;
}

static int photo_card_present(void) {
    int type = 0, free_clusters = 0, formatted = 0;
    if (mcGetInfo(0, 0, &type, &free_clusters, &formatted) < 0)
        return 0;
    int result = mc_wait_result();
    if (result == -1) {
        if (mcGetInfo(0, 0, &type, &free_clusters, &formatted) < 0)
            return 0;
        result = mc_wait_result();
    }
    return result >= 0 && type == 2 && formatted == 1;
}

/* PS2 GS local-to-host transfer, based on the PS2SDK screenshot routine.
   The transfer is deliberately limited to two scanlines per DMA request:
   this keeps the VIF1 QWC below the 16-bit DMA count limit. */
static int gs_read_rows(void *destination, u32 vram_address, int y, int width, int height, int psm) {
    static union {
        u32 words[4];
        u128 value;
    } path3_enable __attribute__((aligned(16))) = {
        { PHOTO_VIF1_MSKPATH3(0), PHOTO_VIF1_NOP, PHOTO_VIF1_NOP, PHOTO_VIF1_NOP }
    };

    u32 dma_chain[20 * 2] __attribute__((aligned(16)));
    u32 *dma32 = dma_chain;
    u64 *dma64 = (u64 *)(dma32 + 4);
    u32 qwc = (u32)((width * height * 4) / 16);
    u32 previous_imr, previous_chcr;

    if (!destination || width <= 0 || height <= 0 || qwc == 0 || qwc > 0xffff)
        return 0;
    if ((*PHOTO_DMA1_CHCR & 0x0100) != 0)
        return 0;

    dma32[0] = PHOTO_VIF1_NOP;
    dma32[1] = PHOTO_VIF1_MSKPATH3(0x8000);
    dma32[2] = PHOTO_VIF1_FLUSHA;
    dma32[3] = PHOTO_VIF1_DIRECT(6);

    dma64[0] = PHOTO_GIFTAG(5, 1, 0, 0, 0, 1);
    dma64[1] = PHOTO_GIF_AD;
    dma64[2] = PHOTO_BITBLTBUF(vram_address, width / 64, psm, 0, 0, psm);
    dma64[3] = 0x50;
    dma64[4] = PHOTO_TRXPOS(0, y, 0, 0, 0);
    dma64[5] = 0x51;
    dma64[6] = PHOTO_TRXREG(width, height);
    dma64[7] = 0x52;
    dma64[8] = 0;
    dma64[9] = 0x61;
    dma64[10] = 1;
    dma64[11] = 0x53;

    previous_imr = (u32)(*GS_IMR);
    *GS_IMR = (u64)(previous_imr | 0x0200);
    previous_chcr = *PHOTO_DMA1_CHCR;
    *PHOTO_GS_CSR = PHOTO_CSR_FINISH;

    FlushCache(0);
    *PHOTO_DMA1_QWC = 7;
    *PHOTO_DMA1_MADR = (u32)dma32;
    *PHOTO_DMA1_CHCR = 0x101;
    EE_SYNCL();
    while (*PHOTO_DMA1_CHCR & 0x0100) { }
    while (((u32)(*PHOTO_GS_CSR) & PHOTO_CSR_FINISH) == 0) { }
    while (*PHOTO_VIF1_STAT & 0x1f000000) { }

    *PHOTO_VIF1_STAT = PHOTO_VIF1_FDR;
    *PHOTO_GS_BUSDIR = 1;
    FlushCache(0);
    *PHOTO_DMA1_QWC = qwc;
    *PHOTO_DMA1_MADR = (u32)destination;
    *PHOTO_DMA1_CHCR = 0x100;
    EE_SYNCL();
    while (*PHOTO_DMA1_CHCR & 0x0100) { }

    *PHOTO_DMA1_CHCR = previous_chcr;
    EE_SYNCL();
    *PHOTO_VIF1_STAT = 0;
    *PHOTO_GS_BUSDIR = 0;
    *GS_IMR = previous_imr;
    *PHOTO_GS_CSR = PHOTO_CSR_FINISH;
    *PHOTO_VIF1_FIFO = path3_enable.value;
    return 1;
}

static int mc_write_all(const char *path, const void *data, int size) {
    int fd = mcOpen(0, 0, path, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return 0;
    fd = mc_wait_result();
    if (fd < 0) return 0;

    const u8 *bytes = (const u8 *)data;
    int offset = 0, ok = 1;
    while (offset < size) {
        int chunk = size - offset;
        if (chunk > 8192) chunk = 8192;
        if (mcWrite(fd, bytes + offset, chunk) < 0) { ok = 0; break; }
        int written = mc_wait_result();
        if (written != chunk) { ok = 0; break; }
        offset += written;
    }
    if (mcClose(fd) < 0) ok = 0;
    else if (mc_wait_result() < 0) ok = 0;
    return ok && offset == size;
}

static int mc_read_all(int fd, void *data, int size) {
    u8 *bytes = (u8 *)data;
    int offset = 0;
    while (offset < size) {
        int chunk = size - offset;
        if (chunk > 8192) chunk = 8192;
        if (mcRead(fd, bytes + offset, chunk) < 0) return 0;
        int got = mc_wait_result();
        if (got != chunk) return 0;
        offset += got;
    }
    return 1;
}

int photo_capture_to_mc(GSGLOBAL *gs, int slot) {
    if (!gs || slot < 0 || slot > 3 || gs->Width != SOURCE_WIDTH ||
        gs->Height < SOURCE_HEIGHT || gs->PSM != GS_PSM_CT32)
        return 0;
    if (!photo_card_present()) return 0;

    /* Ensure the save folder exists. An already-existing directory is fine. */
    if (mcMkDir(0, 0, "/BESLES-00000QH") >= 0)
        mc_wait_result();

    /* Capture the rendered camera view from the active render buffer. */
    u32 framebuffer = gs->ScreenBuffer[gs->ActiveBuffer & 1] / 256;
    memset(photo_file, 0, PHOTO_HEADER_SIZE);
    photo_file[2] = 2; /* uncompressed true-colour TGA */
    photo_file[12] = (u8)(PHOTO_WIDTH & 255);
    photo_file[13] = (u8)(PHOTO_WIDTH >> 8);
    photo_file[14] = (u8)(PHOTO_HEIGHT & 255);
    photo_file[15] = (u8)(PHOTO_HEIGHT >> 8);
    photo_file[16] = 24;
    photo_file[17] = 0x20; /* top-left image origin */

    for (int y = 0; y < PHOTO_HEIGHT; y++) {
        if (!gs_read_rows(capture_rows, framebuffer, y * 2, SOURCE_WIDTH, 2, GS_PSM_CT32))
            return 0;
        u8 *out = photo_file + PHOTO_HEADER_SIZE + y * PHOTO_WIDTH * 3;
        for (int x = 0; x < PHOTO_WIDTH; x++) {
            u32 p00 = capture_rows[(x * 2) + 0];
            u32 p01 = capture_rows[(x * 2) + 1];
            u32 p10 = capture_rows[SOURCE_WIDTH + (x * 2) + 0];
            u32 p11 = capture_rows[SOURCE_WIDTH + (x * 2) + 1];
            unsigned int red = ((p00 & 255) + (p01 & 255) + (p10 & 255) + (p11 & 255)) >> 2;
            unsigned int green = (((p00 >> 8) & 255) + ((p01 >> 8) & 255) +
                                  ((p10 >> 8) & 255) + ((p11 >> 8) & 255)) >> 2;
            unsigned int blue = (((p00 >> 16) & 255) + ((p01 >> 16) & 255) +
                                 ((p10 >> 16) & 255) + ((p11 >> 16) & 255)) >> 2;
            out[x * 3 + 0] = (u8)blue;
            out[x * 3 + 1] = (u8)green;
            out[x * 3 + 2] = (u8)red;
        }
    }

    char path[48];
    snprintf(path, sizeof(path), PHOTO_PATH, slot);
    return mc_write_all(path, photo_file, PHOTO_FILE_SIZE);
}

int photo_album_load(GSGLOBAL *gs, int slot) {
    if (!gs || slot < 0 || slot > 3 || !photo_card_present())
        return 0;
    char path[48];
    snprintf(path, sizeof(path), PHOTO_PATH, slot);
    int fd = mcOpen(0, 0, path, O_RDONLY);
    if (fd < 0) return 0;
    fd = mc_wait_result();
    if (fd < 0) return 0;

    u8 header[PHOTO_HEADER_SIZE];
    int ok = mc_read_all(fd, header, PHOTO_HEADER_SIZE);
    if (!ok || header[2] != 2 || header[16] != 24 ||
        header[12] != (PHOTO_WIDTH & 255) || header[13] != (PHOTO_WIDTH >> 8) ||
        header[14] != (PHOTO_HEIGHT & 255) || header[15] != (PHOTO_HEIGHT >> 8) ||
        (header[17] & 0x20) == 0) {
        mcClose(fd); mc_wait_result(); return 0;
    }

    u8 row[PHOTO_WIDTH * 3] __attribute__((aligned(16)));
    for (int y = 0; y < PHOTO_HEIGHT && ok; y++) {
        ok = mc_read_all(fd, row, sizeof(row));
        if (!ok) break;
        for (int x = 0; x < PHOTO_WIDTH; x++) {
            u32 b = row[x * 3 + 0], g = row[x * 3 + 1], r = row[x * 3 + 2];
            album_pixels[y * PHOTO_WIDTH + x] = 0x80000000u | (r) | (g << 8) | (b << 16);
        }
    }
    mcClose(fd);
    mc_wait_result();
    if (!ok) return 0;

    if (!album_texture_ready) {
        memset(&album_texture, 0, sizeof(album_texture));
        album_texture.Width = PHOTO_WIDTH;
        album_texture.Height = PHOTO_HEIGHT;
        album_texture.PSM = GS_PSM_CT32;
        album_texture.Filter = GS_FILTER_NEAREST;
        album_texture.TBW = PHOTO_WIDTH / 64;
        album_texture.Vram = gsKit_vram_alloc(gs,
            gsKit_texture_size(PHOTO_WIDTH, PHOTO_HEIGHT, GS_PSM_CT32),
            GSKIT_ALLOC_USERBUFFER);
        if (album_texture.Vram == GSKIT_ALLOC_ERROR) return 0;
        album_texture_ready = 1;
    }
    gsKit_texture_send((u32 *)album_pixels, PHOTO_WIDTH, PHOTO_HEIGHT,
                       album_texture.Vram, GS_PSM_CT32, PHOTO_WIDTH / 64, GS_CLUT_NONE);
    album_loaded = 1;
    album_loaded_slot = slot;
    return 1;
}

void photo_album_draw(GSGLOBAL *gs) {
    if (!gs) return;
    gsKit_prim_sprite(gs, 80, 90, 560, 390, 1, GS_SETREG_RGBAQ(18, 27, 36, 0x80, 0));
    gsKit_prim_sprite(gs, 124, 104, 516, 342, 1, GS_SETREG_RGBAQ(65, 80, 92, 0x80, 0));
    if (album_loaded) {
        gsKit_prim_sprite_texture(gs, &album_texture,
            160, 115, 0, 0, 480, 339, PHOTO_WIDTH, PHOTO_HEIGHT, 1,
            GS_SETREG_RGBAQ(128, 128, 128, 0x80, 0));
    } else {
        gsKit_prim_sprite(gs, 160, 115, 480, 339, 1, GS_SETREG_RGBAQ(45, 55, 65, 0x80, 0));
    }
    /* Album index is also shown as a small visual page marker. */
    gsKit_prim_sprite(gs, 290, 358, 350, 364, 1, GS_SETREG_RGBAQ(120, 220, 160, 0x80, 0));
    (void)album_loaded_slot;
}
