/*
 * Transporte USB do btpad no Xbox 360 (fase 2). Ver usb_transport.h.
 *
 * Segue o padrao dos drivers do proprio kernel (Wgc, armazenamento):
 *   AddDevice:    UsbdAddDeviceComplete(dev, 0), abre os endpoints e deixa
 *                 URBs de leitura sempre na fila (interrupt IN = eventos HCI,
 *                 bulk IN = ACL), reenviando cada uma na sua conclusao;
 *   RemoveDevice: cancela as URBs e fecha os endpoints em cadeia; a ultima
 *                 conclusao chama UsbdRemoveDeviceComplete.
 *
 * Os pontos marcados [?] dependem de detalhes do usbd.h ainda nao
 * confirmados no console.
 */
#include <xtl.h>
#include "usbd.h"
#include "usb_transport.h"
#include "../core/btpad.h"

/* Do xboxkrnl (simbolos no xboxkrnl.lib; o xtl.h nao declara). */
#ifdef __cplusplus
extern "C" {
#endif
UCHAR KeRaiseIrqlToDpcLevel(void);
VOID  KfLowerIrql(UCHAR Irql);
#ifdef __cplusplus
}
#endif

#define BT_CLASS     0xE0   /* Wireless Controller */
#define BT_SUBCLASS  0x01   /* RF Controller */
#define BT_PROTOCOL  0x01   /* Bluetooth Programming Interface */

#define EVT_BUF      64     /* maior evento HCI cabe em 2 pacotes de 64; o nucleo remonta */
#define ACL_BUF      1024   /* multiplo do maxpacket do bulk */
#define CMD_BUF      260    /* 3 + 255 */
#define ACL_RX_URBS  2
#define RX_RING      16384  /* registros [tipo][len lo][len hi][dados] */
#define TXQ          32

#define REC_EVT      1
#define REC_ACL      2

#define ST_NONE      0
#define ST_UP        1
#define ST_REMOVING  2

/* Uma URB e os dados do transporte que vao com ela. A URB vem primeiro:
 * na conclusao o kernel devolve o ponteiro da URB, e o resto e achado
 * pelo mesmo endereco (nao ha campo de contexto na URB). */
typedef struct {
    USBD_URB      urb;
    UCHAR        *buf;
    ULONG         cap;
    volatile LONG busy;   /* 1 = na fila do kernel */
} bt_urb_t;

typedef struct { int is_cmd; int len; UCHAR *data; } txpkt_t;

static USBD_DRIVER_OBJECT g_drv;
static volatile LONG      g_state = ST_NONE;
static volatile LONG      g_gen;
static PUSBD_DEVICE       g_dev;
static PUSBD_ENDPOINT     g_ep0, g_ep_evt, g_ep_acl_in, g_ep_acl_out;

static bt_urb_t *g_evt, *g_acl[ACL_RX_URBS], *g_cmd, *g_aclo, *g_close;
static int       g_close_step;

/* Fila de entrada: produtor = conclusoes (DPC), consumidor = thread. */
static UCHAR        *g_rx;
static volatile LONG g_rx_head, g_rx_tail;   /* head: produtor escreve; tail: consumidor */
static volatile LONG g_rx_lock;              /* produtores concorrentes (DPCs em nucleos diferentes) */

/* Fila de saida: so a thread mexe. */
static txpkt_t g_txq[TXQ];
static int     g_txq_head, g_txq_tail;

static bt_usb_stats_t g_st;

/* ---------------- memoria ---------------- */

/* Buffers de DMA em memoria fisica contigua. O Wgc usa memoria comum do
 * kernel (ja contigua), entao cache comum deve servir. [?] */
static void *phys_alloc(ULONG size)
{
    void *p = XPhysicalAlloc(size, MAXULONG_PTR, 0, PAGE_READWRITE);
    if (p) memset(p, 0, size);
    return p;
}

static bt_urb_t *urb_alloc(ULONG cap)
{
    bt_urb_t *u = (bt_urb_t *)phys_alloc(sizeof(bt_urb_t));
    if (!u) return NULL;
    if (cap) {
        u->buf = (UCHAR *)phys_alloc(cap);
        if (!u->buf) return NULL;
        u->cap = cap;
    }
    return u;
}

/* ---------------- fila de entrada (DPC -> thread) ---------------- */

static void rx_push(int type, const UCHAR *d, ULONG len)
{
    ULONG need = 3 + len, used, i;
    LONG head;
    while (InterlockedCompareExchange(&g_rx_lock, 1, 0) != 0) { }
    head = g_rx_head;
    used = (ULONG)(head - g_rx_tail);
    if (used + need > RX_RING) {
        g_st.rx_drop++;
    } else {
        g_rx[head % RX_RING]       = (UCHAR)type;
        g_rx[(head + 1) % RX_RING] = (UCHAR)len;
        g_rx[(head + 2) % RX_RING] = (UCHAR)(len >> 8);
        for (i = 0; i < len; i++) g_rx[(head + 3 + i) % RX_RING] = d[i];
        __lwsync();                      /* dados antes do indice */
        g_rx_head = head + (LONG)need;
    }
    __lwsync();
    g_rx_lock = 0;
}

static int rx_pop(int *type, UCHAR *out, ULONG *len)
{
    LONG tail = g_rx_tail;
    ULONG n, i;
    if (tail == g_rx_head) return 0;
    __lwsync();                          /* indice antes dos dados */
    *type = g_rx[tail % RX_RING];
    n = g_rx[(tail + 1) % RX_RING] | (g_rx[(tail + 2) % RX_RING] << 8);
    for (i = 0; i < n; i++) out[i] = g_rx[(tail + 3 + i) % RX_RING];
    *len = n;
    __lwsync();
    g_rx_tail = tail + 3 + (LONG)n;
    return 1;
}

/* ---------------- URBs de leitura ---------------- */

static VOID rx_done(PUSBD_URB urb, NTSTATUS status);

static void rx_submit(bt_urb_t *u, PUSBD_ENDPOINT ep, UCHAR flags)
{
    memset(&u->urb, 0, sizeof(u->urb));
    u->urb.Completion = rx_done;
    u->urb.Endpoint   = ep;
    /* Flags != 0 liga o "buffer rounding" do TD do controlador (bit 18 da
     * palavra 0): aceita pacote curto. Sem ele, um pacote menor que o buffer
     * vira erro (data underrun). Visto no console: o ACL IN com 0 nunca
     * entregava nada e dava 0xC0050003. Toda leitura usa 1. */
    u->urb.Flags      = flags;
    u->urb.Buffer     = u->buf;
    u->urb.Length     = u->cap;
    u->busy = 1;
    UsbdQueueAsyncTransfer(g_dev, &u->urb);
}

static VOID rx_done(PUSBD_URB urb, NTSTATUS status)
{
    bt_urb_t *u = (bt_urb_t *)urb;      /* a URB e o 1o campo */
    int is_evt = (u == g_evt);
    u->busy = 0;
    if (status >= 0) {
        if (urb->Actual) {
            rx_push(is_evt ? REC_EVT : REC_ACL, u->buf, urb->Actual > u->cap ? u->cap : urb->Actual);
            if (is_evt) g_st.evt_in++; else g_st.acl_in++;
        }
    } else if (status != STATUS_USBD_CANCELLED) {
        g_st.usb_err++;
        g_st.last_err = status;
        /* Como o Wgc, seguimos reenviando; depois de muitos erros seguidos
         * ele chama UsbdResetDevice. Aqui so contamos, por ora. [?] */
    }
    if (g_state == ST_UP && status != STATUS_USBD_CANCELLED)
        rx_submit(u, is_evt ? g_ep_evt : g_ep_acl_in, 1);
}

/* ---------------- URBs de escrita ---------------- */

static VOID tx_done(PUSBD_URB urb, NTSTATUS status)
{
    bt_urb_t *u = (bt_urb_t *)urb;
    if (status < 0 && status != STATUS_USBD_CANCELLED) {
        g_st.usb_err++;
        g_st.last_err = status;
    }
    __lwsync();
    u->busy = 0;
}

/* Chamado so pela thread. */
static void tx_submit(bt_urb_t *u, const txpkt_t *p)
{
    UCHAR irql;
    memcpy(u->buf, p->data, p->len);
    memset(&u->urb, 0, sizeof(u->urb));
    u->urb.Completion = tx_done;
    u->urb.Buffer     = u->buf;
    u->urb.Length     = (ULONG)p->len;
    if (p->is_cmd) {
        /* Comando HCI: control transfer de classe para a interface 0. */
        u->urb.Endpoint            = g_ep0;
        u->urb.Setup.bmRequestType = 0x20;
        u->urb.Setup.bRequest      = 0x00;
        u->urb.Setup.wValue_le     = 0;
        u->urb.Setup.wIndex_le     = 0;
        u->urb.Setup.wLength_le    = UsbLe16((USHORT)p->len);
        g_st.cmd_out++;
    } else {
        u->urb.Endpoint = g_ep_acl_out;
        g_st.acl_out++;
    }
    u->busy = 1;
    /* Os drivers do kernel enviam de DPC; da thread, subimos o IRQL. [?] */
    irql = KeRaiseIrqlToDpcLevel();
    UsbdQueueAsyncTransfer(g_dev, &u->urb);
    KfLowerIrql(irql);
}

static int tx_push(int is_cmd, const unsigned char *buf, int len)
{
    int next = (g_txq_tail + 1) % TXQ;
    if (len <= 0 || len > (is_cmd ? CMD_BUF : ACL_BUF) || next == g_txq_head || g_state != ST_UP) {
        g_st.tx_drop++;
        return -1;
    }
    memcpy(g_txq[g_txq_tail].data, buf, len);
    g_txq[g_txq_tail].is_cmd = is_cmd;
    g_txq[g_txq_tail].len = len;
    g_txq_tail = next;
    return len;
}

int bt_usb_send_cmd(void *ctx, const unsigned char *buf, int len) { (void)ctx; return tx_push(1, buf, len); }
int bt_usb_send_acl(void *ctx, const unsigned char *buf, int len) { (void)ctx; return tx_push(0, buf, len); }

/* Mantem a ordem da fila: so envia o proximo quando a URB do seu tipo
 * estiver livre; um pacote do outro tipo nao passa a frente. */
static void tx_flush(void)
{
    while (g_txq_head != g_txq_tail && g_state == ST_UP) {
        txpkt_t *p = &g_txq[g_txq_head];
        bt_urb_t *u = p->is_cmd ? g_cmd : g_aclo;
        if (u->busy) break;
        tx_submit(u, p);
        g_txq_head = (g_txq_head + 1) % TXQ;
    }
}

/* ---------------- callbacks do Usbd (DPC) ---------------- */

static BOOL bt_match(const USB_INTERFACE_DESCRIPTOR *ifd, const USB_DEVICE_DESCRIPTOR *dd,
                     PUSBD_DRIVER_OBJECT self)
{
    (void)dd; (void)self;
    /* Interface 0 = HCI (eventos, ACL). A 1 (SCO isocrono) fica sem dono.
     * Um dongle por vez. */
    return ifd->bInterfaceClass == BT_CLASS && ifd->bInterfaceSubClass == BT_SUBCLASS &&
           ifd->bInterfaceProtocol == BT_PROTOCOL && ifd->bInterfaceNumber == 0 &&
           g_state == ST_NONE;
}

static VOID bt_add_device(PUSBD_DEVICE dev)
{
    const USB_ENDPOINT_DESCRIPTOR *ei = UsbdGetEndpointDescriptor(dev, 0, 3, 1);
    const USB_ENDPOINT_DESCRIPTOR *bi = UsbdGetEndpointDescriptor(dev, 0, 2, 1);
    const USB_ENDPOINT_DESCRIPTOR *bo = UsbdGetEndpointDescriptor(dev, 0, 2, 0);
    int i;

    if (!ei || !bi || !bo || g_state != ST_NONE) {
        UsbdAddDeviceComplete(dev, (NTSTATUS)0xC0000001L);
        return;
    }
    dev->DriverContext = &g_drv;
    g_dev = dev;
    UsbdAddDeviceComplete(dev, 0);

    UsbdOpenDefaultEndpoint(dev, &g_ep0);
    if (UsbdOpenEndpoint(dev, 3, ei->bEndpointAddress, UsbLe16(ei->wMaxPacketSize_le) & 0x7FF,
                         ei->bInterval, &g_ep_evt) < 0 ||
        UsbdOpenEndpoint(dev, 2, bi->bEndpointAddress, UsbLe16(bi->wMaxPacketSize_le) & 0x7FF,
                         0, &g_ep_acl_in) < 0 ||
        UsbdOpenEndpoint(dev, 2, bo->bEndpointAddress, UsbLe16(bo->wMaxPacketSize_le) & 0x7FF,
                         0, &g_ep_acl_out) < 0) {
        g_st.usb_err++;
        return;   /* fica em ST_NONE; o RemoveDevice fecha o que abriu */
    }

    g_rx_head = g_rx_tail = 0;
    g_state = ST_UP;
    InterlockedIncrement(&g_gen);
    rx_submit(g_evt, g_ep_evt, 1);
    for (i = 0; i < ACL_RX_URBS; i++) rx_submit(g_acl[i], g_ep_acl_in, 1);
}

/* Fecha um endpoint por vez; cada conclusao fecha o proximo. */
static VOID close_next(PUSBD_URB urb, NTSTATUS status)
{
    PUSBD_ENDPOINT *eps[3] = { &g_ep_acl_out, &g_ep_acl_in, &g_ep_evt };
    (void)urb; (void)status;
    while (g_close_step < 3) {
        PUSBD_ENDPOINT *pe = eps[g_close_step++];
        if (*pe) {
            memset(&g_close->urb, 0, sizeof(g_close->urb));
            g_close->urb.Completion = close_next;
            g_close->urb.Endpoint = *pe;
            *pe = NULL;
            UsbdQueueCloseEndpoint(g_dev, &g_close->urb);
            return;
        }
    }
    if (g_close_step == 3) {
        g_close_step++;
        if (g_ep0) {
            memset(&g_close->urb, 0, sizeof(g_close->urb));
            g_close->urb.Completion = close_next;
            g_close->urb.Endpoint = g_ep0;
            g_ep0 = NULL;
            UsbdQueueCloseDefaultEndpoint(g_dev, &g_close->urb);
            return;
        }
    }
    {   /* tudo fechado */
        PUSBD_DEVICE dev = g_dev;
        g_dev = NULL;
        g_state = ST_NONE;
        UsbdRemoveDeviceComplete(dev);
    }
}

static VOID bt_remove_device(PUSBD_DEVICE dev)
{
    int i;
    if (dev != g_dev) { UsbdRemoveDeviceComplete(dev); return; }
    g_state = ST_REMOVING;
    /* As leituras pendentes voltam com STATUS_CANCELLED e nao sao
     * reenviadas. Cancelar antes de fechar e precaucao. [?] */
    if (g_evt->busy) UsbdCancelAsyncTransfer(&g_evt->urb);
    for (i = 0; i < ACL_RX_URBS; i++) if (g_acl[i]->busy) UsbdCancelAsyncTransfer(&g_acl[i]->urb);
    if (g_cmd->busy) UsbdCancelAsyncTransfer(&g_cmd->urb);
    if (g_aclo->busy) UsbdCancelAsyncTransfer(&g_aclo->urb);
    g_close_step = 0;
    close_next(NULL, 0);
}

/* ---------------- API ---------------- */

int bt_usb_init(void)
{
    int i;
    g_rx = (UCHAR *)phys_alloc(RX_RING);
    g_evt = urb_alloc(EVT_BUF);
    for (i = 0; i < ACL_RX_URBS; i++) g_acl[i] = urb_alloc(ACL_BUF);
    g_cmd = urb_alloc(CMD_BUF);
    g_aclo = urb_alloc(ACL_BUF);
    g_close = urb_alloc(0);
    if (!g_rx || !g_evt || !g_acl[ACL_RX_URBS - 1] || !g_cmd || !g_aclo || !g_close) return -1;
    for (i = 0; i < TXQ; i++) {
        g_txq[i].data = (UCHAR *)phys_alloc(ACL_BUF);
        if (!g_txq[i].data) return -1;
    }

    memset(&g_drv, 0, sizeof(g_drv));
    g_drv.Flags        = 0x00020000;   /* igual ao do Wgc [?] */
    g_drv.AddDevice    = bt_add_device;
    g_drv.RemoveDevice = bt_remove_device;
    g_drv.Match        = bt_match;
    UsbdRegisterDriverObject(&g_drv);
    return 0;
}

/* Pede ao kernel que reapresente os dispositivos que ficaram sem dono. Um
 * dongle ja plugado ao ligar e enumerado antes de o plugin registrar o
 * driver; sem isto, ele so aparece se for replugado (visto no console).
 * Chamado so pela thread, uma vez. Devolve 1 se o kernel terminou a
 * varredura, 0 se nao terminou no prazo (o contexto fica reservado). */
int bt_usb_rescan(unsigned long timeout_ms)
{
    static UCHAR *ctx;
    volatile LONG *signal;
    UCHAR *ev;
    UCHAR irql;
    DWORD t0;

    if (ctx) return 0;                               /* so uma vez */
    ctx = (UCHAR *)phys_alloc(USBD_TITLE_RESET_CTX_SIZE);
    if (!ctx) return 0;
    memset(ctx, 0, USBD_TITLE_RESET_CTX_SIZE);       /* sem drivers na lista: so as portas */

    /* KEVENT de notificacao, montado a mao (DISPATCHER_HEADER: Type, Absolute,
     * Size em ULONGs, Inserted, SignalState, WaitListHead vazia). */
    ev = ctx + USBD_TITLE_RESET_EVENT_OFS;
    ev[0] = 0;                                       /* NotificationEvent */
    ev[2] = 4;
    signal = (volatile LONG *)(ev + 4);
    *signal = 0;
    ((PVOID *)(ev + 8))[0] = ev + 8;
    ((PVOID *)(ev + 8))[1] = ev + 8;
    __lwsync();

    irql = KeRaiseIrqlToDpcLevel();                  /* como o resto do Usbd [?] */
    UsbdTitleDriverResetAllUnrecognizedPorts(ctx);
    KfLowerIrql(irql);

    t0 = GetTickCount();
    while (*signal == 0) {
        if (GetTickCount() - t0 > timeout_ms) return 0;
        Sleep(20);
    }
    return 1;
}

void bt_usb_shutdown(void)
{
    UsbdUnregisterDriverObject(&g_drv);
}

int           bt_usb_is_up(void)      { return g_state == ST_UP; }
unsigned long bt_usb_generation(void) { return (unsigned long)g_gen; }

void bt_usb_poll(void)
{
    static UCHAR pkt[ACL_BUF];
    int type;
    ULONG len;
    while (rx_pop(&type, pkt, &len)) {
        if (type == REC_EVT) btpad_usb_event_in(pkt, (int)len);
        else                 btpad_usb_acl_in(pkt, (int)len);
    }
    if (g_state != ST_UP) g_txq_head = g_txq_tail;   /* sem dongle: descarta */
    tx_flush();
}

void bt_usb_get_stats(bt_usb_stats_t *out)
{
    *out = g_st;
}
