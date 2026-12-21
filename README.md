# btpad

Controles **Bluetooth** no **Xbox 360 RGH** por meio de um dongle Bluetooth USB genérico.

O objetivo é um plugin de sistema do Dashlaunch que pareie controles Bluetooth comuns (DualShock 4,
clones e, depois, outros modelos) e os entregue aos jogos como controles do Xbox 360. A motivação é
a falta de controles originais do 360.

> **Estado:** em desenvolvimento. A **fase 1 (pilha Bluetooth no PC) está concluída** desde
> 21/12/2026. O plugin do console (fases 2 a 4) ainda não existe.

---

## Fases

| Fase | O que é | Estado |
|---|---|---|
| 1 | Pilha Bluetooth (HCI, L2CAP, HID) + driver DS4, testada no PC via libusb | ✅ concluída |
| 1b | Mais controles: identificação pelo SDP Device ID (feito), DualSense, Switch Pro, 8BitDo; depois BLE | em andamento |
| 2 | Transporte USB no console (driver `Usbd*` do kernel) e chaves de pareamento no HD | a fazer |
| 3 | Injeção no `XamInputGetState`: os jogos passam a ver os controles BT | a fazer |
| 4 | Controle virtual de verdade no driver `Wgc*` (Guide, anel de luz, login de perfil) | a fazer |

O plano detalhado, com o histórico de engenharia reversa do kernel e do xam, está em
[PLANO.md](PLANO.md).

---

## Como funciona

```
Controle BT ─► dongle USB ─► transporte USB ─► HCI ─► L2CAP ─► HID ─► driver do controle
                             (PC: libusb       (hci.c) (l2cap.c) (hid.c)  (ds4.c)
                              360: Usbd*)                                    │
                                                         estado no formato XInput (btpad.h)
                                                                             │
                                                   PC: mostra na tela │ 360: hook no XInput
```

- O **núcleo** (`core/`) é C puro: não depende de sistema operacional, não usa `malloc`, tem estado
  global fixo e roda num único fluxo. Ele lê os bytes dos protocolos explicitamente em
  little-endian, então roda sem mudanças no PowerPC big-endian do 360.
- Tudo que depende da plataforma (enviar comandos e pacotes ao dongle, guardar chaves, relógio, log)
  passa pela struct `btpad_platform_t` em [core/btpad.h](core/btpad.h).
- O estado de cada jogador usa o **mesmo layout do `XINPUT_GAMEPAD`**, para ser copiado direto no
  hook do console.

**O que já funciona:**
- inicialização do dongle, busca (inquiry) e conexão;
- pareamento Secure Simple Pairing "just works" (e PIN `0000` para controles antigos), com as
  chaves salvas;
- reconexão sozinha ao apertar Home/PS, tanto com controles que abrem os canais HID quanto com os
  que esperam o host abri-los;
- até 4 controles ao mesmo tempo, cada um no seu jogador;
- driver DualShock 4: botões, analógicos, gatilhos e vibração (cor da barra de luz por jogador).

---

## Hardware testado

| Item | Detalhes |
|---|---|
| Dongle | **Barrot Bluetooth 6.0** (`33FA:0012`). HCI padrão, sem firmware para carregar. |
| Controle 1 | **GameSir T4n Lite** em modo DS4 (se apresenta como `054C:09CC`, DualShock 4 v2) |
| Controle 2 | Outro controle GameSir em modo DS4 |

Dois controles juntos, com entradas e vibração separadas, e os dois reconectando sozinhos.

---

## Compilar (Windows, MSYS2)

Use o ambiente **UCRT64** do [MSYS2](https://www.msys2.org/) (o MINGW64 não tem mais o pacote do
libusb):

```bash
pacman -S --needed mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-libusb mingw-w64-ucrt-x86_64-pkgconf make
make            # gera btpad.exe e copia a libusb-1.0.dll para a pasta
make usbdesc    # opcional: ferramenta que mostra os descritores USB de um aparelho
```

---

## Preparar o dongle

O `btpad.exe` fala HCI direto com o dongle, então o dongle precisa sair do Bluetooth do Windows e
usar o driver **WinUSB**. Use um dongle **separado** do Bluetooth interno do PC.

1. Se o Windows mostrar o dongle com erro (código 31), desative o Bluetooth interno no Gerenciador
   de Dispositivos: o Windows só aceita um rádio Bluetooth ativo.
2. Troque o driver do dongle para WinUSB, de um destes jeitos:
   - **Zadig:** Options → List All Devices → escolha o dongle → WinUSB → Replace Driver;
   - **Gerenciador de Dispositivos** (se o Zadig não listar o dongle): botão direito no dongle →
     Atualizar driver → Procurar drivers no meu computador → Permitir que eu escolha → desmarque
     "Mostrar hardware compatível" → **WinUsb Device**.
3. Para desfazer: desinstale o dispositivo no Gerenciador de Dispositivos e replugue o dongle.

---

## Usar

```powershell
.\btpad.exe                  # usa o primeiro dongle que responder
.\btpad.exe 33FA:0012        # força um dongle (VID:PID)
.\btpad.exe pair 33FA:0012   # já começa buscando um controle para parear
```

- **p**: busca um controle para parear por 30 s (cada busca pareia um controle);
- **q**: sai.

**Parear:** coloque o controle em modo de pareamento (luz piscando **rápido**) e aperte **p**. No
GameSir T4n Lite: modo DS4 com **B + Home**; se ele só piscar devagar (tentando voltar ao aparelho
antigo), segure **Capture + Home por 3 s**.

**Reconectar:** com o `btpad.exe` aberto, ligue o controle já pareado com **Home**/**PS**.

As chaves de pareamento ficam em `linkkeys.bin`, na pasta do programa. Esse arquivo é um segredo
e só vale neste PC, por isso está no `.gitignore`.

---

## Estrutura

| Caminho | O que tem |
|---|---|
| `core/btpad.h` | API pública: estado dos jogadores e `btpad_platform_t` |
| `core/hci.c` | HCI: inicialização, busca, conexão, autenticação, criptografia e chaves |
| `core/l2cap.c` | L2CAP mínimo: canais HID de controle (`0x11`) e interrupção (`0x13`), e SDP (`0x01`) |
| `core/sdp.c` | SDP: lê o VID/PID do controle (Device ID) e responde às consultas do controle |
| `core/hid.c` | HID host: jogadores, escolha do driver pelo VID/PID e remontagem do fluxo USB |
| `core/ds4.c` | Driver DualShock 4 |
| `pc/main.c` | Versão para PC: transporte libusb, chaves em arquivo, linha de estado |
| `pc/usbdesc.c` | Ferramenta para ler descritores USB (estudo de controles com fio) |
| `xbox360/usbd.h` | API USB do kernel (`Usbd*`), levantada por engenharia reversa do kernel 17559 |
| `xbox360/usb_transport.c` | Transporte USB do console: driver para o dongle (`E0/01/01`) sobre os `Usbd*` (compila com o XDK; não testado no console) |
| `xbox360/plugin.c` | Plugin do console (fase 2): thread da pilha, chaves e log no HD e trava de segurança que o desliga se uma inicialização der errado (`build_plugin.bat` gera o `btpad.xex`; não testado no console) |
| `xbox360/plugin_esboco.c` | Esboço antigo, mantido pelo rascunho do hook da fase 3 |
| `PLANO.md` | Plano, decisões e engenharia reversa do Xbox 360 |

---

## Limitações conhecidas

- Só o protocolo **DS4** está implementado. O btpad já identifica o controle pelo VID/PID (SDP
  Device ID), mas um controle em outro modo (ex.: Switch) ainda é tentado como DS4 e desconecta.
- O servidor SDP é mínimo: responde "nenhum serviço" às consultas do controle.
- Ainda não há **BLE** (controles Xbox Series e Xbox One com firmware novo).

---

## Projeto relacionado

**[usbdsec-multi](https://github.com/manoel0810/usbdsec-multi):** fork do
[UsbdSecPatch](https://github.com/InvoxiPlayGames/UsbdSecPatch) que permite vários controles USB
de terceiros ao mesmo tempo no 360. Nasceu da engenharia reversa do pareamento controle → jogador
feita para a fase 4 deste projeto.

---

## Licença

[MIT](LICENSE). O `btpad.exe` usa o [libusb](https://libusb.info/) (LGPL-2.1) como biblioteca
dinâmica (`libusb-1.0.dll`), que não faz parte deste repositório.
