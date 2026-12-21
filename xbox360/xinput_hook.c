/*
 * Desvio das funcoes de entrada do xam.xex (ver xinput_hook.h).
 *
 * Lido no xam 17559 (xam_unpacked, offline):
 *   0x191 = 0x816F14E8: zera os 16 bytes do XINPUT_STATE, acha o
 *     dispositivo do usuario (0x816D8A58) e, sem dispositivo, devolve
 *     0x48F (ERROR_DEVICE_NOT_CONNECTED); com dispositivo, chama o
 *     XInputdReadState do kernel.
 *   0x190 = 0x816F2E70: zera 0x14 bytes (XINPUT_CAPABILITIES) e consulta.
 *   0x192 = 0x816F1740: (user, flags, vibracao, r6, r7, r8) -> XInputdWriteState.
 * As tres comecam igual: mflr r12; bl __savegprlr_N; stwu r1,-X(r1); e uma
 * instrucao simples (li/mr). O desvio troca essas 4 instrucoes por um salto
 * absoluto (lis/ori/mtctr/bctr) para o nosso codigo, e um trampolim refaz as
 * 4 originais (com o bl virado salto absoluto) e volta para func+16.
 */
#include <xtl.h>
#include <string.h>
#include "xinput_hook.h"

#ifdef __cplusplus
extern "C" {
#endif
LONG XexGetModuleHandle(PCSTR name, PHANDLE handle);
LONG XexGetProcedureAddress(HANDLE module, DWORD ordinal, PVOID *address);
#ifdef __cplusplus
}
#endif

#define ORD_GET_CAPS    0x190
#define ORD_GET_STATE   0x191
#define ORD_SET_STATE   0x192
#define NOT_CONNECTED   0x48F       /* ERROR_DEVICE_NOT_CONNECTED */
#define TRAMP_WORDS     11

typedef DWORD (*get_state_fn)(DWORD user, DWORD flags, PXINPUT_STATE st);
typedef DWORD (*get_caps_fn)(DWORD user, DWORD flags, PXINPUT_CAPABILITIES caps);
typedef DWORD (*set_state_fn)(DWORD user, DWORD flags, PXINPUT_VIBRATION vib,
                              DWORD a6, DWORD a7, DWORD a8);

/* ---------------- codigo gravado em tempo de execucao ---------------- */

/* Trampolins: espaco em .text, preenchido por install_one. Uma area so,
 * com lugar para os tres: funcoes separadas e identicas eram fundidas pelo
 * /OPT:ICF do linker (as tres apontavam para o mesmo endereco). */
#define NOP __emit(0x60000000)
#define NOP11 NOP; NOP; NOP; NOP; NOP; NOP; NOP; NOP; NOP; NOP; NOP
__declspec(naked) static void tramp_area(void) { NOP11; NOP11; NOP11; __emit(0x4E800020); }
#define TRAMP(i) ((void (*)(void))((DWORD)tramp_area + (i) * TRAMP_WORDS * 4))

/* dcbst 0,r3; sync; icbi 0,r3; isync; blr: torna a palavra em r3 visivel
 * para a busca de instrucoes depois de gravada. */
__declspec(naked) static void flush_word(void *p)
{
    __emit(0x7C00186C);
    __emit(0x7C0004AC);
    __emit(0x7C001FAC);
    __emit(0x4C00012C);
    __emit(0x4E800020);
}

static void put_word(DWORD *at, DWORD w)
{
    *at = w;
    flush_word(at);
}

static void put_jump(DWORD *at, DWORD target, int link)
{
    put_word(at + 0, 0x3D600000 | (target >> 16));      /* lis  r11,hi */
    put_word(at + 1, 0x616B0000 | (target & 0xFFFF));   /* ori  r11,r11,lo */
    put_word(at + 2, 0x7D6903A6);                       /* mtctr r11 */
    put_word(at + 3, link ? 0x4E800421 : 0x4E800420);   /* bctrl / bctr */
}

/* Confere o prologo: mflr r12; bl; stwu r1,-X(r1); li/mr que nao use r11/r12. */
static int prologue_ok(const DWORD *f)
{
    DWORD w3 = f[3];
    int rd, ra, rb;
    if (f[0] != 0x7D8802A6) return 0;
    if ((f[1] & 0xFC000003) != 0x48000001) return 0;
    if ((f[2] & 0xFFFF0000) != 0x94210000) return 0;
    rd = (w3 >> 21) & 31; ra = (w3 >> 16) & 31; rb = (w3 >> 11) & 31;
    if ((w3 & 0xFC1F0000) == 0x38000000)                      /* li rD,imm */
        return rd != 11 && rd != 12;
    if ((w3 & 0xFC0007FF) == 0x7C000378 && rd == rb)          /* mr rA,rS */
        return ra != 11 && ra != 12 && rd != 11 && rd != 12;
    return 0;
}

static void *install_one(DWORD ordinal, void (*tramp)(void), void *hook, xh_log_fn log)
{
    HANDLE xam = NULL;
    PVOID addr = NULL;
    DWORD *f, *t, save;
    LONG d;

    if (XexGetModuleHandle("xam.xex", &xam) < 0 || !xam ||
        XexGetProcedureAddress(xam, ordinal, &addr) < 0 || !addr) {
        log("hook %03X: export nao encontrado\n", ordinal);
        return NULL;
    }
    f = (DWORD *)addr;
    if (!prologue_ok(f)) {
        log("hook %03X @%08lX: inicio inesperado (%08lX %08lX %08lX %08lX); nao desviado\n",
            ordinal, (unsigned long)f, f[0], f[1], f[2], f[3]);
        return NULL;
    }
    d = (LONG)(f[1] & 0x03FFFFFC);
    if (d & 0x02000000) d -= 0x04000000;                      /* sinal de 26 bits */
    save = (DWORD)f + 4 + d;                                  /* __savegprlr_N */

    t = (DWORD *)tramp;
    put_word(t + 0, f[0]);                                    /* mflr r12 */
    put_jump(t + 1, save, 1);                                 /* bl __savegprlr_N */
    put_word(t + 5, f[2]);                                    /* stwu r1,-X(r1) */
    put_word(t + 6, f[3]);                                    /* li/mr */
    put_jump(t + 7, (DWORD)f + 16, 0);                        /* volta */

    put_jump(f, (DWORD)hook, 0);                              /* desvia */
    log("hook %03X @%08lX desviado (savegpr %08lX)\n", ordinal, (unsigned long)f,
        (unsigned long)save);
    return (void *)t;
}

/* ---------------- estado compartilhado ---------------- */

typedef struct {
    volatile LONG seq;              /* impar = sendo escrito */
    int           connected;
    btpad_state_t st;
} pub_t;

static pub_t         g_pub[BTPAD_MAX_PADS];
static volatile LONG g_user[BTPAD_MAX_PADS] = { -1, -1, -1, -1 };  /* porta de cada slot */
static int           g_conn[BTPAD_MAX_PADS];                       /* copia da thread */
static volatile LONG g_rumble[BTPAD_MAX_PADS];                     /* forte<<8 | fraca */
static LONG          g_rumble_seen[BTPAD_MAX_PADS];

static unsigned      g_external;                                   /* slots do controle virtual */
static get_state_fn  g_orig_get;
static get_caps_fn   g_orig_caps;
static set_state_fn  g_orig_set;

static int slot_of_user(DWORD user)
{
    int i;
    if (user >= BTPAD_MAX_PADS) return -1;
    for (i = 0; i < BTPAD_MAX_PADS; i++) if (g_user[i] == (LONG)user) return i;
    return -1;
}

static int read_pub(int slot, btpad_state_t *out)
{
    int tries;
    for (tries = 0; tries < 8; tries++) {
        LONG s1 = g_pub[slot].seq;
        int conn;
        __lwsync();
        conn = g_pub[slot].connected;
        *out = g_pub[slot].st;
        __lwsync();
        if (!(s1 & 1) && s1 == g_pub[slot].seq) return conn;
    }
    return 0;
}

void xh_publish(int slot, int connected, const btpad_state_t *st)
{
    pub_t *p = &g_pub[slot];
    p->seq++;
    __lwsync();
    p->connected = connected;
    if (connected) p->st = *st;
    __lwsync();
    p->seq++;
    g_conn[slot] = connected;
}

/* ---------------- desvios ---------------- */

static DWORD hk_get_state(DWORD user, DWORD flags, PXINPUT_STATE s)
{
    DWORD r = g_orig_get(user, flags, s);
    btpad_state_t st;
    int slot;
    if (r != NOT_CONNECTED || !s) return r;
    slot = slot_of_user(user);
    if (slot < 0 || !read_pub(slot, &st)) return r;
    s->dwPacketNumber        = st.packet;
    s->Gamepad.wButtons      = st.pad.buttons;
    s->Gamepad.bLeftTrigger  = st.pad.left_trigger;
    s->Gamepad.bRightTrigger = st.pad.right_trigger;
    s->Gamepad.sThumbLX      = st.pad.thumb_lx;
    s->Gamepad.sThumbLY      = st.pad.thumb_ly;
    s->Gamepad.sThumbRX      = st.pad.thumb_rx;
    s->Gamepad.sThumbRY      = st.pad.thumb_ry;
    return ERROR_SUCCESS;
}

static DWORD hk_get_caps(DWORD user, DWORD flags, PXINPUT_CAPABILITIES c)
{
    DWORD r = g_orig_caps(user, flags, c);
    btpad_state_t st;
    int slot;
    if (r != NOT_CONNECTED || !c) return r;
    slot = slot_of_user(user);
    if (slot < 0 || !read_pub(slot, &st)) return r;
    memset(c, 0, sizeof(*c));
    c->Type    = XINPUT_DEVTYPE_GAMEPAD;
    c->SubType = XINPUT_DEVSUBTYPE_GAMEPAD;
    c->Gamepad.wButtons      = 0xF3FF;     /* tudo menos os bits reservados */
    c->Gamepad.bLeftTrigger  = 0xFF;
    c->Gamepad.bRightTrigger = 0xFF;
    c->Gamepad.sThumbLX = c->Gamepad.sThumbLY = (SHORT)0xFFC0;
    c->Gamepad.sThumbRX = c->Gamepad.sThumbRY = (SHORT)0xFFC0;
    c->Vibration.wLeftMotorSpeed  = 0xFFFF;
    c->Vibration.wRightMotorSpeed = 0xFFFF;
    return ERROR_SUCCESS;
}

static DWORD hk_set_state(DWORD user, DWORD flags, PXINPUT_VIBRATION v, DWORD a6, DWORD a7, DWORD a8)
{
    DWORD r = g_orig_set(user, flags, v, a6, a7, a8);
    int slot;
    if (r != NOT_CONNECTED || !v) return r;
    slot = slot_of_user(user);
    if (slot < 0 || !g_pub[slot].connected) return r;
    g_rumble[slot] = (LONG)(((v->wLeftMotorSpeed >> 8) << 8) | (v->wRightMotorSpeed >> 8)) |
                     0x10000;     /* marca "ja houve pedido" */
    return ERROR_SUCCESS;
}

/* ---------------- API ---------------- */

int xh_install(xh_log_fn log)
{
    int n = 0;
    g_orig_get = (get_state_fn)install_one(ORD_GET_STATE, TRAMP(0), (void *)hk_get_state, log);
    if (!g_orig_get) {
        log("sem o desvio do GetState, o fallback XamInput fica desligado\n");
        return 0;
    }
    n++;
    g_orig_caps = (get_caps_fn)install_one(ORD_GET_CAPS, TRAMP(1), (void *)hk_get_caps, log);
    if (g_orig_caps) n++;
    g_orig_set = (set_state_fn)install_one(ORD_SET_STATE, TRAMP(2), (void *)hk_set_state, log);
    if (g_orig_set) n++;
    return n;
}

/* A porta tem um controle de verdade? */
static int real_pad_on(DWORD user)
{
    XINPUT_STATE s;
    return g_orig_get(user, 0, &s) != NOT_CONNECTED;
}

void xh_assign_tick(xh_log_fn log)
{
    int i;
    DWORD u;
    if (!g_orig_get) return;
    for (i = 0; i < BTPAD_MAX_PADS; i++) {
        if (g_external & (1u << i)) {          /* ligado ao xam pelo controle virtual */
            if (g_user[i] >= 0) {
                log("controle Bluetooth %d: porta %ld liberada (controle virtual assumiu)\n",
                    i + 1, g_user[i] + 1);
                g_user[i] = -1;
            }
            continue;
        }
        if (!g_conn[i]) {
            if (g_user[i] >= 0) {
                log("controle Bluetooth %d saiu da porta %ld\n", i + 1, g_user[i] + 1);
                g_user[i] = -1;
            }
            continue;
        }
        if (g_user[i] >= 0) {
            if (!real_pad_on((DWORD)g_user[i])) continue;
            log("porta %ld agora tem um controle de verdade; procurando outra para o "
                "controle Bluetooth %d\n", g_user[i] + 1, i + 1);
            g_user[i] = -1;
        }
        for (u = 0; u < BTPAD_MAX_PADS; u++) {
            if (slot_of_user(u) >= 0 || real_pad_on(u)) continue;
            g_user[i] = (LONG)u;
            log("controle Bluetooth %d -> porta %lu\n", i + 1, (unsigned long)u + 1);
            break;
        }
    }
}

int  xh_read(int slot, btpad_state_t *out) { return read_pub(slot, out); }
void xh_flush_word(void *p) { flush_word(p); }

void xh_set_external(unsigned mask) { g_external = mask; }

int xh_user(int slot)
{
    LONG u;
    if (slot < 0 || slot >= BTPAD_MAX_PADS) return -1;
    u = g_user[slot];
    return (u >= 0 && u < BTPAD_MAX_PADS) ? (int)u : -1;
}

int xh_read_real(int user, btpad_gamepad_t *out)
{
    XINPUT_STATE s;
    if (!g_orig_get || user < 0 || user >= BTPAD_MAX_PADS || !out) return 0;
    if (g_orig_get((DWORD)user, 0, &s) != ERROR_SUCCESS) return 0;
    out->buttons       = s.Gamepad.wButtons;
    out->left_trigger  = s.Gamepad.bLeftTrigger;
    out->right_trigger = s.Gamepad.bRightTrigger;
    out->thumb_lx      = s.Gamepad.sThumbLX;
    out->thumb_ly      = s.Gamepad.sThumbLY;
    out->thumb_rx      = s.Gamepad.sThumbRX;
    out->thumb_ry      = s.Gamepad.sThumbRY;
    return 1;
}

int xh_take_rumble(int slot, uint8_t *strong, uint8_t *weak)
{
    LONG v = g_rumble[slot];
    if (!(v & 0x10000) || v == g_rumble_seen[slot]) return 0;
    g_rumble_seen[slot] = v;
    *strong = (uint8_t)((v >> 8) & 0xFF);
    *weak   = (uint8_t)(v & 0xFF);
    return 1;
}
