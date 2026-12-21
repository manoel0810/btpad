/*
 * Transporte USB do btpad no Xbox 360: liga o dongle Bluetooth (classe
 * E0/01/01) ao nucleo, usando a API Usbd* do kernel (usbd.h).
 *
 * Dois contextos:
 *   - DPC do Usbd: Match/AddDevice/RemoveDevice e as conclusoes das URBs.
 *     Nunca chamam o nucleo; so copiam bytes para uma fila.
 *   - thread do plugin: bt_usb_poll() entrega a fila ao nucleo e envia o
 *     que o nucleo pediu (send_cmd/send_acl).
 */
#ifndef BTPAD_USB_TRANSPORT_H
#define BTPAD_USB_TRANSPORT_H

#ifdef __cplusplus
extern "C" {
#endif

/* Aloca os buffers e registra o driver USB. Chamar na thread (PASSIVE). 0 = ok. */
int  bt_usb_init(void);
/* Remove o registro (o dongle, se presente, continua aberto ate sair). */
void bt_usb_shutdown(void);
/* Reapresenta ao driver um dongle que ja estava plugado antes do registro
 * (UsbdTitleDriverResetAllUnrecognizedPorts). 1 = varredura terminou. */
int  bt_usb_rescan(unsigned long timeout_ms);

/* Estado do dongle. A geracao muda a cada dongle novo: quando mudar, o
 * plugin deve reiniciar a pilha (btpad_init). */
int           bt_usb_is_up(void);
unsigned long bt_usb_generation(void);

/* Entrega o que chegou (eventos e ACL) ao nucleo e envia o que estiver na
 * fila de saida. Chamar a cada 1 a 2 ms na thread do plugin. */
void bt_usb_poll(void);

/* Para btpad_platform_t: so enfileiram; o envio acontece no bt_usb_poll. */
int  bt_usb_send_cmd(void *ctx, const unsigned char *buf, int len);
int  bt_usb_send_acl(void *ctx, const unsigned char *buf, int len);

/* Contadores para o log do plugin. */
typedef struct {
    unsigned long evt_in, acl_in, cmd_out, acl_out;  /* pacotes */
    unsigned long rx_drop;     /* fila de entrada cheia */
    unsigned long tx_drop;     /* fila de saida cheia ou pacote grande */
    unsigned long usb_err;     /* conclusoes com erro */
    long          last_err;    /* ultimo NTSTATUS de erro */
} bt_usb_stats_t;
void bt_usb_get_stats(bt_usb_stats_t *out);

#ifdef __cplusplus
}
#endif

#endif
