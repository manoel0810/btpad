/*
 * Controle virtual no xam via handle 0x6000000n (ver vpad.h).
 *
 * Lido no 17559 (offline e por leituras XBDM):
 *   - thunks de import do xam (4 palavras: lis r11,H; addi r11,r11,L;
 *     mtctr r11; bctr), reescritos pelo carregador com o destino:
 *       0x81A73034 XInputdGetCapabilities (ord 485)
 *       0x81A73044 XInputdReadState       (ord 486)
 *     Ao vivo o de ReadState ja aponta para o guia360.xex (0x91A13830).
 *   - callback de vinculo do xam: ponteiro em 0x80189EB0 (= 0x816D9060).
 *     O Wgc chama (id, 0x20000000|slot, 0, 0, &jogador) para ligar e
 *     (0, handle, 0, 1, NULL) para desligar.
 *   - XInputdReadState(handle, &pacote, XINPUT_GAMEPAD*, &flag): o Wgc zera
 *     *flag, grava o pacote e o gamepad (campos nativos) e devolve 0.
 *   - XInputdGetCapabilities(handle, caps*, &flag): caps de 0x20 bytes:
 *     +0 tipo, +1 subtipo, +2 flags, +4 gamepad (12), +0x10/+0x12 vibracao,
 *     +0x14 VID, +0x16 PID, +0x18 versao, +0x1C id do aparelho.
 */
#include <xtl.h>
#include <string.h>
#include "vpad.h"
#include "xinput_hook.h"

#ifdef __cplusplus
extern "C"
#endif
void *_ReturnAddress(void);
#pragma intrinsic(_ReturnAddress)

#define THUNK_DEV_STATS    0x81A73014
#define THUNK_GET_CAPS     0x81A73034
#define THUNK_READ_STATE   0x81A73044
#define SYSREQ_CB_SLOT     0x80189EAC
#define BIND_CB_SLOT       0x80189EB0
#define GUIDE_HOLD_MS      2000            /* como o Wgc: segurar = desligar */
#define XAM_LO             0x815F0000
#define XAM_HI             0x81C00000

#define VP_NIBBLE          0x60000000
#define VP_ID_BASE         0xB7B70000      /* id unico por slot (experimento) */
#define ST_NOT_CONNECTED   0xC000009DL     /* o que o Wgc devolve sem aparelho */

typedef LONG (*read_state_fn)(DWORD h, PDWORD pkt, PXINPUT_GAMEPAD gp, PDWORD flag);
typedef LONG (*get_caps_fn)(DWORD h, PBYTE caps, PDWORD flag);
typedef LONG (*dev_stats_fn)(DWORD h, DWORD r4, PBYTE stats, PDWORD flag);
typedef void (*sysreq_fn)(DWORD handle, DWORD type, DWORD hold);
typedef LONG (*bind_fn)(DWORD id, DWORD handle, DWORD a5, DWORD unbind, PBYTE player);

static read_state_fn g_next_read;
static get_caps_fn   g_next_caps;
static dev_stats_fn  g_next_stats;
static bind_fn       g_bind;
static int           g_bound[BTPAD_MAX_PADS];
static int           g_failed[BTPAD_MAX_PADS];
static int           g_player[BTPAD_MAX_PADS] = { -1, -1, -1, -1 };

/* ---------------- diagnostico ----------------
 * Contadores por ponto desviado (so chamadas com handle nosso) e o ultimo
 * endereco de retorno; vp_tick loga o resumo a cada segundo com mudanca. */
#define SPY_READ      0
#define SPY_CAPS      1
#define SPY_STATS     2
#define SPY_FIRST     3
#define SPY_WRITE     6
#define SPY_FF_RUMBLE 11
typedef LONG (*any_fn)(DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD);
typedef struct { const char *name; DWORD thunk; int setter; any_fn next; } spy_t;
static spy_t g_spy[] = {
    { "ReadState",       0x81A73044, 0, 0 },
    { "GetCapabilities", 0x81A73034, 0, 0 },
    { "GetDeviceStats",  0x81A73014, 0, 0 },
    { "SetRingOfLight",  0x81A72ED4, 1, 0 },
    { "Notify",          0x81A72EF4, 1, 0 },
    { "PowerDownDevice", 0x81A73004, 0, 0 },
    { "WriteState",      0x81A73054, 1, 0 },
    { "SendStayAlive",   0x81A73064, 1, 0 },
    { "RawState",        0x81A73094, 0, 0 },
    { "Control",         0x81A730A4, 0, 0 },
    { "FFDeviceControl", 0x81A72E84, 1, 0 },
    { "FFSetRumble",     0x81A73114, 1, 0 },
    { "FFSetDeviceGain", 0x81A73124, 1, 0 },
    { "GetDevicePid",    0x81A72354, 0, 0 },
};
#define NSPY (sizeof(g_spy) / sizeof(g_spy[0]))
static volatile LONG  g_cnt[NSPY];
static volatile DWORD g_lr[NSPY], g_arg[NSPY];
static volatile LONG  g_fail[NSPY];
static void spy_hit(int k, DWORD lr, DWORD a1, int failed)
{
    InterlockedIncrement(&g_cnt[k]);
    g_lr[k] = lr; g_arg[k] = a1;
    if (failed) InterlockedIncrement(&g_fail[k]);
}

static int is_ours(DWORD h, int *slot)
{
    if ((h & 0xF0000000) != VP_NIBBLE || (h & 0x0FFFFFF0)) return 0;
    if ((int)(h & 0xF) >= BTPAD_MAX_PADS) return 0;
    *slot = (int)(h & 0xF);
    return 1;
}

/* ---------------- desvios ---------------- */

static LONG vp_read_state(DWORD h, PDWORD pkt, PXINPUT_GAMEPAD gp, PDWORD flag)
{
    btpad_state_t st;
    int slot;
    if (!is_ours(h, &slot)) return g_next_read(h, pkt, gp, flag);
    if (flag) *flag = 0;
    if (!g_bound[slot] || !xh_read(slot, &st)) {
        spy_hit(SPY_READ, (DWORD)_ReturnAddress(), 0, 1);
        return ST_NOT_CONNECTED;
    }
    spy_hit(SPY_READ, (DWORD)_ReturnAddress(), st.pad.buttons, 0);
    if (pkt) *pkt = st.packet;
    if (gp) {
        gp->wButtons      = st.pad.buttons;
        gp->bLeftTrigger  = st.pad.left_trigger;
        gp->bRightTrigger = st.pad.right_trigger;
        gp->sThumbLX      = st.pad.thumb_lx;
        gp->sThumbLY      = st.pad.thumb_ly;
        gp->sThumbRX      = st.pad.thumb_rx;
        gp->sThumbRY      = st.pad.thumb_ry;
    }
    return 0;
}

static LONG vp_get_caps(DWORD h, PBYTE c, PDWORD flag)
{
    btpad_state_t st;
    int slot;
    if (!is_ours(h, &slot)) return g_next_caps(h, c, flag);
    spy_hit(SPY_CAPS, (DWORD)_ReturnAddress(), 0, 0);
    if (flag) *flag = 0;
    if (!g_bound[slot] || !xh_read(slot, &st)) return ST_NOT_CONNECTED;
    if (c) {
        memset(c, 0, 0x20);
        c[0] = XINPUT_DEVTYPE_GAMEPAD;
        c[1] = XINPUT_DEVSUBTYPE_GAMEPAD;
        *(USHORT *)(c + 0x04) = 0xF7FF;              /* botoes (com o Guide 0x0400) */
        c[0x06] = 0xFF; c[0x07] = 0xFF;              /* gatilhos */
        *(SHORT *)(c + 0x08) = (SHORT)0xFFC0;
        *(SHORT *)(c + 0x0A) = (SHORT)0xFFC0;
        *(SHORT *)(c + 0x0C) = (SHORT)0xFFC0;
        *(SHORT *)(c + 0x0E) = (SHORT)0xFFC0;
        *(USHORT *)(c + 0x10) = 0xFF00;              /* vibracao */
        *(USHORT *)(c + 0x12) = 0xFF00;
        *(USHORT *)(c + 0x14) = 0x054C;              /* VID/PID do DS4 v2 */
        *(USHORT *)(c + 0x16) = 0x09CC;
        *(USHORT *)(c + 0x18) = 0x0100;
        *(DWORD *)(c + 0x1C)  = VP_ID_BASE | (DWORD)slot;
    }
    return 0;
}

/* Como o Wgc (0x800FA370): 0x1C bytes; +0xC = barramento (0x20000000 = com
 * fio, o xam usa para escolher as opcoes do aviso de desligar). */
static LONG vp_dev_stats(DWORD h, DWORD r4, PBYTE c, PDWORD flag)
{
    btpad_state_t st;
    int slot;
    if (!is_ours(h, &slot)) return g_next_stats(h, r4, c, flag);
    spy_hit(SPY_STATS, (DWORD)_ReturnAddress(), r4, 0);
    if (flag) *flag = 0;
    if (!g_bound[slot] || !xh_read(slot, &st)) return ST_NOT_CONNECTED;
    if (c) {
        memset(c, 0, 0x1C);
        *(DWORD *)(c + 0x04) = 4;
        *(DWORD *)(c + 0x08) = 3;
        *(DWORD *)(c + 0x0C) = 0x20000000;
    }
    return 0;
}

static volatile LONG g_vp_rumble[BTPAD_MAX_PADS];
static LONG          g_vp_rumble_seen[BTPAD_MAX_PADS];

static LONG vp_write_state(DWORD h, DWORD mode, const XINPUT_VIBRATION *vib,
                           DWORD a6, DWORD a7, DWORD a8)
{
    int slot;
    if (!is_ours(h, &slot)) {
        typedef LONG (*ws_fn)(DWORD, DWORD, const XINPUT_VIBRATION *, DWORD, DWORD, DWORD);
        return ((ws_fn)g_spy[SPY_WRITE].next)(h, mode, vib, a6, a7, a8);
    }
    if (!g_bound[slot]) {
        spy_hit(SPY_WRITE, (DWORD)_ReturnAddress(), mode, 1);
        return ST_NOT_CONNECTED;
    }
    if (vib) {
        /* XamInputSetState passa mode=0 quando vibracao esta desligada no perfil, ou 3. */
        uint8_t l = (mode == 0) ? 0 : (uint8_t)(vib->wLeftMotorSpeed >> 8);
        uint8_t r = (mode == 0) ? 0 : (uint8_t)(vib->wRightMotorSpeed >> 8);
        g_vp_rumble[slot] = (LONG)(((DWORD)l << 8) | r) | 0x10000L;
        spy_hit(SPY_WRITE, (DWORD)_ReturnAddress(), ((DWORD)l << 8) | r, 0);
    } else {
        spy_hit(SPY_WRITE, (DWORD)_ReturnAddress(), mode, 0);
    }
    return 0;
}

static LONG vp_ff_rumble(DWORD h, const XINPUT_VIBRATION *vib, DWORD a5)
{
    int slot;
    if (!is_ours(h, &slot)) {
        typedef LONG (*fr_fn)(DWORD, const XINPUT_VIBRATION *, DWORD);
        return ((fr_fn)g_spy[SPY_FF_RUMBLE].next)(h, vib, a5);
    }
    if (!g_bound[slot]) {
        spy_hit(SPY_FF_RUMBLE, (DWORD)_ReturnAddress(), 0, 1);
        return ST_NOT_CONNECTED;
    }
    if (vib) {
        uint8_t l = (uint8_t)(vib->wLeftMotorSpeed >> 8);
        uint8_t r = (uint8_t)(vib->wRightMotorSpeed >> 8);
        g_vp_rumble[slot] = (LONG)(((DWORD)l << 8) | r) | 0x10000L;
        spy_hit(SPY_FF_RUMBLE, (DWORD)_ReturnAddress(), ((DWORD)l << 8) | r, 0);
    } else {
        spy_hit(SPY_FF_RUMBLE, (DWORD)_ReturnAddress(), 0, 0);
    }
    return 0;
}

/* Espioes genericos: handle nosso -> conta; escritas devolvem 0 (ignoradas),
 * o resto segue para o destino anterior (o kernel recusa o nibble 6, como
 * antes). Outros handles: sempre o destino anterior. */
static LONG spy_call(int k, DWORD lr, DWORD a, DWORD b, DWORD c, DWORD d, DWORD e, DWORD f, DWORD g, DWORD h)
{
    int slot;
    if (is_ours(a, &slot)) {
        spy_hit(k, lr, b, !g_spy[k].setter);
        if (g_spy[k].setter) return 0;
    }
    return g_spy[k].next(a, b, c, d, e, f, g, h);
}
#define SPY_FN(k) \
    static LONG spy_##k(DWORD a, DWORD b, DWORD c, DWORD d, DWORD e, DWORD f, DWORD g, DWORD h) \
    { return spy_call(k, (DWORD)_ReturnAddress(), a, b, c, d, e, f, g, h); }
SPY_FN(3) SPY_FN(4) SPY_FN(5) SPY_FN(7) SPY_FN(8)
SPY_FN(9) SPY_FN(10) SPY_FN(12) SPY_FN(13)
static void *const g_spy_fn[NSPY] = {
    0, 0, 0, (void *)spy_3, (void *)spy_4, (void *)spy_5, (void *)vp_write_state, (void *)spy_7,
    (void *)spy_8, (void *)spy_9, (void *)spy_10, (void *)vp_ff_rumble, (void *)spy_12, (void *)spy_13,
};

/* ---------------- thunks ---------------- */


static DWORD thunk_target(const DWORD *t)
{
    DWORD hi = (t[0] & 0xFFFF) << 16;
    if ((t[1] & 0xFFFF0000) == 0x396B0000) return hi + (DWORD)(LONG)(SHORT)(t[1] & 0xFFFF);
    return hi | (t[1] & 0xFFFF);                      /* ori */
}

static int thunk_ok(const DWORD *t)
{
    return (t[0] & 0xFFFF0000) == 0x3D600000 &&
           ((t[1] & 0xFFFF0000) == 0x396B0000 || (t[1] & 0xFFFF0000) == 0x616B0000) &&
           t[2] == 0x7D6903A6 && t[3] == 0x4E800420;
}

/* Instala o desvio no thunk e guarda o destino anterior em *next (antes de
 * gravar, para nunca haver chamada sem destino). Se o thunk ja aponta para
 * o btpad, nao mexe. Devolve 1 se o desvio esta no lugar. */
static int patch_thunk(DWORD addr, void *hook, void **next, const char *name, vp_log_fn log)
{
    DWORD *t = (DWORD *)addr;
    DWORD old, h = (DWORD)hook;
    if (!thunk_ok(t)) {
        log("vpad: thunk %s @%08lX inesperado (%08lX %08lX %08lX %08lX)\n", name,
            (unsigned long)addr, t[0], t[1], t[2], t[3]);
        return 0;
    }
    old = thunk_target(t);
    if (old == h) return 1;
    *next = (void *)old;
    t[1] = 0x616B0000 | (h & 0xFFFF);                 /* ori r11,r11,lo */
    t[0] = 0x3D600000 | (h >> 16);                    /* lis r11,hi */
    xh_flush_word(&t[1]);
    xh_flush_word(&t[0]);
    log("vpad: thunk %s @%08lX: %08lX -> btpad (repassa para %08lX)\n", name,
        (unsigned long)addr, (unsigned long)old, (unsigned long)old);
    return 1;
}

/* Outro plugin (o guia360) regrava o thunk do ReadState depois do btpad,
 * apontando direto para o kernel. A cada volta confere e se reinstala na
 * frente, encadeando com quem estiver la. */
static unsigned g_retakes;
static void guard_thunks(vp_log_fn log)
{
    static int bad_read, bad_caps;
    DWORD *t = (DWORD *)THUNK_READ_STATE;
    if (thunk_ok(t) && thunk_target(t) != (DWORD)vp_read_state) {
        if (g_retakes < 20) log("vpad: thunk ReadState foi regravado por outro plugin; retomando\n");
        g_retakes++;
        patch_thunk(THUNK_READ_STATE, (void *)vp_read_state, (void **)&g_next_read, "ReadState", log);
    } else if (!thunk_ok(t) && !bad_read) {
        bad_read = 1;
        log("vpad: thunk ReadState com formato desconhecido; nao mexo mais\n");
    }
    t = (DWORD *)THUNK_GET_CAPS;
    if (g_next_caps && thunk_ok(t) && thunk_target(t) != (DWORD)vp_get_caps) {
        log("vpad: thunk GetCapabilities foi regravado por outro plugin; retomando\n");
        patch_thunk(THUNK_GET_CAPS, (void *)vp_get_caps, (void **)&g_next_caps, "GetCapabilities", log);
    } else if (g_next_caps && !thunk_ok(t) && !bad_caps) {
        bad_caps = 1;
        log("vpad: thunk GetCapabilities com formato desconhecido; nao mexo mais\n");
    }
    {
        int k;
        for (k = SPY_FIRST; k < (int)NSPY; k++) {
            DWORD *q = (DWORD *)g_spy[k].thunk;
            if (g_spy[k].next && thunk_ok(q) && thunk_target(q) != (DWORD)g_spy_fn[k]) {
                log("vpad: thunk %s foi regravado por outro plugin; retomando\n", g_spy[k].name);
                patch_thunk(g_spy[k].thunk, g_spy_fn[k], (void **)&g_spy[k].next, g_spy[k].name, log);
            }
        }
    }
    t = (DWORD *)THUNK_DEV_STATS;
    if (g_next_stats && thunk_ok(t) && thunk_target(t) != (DWORD)vp_dev_stats) {
        log("vpad: thunk GetDeviceStats foi regravado por outro plugin; retomando\n");
        patch_thunk(THUNK_DEV_STATS, (void *)vp_dev_stats, (void **)&g_next_stats, "GetDeviceStats", log);
    }
}

/* ---------------- API ---------------- */

int vp_install(vp_log_fn log)
{
    DWORD cb = *(volatile DWORD *)BIND_CB_SLOT;
    if (cb < XAM_LO || cb >= XAM_HI) {
        log("vpad: callback de vinculo %08lX fora do xam; controle virtual desligado\n", (unsigned long)cb);
        return 0;
    }
    g_bind = (bind_fn)cb;
    if (!patch_thunk(THUNK_READ_STATE, (void *)vp_read_state, (void **)&g_next_read, "ReadState", log))
        return 0;
    if (!patch_thunk(THUNK_GET_CAPS, (void *)vp_get_caps, (void **)&g_next_caps, "GetCapabilities", log))
        log("vpad: sem GetCapabilities (seguindo so com ReadState)\n");
    if (!patch_thunk(THUNK_DEV_STATS, (void *)vp_dev_stats, (void **)&g_next_stats, "GetDeviceStats", log))
        log("vpad: sem GetDeviceStats (o Home nao vai funcionar)\n");
    {
        int k;
        for (k = SPY_FIRST; k < (int)NSPY; k++)
            patch_thunk(g_spy[k].thunk, g_spy_fn[k], (void **)&g_spy[k].next, g_spy[k].name, log);
    }
    log("vpad: pronto (vinculo pelo xam em %08lX)\n", (unsigned long)cb);
    return 1;
}

/* Botao Home como o Wgc (0x800F94A0..0x800F95B0 e o timer 0x800F8DA8):
 * apertou -> conta 2 s; soltou antes -> SysReq(handle, 0, 0) (Guide);
 * completou 2 s segurando -> SysReq(handle, 0, 1) (aviso de desligar). */
static int   g_guide[BTPAD_MAX_PADS];          /* 0 solto, 1 contando, 2 ja segurou */
static DWORD g_guide_t0[BTPAD_MAX_PADS];

static void sysreq(DWORD h, DWORD hold, int slot, vp_log_fn log)
{
    sysreq_fn cb = (sysreq_fn)*(volatile DWORD *)SYSREQ_CB_SLOT;
    if ((DWORD)cb < XAM_LO || (DWORD)cb >= XAM_HI) {
        log("vpad: callback de SysReq %08lX fora do xam; Home ignorado\n", (unsigned long)cb);
        return;
    }
    log("vpad: controle %d: Home %s\n", slot + 1, hold ? "segurado (desligar)" : "apertado (Guide)");
    cb(h, 0, hold);
}

static void guide_tick(int i, DWORD h, int down, vp_log_fn log)
{
    DWORD now = GetTickCount();
    if (down) {
        if (g_guide[i] == 0) { g_guide[i] = 1; g_guide_t0[i] = now; }
        else if (g_guide[i] == 1 && now - g_guide_t0[i] >= GUIDE_HOLD_MS) {
            g_guide[i] = 2;
            sysreq(h, 1, i, log);
        }
    } else {
        if (g_guide[i] == 1) sysreq(h, 0, i, log);
        g_guide[i] = 0;
    }
}

static void spy_report(vp_log_fn log)
{
    static DWORD last;
    static LONG prev[NSPY];
    static int lines;
    DWORD now = GetTickCount();
    DWORD dt;
    int k;
    if (!last) { last = now; return; }
    dt = now - last;
    if (dt < 1000) return;
    last = now;
    for (k = 0; k < (int)NSPY; k++) {
        LONG c = g_cnt[k], n = c - prev[k];
        /* ReadState e GetCapabilities chegam o tempo todo: so a primeira vez e
         * quando falham ou o chamador muda; os outros sempre que houver. */
        static DWORD last_lr[NSPY];
        static int stopped[NSPY];
        if (!n) {
            if (k <= SPY_CAPS && c && !stopped[k]) {
                stopped[k] = 1;
                if (lines++ <= 400) log("vpad: %s parou de chegar com o handle nosso\n", g_spy[k].name);
            }
            continue;
        }
        prev[k] = c;
        if ((k <= SPY_CAPS || k == SPY_WRITE) && last_lr[k] == g_lr[k] && !g_fail[k] &&
            !stopped[k] && (now / 1000) % 5) continue;
        stopped[k] = 0;
        last_lr[k] = g_lr[k];
        if (lines++ > 400) return;
        if (dt >= 1500) {
            LONG hz = (LONG)(((__int64)n * 1000) / dt);
            log("vpad: %s x%ld em %lums (~%ld/s; de %08lX; arg %08lX; falhas %ld)\n",
                g_spy[k].name, n, (unsigned long)dt, hz,
                (unsigned long)g_lr[k], (unsigned long)g_arg[k], g_fail[k]);
        } else {
            log("vpad: %s x%ld/s (handle nosso; de %08lX; arg %08lX; falhas %ld)\n",
                g_spy[k].name, n, (unsigned long)g_lr[k], (unsigned long)g_arg[k], g_fail[k]);
        }
        g_fail[k] = 0;
    }
}

unsigned vp_tick(vp_log_fn log)
{
    unsigned mask = 0;
    int i;
    if (!g_bind || !g_next_read) return 0;
    guard_thunks(log);
    spy_report(log);
    for (i = 0; i < BTPAD_MAX_PADS; i++) {
        btpad_state_t st;
        int conn = xh_read(i, &st);
        DWORD h = VP_NIBBLE | (DWORD)i;
        if (conn && !g_bound[i] && !g_failed[i]) {
            BYTE player = 0xFF;
            LONG r;
            g_bound[i] = 1;                            /* antes: o xam pode ler ja */
            r = g_bind(VP_ID_BASE | (DWORD)i, h, 0, 0, &player);
            if (r < 0) {
                g_bound[i] = 0;
                g_failed[i] = 1;                       /* nao insiste ate desconectar */
                g_player[i] = -1;
                log("vpad: xam recusou ligar o controle %d (handle %08lX): %08lX\n",
                    i + 1, (unsigned long)h, (unsigned long)r);
            } else {
                g_player[i] = (player < BTPAD_MAX_PADS) ? (int)player : -1;
                log("vpad: controle %d ligado (handle %08lX, id %08lX): jogador %u\n", i + 1,
                    (unsigned long)h, (unsigned long)(VP_ID_BASE | (DWORD)i), (unsigned)player + 1);
            }
        } else if (!conn && (g_bound[i] || g_failed[i])) {
            if (g_bound[i]) {
                LONG r = g_bind(0, h, 0, 1, NULL);
                log("vpad: controle %d desligado do xam (%08lX)\n", i + 1, (unsigned long)r);
            }
            g_bound[i] = 0;
            g_failed[i] = 0;
            g_player[i] = -1;
            g_vp_rumble[i] = 0;
            g_vp_rumble_seen[i] = 0;
        }
        if (g_bound[i]) guide_tick(i, h, conn && (st.pad.buttons & BTPAD_GUIDE), log);
        else g_guide[i] = 0;
        if (g_bound[i]) mask |= 1u << i;
    }
    return mask;
}

int vp_player(int slot)
{
    if (slot < 0 || slot >= BTPAD_MAX_PADS || !g_bound[slot]) return -1;
    return g_player[slot];
}

int vp_has_user(int user)
{
    int i;
    if (user < 0 || user >= BTPAD_MAX_PADS) return 0;
    for (i = 0; i < BTPAD_MAX_PADS; i++)
        if (g_bound[i] && g_player[i] == user) return 1;
    return 0;
}

int vp_take_rumble(int slot, uint8_t *strong, uint8_t *weak)
{
    LONG v;
    if (slot < 0 || slot >= BTPAD_MAX_PADS) return 0;
    v = g_vp_rumble[slot];
    if (!(v & 0x10000L) || v == g_vp_rumble_seen[slot]) return 0;
    g_vp_rumble_seen[slot] = v;
    *strong = (uint8_t)((v >> 8) & 0xFF);
    *weak   = (uint8_t)(v & 0xFF);
    return 1;
}
