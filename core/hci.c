/*
 * Camada HCI: inicializacao do dongle, inquiry (busca), conexao,
 * autenticacao (Secure Simple Pairing "just works") e chaves de pareamento.
 */
#include <stdio.h>
#include "bt_internal.h"

bt_global_t g_bt;

/* Opcodes (OGF << 10 | OCF) */
#define OP_INQUIRY              0x0401
#define OP_INQUIRY_CANCEL       0x0402
#define OP_CREATE_CONN          0x0405
#define OP_DISCONNECT           0x0406
#define OP_ACCEPT_CONN          0x0409
#define OP_REJECT_CONN          0x040A
#define OP_LINK_KEY_REPLY       0x040B
#define OP_LINK_KEY_NEG_REPLY   0x040C
#define OP_PIN_CODE_REPLY       0x040D
#define OP_AUTH_REQUESTED       0x0411
#define OP_SET_CONN_ENCRYPTION  0x0413
#define OP_IO_CAP_REPLY         0x042B
#define OP_USER_CONFIRM_REPLY   0x042C
#define OP_SET_EVENT_MASK       0x0C01
#define OP_RESET                0x0C03
#define OP_WRITE_SCAN_ENABLE    0x0C1A
#define OP_WRITE_CLASS_OF_DEV   0x0C24
#define OP_WRITE_SSP_MODE       0x0C56
#define OP_READ_BD_ADDR         0x1009

/* Eventos */
#define EV_INQUIRY_COMPLETE     0x01
#define EV_INQUIRY_RESULT       0x02
#define EV_CONN_COMPLETE        0x03
#define EV_CONN_REQUEST         0x04
#define EV_DISCONN_COMPLETE     0x05
#define EV_AUTH_COMPLETE        0x06
#define EV_ENCRYPTION_CHANGE    0x08
#define EV_CMD_COMPLETE         0x0E
#define EV_CMD_STATUS           0x0F
#define EV_NUM_COMPLETED_PKTS   0x13
#define EV_PIN_CODE_REQUEST     0x16
#define EV_LINK_KEY_REQUEST     0x17
#define EV_LINK_KEY_NOTIFY      0x18
#define EV_INQUIRY_RESULT_RSSI  0x22
#define EV_EXT_INQUIRY_RESULT   0x2F
#define EV_IO_CAP_REQUEST       0x31
#define EV_USER_CONFIRM_REQUEST 0x33
#define EV_SSP_COMPLETE         0x36

/* ---------- fila de comandos (o dongle aceita N comandos por vez) ---------- */

#define CMDQ_SIZE 16
typedef struct { uint16_t op; uint8_t len; uint8_t p[32]; } hci_cmd_t;
static hci_cmd_t cmdq[CMDQ_SIZE];
static int cmdq_head, cmdq_tail;
static int cmd_credits = 1;

static void hci_pump(void)
{
    while (cmd_credits > 0 && cmdq_head != cmdq_tail) {
        hci_cmd_t *c = &cmdq[cmdq_head];
        uint8_t buf[3 + 32];
        wr16(buf, c->op);
        buf[2] = c->len;
        memcpy(buf + 3, c->p, c->len);
        g_bt.plat.send_cmd(g_bt.plat.ctx, buf, 3 + c->len);
        cmd_credits--;
        cmdq_head = (cmdq_head + 1) % CMDQ_SIZE;
    }
}

void hci_send(uint16_t op, const uint8_t *params, uint8_t plen)
{
    int next = (cmdq_tail + 1) % CMDQ_SIZE;
    if (next == cmdq_head || plen > 32) {
        LOG("HCI: fila cheia, comando %04X descartado\n", op);
        return;
    }
    cmdq[cmdq_tail].op = op;
    cmdq[cmdq_tail].len = plen;
    if (plen) memcpy(cmdq[cmdq_tail].p, params, plen);
    cmdq_tail = next;
    hci_pump();
}

void hci_disconnect(uint16_t handle, uint8_t reason)
{
    uint8_t p[3];
    wr16(p, handle);
    p[2] = reason;
    hci_send(OP_DISCONNECT, p, 3);
}

static void hci_addr_cmd(uint16_t op, const uint8_t *bdaddr)
{
    hci_send(op, bdaddr, 6);
}

/* ---------- conexoes ---------- */

void fmt_addr(const uint8_t *a, char *out)
{
    /* BD_ADDR vem little-endian: imprime do byte 5 ao 0 */
    sprintf(out, "%02X:%02X:%02X:%02X:%02X:%02X", a[5], a[4], a[3], a[2], a[1], a[0]);
}

bt_conn_t *conn_by_handle(uint16_t handle)
{
    for (int i = 0; i < BT_MAX_CONNS; i++)
        if (g_bt.conns[i].used && g_bt.conns[i].connected && g_bt.conns[i].handle == handle)
            return &g_bt.conns[i];
    return NULL;
}

bt_conn_t *conn_by_addr(const uint8_t *bdaddr)
{
    for (int i = 0; i < BT_MAX_CONNS; i++)
        if (g_bt.conns[i].used && memcmp(g_bt.conns[i].bdaddr, bdaddr, 6) == 0)
            return &g_bt.conns[i];
    return NULL;
}

static bt_conn_t *conn_alloc(const uint8_t *bdaddr, int outgoing)
{
    for (int i = 0; i < BT_MAX_CONNS; i++) {
        bt_conn_t *c = &g_bt.conns[i];
        if (!c->used) {
            memset(c, 0, sizeof(*c));
            c->used = 1;
            c->outgoing = outgoing;
            c->handle = 0xFFFF;
            c->slot = -1;
            memcpy(c->bdaddr, bdaddr, 6);
            l2cap_reset(c, i);
            return c;
        }
    }
    return NULL;
}

static void conn_free(bt_conn_t *c)
{
    if (c->hid_open) hid_on_close(c);
    c->used = 0;
}

/* ---------- pareamento (busca ativa) ---------- */

static void start_inquiry(void)
{
    /* LAP GIAC 0x9E8B33, duracao 5 * 1.28s, sem limite de respostas */
    uint8_t p[5] = { 0x33, 0x8B, 0x9E, 0x05, 0x00 };
    g_bt.inquiry_active = 1;
    hci_send(OP_INQUIRY, p, 5);
}

void btpad_start_pairing(uint32_t seconds)
{
    if (!g_bt.ready) return;
    g_bt.pairing = 1;
    g_bt.pairing_until = g_bt.plat.now_ms(g_bt.plat.ctx) + seconds * 1000;
    LOG("Pareamento: procurando controles por %u s. Coloque o controle em modo de pareamento.\n",
        (unsigned)seconds);
    if (!g_bt.inquiry_active && !g_bt.connecting) start_inquiry();
}

void btpad_stop_pairing(void)
{
    if (!g_bt.pairing && !g_bt.inquiry_active) return;
    g_bt.pairing = 0;
    if (g_bt.inquiry_active) {
        hci_send(OP_INQUIRY_CANCEL, NULL, 0);
        g_bt.inquiry_active = 0;
    }
    LOG("Pareamento: cancelado.\n");
}

int btpad_is_pairing(void) { return g_bt.pairing; }
int btpad_is_ready(void) { return g_bt.ready; }

void btpad_pairing_tick(uint32_t now)
{
    if (g_bt.pairing && (int32_t)(now - g_bt.pairing_until) >= 0) {
        g_bt.pairing = 0;
        if (g_bt.inquiry_active) {
            hci_send(OP_INQUIRY_CANCEL, NULL, 0);
            g_bt.inquiry_active = 0;
        }
        LOG("Pareamento: tempo esgotado.\n");
    }
}

void hci_conn_tick(uint32_t now)
{
    for (int i = 0; i < BT_MAX_CONNS; i++) {
        bt_conn_t *c = &g_bt.conns[i];
        if (!c->used || !c->connected) continue;
        if ((c->sdp_state == SDP_OPENING || c->sdp_state == SDP_QUERY) &&
            (int32_t)(now - c->sdp_ms) >= SDP_TIMEOUT_MS)
            sdp_client_abort(c, "sem resposta");
        if (!c->enc_ms) continue;
        if (c->ctrl.started) { c->enc_ms = 0; continue; }  /* o controle abriu */
        if ((int32_t)(now - c->enc_ms) >= 1000) {
            char s[18];
            fmt_addr(c->bdaddr, s);
            LOG("L2CAP: %s nao abriu o HID; abrindo pelo host\n", s);
            c->enc_ms = 0;
            l2cap_start_outgoing(c);
        }
    }
}

static int cod_is_gamepad(const uint8_t *cod)
{
    uint32_t v = cod[0] | (cod[1] << 8) | ((uint32_t)cod[2] << 16);
    uint32_t major = (v >> 8) & 0x1F;
    uint32_t minor_type = (v >> 2) & 0x0F;
    uint32_t kbd_mouse = (v >> 6) & 0x03;
    /* joystick/gamepad, ou "periferico sem categoria" sem teclado/mouse:
     * alguns clones (ex.: GameSir em modo DS4) anunciam assim. */
    return major == 0x05 && kbd_mouse == 0 && minor_type <= 0x02;
}

static void on_inquiry_result(const uint8_t *bdaddr, uint8_t psrm, const uint8_t *cod, uint16_t clock)
{
    char s[18];
    if (!g_bt.pairing || g_bt.connecting) return;
    fmt_addr(bdaddr, s);
    if (!cod_is_gamepad(cod)) {
        LOG("Inquiry: %s ignorado (CoD %02X%02X%02X nao e controle)\n", s, cod[2], cod[1], cod[0]);
        return;
    }
    if (conn_by_addr(bdaddr)) return;
    bt_conn_t *c = conn_alloc(bdaddr, 1);
    if (!c) { LOG("Inquiry: sem espaco para mais controles\n"); return; }

    LOG("Inquiry: controle encontrado %s, conectando...\n", s);
    g_bt.connecting = 1;
    if (g_bt.inquiry_active) {
        hci_send(OP_INQUIRY_CANCEL, NULL, 0);
        g_bt.inquiry_active = 0;
    }
    uint8_t p[13];
    memcpy(p, bdaddr, 6);
    wr16(p + 6, 0xCC18);           /* DM1 DH1 DM3 DH3 DM5 DH5 */
    p[8] = psrm;
    p[9] = 0;
    wr16(p + 10, clock | 0x8000);  /* clock offset valido */
    p[12] = 1;                     /* permite role switch */
    hci_send(OP_CREATE_CONN, p, 13);
}

/* ---------- eventos ---------- */

static void on_cmd_complete(uint16_t op, uint8_t status, const uint8_t *ret, int rlen)
{
    (void)rlen;
    if (status) LOG("HCI: comando %04X falhou, status %02X\n", op, status);
    switch (op) {
    case OP_READ_BD_ADDR:
        if (!status) {
            char s[18];
            memcpy(g_bt.local_addr, ret, 6);
            fmt_addr(g_bt.local_addr, s);
            LOG("Dongle: endereco %s\n", s);
        }
        break;
    case OP_WRITE_SCAN_ENABLE:
        if (!status && !g_bt.ready) {
            g_bt.ready = 1;
            LOG("Dongle pronto. Controles ja pareados podem reconectar (botao PS).\n");
        }
        break;
    case OP_INQUIRY_CANCEL:
        g_bt.inquiry_active = 0;
        break;
    }
}

static void on_conn_failed(bt_conn_t *c)
{
    if (c && c->outgoing) g_bt.connecting = 0;
    if (c) conn_free(c);
    if (g_bt.pairing && !g_bt.inquiry_active && !g_bt.connecting) start_inquiry();
}

void btpad_on_hci_event(const uint8_t *ev, int len)
{
    uint8_t code = ev[0];
    const uint8_t *p = ev + 2;
    int plen = ev[1];
    char s[18];
    bt_conn_t *c;

    if (len < 2 || plen + 2 > len) return;

    switch (code) {
    case EV_CMD_COMPLETE:
        if (plen < 4) break;
        cmd_credits = p[0];
        on_cmd_complete(rd16(p + 1), p[3], p + 4, plen - 4);
        hci_pump();
        break;

    case EV_CMD_STATUS:
        if (plen < 4) break;
        cmd_credits = p[1];
        if (p[0]) {
            uint16_t op = rd16(p + 2);
            LOG("HCI: status %02X para comando %04X\n", p[0], op);
            if (op == OP_CREATE_CONN) {
                for (int i = 0; i < BT_MAX_CONNS; i++)
                    if (g_bt.conns[i].used && g_bt.conns[i].outgoing && !g_bt.conns[i].connected)
                        on_conn_failed(&g_bt.conns[i]);
            } else if (op == OP_INQUIRY) {
                g_bt.inquiry_active = 0;
            }
        }
        hci_pump();
        break;

    case EV_INQUIRY_RESULT:  /* num(1) bdaddr(6) psrm(1) reserved(2) cod(3) clock(2) */
        if (plen >= 15) on_inquiry_result(p + 1, p[7], p + 10, rd16(p + 13));
        break;
    case EV_INQUIRY_RESULT_RSSI: /* num bdaddr psrm reserved(1) cod clock rssi */
    case EV_EXT_INQUIRY_RESULT:
        if (plen >= 15) on_inquiry_result(p + 1, p[7], p + 9, rd16(p + 12));
        break;
    case EV_INQUIRY_COMPLETE:
        g_bt.inquiry_active = 0;
        if (g_bt.pairing && !g_bt.connecting) start_inquiry();
        break;

    case EV_CONN_REQUEST: { /* bdaddr cod(3) link_type */
        if (plen < 10) break;
        const uint8_t *addr = p;
        uint8_t key[16];
        int known = g_bt.plat.key_load(g_bt.plat.ctx, addr, key);
        fmt_addr(addr, s);
        if (p[9] == 0x01 && (known || g_bt.pairing) && !conn_by_addr(addr) && conn_alloc(addr, 0)) {
            uint8_t r[7];
            memcpy(r, addr, 6);
            r[6] = 0x00; /* queremos ser master: permite varios controles */
            LOG("Conexao de entrada de %s aceita\n", s);
            hci_send(OP_ACCEPT_CONN, r, 7);
        } else {
            uint8_t r[7];
            memcpy(r, addr, 6);
            r[6] = 0x0F; /* endereco nao aceito */
            LOG("Conexao de entrada de %s recusada (nao pareado)\n", s);
            hci_send(OP_REJECT_CONN, r, 7);
        }
        break;
    }

    case EV_CONN_COMPLETE: /* status handle(2) bdaddr link_type enc */
        if (plen < 11) break;
        c = conn_by_addr(p + 3);
        fmt_addr(p + 3, s);
        if (!c) {
            if (p[0] == 0) hci_disconnect(rd16(p + 1) & 0x0FFF, 0x13);
            break;
        }
        if (p[0] != 0) {
            LOG("Conexao com %s falhou (status %02X)\n", s, p[0]);
            on_conn_failed(c);
            break;
        }
        c->handle = rd16(p + 1) & 0x0FFF;
        c->connected = 1;
        LOG("ACL conectado: %s handle %03X\n", s, c->handle);
        {
            /* Autentica e criptografa tambem na conexao de entrada: o DS4 (e
             * clones) reconectam e esperam o host fazer isso antes de abrir os
             * canais HID; sem isso ficam parados e desistem (motivo 0x13). */
            uint8_t h[2];
            wr16(h, c->handle);
            hci_send(OP_AUTH_REQUESTED, h, 2);
        }
        break;

    case EV_DISCONN_COMPLETE: /* status handle reason */
        if (plen < 4) break;
        c = conn_by_handle(rd16(p + 1) & 0x0FFF);
        if (c) {
            int retry = c->outgoing && !c->hid_open;
            fmt_addr(c->bdaddr, s);
            LOG("Desconectado: %s (motivo %02X)\n", s, p[3]);
            if (retry) g_bt.connecting = 0;
            conn_free(c);
            if (retry && g_bt.pairing && !g_bt.inquiry_active && !g_bt.connecting)
                start_inquiry();
        }
        break;

    case EV_AUTH_COMPLETE: /* status handle */
        if (plen < 3) break;
        c = conn_by_handle(rd16(p + 1) & 0x0FFF);
        if (!c) break;
        if (p[0]) {
            LOG("Autenticacao falhou (status %02X)\n", p[0]);
            hci_disconnect(c->handle, 0x05);
        } else {
            uint8_t e[3];
            fmt_addr(c->bdaddr, s);
            LOG("Autenticado: %s\n", s);
            wr16(e, c->handle);
            e[2] = 1;
            hci_send(OP_SET_CONN_ENCRYPTION, e, 3);
        }
        break;

    case EV_ENCRYPTION_CHANGE: /* status handle enabled */
        if (plen < 4) break;
        c = conn_by_handle(rd16(p + 1) & 0x0FFF);
        if (!c) break;
        if (p[0]) LOG("Criptografia falhou (status %02X), seguindo mesmo assim\n", p[0]);
        else LOG("Criptografia %s\n", p[3] ? "ligada" : "desligada");
        /* Pergunta o VID/PID ao controle (SDP Device ID). Na saida, o HID so
         * abre quando o SDP termina (sdp_finish); na entrada corre junto. */
        if (c->sdp_state == SDP_IDLE) sdp_client_start(c);
        /* Entrada: o DS4 original abre os canais HID sozinho; alguns clones
         * (ex.: GameSir T4n Lite) esperam o host. Damos um tempo ao controle
         * e, se ele nao abrir, abrimos nos (hci_conn_tick). */
        if (!c->outgoing && !c->ctrl.started) c->enc_ms = g_bt.plat.now_ms(g_bt.plat.ctx) | 1;
        break;

    case EV_PIN_CODE_REQUEST: { /* controles antigos: PIN "0000" */
        uint8_t r[23] = { 0 };
        memcpy(r, p, 6);
        r[6] = 4;
        memcpy(r + 7, "0000", 4);
        hci_send(OP_PIN_CODE_REPLY, r, 23);
        break;
    }

    case EV_LINK_KEY_REQUEST: {
        uint8_t r[22];
        c = conn_by_addr(p);
        memcpy(r, p, 6);
        fmt_addr(p, s);
        /* Em pareamento de saida (Inquiry), forca troca de chave nova para
         * nao travar em chave antiga se o controle apagou o pareamento. */
        if ((!c || !c->outgoing) && g_bt.plat.key_load(g_bt.plat.ctx, p, r + 6)) {
            LOG("Chave pedida para %s: enviada a salva\n", s);
            hci_send(OP_LINK_KEY_REPLY, r, 22);
        } else {
            LOG("Chave pedida para %s: negociando chave nova\n", s);
            hci_addr_cmd(OP_LINK_KEY_NEG_REPLY, p);
        }
        break;
    }

    case EV_LINK_KEY_NOTIFY: /* bdaddr key(16) type */
        if (plen < 23) break;
        fmt_addr(p, s);
        LOG("Pareado com %s (chave salva)\n", s);
        g_bt.plat.key_save(g_bt.plat.ctx, p, p + 6);
        break;

    case EV_IO_CAP_REQUEST: {
        uint8_t r[9];
        memcpy(r, p, 6);
        r[6] = 0x03; /* NoInputNoOutput -> "just works" */
        r[7] = 0x00; /* sem OOB */
        r[8] = 0x04; /* general bonding, sem MITM: queremos guardar a chave */
        hci_send(OP_IO_CAP_REPLY, r, 9);
        break;
    }

    case EV_USER_CONFIRM_REQUEST:
        hci_addr_cmd(OP_USER_CONFIRM_REPLY, p);
        break;

    case EV_NUM_COMPLETED_PKTS:
    case EV_SSP_COMPLETE:
        break;

    default:
        break;
    }
}

/* ---------- inicializacao ---------- */

void btpad_init(const btpad_platform_t *plat)
{
    static const uint8_t event_mask[8] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x1F };
    static const uint8_t ssp_on[1] = { 0x01 };
    static const uint8_t cod[3] = { 0x04, 0x01, 0x00 };   /* computador/desktop */
    static const uint8_t page_scan[1] = { 0x02 };          /* aceita conexoes, invisivel */

    memset(&g_bt, 0, sizeof(g_bt));
    g_bt.plat = *plat;
    cmdq_head = cmdq_tail = 0;
    cmd_credits = 1;

    /* Os comandos saem um por vez, conforme o dongle responde. */
    hci_send(OP_RESET, NULL, 0);
    hci_send(OP_SET_EVENT_MASK, event_mask, 8);
    hci_send(OP_READ_BD_ADDR, NULL, 0);
    hci_send(OP_WRITE_SSP_MODE, ssp_on, 1);
    hci_send(OP_WRITE_CLASS_OF_DEV, cod, 3);
    hci_send(OP_WRITE_SCAN_ENABLE, page_scan, 1);
}
