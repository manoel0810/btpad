/*
 * SDP (Service Discovery Protocol, L2CAP PSM 0x0001).
 *
 * Cliente: depois da criptografia, pergunta ao controle pelo registro
 * Device ID (UUID 0x1200) e le VendorID (0x0201), ProductID (0x0202) e
 * VendorIDSource (0x0205). O VID/PID escolhe o driver (hid.c). Se o SDP
 * falhar ou demorar, a conexao segue sem VID/PID, como antes.
 *
 * Servidor minimo: alguns controles consultam o SDP do host ao conectar.
 * Respondemos "nenhum servico", que e uma resposta valida pelo protocolo.
 *
 * Atencao: ao contrario do resto do Bluetooth, o SDP e BIG-ENDIAN.
 */
#include "bt_internal.h"

#define SDP_ERROR_RSP          0x01
#define SDP_SEARCH_REQ         0x02
#define SDP_SEARCH_RSP         0x03
#define SDP_ATTR_REQ           0x04
#define SDP_SEARCH_ATTR_REQ    0x06
#define SDP_SEARCH_ATTR_RSP    0x07

/* tipos de elemento de dados */
#define DE_UINT 1
#define DE_DES  6

static uint16_t rd16be(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
static uint32_t rd32be(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static void wr16be(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }

/* ---------- elementos de dados ---------- */

/* Le o cabecalho de um elemento em p. Devolve 1 e preenche tipo, tamanho do
 * valor e tamanho do cabecalho; 0 se estiver malformado ou passar de end. */
static int de_hdr(const uint8_t *p, const uint8_t *end, uint8_t *type, uint32_t *len, int *hl)
{
    if (p >= end) return 0;
    uint8_t t = p[0] >> 3, s = p[0] & 7;
    int h = 1;
    uint32_t n;
    if (t == 0)      n = 0;                         /* nil */
    else if (s <= 4) n = 1u << s;                   /* 1, 2, 4, 8 ou 16 bytes */
    else {
        int extra = s == 5 ? 1 : s == 6 ? 2 : 4;
        if (end - p < 1 + extra) return 0;
        n = s == 5 ? p[1] : s == 6 ? rd16be(p + 1) : rd32be(p + 1);
        h += extra;
    }
    if ((uint32_t)(end - p) < (uint32_t)h + n) return 0;
    *type = t; *len = n; *hl = h;
    return 1;
}

static uint32_t de_uint(const uint8_t *v, uint32_t len)
{
    if (len == 1) return v[0];
    if (len == 2) return rd16be(v);
    if (len == 4) return rd32be(v);
    return 0;
}

/* Percorre a lista de registros (DES de DES de pares atributo/valor) e
 * pega o primeiro registro que tiver VendorID. */
static void parse_device_id(bt_conn_t *c)
{
    const uint8_t *p = c->sdp_buf, *end = c->sdp_buf + c->sdp_len;
    uint8_t t; uint32_t n; int hl;

    if (!de_hdr(p, end, &t, &n, &hl) || t != DE_DES) return;
    const uint8_t *rec = p + hl, *rend = rec + n;
    while (rec < rend) {
        if (!de_hdr(rec, rend, &t, &n, &hl)) return;
        const uint8_t *a = rec + hl, *aend = a + n;
        uint16_t vid = 0, pid = 0, src = 0;
        int have_vid = 0;
        if (t == DE_DES) {
            while (a < aend) {
                uint8_t ti, tv; uint32_t ni, nv; int hi, hv;
                if (!de_hdr(a, aend, &ti, &ni, &hi) || ti != DE_UINT || ni != 2) break;
                uint16_t id = rd16be(a + hi);
                a += hi + ni;
                if (!de_hdr(a, aend, &tv, &nv, &hv)) break;
                if (tv == DE_UINT) {
                    uint32_t val = de_uint(a + hv, nv);
                    if (id == 0x0201) { vid = (uint16_t)val; have_vid = 1; }
                    else if (id == 0x0202) pid = (uint16_t)val;
                    else if (id == 0x0205) src = (uint16_t)val;
                }
                a += hv + nv;
            }
        }
        if (have_vid) {
            c->vid = vid; c->pid = pid; c->vid_src = src;
            return;
        }
        rec = aend;
    }
}

/* ---------- cliente ---------- */

static void send_request(bt_conn_t *c)
{
    static const uint8_t query[14] = {
        0x35, 0x03, 0x19, 0x12, 0x00,         /* busca: DES { UUID16 0x1200 (PnP Information) } */
        0x01, 0xF0,                           /* no maximo 496 bytes de atributos por resposta */
        0x35, 0x05, 0x0A, 0x02, 0x01, 0x02, 0x05 /* atributos: DES { faixa 0x0201..0x0205 } */
    };
    uint8_t pdu[5 + sizeof(query) + 1 + 16];
    int plen = (int)sizeof(query) + 1 + c->sdp_cont_len;

    pdu[0] = SDP_SEARCH_ATTR_REQ;
    wr16be(pdu + 1, ++c->sdp_tid);
    wr16be(pdu + 3, (uint16_t)plen);
    memcpy(pdu + 5, query, sizeof(query));
    pdu[5 + sizeof(query)] = c->sdp_cont_len;              /* estado de continuacao */
    memcpy(pdu + 6 + sizeof(query), c->sdp_cont, c->sdp_cont_len);
    l2cap_send(c, c->sdpc.rcid, pdu, 5 + plen);
    c->sdp_ms = g_bt.plat.now_ms(g_bt.plat.ctx);
}

static void sdp_finish(bt_conn_t *c)
{
    c->sdp_state = SDP_DONE;
    l2cap_close_chan(c, &c->sdpc);
    /* Saida (pareamento): o HID so abre depois do SDP. */
    if (c->outgoing && !c->ctrl.started) l2cap_start_outgoing(c);
    /* Canais HID ja prontos esperando o VID/PID para escolher o driver. */
    if (c->hid_pending) { c->hid_pending = 0; hid_on_open(c); }
}

void sdp_client_start(bt_conn_t *c)
{
    c->sdp_state = SDP_OPENING;
    c->sdp_ms = g_bt.plat.now_ms(g_bt.plat.ctx);
    c->sdp_len = 0;
    c->sdp_cont_len = 0;
    c->vid = c->pid = c->vid_src = 0;
    l2cap_open_chan(c, &c->sdpc);
}

void sdp_client_on_open(bt_conn_t *c)
{
    send_request(c);
}

void sdp_client_abort(bt_conn_t *c, const char *why)
{
    char s[18];
    if (c->sdp_state != SDP_OPENING && c->sdp_state != SDP_QUERY) return;
    fmt_addr(c->bdaddr, s);
    LOG("SDP: %s: %s; seguindo sem VID/PID\n", s, why);
    sdp_finish(c);
}

void sdp_client_on_data(bt_conn_t *c, const uint8_t *d, int len)
{
    char s[18];
    if (c->sdp_state != SDP_QUERY || len < 5) return;
    uint16_t plen = rd16be(d + 3);
    if (5 + plen > len || rd16be(d + 1) != c->sdp_tid) return;
    const uint8_t *p = d + 5;

    if (d[0] == SDP_ERROR_RSP) {
        fmt_addr(c->bdaddr, s);
        LOG("SDP: %s respondeu erro %04X\n", s, plen >= 2 ? rd16be(p) : 0);
        sdp_client_abort(c, "erro na consulta");
        return;
    }
    if (d[0] != SDP_SEARCH_ATTR_RSP || plen < 3) { sdp_client_abort(c, "resposta inesperada"); return; }

    uint16_t n = rd16be(p);
    if (2 + n + 1 > plen) { sdp_client_abort(c, "resposta truncada"); return; }
    if (c->sdp_len + n > (int)sizeof(c->sdp_buf)) { sdp_client_abort(c, "resposta grande demais"); return; }
    memcpy(c->sdp_buf + c->sdp_len, p + 2, n);
    c->sdp_len += n;

    uint8_t cl = p[2 + n];
    if (cl > 16 || 3 + n + cl > plen) { sdp_client_abort(c, "continuacao invalida"); return; }
    if (cl) {                                   /* ha mais: pede a proxima parte */
        memcpy(c->sdp_cont, p + 3 + n, cl);
        c->sdp_cont_len = cl;
        send_request(c);
        return;
    }

    parse_device_id(c);
    fmt_addr(c->bdaddr, s);
    if (c->vid) {
        const char *name = hid_model_name(c->vid, c->pid);
        LOG("SDP: %s e %04X:%04X%s%s (VID %s)\n", s, c->vid, c->pid,
            name ? " = " : "", name ? name : "",
            c->vid_src == 1 ? "Bluetooth SIG" : c->vid_src == 2 ? "USB-IF" : "de fonte desconhecida");
    } else {
        LOG("SDP: %s nao tem registro Device ID\n", s);
    }
    sdp_finish(c);
}

/* ---------- servidor minimo ---------- */

void sdp_server_on_data(bt_conn_t *c, const uint8_t *d, int len)
{
    uint8_t r[5 + 5];
    char s[18];
    int plen;
    if (len < 5 || !c->sdps.rcid) return;

    switch (d[0]) {
    case SDP_SEARCH_REQ:        /* 0 registros, sem continuacao */
        r[0] = SDP_SEARCH_RSP;
        memset(r + 5, 0, 5);
        plen = 5;
        break;
    case SDP_SEARCH_ATTR_REQ:   /* lista vazia: 2 bytes (DES vazio), sem continuacao */
        r[0] = SDP_SEARCH_ATTR_RSP;
        r[5] = 0x00; r[6] = 0x02; r[7] = 0x35; r[8] = 0x00; r[9] = 0x00;
        plen = 5;
        break;
    case SDP_ATTR_REQ:          /* nao temos registros: handle invalido */
        r[0] = SDP_ERROR_RSP;
        wr16be(r + 5, 0x0002);
        plen = 2;
        break;
    default:                    /* sintaxe invalida */
        r[0] = SDP_ERROR_RSP;
        wr16be(r + 5, 0x0003);
        plen = 2;
        break;
    }
    r[1] = d[1]; r[2] = d[2];   /* mesmo transaction ID */
    wr16be(r + 3, (uint16_t)plen);
    l2cap_send(c, c->sdps.rcid, r, 5 + plen);

    fmt_addr(c->bdaddr, s);
    LOG("SDP: %s consultou o nosso SDP (pedido %02X, respondido: nenhum servico)\n", s, d[0]);
}
