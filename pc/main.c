/*
 * Versao PC: roda a pilha btpad no computador usando o dongle via libusb.
 *
 * Teclas:  p = parear novo controle (30 s)   q = sair
 * O rumble segue os gatilhos (L2 = motor forte, R2 = motor fraco), para
 * testar o caminho de saida.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

#ifdef _WIN32
#include <windows.h>
#include <conio.h>
#else
#include <time.h>
#include <sys/time.h>
#endif

#include <libusb.h>
#include "btpad.h"

#define KEYFILE "linkkeys.bin"
#define MAX_KEYS 16

/* ---------------- relogio e log ---------------- */

static uint32_t now_ms(void *ctx)
{
    (void)ctx;
#ifdef _WIN32
    return (uint32_t)GetTickCount();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
#endif
}

/* Bloco de estado: uma linha por controle, sempre no fim da tela. E
 * redesenhado no lugar com codigos ANSI (sobe N linhas e limpa ate o fim),
 * para nao poluir o terminal quando ha varios controles. */
static int  status_rows;                        /* linhas do bloco na tela */
static char status_last[BTPAD_MAX_PADS * 96];   /* ultimo conteudo desenhado */

static void status_erase(void)
{
    if (status_rows) {
        printf("\x1b[%dA\x1b[J", status_rows);
        fflush(stdout);         /* antes de qualquer fprintf(stderr) */
        status_rows = 0;
    }
    status_last[0] = 0;
}

static void log_fn(const char *fmt, ...)
{
    va_list ap;
    status_erase();             /* o log entra acima; o bloco volta no proximo print_status */
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    fflush(stdout);
}

/* ---------------- chaves de pareamento em arquivo ---------------- */

typedef struct { uint8_t addr[6]; uint8_t key[16]; } keyrec_t;
static keyrec_t keys[MAX_KEYS];
static int nkeys;

static void keys_load_file(void)
{
    FILE *f = fopen(KEYFILE, "rb");
    if (!f) return;
    nkeys = (int)fread(keys, sizeof(keyrec_t), MAX_KEYS, f);
    fclose(f);
    printf("%d controle(s) pareado(s) em %s\n", nkeys, KEYFILE);
}

static int key_load(void *ctx, const uint8_t addr[6], uint8_t key[16])
{
    (void)ctx;
    for (int i = 0; i < nkeys; i++)
        if (memcmp(keys[i].addr, addr, 6) == 0) { memcpy(key, keys[i].key, 16); return 1; }
    return 0;
}

static void key_save(void *ctx, const uint8_t addr[6], const uint8_t key[16])
{
    (void)ctx;
    int i;
    for (i = 0; i < nkeys; i++)
        if (memcmp(keys[i].addr, addr, 6) == 0) break;
    if (i == nkeys) {
        if (nkeys < MAX_KEYS) nkeys++;
        else i = MAX_KEYS - 1;      /* cheio: sobrescreve o ultimo */
    }
    memcpy(keys[i].addr, addr, 6);
    memcpy(keys[i].key, key, 16);
    FILE *f = fopen(KEYFILE, "wb");
    if (f) { fwrite(keys, sizeof(keyrec_t), nkeys, f); fclose(f); }
}

/* ---------------- transporte USB (HCI over USB) ---------------- */

static libusb_device_handle *dev;
static uint8_t ep_int_in, ep_bulk_in, ep_bulk_out;
static int mps_int, mps_bulk;
static volatile int usb_dead;

/* A pilha pode pedir envio de dentro dos callbacks do libusb, onde nao se
 * deve fazer I/O sincrono. Entao enfileiramos e o loop principal envia. */
#define TXQ 32
typedef struct { int is_cmd; int len; uint8_t buf[720]; } txpkt_t;
static txpkt_t txq[TXQ];
static int txq_head, txq_tail;

static int tx_push(int is_cmd, const uint8_t *buf, int len)
{
    int next = (txq_tail + 1) % TXQ;
    if (next == txq_head || len > (int)sizeof(txq[0].buf)) {
        status_erase();
        fprintf(stderr, "fila de envio cheia\n");
        return -1;
    }
    txq[txq_tail].is_cmd = is_cmd;
    txq[txq_tail].len = len;
    memcpy(txq[txq_tail].buf, buf, len);
    txq_tail = next;
    return len;
}

static int send_cmd(void *ctx, const uint8_t *buf, int len) { (void)ctx; return tx_push(1, buf, len); }
static int send_acl(void *ctx, const uint8_t *buf, int len) { (void)ctx; return tx_push(0, buf, len); }

static void tx_flush(void)
{
    while (txq_head != txq_tail) {
        txpkt_t *p = &txq[txq_head];
        int r, done = 0;
        if (p->is_cmd)  /* comandos HCI: control transfer de classe, interface 0 */
            r = libusb_control_transfer(dev, 0x20, 0x00, 0, 0, p->buf, (uint16_t)p->len, 1000);
        else
            r = libusb_bulk_transfer(dev, ep_bulk_out, p->buf, p->len, &done, 1000);
        if (r < 0) { status_erase(); fprintf(stderr, "envio USB falhou: %s\n", libusb_error_name(r)); }
        txq_head = (txq_head + 1) % TXQ;
    }
}

static void LIBUSB_CALL on_event(struct libusb_transfer *t)
{
    if (t->status == LIBUSB_TRANSFER_COMPLETED) {
        btpad_usb_event_in(t->buffer, t->actual_length);
    } else if (t->status != LIBUSB_TRANSFER_TIMED_OUT) {
        usb_dead = 1;
        return;
    }
    if (libusb_submit_transfer(t) < 0) usb_dead = 1;
}

static void LIBUSB_CALL on_acl(struct libusb_transfer *t)
{
    if (t->status == LIBUSB_TRANSFER_COMPLETED) {
        btpad_usb_acl_in(t->buffer, t->actual_length);
    } else if (t->status != LIBUSB_TRANSFER_TIMED_OUT) {
        usb_dead = 1;
        return;
    }
    if (libusb_submit_transfer(t) < 0) usb_dead = 1;
}

static uint16_t want_vid, want_pid;   /* filtro opcional VID:PID */

/* Abre o adaptador e testa se ele responde a um comando HCI de verdade.
 * Adaptadores ainda com o driver Bluetooth do Windows (sem WinUSB) falham
 * aqui e sao pulados, sem nenhuma alteracao neles. */
static int try_adapter(libusb_device *d)
{
    static const uint8_t read_version[3] = { 0x01, 0x10, 0x00 }; /* HCI Read Local Version */
    uint8_t ev[64];
    int r, got = 0;

    if (!ep_int_in || !ep_bulk_in || !ep_bulk_out) { printf("sem endpoints, pulando\n"); return 0; }
    r = libusb_open(d, &dev);
    if (r < 0) { printf("nao abriu (%s), pulando\n", libusb_error_name(r)); return 0; }
    libusb_set_auto_detach_kernel_driver(dev, 1);
    r = libusb_claim_interface(dev, 0);
    if (r >= 0)
        r = libusb_control_transfer(dev, 0x20, 0x00, 0, 0, (unsigned char *)read_version, 3, 1000);
    if (r >= 0)  /* consome a resposta para ela nao confundir a pilha depois */
        r = libusb_interrupt_transfer(dev, ep_int_in, ev, mps_int > 64 ? 64 : mps_int, &got, 1000);
    if (r < 0 || got < 1) {
        printf("nao responde (%s), pulando.\n"
               "    Se este for o dongle de teste, instale o driver WinUSB nele com o Zadig.\n",
               r < 0 ? libusb_error_name(r) : "sem resposta");
        libusb_close(dev);
        dev = NULL;
        return 0;
    }
    printf("OK, usando este\n");
    return 1;
}

/* Procura um dispositivo com interface classe E0/01/01 (Bluetooth HCI). */
static int open_dongle(libusb_context *uctx)
{
    libusb_device **list;
    ssize_t n = libusb_get_device_list(uctx, &list);
    int found = 0;

    for (ssize_t i = 0; i < n && !found; i++) {
        struct libusb_device_descriptor dd;
        struct libusb_config_descriptor *cfg;
        if (libusb_get_device_descriptor(list[i], &dd) < 0) continue;
        if (want_vid && (dd.idVendor != want_vid || dd.idProduct != want_pid)) continue;
        if (libusb_get_config_descriptor(list[i], 0, &cfg) < 0) continue;
        if (cfg->bNumInterfaces > 0 && cfg->interface[0].num_altsetting > 0) {
            const struct libusb_interface_descriptor *id = &cfg->interface[0].altsetting[0];
            if (id->bInterfaceClass == 0xE0 && id->bInterfaceSubClass == 0x01 && id->bInterfaceProtocol == 0x01) {
                ep_int_in = ep_bulk_in = ep_bulk_out = 0;
                for (int e = 0; e < id->bNumEndpoints; e++) {
                    const struct libusb_endpoint_descriptor *ep = &id->endpoint[e];
                    int type = ep->bmAttributes & 3, in = ep->bEndpointAddress & 0x80;
                    if (type == LIBUSB_TRANSFER_TYPE_INTERRUPT && in) { ep_int_in = ep->bEndpointAddress; mps_int = ep->wMaxPacketSize; }
                    if (type == LIBUSB_TRANSFER_TYPE_BULK && in)      { ep_bulk_in = ep->bEndpointAddress; mps_bulk = ep->wMaxPacketSize; }
                    if (type == LIBUSB_TRANSFER_TYPE_BULK && !in)     ep_bulk_out = ep->bEndpointAddress;
                }
                printf("Adaptador Bluetooth: VID %04X PID %04X ... ", dd.idVendor, dd.idProduct);
                found = try_adapter(list[i]);
            }
        }
        libusb_free_config_descriptor(cfg);
    }
    libusb_free_device_list(list, 1);
    return found;
}

/* ---------------- principal ---------------- */

static void print_status(void)
{
    char buf[sizeof(status_last)];
    int pos = 0, rows = 0;
    buf[0] = 0;
    for (int i = 0; i < BTPAD_MAX_PADS; i++) {
        btpad_state_t st;
        if (btpad_get_state(i, &st)) {
            /* ~68 colunas: cabe num terminal de 80 */
            pos += snprintf(buf + pos, sizeof(buf) - pos,
                            "P%d btn=%04X  LX=%6d LY=%6d  RX=%6d RY=%6d  LT=%3u RT=%3u\n",
                            i + 1, st.pad.buttons, st.pad.thumb_lx, st.pad.thumb_ly,
                            st.pad.thumb_rx, st.pad.thumb_ry,
                            st.pad.left_trigger, st.pad.right_trigger);
            rows++;
            btpad_set_rumble(i, st.pad.left_trigger, st.pad.right_trigger);
        }
    }
    if (strcmp(buf, status_last) == 0) return;   /* nada mudou: nao redesenha */
    status_erase();
    fputs(buf, stdout);
    status_rows = rows;
    memcpy(status_last, buf, (size_t)pos + 1);
    fflush(stdout);
}

int main(int argc, char **argv)
{
    libusb_context *uctx;
    int pair_now = 0;

    /* uso: btpad [pair] [VID:PID]   ex.: btpad pair 0A12:0001 */
    for (int i = 1; i < argc; i++) {
        unsigned v, p;
        if (strcmp(argv[i], "pair") == 0) pair_now = 1;
        else if (sscanf(argv[i], "%x:%x", &v, &p) == 2) { want_vid = (uint16_t)v; want_pid = (uint16_t)p; }
    }

#ifdef _WIN32
    {   /* liga os codigos ANSI no console do Windows (bloco de estado) */
#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif
        HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
        DWORD mode;
        if (GetConsoleMode(h, &mode)) SetConsoleMode(h, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    }
#endif

    if (libusb_init(&uctx) < 0) { fprintf(stderr, "libusb_init falhou\n"); return 1; }
    if (!open_dongle(uctx)) {
        fprintf(stderr, "Nenhum dongle Bluetooth utilizavel encontrado.\n");
        libusb_exit(uctx);
        return 1;
    }
    keys_load_file();

    /* Transferencias de entrada sempre pendentes; o tamanho de 1 pacote
     * evita atraso quando um evento cai exatamente na borda do pacote. */
    struct libusb_transfer *tev = libusb_alloc_transfer(0);
    static uint8_t evb[64];
    libusb_fill_interrupt_transfer(tev, dev, ep_int_in, evb, mps_int > 64 ? 64 : mps_int, on_event, NULL, 0);
    libusb_submit_transfer(tev);

    enum { NACL = 4 };
    static uint8_t aclb[NACL][512];
    for (int i = 0; i < NACL; i++) {
        struct libusb_transfer *t = libusb_alloc_transfer(0);
        libusb_fill_bulk_transfer(t, dev, ep_bulk_in, aclb[i], mps_bulk > 512 ? 512 : mps_bulk, on_acl, NULL, 0);
        libusb_submit_transfer(t);
    }

    btpad_platform_t plat = { send_cmd, send_acl, key_load, key_save, now_ms, log_fn, NULL };
    btpad_init(&plat);

    printf("Teclas: p = parear controle, q = sair\n");
    uint32_t last_print = 0;
    int running = 1;
    while (running && !usb_dead) {
        struct timeval tv = { 0, 2000 };
        tx_flush();
        libusb_handle_events_timeout_completed(uctx, &tv, NULL);
        btpad_tick();
        tx_flush();

        if (pair_now && btpad_is_ready()) { btpad_start_pairing(30); pair_now = 0; }
#ifdef _WIN32
        while (_kbhit()) {
            int ch = _getch();
            if (ch == 'q') running = 0;
            if (ch == 'p') btpad_start_pairing(30);
        }
#endif
        uint32_t now = now_ms(NULL);
        if (now - last_print >= 100) { last_print = now; print_status(); }
    }
    if (usb_dead) { status_erase(); fprintf(stderr, "Dongle desconectado ou erro de USB.\n"); }

    libusb_release_interface(dev, 0);
    libusb_close(dev);
    libusb_exit(uctx);
    printf("\n");
    return 0;
}
