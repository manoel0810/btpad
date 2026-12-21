/*
 * btpad - pilha Bluetooth HID minima para controles, pensada para rodar
 * tanto no PC (libusb) quanto, depois, num plugin de Xbox 360 RGH.
 *
 * O nucleo (pasta core/) nao depende de sistema operacional: tudo que e
 * especifico da plataforma passa pela struct btpad_platform_t.
 */
#ifndef BTPAD_H
#define BTPAD_H

#include <stdint.h>

#define BTPAD_MAX_PADS 4

/* Mesmos bits do XINPUT_GAMEPAD do Xbox 360 (GUIDE incluso). */
#define BTPAD_DPAD_UP        0x0001
#define BTPAD_DPAD_DOWN      0x0002
#define BTPAD_DPAD_LEFT      0x0004
#define BTPAD_DPAD_RIGHT     0x0008
#define BTPAD_START          0x0010
#define BTPAD_BACK           0x0020
#define BTPAD_LEFT_THUMB     0x0040
#define BTPAD_RIGHT_THUMB    0x0080
#define BTPAD_LEFT_SHOULDER  0x0100
#define BTPAD_RIGHT_SHOULDER 0x0200
#define BTPAD_GUIDE          0x0400
#define BTPAD_A              0x1000
#define BTPAD_B              0x2000
#define BTPAD_X              0x4000
#define BTPAD_Y              0x8000

/* Layout identico ao XINPUT_GAMEPAD, para copiar direto no hook. */
typedef struct {
    uint16_t buttons;
    uint8_t  left_trigger;
    uint8_t  right_trigger;
    int16_t  thumb_lx, thumb_ly;   /* Y positivo = para cima, como no XInput */
    int16_t  thumb_rx, thumb_ry;
} btpad_gamepad_t;

typedef struct {
    int             connected;
    uint32_t        packet;        /* incrementa a cada relatorio recebido */
    btpad_gamepad_t pad;
    char            name[24];      /* nome do driver ("DualShock 4") */
} btpad_state_t;

typedef struct {
    /* Envia um comando HCI completo (opcode + len + params) ao dongle. */
    int  (*send_cmd)(void *ctx, const uint8_t *buf, int len);
    /* Envia um pacote ACL completo (header de 4 bytes + dados). */
    int  (*send_acl)(void *ctx, const uint8_t *buf, int len);
    /* Chaves de pareamento: retorna 1 se encontrou. */
    int  (*key_load)(void *ctx, const uint8_t bdaddr[6], uint8_t key[16]);
    void (*key_save)(void *ctx, const uint8_t bdaddr[6], const uint8_t key[16]);
    uint32_t (*now_ms)(void *ctx);
    void (*log)(const char *fmt, ...);
    void *ctx;
} btpad_platform_t;

void btpad_init(const btpad_platform_t *plat);

/* Dados brutos vindos do USB (podem chegar fragmentados; o nucleo remonta). */
void btpad_usb_event_in(const uint8_t *data, int len);  /* endpoint interrupt IN */
void btpad_usb_acl_in(const uint8_t *data, int len);    /* endpoint bulk IN */

/* Chamar periodicamente (a cada poucos ms). */
void btpad_tick(void);

int  btpad_is_ready(void);
/* Procura controles em modo de pareamento por `seconds` segundos. */
void btpad_start_pairing(uint32_t seconds);
void btpad_stop_pairing(void);
int  btpad_is_pairing(void);

int  btpad_get_state(int slot, btpad_state_t *out);
void btpad_set_rumble(int slot, uint8_t left_strong, uint8_t right_weak);
/* max=0 aplica curva analogica nos gatilhos; max=1 envia 255 ao menor toque. */
void btpad_set_trig_max(int max_on_touch);
int  btpad_get_trig_max(void);

#endif
