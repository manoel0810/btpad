/*
 * HID host: distribui os slots de jogador (1 a 4), escolhe o driver do
 * controle e expoe o estado no formato XInput.
 */
#include "bt_internal.h"

#define HIDP_DATA_INPUT   0xA1
#define HIDP_DATA_OUTPUT  0xA2

/* Modelos conhecidos pelo VID/PID do SDP Device ID. drv NULL = ainda sem
 * driver proprio; por enquanto cai no DS4. */
static const struct {
    uint16_t vid, pid;
    const char *name;
    const hid_driver_t *drv;
} models[] = {
    { 0x054C, 0x05C4, "DualShock 4 (v1)",      &ds4_driver },
    { 0x054C, 0x09CC, "DualShock 4 (v2)",      &ds4_driver },
    { 0x054C, 0x0BA0, "DualShock 4 (adaptador)", &ds4_driver },
    { 0x054C, 0x0CE6, "DualSense",             NULL },
    { 0x054C, 0x0DF2, "DualSense Edge",        NULL },
    { 0x057E, 0x2009, "Switch Pro Controller", NULL },
    { 0x057E, 0x2006, "Joy-Con (L)",           NULL },
    { 0x057E, 0x2007, "Joy-Con (R)",           NULL },
    { 0x045E, 0x02E0, "Xbox One S",            NULL },
    { 0x045E, 0x0B13, "Xbox Series",           NULL },
};

const char *hid_model_name(uint16_t vid, uint16_t pid)
{
    for (unsigned i = 0; i < sizeof(models) / sizeof(models[0]); i++)
        if (models[i].vid == vid && models[i].pid == pid) return models[i].name;
    return NULL;
}

static const hid_driver_t *pick_driver(bt_conn_t *c)
{
    char s[18];
    if (!c->vid) return &ds4_driver;   /* sem SDP Device ID: comportamento antigo */
    for (unsigned i = 0; i < sizeof(models) / sizeof(models[0]); i++) {
        if (models[i].vid == c->vid && models[i].pid == c->pid) {
            if (models[i].drv) return models[i].drv;
            fmt_addr(c->bdaddr, s);
            LOG("HID: %s (%s) ainda nao tem driver proprio; tentando como DualShock 4\n",
                s, models[i].name);
            return &ds4_driver;
        }
    }
    fmt_addr(c->bdaddr, s);
    LOG("HID: %s com VID/PID %04X:%04X desconhecido; tentando como DualShock 4\n", s, c->vid, c->pid);
    return &ds4_driver;
}

void hid_on_open(bt_conn_t *c)
{
    char s[18];
    int slot = -1;
    /* O driver depende do VID/PID: se o SDP ainda esta em andamento,
     * espera ele terminar (sdp_finish chama de novo). */
    if (c->sdp_state == SDP_OPENING || c->sdp_state == SDP_QUERY) {
        c->hid_pending = 1;
        return;
    }
    for (int i = 0; i < BTPAD_MAX_PADS; i++) {
        if (!g_bt.pads[i].connected) { slot = i; break; }
    }
    fmt_addr(c->bdaddr, s);
    if (slot < 0) {
        LOG("HID: %s conectado, mas os 4 slots estao ocupados\n", s);
        hci_disconnect(c->handle, 0x13);
        return;
    }
    c->hid_open = 1;
    c->slot = slot;
    c->drv = pick_driver(c);
    memset(&g_bt.pads[slot], 0, sizeof(g_bt.pads[slot]));
    g_bt.pads[slot].connected = 1;
    strncpy(g_bt.pads[slot].name, c->drv->name, sizeof(g_bt.pads[slot].name) - 1);

    if (c->outgoing) {
        g_bt.connecting = 0;
        g_bt.pairing = 0;   /* um controle por pareamento */
    }
    LOG("HID: %s pronto como jogador %d (%s)\n", s, slot + 1, c->drv->name);
    if (c->drv->on_open) c->drv->on_open(c);
}

void hid_on_close(bt_conn_t *c)
{
    if (!c->hid_open) return;
    c->hid_open = 0;
    if (c->slot >= 0) {
        LOG("HID: jogador %d saiu\n", c->slot + 1);
        memset(&g_bt.pads[c->slot], 0, sizeof(g_bt.pads[c->slot]));
    }
    c->slot = -1;
}

void hid_send_intr(bt_conn_t *c, const uint8_t *d, int len)
{
    if (c->intr.rcid) l2cap_send(c, c->intr.rcid, d, len);
}

void hid_send_ctrl(bt_conn_t *c, const uint8_t *d, int len)
{
    if (c->ctrl.rcid) l2cap_send(c, c->ctrl.rcid, d, len);
}

void hid_on_ctrl_data(bt_conn_t *c, const uint8_t *d, int len)
{
    (void)c; (void)d; (void)len;
    /* respostas de GET_REPORT/SET_REPORT: ignoradas por enquanto */
}

void hid_on_intr_data(bt_conn_t *c, const uint8_t *d, int len)
{
    if (!c->hid_open || c->slot < 0 || len < 2 || d[0] != HIDP_DATA_INPUT) return;
    btpad_state_t *st = &g_bt.pads[c->slot];
    c->drv->on_input(c, d + 1, len - 1, &st->pad);
    st->packet++;
}

int btpad_get_state(int slot, btpad_state_t *out)
{
    if (slot < 0 || slot >= BTPAD_MAX_PADS) return 0;
    *out = g_bt.pads[slot];
    return out->connected;
}

void btpad_set_rumble(int slot, uint8_t left_strong, uint8_t right_weak)
{
    for (int i = 0; i < BT_MAX_CONNS; i++) {
        bt_conn_t *c = &g_bt.conns[i];
        if (c->used && c->hid_open && c->slot == slot) {
            if (c->rumble_l != left_strong || c->rumble_r != right_weak) {
                c->rumble_l = left_strong;
                c->rumble_r = right_weak;
                c->out_dirty = 1;
            }
        }
    }
}

void btpad_set_trig_max(int max_on_touch)
{
    g_bt.trig_max = max_on_touch ? 1 : 0;
}

int btpad_get_trig_max(void)
{
    return g_bt.trig_max;
}

void btpad_tick(void)
{
    uint32_t now = g_bt.plat.now_ms(g_bt.plat.ctx);
    btpad_pairing_tick(now);
    hci_conn_tick(now);
    for (int i = 0; i < BT_MAX_CONNS; i++) {
        bt_conn_t *c = &g_bt.conns[i];
        /* no maximo um relatorio de saida a cada 20 ms por controle */
        if (c->used && c->hid_open && c->out_dirty && now - c->last_out_ms >= 20) {
            c->out_dirty = 0;
            c->last_out_ms = now;
            if (c->drv->send_output) c->drv->send_output(c);
        }
    }
}

/* ---------- remontagem do fluxo USB em pacotes HCI ---------- */

static uint8_t evbuf[2 + 255];
static int evlen;
static uint8_t aclbuf[4 + BT_RX_MAX];
static int acllen;

void btpad_usb_event_in(const uint8_t *d, int n)
{
    while (n > 0) {
        int need = evlen < 2 ? 2 - evlen : 2 + evbuf[1] - evlen;
        int take = n < need ? n : need;
        memcpy(evbuf + evlen, d, take);
        evlen += take; d += take; n -= take;
        if (evlen >= 2 && evlen == 2 + evbuf[1]) {
            btpad_on_hci_event(evbuf, evlen);
            evlen = 0;
            /* No USB todo evento HCI comeca num pacote novo, entao o que
             * sobrar neste pacote e lixo. Alguns chips Barrot (33FA:0010/0012)
             * anexam um byte extra apos certos eventos; sem este descarte ele
             * viraria o inicio do proximo evento e dessincronizaria tudo. */
            return;
        }
    }
}

void btpad_usb_acl_in(const uint8_t *d, int n)
{
    while (n > 0) {
        int need = acllen < 4 ? 4 - acllen : 4 + rd16(aclbuf + 2) - acllen;
        int take = n < need ? n : need;
        memcpy(aclbuf + acllen, d, take);
        acllen += take; d += take; n -= take;
        if (acllen >= 4) {
            int total = 4 + rd16(aclbuf + 2);
            if (total > (int)sizeof(aclbuf)) { acllen = 0; continue; } /* lixo: descarta */
            if (acllen == total) {
                btpad_on_acl(aclbuf, acllen);
                acllen = 0;
            }
        }
    }
}
