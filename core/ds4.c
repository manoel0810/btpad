/*
 * Driver do DualShock 4 (Bluetooth).
 * Layout dos relatorios conforme o driver hid-playstation do Linux.
 */
#include "bt_internal.h"

uint32_t crc32_calc(uint32_t crc, const uint8_t *d, int len)
{
    crc = ~crc;
    while (len--) {
        crc ^= *d++;
        for (int k = 0; k < 8; k++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
    }
    return ~crc;
}

static int16_t axis(uint8_t v)
{
    if (v == 0x80) return 0;
    return (int16_t)((v < 0x80) ? (((int)v - 128) * 256) : (((int)v - 128) * 258));
}

static int16_t axis_inv(uint8_t v)
{
    int32_t a = -(int32_t)axis(v);
    if (a > 32767) a = 32767;
    return (int16_t)a;
}

/* Cor da barra de luz por jogador, como no PS4. */
static const uint8_t player_color[4][3] = {
    { 0x00, 0x00, 0x40 },  /* 1 azul */
    { 0x40, 0x00, 0x00 },  /* 2 vermelho */
    { 0x00, 0x40, 0x00 },  /* 3 verde */
    { 0x20, 0x00, 0x20 },  /* 4 rosa */
};

static void ds4_send_output(bt_conn_t *c)
{
    uint8_t buf[1 + 78];
    uint8_t *r = buf + 1;
    memset(buf, 0, sizeof(buf));
    buf[0] = 0xA2;              /* HIDP DATA | OUTPUT */
    r[0] = 0x11;                /* report id */
    r[1] = 0xC0;                /* HID + CRC32 */
    r[2] = 0x00;
    r[3] = 0x07;                /* habilita motor + led + blink */
    r[6] = c->rumble_r;         /* motor fraco (direita) */
    r[7] = c->rumble_l;         /* motor forte (esquerda) */
    if (c->slot >= 0 && c->slot < 4) {
        r[8]  = player_color[c->slot][0];
        r[9]  = player_color[c->slot][1];
        r[10] = player_color[c->slot][2];
    }
    /* CRC sobre o byte 0xA2 + 74 bytes do relatorio, gravado nos 4 ultimos */
    uint32_t crc = crc32_calc(0, buf, 1 + 74);
    r[74] = (uint8_t)crc;
    r[75] = (uint8_t)(crc >> 8);
    r[76] = (uint8_t)(crc >> 16);
    r[77] = (uint8_t)(crc >> 24);
    hid_send_intr(c, buf, sizeof(buf));
}

static void ds4_on_open(bt_conn_t *c)
{
    /* GET_REPORT feature 0x02 (calibracao): faz o DS4 passar a mandar o
     * relatorio completo 0x11 em vez do simplificado 0x01.
     * Clones (ex.: GameSir T4n Lite) nao respondem a esse pedido, mas ja
     * mandam 0x11 por conta propria; a resposta e ignorada, entao tanto faz. */
    static const uint8_t get_feature[2] = { 0x43, 0x02 };
    hid_send_ctrl(c, get_feature, 2);
    c->out_dirty = 1;           /* manda cor do jogador no proximo tick */
}

static uint8_t trig_curve(uint8_t v)
{
    unsigned n, x = 0, bit = 1u << 14;
    if (!v) return 0;
    n = (unsigned)v * 255u;
    /* Raiz quadrada: compensa a folga inicial dos gatilhos em modo DS4 sem perder o curso analogico. */
    while (bit) {
        if ((x | bit) * (x | bit) <= n) x |= bit;
        bit >>= 1;
    }
    return (x > 255u) ? 255 : (uint8_t)x;
}

static void ds4_on_input(bt_conn_t *c, const uint8_t *r, int len, btpad_gamepad_t *out)
{
    const uint8_t *b;
    (void)c;
    if (r[0] == 0x11 && len >= 12) b = r + 3;       /* relatorio completo */
    else if (r[0] == 0x01 && len >= 10) b = r + 1;  /* relatorio simples */
    else return;

    /* b: LX LY RX RY btn0 btn1 btn2 L2 R2 */
    uint16_t bt = 0;
    switch (b[4] & 0x0F) {      /* hat do direcional */
    case 0: bt |= BTPAD_DPAD_UP; break;
    case 1: bt |= BTPAD_DPAD_UP | BTPAD_DPAD_RIGHT; break;
    case 2: bt |= BTPAD_DPAD_RIGHT; break;
    case 3: bt |= BTPAD_DPAD_DOWN | BTPAD_DPAD_RIGHT; break;
    case 4: bt |= BTPAD_DPAD_DOWN; break;
    case 5: bt |= BTPAD_DPAD_DOWN | BTPAD_DPAD_LEFT; break;
    case 6: bt |= BTPAD_DPAD_LEFT; break;
    case 7: bt |= BTPAD_DPAD_UP | BTPAD_DPAD_LEFT; break;
    default: break;
    }
    if (b[4] & 0x10) bt |= BTPAD_X;               /* quadrado */
    if (b[4] & 0x20) bt |= BTPAD_A;               /* X */
    if (b[4] & 0x40) bt |= BTPAD_B;               /* circulo */
    if (b[4] & 0x80) bt |= BTPAD_Y;               /* triangulo */
    if (b[5] & 0x01) bt |= BTPAD_LEFT_SHOULDER;   /* L1 */
    if (b[5] & 0x02) bt |= BTPAD_RIGHT_SHOULDER;  /* R1 */
    if (b[5] & 0x10) bt |= BTPAD_BACK;            /* share */
    if (b[5] & 0x20) bt |= BTPAD_START;           /* options */
    if (b[5] & 0x40) bt |= BTPAD_LEFT_THUMB;      /* L3 */
    if (b[5] & 0x80) bt |= BTPAD_RIGHT_THUMB;     /* R3 */
    if (b[6] & 0x01) bt |= BTPAD_GUIDE;           /* PS */
    if (b[6] & 0x02) bt |= BTPAD_BACK;            /* clique no touchpad */

    out->buttons = bt;
    out->thumb_lx = axis(b[0]);
    out->thumb_ly = axis_inv(b[1]);
    out->thumb_rx = axis(b[2]);
    out->thumb_ry = axis_inv(b[3]);
    out->left_trigger  = g_bt.trig_max ? (b[7] ? 255 : 0) : trig_curve(b[7]);
    out->right_trigger = g_bt.trig_max ? (b[8] ? 255 : 0) : trig_curve(b[8]);
}

const hid_driver_t ds4_driver = {
    "DualShock 4",
    ds4_on_open,
    ds4_on_input,
    ds4_send_output,
};
