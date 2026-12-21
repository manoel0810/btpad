/*
 * usbdesc: mostra os descritores USB de um dispositivo (so leitura).
 * Uso: usbdesc VID:PID     ex.: usbdesc 3537:1040
 * Serve para comparar controles com fio (originais x clones) no estudo do
 * UsbdSecPatch / Wgc.
 */
#include <stdio.h>
#include <libusb.h>

static void dump_extra(const unsigned char *p, int len)
{
    while (len >= 2 && p[0] >= 2 && p[0] <= len) {
        printf("        extra: tipo 0x%02X, %u bytes:", p[1], p[0]);
        for (int i = 0; i < p[0]; i++) printf(" %02X", p[i]);
        printf("\n");
        len -= p[0];
        p += p[0];
    }
}

int main(int argc, char **argv)
{
    unsigned vid, pid;
    libusb_context *ctx;
    libusb_device **list;
    if (argc < 2 || sscanf(argv[1], "%x:%x", &vid, &pid) != 2) {
        printf("uso: usbdesc VID:PID\n");
        return 1;
    }
    libusb_init(&ctx);
    ssize_t n = libusb_get_device_list(ctx, &list);
    for (ssize_t i = 0; i < n; i++) {
        struct libusb_device_descriptor d;
        libusb_get_device_descriptor(list[i], &d);
        if (d.idVendor != vid || d.idProduct != pid) continue;

        printf("Dispositivo %04X:%04X  USB %X.%02X  classe %02X/%02X/%02X  bcdDevice %X.%02X\n",
               d.idVendor, d.idProduct, d.bcdUSB >> 8, d.bcdUSB & 0xFF,
               d.bDeviceClass, d.bDeviceSubClass, d.bDeviceProtocol, d.bcdDevice >> 8, d.bcdDevice & 0xFF);
        printf("  strings: fabricante=%u produto=%u serial=%u %s\n", d.iManufacturer, d.iProduct,
               d.iSerialNumber, d.iSerialNumber ? "" : "(SEM numero de serie)");

        libusb_device_handle *h;
        if (libusb_open(list[i], &h) == 0) {
            unsigned char s[128];
            uint8_t idx[3] = { d.iManufacturer, d.iProduct, d.iSerialNumber };
            const char *nm[3] = { "fabricante", "produto", "serial" };
            for (int k = 0; k < 3; k++)
                if (idx[k] && libusb_get_string_descriptor_ascii(h, idx[k], s, sizeof(s)) > 0)
                    printf("  %s: \"%s\"\n", nm[k], s);
            libusb_close(h);
        } else {
            printf("  (strings nao legiveis sem abrir o dispositivo)\n");
        }

        for (int c = 0; c < d.bNumConfigurations; c++) {
            struct libusb_config_descriptor *cfg;
            if (libusb_get_config_descriptor(list[i], c, &cfg) < 0) continue;
            printf("  Config %u: %u interfaces, atributos %02X, %u mA\n", cfg->bConfigurationValue,
                   cfg->bNumInterfaces, cfg->bmAttributes, cfg->MaxPower * 2);
            for (int f = 0; f < cfg->bNumInterfaces; f++) {
                for (int a = 0; a < cfg->interface[f].num_altsetting; a++) {
                    const struct libusb_interface_descriptor *id = &cfg->interface[f].altsetting[a];
                    printf("    Interface %u alt %u: classe %02X/%02X/%02X, %u endpoints\n",
                           id->bInterfaceNumber, id->bAlternateSetting, id->bInterfaceClass,
                           id->bInterfaceSubClass, id->bInterfaceProtocol, id->bNumEndpoints);
                    dump_extra(id->extra, id->extra_length);
                    for (int e = 0; e < id->bNumEndpoints; e++) {
                        const struct libusb_endpoint_descriptor *ep = &id->endpoint[e];
                        static const char *tipo[4] = { "control", "isoc", "bulk", "interrupt" };
                        printf("      EP %02X %s %-9s maxpkt %u intervalo %u\n", ep->bEndpointAddress,
                               (ep->bEndpointAddress & 0x80) ? "IN " : "OUT", tipo[ep->bmAttributes & 3],
                               ep->wMaxPacketSize, ep->bInterval);
                    }
                }
            }
            libusb_free_config_descriptor(cfg);
        }
    }
    libusb_free_device_list(list, 1);
    libusb_exit(ctx);
    return 0;
}
