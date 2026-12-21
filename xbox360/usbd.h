/*
 * usbd.h: API USB do kernel do Xbox 360 (Usbd*), que o XDK nao publica.
 *
 * Levantada por engenharia reversa OFFLINE de dumps/xboxkrnl_17559.bin
 * (kernel retail 2.0.17559.0), lendo como os drivers do proprio kernel a usam:
 *   - Wgc (controles com fio, WgcAddDevice 0x800F9828);
 *   - armazenamento USB (AddDevice 0x800E4258);
 *   - enumeracao do Usbd (0x800D6F20 -> 0x800D6278 -> 0x800D6178).
 *
 * Legenda dos comentarios:
 *   [ok]  visto no codigo de forma direta e consistente em mais de um driver;
 *   [?]   deducao razoavel, falta confirmar (no console ou em outro chamador).
 *
 * Nada aqui foi testado no console ainda. Os enderecos dos exports sao do 17559,
 * so para referencia: o xboxkrnl.lib do XDK ja tem os simbolos de importacao de
 * todos os Usbd* (faltavam so os prototipos), entao o plugin linka por nome.
 * Os layouts abaixo compilam com o cl.exe do XDK e batem com os offsets vistos.
 */
#ifndef BTPAD_USBD_H
#define BTPAD_USBD_H

#include <xtl.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef _NTSTATUS_DEFINED      /* o xtl.h nao traz NTSTATUS */
#define _NTSTATUS_DEFINED
typedef LONG NTSTATUS;
#endif

/* ------------------------------------------------------------------ */
/* Descritores USB padrao. Ficam na memoria como vieram do aparelho:   */
/* campos de 16 bits em LITTLE-ENDIAN (o kernel le com lhbrx). [ok]    */
/* ------------------------------------------------------------------ */

#pragma pack(push, 1)
typedef struct _USB_DEVICE_DESCRIPTOR {
    UCHAR  bLength, bDescriptorType;
    USHORT bcdUSB_le;
    UCHAR  bDeviceClass, bDeviceSubClass, bDeviceProtocol, bMaxPacketSize0;
    USHORT idVendor_le, idProduct_le, bcdDevice_le;   /* +8, +0xA, +0xC */
    UCHAR  iManufacturer, iProduct, iSerialNumber, bNumConfigurations;
} USB_DEVICE_DESCRIPTOR;

typedef struct _USB_INTERFACE_DESCRIPTOR {
    UCHAR bLength, bDescriptorType;
    UCHAR bInterfaceNumber, bAlternateSetting, bNumEndpoints;
    UCHAR bInterfaceClass, bInterfaceSubClass, bInterfaceProtocol; /* +5, +6, +7 */
    UCHAR iInterface;
} USB_INTERFACE_DESCRIPTOR;

typedef struct _USB_ENDPOINT_DESCRIPTOR {
    UCHAR  bLength, bDescriptorType;
    UCHAR  bEndpointAddress, bmAttributes;
    USHORT wMaxPacketSize_le;
    UCHAR  bInterval;
} USB_ENDPOINT_DESCRIPTOR;

/* Setup packet de um control transfer, tambem little-endian. */
typedef struct _USB_SETUP_PACKET {
    UCHAR  bmRequestType, bRequest;
    USHORT wValue_le, wIndex_le, wLength_le;
} USB_SETUP_PACKET;
#pragma pack(pop)

static __inline USHORT UsbLe16(USHORT v) { return (USHORT)((v >> 8) | (v << 8)); }

/* ------------------------------------------------------------------ */
/* Objetos opacos do kernel.                                           */
/* ------------------------------------------------------------------ */

/* Dispositivo (na pratica, a interface) entregue ao AddDevice. [ok]
 * Por dentro: +0 = CONTEXTO DO DRIVER (o armazenamento grava o seu objeto
 * ali no AddDevice e o Wgc o le no RemoveDevice), +4 = driver dono,
 * +8 (bits 0-1) = indice do controlador USB, +0xA = endereco USB,
 * +0xB (bits 0-2) = tipo do no. O resto e opaco. */
typedef struct _USBD_DEVICE {
    PVOID DriverContext;             /* +0x00 [ok] livre para o driver */
} USBD_DEVICE, *PUSBD_DEVICE;

/* Endpoint aberto: objeto de 16 bytes numa tabela do controlador. Opaco. [ok] */
typedef struct _USBD_ENDPOINT USBD_ENDPOINT, *PUSBD_ENDPOINT;

/* ------------------------------------------------------------------ */
/* URB: pedido de transferencia assincrona.                            */
/* Layout visto no Wgc (controle e interrupcao) e no armazenamento     */
/* (controle e bulk). Tamanho minimo 0x28; reservar mais nao faz mal.  */
/* Deve continuar valido ate a rotina de conclusao ser chamada.        */
/* Nao ha campo de contexto: os drivers do kernel embutem a URB na sua */
/* propria estrutura e acham o dono subtraindo o offset na conclusao.  */
/* ------------------------------------------------------------------ */

struct _USBD_URB;
typedef VOID (*PUSBD_COMPLETION)(struct _USBD_URB *Urb, NTSTATUS Status);

typedef struct _USBD_URB {
    ULONG            Reserved00;     /* +0x00 [?] nao usado pelo kernel (o Wgc guarda dado seu ali) */
    PUSBD_COMPLETION Completion;     /* +0x04 [ok] chamada ao terminar (provavelmente em DPC) */
    PUSBD_ENDPOINT   Endpoint;       /* +0x08 [ok] endpoint de destino (o padrao, para control) */
    ULONG            Reserved0C;     /* +0x0C [?] */
    UCHAR            Flags;          /* +0x10 [?] o Wgc poe 1 na leitura por interrupcao;
                                        provavel "aceita pacote curto". Zero no control. */
    UCHAR            Pending;        /* +0x11 [ok] zerado pelo UsbdQueueAsyncTransfer */
    UCHAR            HcIndex;        /* +0x12 [ok] preenchido pelo kernel */
    UCHAR            DevIndex;       /* +0x13 [ok] preenchido pelo kernel */
    PVOID            Buffer;         /* +0x14 [ok] endereco virtual (o Wgc usa memoria comum do kernel) */
    ULONG            Length;         /* +0x18 [ok] bytes pedidos */
    ULONG            Actual;         /* +0x1C [ok] bytes transferidos (lido na conclusao) */
    USB_SETUP_PACKET Setup;          /* +0x20 [ok] so para control transfer */
    UCHAR            Pad[0x18];      /* folga ate 0x40 */
} USBD_URB, *PUSBD_URB;

#define STATUS_USBD_CANCELLED  ((NTSTATUS)0xC0000120L)  /* STATUS_CANCELLED, visto no Wgc [ok] */

/* ------------------------------------------------------------------ */
/* Objeto de driver registrado por UsbdRegisterDriverObject.           */
/* ------------------------------------------------------------------ */

struct _USBD_DRIVER_OBJECT;

/* Chamado para cada INTERFACE de um dispositivo que chega, ANTES dos
 * drivers internos do kernel (o Usbd consulta primeiro a lista dos
 * registrados). Devolver TRUE reivindica a interface. [ok] */
typedef BOOL (*PUSBD_MATCH)(const USB_INTERFACE_DESCRIPTOR *Interface,
                            const USB_DEVICE_DESCRIPTOR *Device,
                            struct _USBD_DRIVER_OBJECT *Self);

/* Chamado depois do Match. Deve chamar UsbdAddDeviceComplete(dev, status)
 * (0 = aceito; o Wgc recusa com 0xC0000001). Os drivers do kernel chamam
 * AddDeviceComplete antes de abrir os endpoints. Provavelmente roda em
 * DPC: nao bloquear. [ok/?] */
typedef VOID (*PUSBD_ADD_DEVICE)(PUSBD_DEVICE Device);

/* Chamado quando o dispositivo sai. Fecha os endpoints em cadeia
 * (UsbdQueueCloseEndpoint ... UsbdQueueCloseDefaultEndpoint) e, na ultima
 * conclusao, chama UsbdRemoveDeviceComplete(dev). [ok] */
typedef VOID (*PUSBD_REMOVE_DEVICE)(PUSBD_DEVICE Device);

/* Opcional (o Usbd testa se e nao nulo): chamado com (dev, 1, &config)
 * depois do AddDevice. Funcao exata a confirmar. [?] */
typedef VOID (*PUSBD_NOTIFY)(PUSBD_DEVICE Device, ULONG Code, PVOID Config);

typedef struct _USBD_DRIVER_OBJECT {
    LIST_ENTRY          Link;        /* +0x00 [ok] inserido no fim da lista 0x801A8048 */
    ULONG               Flags;       /* +0x08 [?] drivers internos: 0x00020000 (Wgc),
                                        0x00020800 (armazenamento), 0x00020E00 (video),
                                        0x00020100 (audio). O 3o byte parece a classe USB. */
    PUSBD_ADD_DEVICE    AddDevice;   /* +0x0C [ok] */
    PUSBD_REMOVE_DEVICE RemoveDevice;/* +0x10 [ok] */
    PUSBD_MATCH         Match;       /* +0x14 [ok] so para drivers registrados */
    PUSBD_NOTIFY        Notify;      /* +0x18 [?] opcional */
    ULONG               Reserved[4]; /* folga: um driver interno usa +0x1C [?] */
} USBD_DRIVER_OBJECT, *PUSBD_DRIVER_OBJECT;

/* ------------------------------------------------------------------ */
/* Exports do xboxkrnl.exe (ordinal: endereco no 17559).               */
/* ------------------------------------------------------------------ */

/* 0x2F3 @0x800D90B0. Insere na lista; abaixo de DISPATCH_LEVEL o kernel
 * faz a insercao via DPC e bloqueia ate terminar. [ok] */
VOID     UsbdRegisterDriverObject(PUSBD_DRIVER_OBJECT Driver);
/* 0x2F4 @0x800D90F8 [ok] */
VOID     UsbdUnregisterDriverObject(PUSBD_DRIVER_OBJECT Driver);

/* 0x2E4 @0x800D69D8. Status 0 = aceito. [ok] */
VOID     UsbdAddDeviceComplete(PUSBD_DEVICE Device, NTSTATUS Status);
/* 0x2EF @0x800D80E8. Chamado no fim da cadeia de fechamento dos
 * endpoints, depois do RemoveDevice. [ok] */
VOID     UsbdRemoveDeviceComplete(PUSBD_DEVICE Device);

/* Os drivers internos pegam o descritor de interface com 0x800D8500(dev),
 * que NAO e exportado. Um driver registrado recebe o descritor no Match
 * e pode guarda-lo. */

/* 0x2F7 @0x800D83C0 [ok] */
const USB_DEVICE_DESCRIPTOR *UsbdGetDeviceDescriptor(PUSBD_DEVICE Device);

/* 0x2E8 @0x800D83E0. Type: 2 = bulk, 3 = interrupt (bmAttributes);
 * Direction: 1 = IN, 0 = OUT; Index: n-esimo desse tipo/direcao. [ok] */
const USB_ENDPOINT_DESCRIPTOR *UsbdGetEndpointDescriptor(PUSBD_DEVICE Device, ULONG Index,
                                                         ULONG Type, ULONG Direction);

/* 0x2EA @0x800D8180. Devolve sempre 0. [ok] */
NTSTATUS UsbdOpenDefaultEndpoint(PUSBD_DEVICE Device, PUSBD_ENDPOINT *Endpoint);

/* 0x2EB @0x800D81A0. Type 2 = bulk, 3 = interrupt; EndpointAddress com o
 * bit 0x80 para IN (bEndpointAddress do descritor); MaxPacket ja convertido
 * para numero nativo (wMaxPacketSize & 0x7FF); Interval = bInterval para
 * interrupt, 0 para bulk. < 0 = erro. [ok] (visto assim no armazenamento) */
NTSTATUS UsbdOpenEndpoint(PUSBD_DEVICE Device, ULONG Type, UCHAR EndpointAddress,
                          ULONG MaxPacket, ULONG Interval, PUSBD_ENDPOINT *Endpoint);

/* 0x2EC @0x800D8278. O 1o argumento e o DISPOSITIVO; o endpoint vai em
 * Urb->Endpoint. Control (endpoint padrao, com Setup), bulk ou interrupt,
 * conforme o endpoint. [ok] (Wgc e armazenamento passam o dispositivo) */
VOID     UsbdQueueAsyncTransfer(PUSBD_DEVICE Device, PUSBD_URB Urb);
/* 0x2E5 @0x800D82E8. A conclusao vem com STATUS_CANCELLED. [ok] */
VOID     UsbdCancelAsyncTransfer(PUSBD_URB Urb);

/* 0x2ED @0x800D81F8 / 0x2EE @0x800D8238: fecham um endpoint de forma
 * assincrona. O endpoint vai em Urb->Endpoint; a conclusao da URB avisa
 * que fechou. O Wgc e o armazenamento encadeiam: a conclusao fecha o
 * proximo endpoint e, no fim, chama UsbdRemoveDeviceComplete. [ok] */
VOID     UsbdQueueCloseDefaultEndpoint(PUSBD_DEVICE Device, PUSBD_URB Urb);
VOID     UsbdQueueCloseEndpoint(PUSBD_DEVICE Device, PUSBD_URB Urb);

/* 0x37C @0x800D81C8: limpa o STALL de um endpoint [?] assinatura */
VOID     UsbdResetEndpoint(PUSBD_DEVICE Device, PUSBD_URB Urb);
/* 0x2F6 @0x800D8B58: o Wgc chama depois de erros repetidos [ok] */
VOID     UsbdResetDevice(PUSBD_DEVICE Device);

/* 0x37B @0x800D95E8: o Usbd chama (dev, 1) quando nenhum driver quis o
 * dispositivo [ok]. 0x37A @0x800D9BB8 [?] */
VOID     UsbdTitleDriverSetUnrecognizedPort(PUSBD_DEVICE Device, ULONG Flag);

/* 0x37A @0x800D9BB8: reapresenta aos drivers os dispositivos que ficaram sem
 * dono ("unrecognized ports"), para um driver registrado depois da
 * enumeracao (o caso de um plugin, ~6 s apos ligar). Lido no dump 17559:
 * - recebe um contexto do chamador (~0xF84 bytes, em memoria fisica: ha
 *   buffers de DMA dentro); preenche +0x00/+0x04/+0x14 sozinho;
 * - percorre a arvore USB de forma assincrona lendo descritores de alguns
 *   dispositivos (URB em +0x2C, buffers em +0x54 e +0x66) e, para cada
 *   interface, chama o Match dos drivers listados em +0xF40 (contador byte
 *   em +0xF80); com contador 0 nada e removido;
 *   ao terminar faz KeSetEvent no KEVENT de +0x1C (o chamador inicializa);
 * - na hora, reseta as portas da tabela de "nao reconhecidos" (0x801A7FA0),
 *   o que faz esses dispositivos serem enumerados de novo [ok no dump; ? no
 *   console]. */
#define USBD_TITLE_RESET_CTX_SIZE   0x1000
#define USBD_TITLE_RESET_EVENT_OFS  0x1C
VOID     UsbdTitleDriverResetAllUnrecognizedPorts(PVOID Context);

/* 0x37D @0x800D92D8 / 0x37E @0x800D9240: timer do Usbd; o armazenamento
 * usa (obj, ms) e (obj) [?] */

/* ------------------------------------------------------------------ */
/* Como o btpad vai usar (fase 2):                                     */
/*   Match:      classe E0/01/01 e bInterfaceNumber == 0 (a interface 1 */
/*               e o SCO isocrono; deixar sem dono).                    */
/*   AddDevice:  UsbdAddDeviceComplete(dev, 0); abrir o endpoint padrao */
/*               (comandos HCI = control 0x20/0x00), o interrupt IN     */
/*               (eventos) e os bulk IN/OUT (ACL); deixar uma URB de    */
/*               interrupt IN e uma de bulk IN sempre na fila.          */
/*   Conclusao:  copiar os bytes para uma fila e reenviar a URB; a pilha*/
/*               (btpad_tick) roda na thread do plugin, fora da DPC.    */
/* ------------------------------------------------------------------ */

#ifdef __cplusplus
}
#endif

#endif /* BTPAD_USBD_H */
