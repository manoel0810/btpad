# Compilar no Windows com MSYS2 (ambiente UCRT64; o MINGW64 nao tem mais libusb):
#   pacman -S --needed mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-libusb mingw-w64-ucrt-x86_64-pkgconf make
#   make
# O make copia a libusb-1.0.dll para esta pasta, entao o btpad.exe roda
# direto do PowerShell ou do Explorer.

CC      ?= gcc
CFLAGS  ?= -O2 -g -Wall -Wextra -std=gnu99
CFLAGS  += -Icore $(shell pkg-config --cflags libusb-1.0)
LDLIBS  += $(shell pkg-config --libs libusb-1.0)
USBDLL   = $(shell pkg-config --variable=prefix libusb-1.0)/bin/libusb-1.0.dll

CORE = core/hci.c core/l2cap.c core/sdp.c core/hid.c core/ds4.c
SRC  = $(CORE) pc/main.c

btpad: $(SRC) core/btpad.h core/bt_internal.h
	$(CC) $(CFLAGS) -o $@ $(SRC) $(LDLIBS)
	-cp -u "$(USBDLL)" . 2>/dev/null || true

# Ferramenta de leitura de descritores USB: make usbdesc && ./usbdesc VID:PID
usbdesc: pc/usbdesc.c
	$(CC) $(CFLAGS) -o $@ pc/usbdesc.c $(LDLIBS)

clean:
	rm -f btpad btpad.exe usbdesc usbdesc.exe

.PHONY: clean
