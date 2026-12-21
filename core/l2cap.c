/*
 * L2CAP minimo: so o necessario para os dois canais HID
 * (controle PSM 0x11 e interrupcao PSM 0x13) e para o SDP (PSM 0x01,
 * um canal nosso e um do controle), modo basico, sem retransmissao.
 */
#include "bt_internal.h"

#define SIG_CMD_REJECT   0x01
#define SIG_CONN_REQ     0x02
#define SIG_CONN_RSP     0x03
#define SIG_CONF_REQ     0x04
#define SIG_CONF_RSP     0x05
#define SIG_DISCONN_REQ  0x06
#define SIG_DISCONN_RSP  0x07
#define SIG_ECHO_REQ     0x08
#define SIG_ECHO_RSP     0x09
#define SIG_INFO_REQ     0x0A
#define SIG_INFO_RSP     0x0B

static uint8_t sig_id = 1;

static uint8_t next_id(void)
{
    uint8_t id = sig_id++;
    if (sig_id == 0) sig_id = 1;
    return id;
}

void l2cap_reset(bt_conn_t *c, int index)
{
    memset(&c->ctrl, 0, sizeof(c->ctrl));
    memset(&c->intr, 0, sizeof(c->intr));
    memset(&c->sdpc, 0, sizeof(c->sdpc));
    memset(&c->sdps, 0, sizeof(c->sdps));
    c->ctrl.psm = PSM_HID_CTRL;
    c->intr.psm = PSM_HID_INTR;
    c->sdpc.psm = c->sdps.psm = PSM_SDP;
    c->ctrl.lcid = (uint16_t)(0x0040 + index * 2);
    c->intr.lcid = (uint16_t)(0x0041 + index * 2);
    c->sdpc.lcid = (uint16_t)(0x0050 + index);
    c->sdps.lcid = (uint16_t)(0x0058 + index);
    c->rx_len = c->rx_expect = 0;
}

void l2cap_send(bt_conn_t *c, uint16_t cid, const uint8_t *data, int len)
{
    uint8_t buf[8 + BT_TX_MAX];
    if (len > BT_TX_MAX) return;
    wr16(buf, (uint16_t)(c->handle | 0x2000)); /* PB=10: inicio, auto-flush */
    wr16(buf + 2, (uint16_t)(len + 4));
    wr16(buf + 4, (uint16_t)len);
    wr16(buf + 6, cid);
    memcpy(buf + 8, data, len);
    g_bt.plat.send_acl(g_bt.plat.ctx, buf, 8 + len);
}

static void sig_send(bt_conn_t *c, uint8_t code, uint8_t id, const uint8_t *data, int len)
{
    uint8_t buf[64];
    if (len > 60) return;
    buf[0] = code;
    buf[1] = id;
    wr16(buf + 2, (uint16_t)len);
    memcpy(buf + 4, data, len);
    l2cap_send(c, L2CAP_SIG_CID, buf, 4 + len);
}

static void send_conf_req(bt_conn_t *c, l2cap_chan_t *ch)
{
    uint8_t d[8];
    wr16(d, ch->rcid);
    wr16(d + 2, 0);          /* flags */
    d[4] = 0x01;             /* opcao MTU */
    d[5] = 2;
    wr16(d + 6, L2CAP_MTU);
    sig_send(c, SIG_CONF_REQ, next_id(), d, 8);
}

static void connect_chan(bt_conn_t *c, l2cap_chan_t *ch)
{
    uint8_t d[4];
    ch->started = 1;
    wr16(d, ch->psm);
    wr16(d + 2, ch->lcid);
    sig_send(c, SIG_CONN_REQ, next_id(), d, 4);
}

void l2cap_start_outgoing(bt_conn_t *c)
{
    c->host_opens = 1;
    connect_chan(c, &c->ctrl);
}

void l2cap_open_chan(bt_conn_t *c, l2cap_chan_t *ch)
{
    connect_chan(c, ch);
}

static void chan_clear(l2cap_chan_t *ch)
{
    ch->rcid = 0;
    ch->started = ch->our_conf_ok = ch->their_conf_ok = 0;
}

/* Fecha um canal nosso. A resposta (Disconnect Response) nao precisa de
 * tratamento: o canal ja fica livre aqui. */
void l2cap_close_chan(bt_conn_t *c, l2cap_chan_t *ch)
{
    if (ch->rcid) {
        uint8_t d[4];
        wr16(d, ch->rcid);
        wr16(d + 2, ch->lcid);
        sig_send(c, SIG_DISCONN_REQ, next_id(), d, 4);
    }
    chan_clear(ch);
}

static int chan_open(const l2cap_chan_t *ch)
{
    return ch->rcid && ch->our_conf_ok && ch->their_conf_ok;
}

static void check_open(bt_conn_t *c)
{
    if (c->host_opens && chan_open(&c->ctrl) && !c->intr.started)
        connect_chan(c, &c->intr);
    if (!c->hid_open && chan_open(&c->ctrl) && chan_open(&c->intr))
        hid_on_open(c);
    if (c->sdp_state == SDP_OPENING && chan_open(&c->sdpc)) {
        c->sdp_state = SDP_QUERY;
        sdp_client_on_open(c);
    }
}

static l2cap_chan_t *chan_by_lcid(bt_conn_t *c, uint16_t lcid)
{
    if (c->ctrl.lcid == lcid) return &c->ctrl;
    if (c->intr.lcid == lcid) return &c->intr;
    if (c->sdpc.lcid == lcid) return &c->sdpc;
    if (c->sdps.lcid == lcid) return &c->sdps;
    return NULL;
}

static void on_signal(bt_conn_t *c, uint8_t code, uint8_t id, const uint8_t *d, int len)
{
    l2cap_chan_t *ch;
    uint8_t r[16];

    switch (code) {
    case SIG_CONN_REQ: { /* psm scid */
        if (len < 4) break;
        uint16_t psm = rd16(d), scid = rd16(d + 2);
        ch = psm == PSM_HID_CTRL ? &c->ctrl : psm == PSM_HID_INTR ? &c->intr
           : psm == PSM_SDP ? &c->sdps : NULL;
        if (psm != PSM_SDP)   /* o SDP do controle e logado em sdp.c, a cada consulta */
            LOG("L2CAP: controle abriu o PSM %04X%s\n", psm, ch ? "" : " (nao suportado)");
        wr16(r + 2, scid);
        wr16(r + 6, 0);
        if (!ch || ch->rcid) {
            wr16(r, 0);
            wr16(r + 4, ch ? 0x0004 : 0x0002);  /* sem recursos (ja aberto) / PSM nao suportado */
            sig_send(c, SIG_CONN_RSP, id, r, 8);
            break;
        }
        ch->rcid = scid;
        ch->started = 1;
        wr16(r, ch->lcid);
        wr16(r + 4, 0x0000);      /* sucesso */
        sig_send(c, SIG_CONN_RSP, id, r, 8);
        send_conf_req(c, ch);
        break;
    }

    case SIG_CONN_RSP: { /* dcid scid result status */
        if (len < 8) break;
        uint16_t dcid = rd16(d), scid = rd16(d + 2), result = rd16(d + 4);
        ch = chan_by_lcid(c, scid);
        if (!ch) break;
        if (result == 0) {
            ch->rcid = dcid;
            send_conf_req(c, ch);
        } else if (result != 1) { /* 1 = pendente */
            if (ch == &c->sdpc) {  /* sem SDP o controle ainda funciona: so segue sem VID/PID */
                chan_clear(ch);
                sdp_client_abort(c, "canal SDP recusado");
                break;
            }
            LOG("L2CAP: canal PSM %04X recusado (%04X)\n", ch->psm, result);
            hci_disconnect(c->handle, 0x13);
        }
        break;
    }

    case SIG_CONF_REQ: { /* dcid flags opcoes... aceitamos tudo */
        if (len < 4) break;
        ch = chan_by_lcid(c, rd16(d));
        if (!ch) break;
        wr16(r, ch->rcid);
        wr16(r + 2, 0);
        wr16(r + 4, 0);           /* sucesso */
        sig_send(c, SIG_CONF_RSP, id, r, 6);
        ch->their_conf_ok = 1;
        check_open(c);
        break;
    }

    case SIG_CONF_RSP: { /* scid flags result */
        if (len < 6) break;
        ch = chan_by_lcid(c, rd16(d));
        if (!ch) break;
        if (rd16(d + 4) == 0) {
            ch->our_conf_ok = 1;
            check_open(c);
        } else {
            LOG("L2CAP: configuracao recusada (%04X)\n", rd16(d + 4));
        }
        break;
    }

    case SIG_DISCONN_REQ: /* dcid scid */
        if (len < 4) break;
        sig_send(c, SIG_DISCONN_RSP, id, d, 4);
        ch = chan_by_lcid(c, rd16(d));
        if (ch) {
            chan_clear(ch);
            if (ch == &c->ctrl || ch == &c->intr) {
                if (c->hid_open) hid_on_close(c);
            } else if (ch == &c->sdpc) {
                sdp_client_abort(c, "canal SDP fechado pelo controle");
            }
        }
        break;

    case SIG_ECHO_REQ:
        sig_send(c, SIG_ECHO_RSP, id, d, len > 60 ? 60 : len);
        break;

    case SIG_INFO_REQ: {
        if (len < 2) break;
        uint16_t type = rd16(d);
        wr16(r, type);
        if (type == 0x0002) {         /* extended features: nenhuma */
            wr16(r + 2, 0);
            memset(r + 4, 0, 4);
            sig_send(c, SIG_INFO_RSP, id, r, 8);
        } else if (type == 0x0003) {  /* fixed channels: so signaling */
            wr16(r + 2, 0);
            memset(r + 4, 0, 8);
            r[4] = 0x02;
            sig_send(c, SIG_INFO_RSP, id, r, 12);
        } else {
            wr16(r + 2, 0x0001);      /* nao suportado */
            sig_send(c, SIG_INFO_RSP, id, r, 4);
        }
        break;
    }

    case SIG_CMD_REJECT:
        LOG("L2CAP: comando rejeitado pelo controle\n");
        break;

    default:
        break;
    }
}

static void on_pdu(bt_conn_t *c, const uint8_t *pdu, int len)
{
    uint16_t plen = rd16(pdu), cid = rd16(pdu + 2);
    const uint8_t *d = pdu + 4;
    if (plen + 4 > len) return;

    if (cid == L2CAP_SIG_CID) {
        while (plen >= 4) {
            uint16_t clen = rd16(d + 2);
            if (clen + 4 > plen) break;
            on_signal(c, d[0], d[1], d + 4, clen);
            d += 4 + clen;
            plen -= 4 + clen;
        }
    } else if (cid == c->ctrl.lcid) {
        hid_on_ctrl_data(c, d, plen);
    } else if (cid == c->intr.lcid) {
        hid_on_intr_data(c, d, plen);
    } else if (cid == c->sdpc.lcid && c->sdpc.rcid) {
        sdp_client_on_data(c, d, plen);
    } else if (cid == c->sdps.lcid && c->sdps.rcid) {
        sdp_server_on_data(c, d, plen);
    }
}

/* Pacote ACL vindo do dongle: remonta fragmentos e entrega o PDU L2CAP. */
void btpad_on_acl(const uint8_t *buf, int len)
{
    if (len < 4) return;
    uint16_t hdr = rd16(buf);
    uint16_t handle = hdr & 0x0FFF;
    uint8_t pb = (hdr >> 12) & 0x3;
    uint16_t dlen = rd16(buf + 2);
    const uint8_t *d = buf + 4;
    bt_conn_t *c = conn_by_handle(handle);
    if (!c || dlen + 4 > len) return;

    if (pb != 0x1) {               /* inicio de PDU */
        if (dlen < 2) return;
        c->rx_expect = rd16(d) + 4;
        c->rx_len = 0;
        if (c->rx_expect > BT_RX_MAX) { c->rx_expect = 0; return; }
    } else if (!c->rx_expect) {
        return;                    /* continuacao sem inicio */
    }
    if (c->rx_len + dlen > BT_RX_MAX) { c->rx_expect = c->rx_len = 0; return; }
    memcpy(c->rx + c->rx_len, d, dlen);
    c->rx_len += dlen;
    if (c->rx_len >= c->rx_expect) {
        on_pdu(c, c->rx, c->rx_expect);
        c->rx_len = c->rx_expect = 0;
    }
}
