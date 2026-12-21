#ifndef BT_INTERNAL_H
#define BT_INTERNAL_H

#include <string.h>
#include "btpad.h"

#define BT_MAX_CONNS   BTPAD_MAX_PADS
#define BT_RX_MAX      1024
#define BT_TX_MAX      700

#define PSM_SDP        0x0001
#define PSM_HID_CTRL   0x0011
#define PSM_HID_INTR   0x0013

/* estado do cliente SDP de cada conexao */
#define SDP_IDLE       0
#define SDP_OPENING    1   /* abrindo o canal L2CAP */
#define SDP_QUERY      2   /* consulta enviada, esperando resposta */
#define SDP_DONE       3   /* terminou (com ou sem VID/PID) */
#define SDP_TIMEOUT_MS 1500
#define L2CAP_SIG_CID  0x0001
#define L2CAP_MTU      672

#define LOG(...) do { if (g_bt.plat.log) g_bt.plat.log(__VA_ARGS__); } while (0)

static inline uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static inline void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

typedef struct {
    uint16_t psm;
    uint16_t lcid;        /* nosso CID */
    uint16_t rcid;        /* CID do controle */
    uint8_t  started;     /* pedimos conexao / aceitamos conexao */
    uint8_t  our_conf_ok; /* controle aceitou nosso Configure Request */
    uint8_t  their_conf_ok; /* respondemos o Configure Request dele */
} l2cap_chan_t;

struct hid_driver;

typedef struct {
    int      used;
    int      outgoing;     /* nos iniciamos (pareamento) */
    int      connected;    /* ACL estabelecido */
    uint16_t handle;
    uint8_t  bdaddr[6];

    l2cap_chan_t ctrl, intr;
    int      hid_open;
    int      host_opens;   /* nos abrimos os canais HID (saida, ou entrada sem iniciativa do controle) */
    uint32_t enc_ms;       /* conexao de entrada: quando a criptografia ligou (0 = nao esperando) */

    l2cap_chan_t sdpc, sdps;   /* SDP: nosso cliente (saida) e o do controle (entrada) */
    uint8_t  sdp_state;        /* SDP_IDLE .. SDP_DONE */
    uint32_t sdp_ms;           /* ultimo passo do cliente SDP (tempo limite) */
    int      hid_pending;      /* canais HID prontos, esperando o SDP para escolher o driver */
    uint16_t sdp_tid;
    uint8_t  sdp_cont[16];
    uint8_t  sdp_cont_len;
    uint8_t  sdp_buf[256];     /* lista de atributos remontada */
    int      sdp_len;
    uint16_t vid, pid, vid_src; /* do SDP Device ID; vid 0 = desconhecido */

    uint8_t  rx[BT_RX_MAX];
    int      rx_len, rx_expect;

    int      slot;
    const struct hid_driver *drv;
    uint8_t  rumble_l, rumble_r;
    int      out_dirty;
    uint32_t last_out_ms;
} bt_conn_t;

typedef struct hid_driver {
    const char *name;
    void (*on_open)(bt_conn_t *c);
    void (*on_input)(bt_conn_t *c, const uint8_t *report, int len, btpad_gamepad_t *out);
    void (*send_output)(bt_conn_t *c);
} hid_driver_t;

typedef struct {
    btpad_platform_t plat;
    uint8_t  local_addr[6];
    int      ready;
    uint32_t pairing_until;
    int      pairing;
    int      inquiry_active;
    int      connecting;
    int      trig_max;
    bt_conn_t conns[BT_MAX_CONNS];
    btpad_state_t pads[BTPAD_MAX_PADS];
} bt_global_t;

extern bt_global_t g_bt;

/* hci.c */
void hci_send(uint16_t opcode, const uint8_t *params, uint8_t plen);
void hci_disconnect(uint16_t handle, uint8_t reason);
void btpad_on_hci_event(const uint8_t *ev, int len);
void btpad_pairing_tick(uint32_t now);
void hci_conn_tick(uint32_t now);
bt_conn_t *conn_by_handle(uint16_t handle);
bt_conn_t *conn_by_addr(const uint8_t *bdaddr);
void fmt_addr(const uint8_t *a, char *out);

/* l2cap.c */
void btpad_on_acl(const uint8_t *buf, int len);
void l2cap_start_outgoing(bt_conn_t *c);
void l2cap_send(bt_conn_t *c, uint16_t cid, const uint8_t *data, int len);
void l2cap_reset(bt_conn_t *c, int index);
void l2cap_open_chan(bt_conn_t *c, l2cap_chan_t *ch);
void l2cap_close_chan(bt_conn_t *c, l2cap_chan_t *ch);

/* sdp.c */
void sdp_client_start(bt_conn_t *c);
void sdp_client_on_open(bt_conn_t *c);
void sdp_client_on_data(bt_conn_t *c, const uint8_t *d, int len);
void sdp_client_abort(bt_conn_t *c, const char *why);
void sdp_server_on_data(bt_conn_t *c, const uint8_t *d, int len);

/* hid.c */
const char *hid_model_name(uint16_t vid, uint16_t pid);
void hid_on_open(bt_conn_t *c);
void hid_on_close(bt_conn_t *c);
void hid_on_ctrl_data(bt_conn_t *c, const uint8_t *d, int len);
void hid_on_intr_data(bt_conn_t *c, const uint8_t *d, int len);
void hid_send_intr(bt_conn_t *c, const uint8_t *d, int len);
void hid_send_ctrl(bt_conn_t *c, const uint8_t *d, int len);

/* ds4.c */
extern const hid_driver_t ds4_driver;
uint32_t crc32_calc(uint32_t crc, const uint8_t *d, int len);

#endif
