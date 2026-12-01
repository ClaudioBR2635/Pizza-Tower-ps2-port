#include <kernel.h>
#include <sifrpc.h>
#include <loadfile.h>
#include <libpad.h>
#include <gsKit.h>
#include <dmaKit.h>
#include <malloc.h>
#include <math.h>

static char padBuf[256] __attribute__((aligned(64)));

typedef struct {
    float x, y;
    float vx, vy;
    int width, height;
    int on_ground;
    int mach_level; // 0 = andando, 1 = corrida, 2 = mach 2, 3 = mach 3
} Player;

void load_modules(void) {
    SifInitRpc(0);
    SifLoadModule("rom0:SIO2MAN", 0, NULL);
    SifLoadModule("rom0:PADMAN", 0, NULL);
}

int init_pad(void) {
    padInit(0);
    if (padPortOpen(0, 0, padBuf) == 0) return 0;
    while (padGetState(0, 0) != PAD_STATE_STABLE && padGetState(0, 0) != PAD_STATE_FINDCTP1) {
        nopdelay();
    }
    padSetMainMode(0, 0, PAD_MMODE_DUALSHOCK, PAD_MMODE_LOCK);
    return 1;
}

int main(void) {
    load_modules();
    init_pad();

    // Inicializa DMA e GS (Tela 640x448 NTSC)
    dmaKit_init(D_CTRL_RELE_OFF, D_CTRL_MFD_OFF, D_CTRL_STS_UNSPEC, D_CTRL_STD_OFF, D_CTRL_RCYC_8, 1 << DMA_CHANNEL_GIF);
    dmaKit_chan_init(DMA_CHANNEL_GIF);

    GSGLOBAL *gsGlobal = gsKit_init_global();
    gsGlobal->Mode = GS_MODE_NTSC;
    gsGlobal->Interlace = GS_INTERLACED;
    gsGlobal->Field = GS_FIELD;
    gsGlobal->Width = 640;
    gsGlobal->Height = 448;
    gsGlobal->PSM = GS_PSM_CT24;
    gsGlobal->PSMZ = GS_PSMZ_16S;
    gsGlobal->DoubleBuffering = GS_SETTING_ON;
    gsGlobal->ZBuffering = GS_SETTING_OFF;

    gsKit_init_screen(gsGlobal);
    gsKit_mode_switch(gsGlobal, GS_ONESHOT);

    // Cores (RGBAQ)
    u64 bg_color     = GS_SETREG_RGBAQ(0x28, 0x1E, 0x3C, 0x00, 0x00); // Roxo escuro
    u64 floor_color  = GS_SETREG_RGBAQ(0x60, 0x50, 0x70, 0x00, 0x00); // Chão
    u64 peppino_norm = GS_SETREG_RGBAQ(0xFF, 0xFF, 0xFF, 0x00, 0x00); // Branco (Normal)
    u64 peppino_m2   = GS_SETREG_RGBAQ(0xFF, 0xA5, 0x00, 0x00, 0x00); // Laranja (Mach 2)
    u64 peppino_m3   = GS_SETREG_RGBAQ(0xFF, 0x20, 0x20, 0x00, 0x00); // Vermelho (Mach 3)

    Player peppino = {100.0f, 200.0f, 0.0f, 0.0f, 32, 48, 0, 0};
    const float FLOOR_Y = 360.0f;
    const float GRAVITY = 0.55f;
    const float JUMP_FORCE = -11.5f;

    struct padButtonStatus buttons;
    u32 paddata = 0;

    while (1) {
        // Leitura do DualShock 2
        if (padGetState(0, 0) == PAD_STATE_STABLE) {
            if (padRead(0, 0, &buttons) != 0) {
                paddata = 0xffff ^ buttons.btns;
            }
        }

        int move_dir = 0;
        if (paddata & PAD_LEFT)  move_dir = -1;
        if (paddata & PAD_RIGHT) move_dir = 1;

        int run_held = (paddata & PAD_R1) || (paddata & PAD_SQUARE);
        int jump_pressed = (paddata & PAD_CROSS);

        // Aceleração e Mach Run
        if (move_dir != 0) {
            float accel = run_held ? 0.35f : 0.45f;
            float max_spd = run_held ? 11.0f : 4.5f;
            peppino.vx += move_dir * accel;
            if (peppino.vx > max_spd) peppino.vx = max_spd;
            if (peppino.vx < -max_spd) peppino.vx = -max_spd;
        } else {
            // Atrito ao soltar o direcional
            peppino.vx *= 0.82f;
            if (fabsf(peppino.vx) < 0.1f) peppino.vx = 0.0f;
        }

        // Define nível de velocidade (Mach)
        float abs_vx = fabsf(peppino.vx);
        if (abs_vx >= 9.5f) peppino.mach_level = 3;
        else if (abs_vx >= 6.5f) peppino.mach_level = 2;
        else if (abs_vx >= 4.0f) peppino.mach_level = 1;
        else peppino.mach_level = 0;

        // Pulo
        if (jump_pressed && peppino.on_ground) {
            peppino.vy = JUMP_FORCE;
            peppino.on_ground = 0;
        }

        // Gravidade e movimento
        peppino.vy += GRAVITY;
        peppino.x += peppino.vx;
        peppino.y += peppino.vy;

        // Colisão simples com o chão
        if (peppino.y + peppino.height >= FLOOR_Y) {
            peppino.y = FLOOR_Y - peppino.height;
            peppino.vy = 0.0f;
            peppino.on_ground = 1;
        }

        // Limites laterais da tela
        if (peppino.x < 0) { peppino.x = 0; peppino.vx = 0; }
        if (peppino.x + peppino.width > 640) { peppino.x = 640 - peppino.width; peppino.vx = 0; }

        // Renderização
        gsKit_clear(gsGlobal, bg_color);

        // Desenha o chão
        gsKit_prim_sprite(gsGlobal, 0, FLOOR_Y, 640, 448, 1, floor_color);

        // Escolhe a cor do personagem conforme o Mach Level
        u64 p_color = peppino_norm;
        if (peppino.mach_level == 2) p_color = peppino_m2;
        if (peppino.mach_level == 3) p_color = peppino_m3;

        // Desenha o Peppino
        gsKit_prim_sprite(gsGlobal, peppino.x, peppino.y, peppino.x + peppino.width, peppino.y + peppino.height, 2, p_color);

        gsKit_queue_exec(gsGlobal);
        gsKit_sync_flip(gsGlobal);
    }

    return 0;
}
