# btpad

Plugin de sistema do Dashlaunch para usar **controles Bluetooth no Xbox 360 RGH** com um dongle Bluetooth USB genérico.

Também inclui uma versão para Windows/PC (`btpad.exe`, via libusb) para testar a pilha e gerar as chaves de pareamento.

> **Estado atual (21/12/2026):** **funcional no console (kernel retail 2.0.17559.0).** Testado em hardware com dongle USB Bluetooth e controles em modo DualShock 4, sem depender do PC: pareamento direto no console (`Hdd:\btpad\keys.bin`), entradas, vibração, modos de gatilho (analógico com curva e rápido `0/255`), jogos, dashboard, notificações nativas do Xbox ao parear/conectar/alternar modos, botão **Home/Guide** (toque curto), tela de desligar (segurar Home por 2 s), navegação dentro dessas telas e reconexão automática.

---

## O que já funciona

### No Xbox 360 (`xbox360/btpad.xex`)
- **Transporte USB direto no kernel (`Usbd*`):** registra driver para dongles Bluetooth classe `E0/01/01` e força a reenumeração de dongles que já estavam plugados ao ligar o console (`UsbdTitleDriverResetAllUnrecognizedPorts`).
- **Controle virtual no `xam.xex` (`0x6000000n`):** vincula cada controle Bluetooth ao usuário pelo `DrvSetUserBindingCallback`, intercepta os thunks `XInputd*` do `xam` (encadeando com outros plugins como o `guia360.xex`), encaminha a vibração de jogos e do sistema (`WriteState` e `FFSetRumble`) e implementa a lógica do botão **Home/Guide** via `DrvSetSysReqCallback`.
- **Fallback por `XamInput*`:** intercepta `XamInputGetCapabilities`, `XamInputGetState` e `XamInputSetState` para preencher portas livres sem disputar com controles originais.
- **Notificações nativas (`XNotifyQueueUI`):** exibe *toasts* do Xbox ao iniciar/encerrar busca de pareamento, ao alternar o modo dos gatilhos e ao conectar/desconectar informando conexão Bluetooth, modo de operação (`DS4`) e jogador atribuído (acendendo o quadrante correspondente), agendado via `XamTaskSchedule` no `xam.xex`.
- **Pareamento direto no console:** dispensa PC e `linkkeys.bin`. Busca automaticamente na primeira inicialização (quando `keys.bin` ainda não existe), ao desplugar e replugar o dongle USB ou ao segurar **`LB + RB + Back` por 1 s** em qualquer controle conectado (original do 360 ou Bluetooth), salvando a chave direto em `Hdd:\btpad\keys.bin`.
- **Atalhos e modos dos gatilhos (`LT`/`RT`):** segurar **`LB + RB + Start` por 1 s** em um controle Bluetooth alterna em tempo real entre o modo **curva (analógico)** — padrão ao iniciar, progressivo `0..255` — e o modo **rápido (`toque = 255`)** — qualquer toque envia o máximo `255` imediatamente (ideal para FPS).
- **Escalonamento estável:** a thread do plugin roda em **CPU 5** com `THREAD_PRIORITY_HIGHEST`, evitando inanição pelas threads de interface do `xam` quando o Guide ou a tela de desligar abrem.
- **Trava de segurança em HD (`Hdd:\btpad\`):** usa `boot.lock` durante os trechos de risco (boot, conexão de dongle e conexão de controle) e cria `disabled` se a inicialização falhar, impedindo ciclos de travamento.

### Pilha Bluetooth (`core/`) e versão PC (`pc/`)
- **C puro e portável:** sem `malloc`, sem dependência de sistema operacional, com leitura/escrita explícita em little-endian (mesmo código no x86_64 e no PowerPC big-endian do 360).
- **Conexão e pareamento:** inicialização do dongle, busca (inquiry), Secure Simple Pairing (*just works*), PIN legado `0000`, salvamento de chaves e reconexão automática ao apertar Home/PS.
- **SDP:** cliente SDP Device ID (lê VID/PID do controle para escolher o driver) e servidor SDP mínimo respondendo às consultas do controle.
- **Driver DualShock 4 (`core/ds4.c`):** botões, analógicos (com centro `0x80 -> 0`), gatilhos (curva analógica ou modo rápido `0/255`), vibração e cor da barra de luz por jogador (no modo `btpad.exe`, os gatilhos acionam a vibração para teste).
- Até **4 controles simultâneos**.

---

## Hardware testado

| Item | Detalhes |
|---|---|
| Console | **Xbox 360 Corona (Slim) RGH**, kernel retail `2.0.17559.0` |
| Dongle USB | **Barrot Bluetooth 6.0** (`33FA:0012`). HCI padrão, sem firmware externo |
| Controles | **GameSir T4n Lite** e segundo GameSir em modo DS4 (`054C:09CC`, DualShock 4 v2) |

---

## Instalação e uso no Xbox 360

1. Baixe o `btpad.xex` na página de [Releases](https://github.com/manoel0810/btpad/releases) (ou compile conforme a seção de build).
2. Copie `btpad.xex` para o HD do console (por exemplo, `Hdd:\Plugins\btpad.xex`) e adicione ao `launch.ini` do Dashlaunch:
   ```ini
   [Plugins]
   plugin1 = Hdd:\Plugins\btpad.xex
   ```
3. **Pareamento direto no Xbox 360 (não precisa de PC):**
   - **Primeira vez (sem `Hdd:\btpad\keys.bin`):** ligue o console com o dongle Bluetooth plugado; ao aparecer a notificação `"Bluetooth: procurando controle"`, coloque o controle em modo de pareamento rápido (no GameSir T4n Lite em modo DS4: **Capture + Home por 3 s** até a luz azul piscar rápido).
   - **Parear outro controle / re-parear depois:** segure **`LB + RB + Back` por 1 s** em qualquer controle já conectado (original do Xbox 360 ou Bluetooth) — segurar de novo cancela — **ou** despluge e repluge o dongle Bluetooth com o console ligado.
   - *(Opcional)* Se já tiver `linkkeys.bin` gerado pelo `btpad.exe` no PC, copie para `Hdd:\btpad\keys.bin` (também aceita `Hdd:\btpad\linkkeys.bin`).
4. Nas próximas vezes, basta ligar o console e apertar **Home/PS** no controle já pareado para reconectar sozinho.

### Atalhos no controle e modos de operação

| Atalho (segurar 1 s) | Onde funciona | Ação e notificação na tela |
|---|---|---|
| **`LB + RB + Back`** *(L1 + R1 + Share)* | Controle Bluetooth ou original do 360 | Inicia a busca de pareamento por 30 s (ou cancela se já estiver buscando) |
| **`LB + RB + Start`** *(L1 + R1 + Options)* | Controle Bluetooth conectado | Alterna o modo dos gatilhos (`LT`/`RT`) entre **curva** e **rápido** |

Modos dos gatilhos (`core/ds4.c`):
- **Modo curva (analógico, padrão ao iniciar):** envia `0..255` proporcional com curva progressiva para compensar a folga inicial do gatilho sem perder o controle analógico (notificação: *Modo curva (analogico)*).
- **Modo rápido (`toque = 255`):** qualquer toque acima de `0` já envia o valor máximo **`255`**, deixando disparo/mira em jogos de tiro imediatos (notificação: *Modo rapido (toque = 255)*).

### Arquivos usados no HD do console (`Hdd:\btpad\`)

| Arquivo | Função |
|---|---|
| `keys.bin` (ou `linkkeys.bin`) | Chaves de pareamento (mesmo formato da versão PC) |
| `btpad.log` | Log recriado a cada inicialização com flush linha a linha |
| `boot.lock` | Criado nos trechos de risco; se sobrar no disco após um crash, desativa o plugin no próximo boot |
| `disabled` | Se existir, o plugin inicia inerte (apague o arquivo para reativar) |
| `nohook` | Se existir, desativa o desvio `XamInput*` e o controle virtual (roda só o log) |
| `novpad` | Se existir, desativa apenas o controle virtual (mantém o fallback `XamInput*`) |

---

## Como funciona

```
Controle BT ─► dongle USB ─► transporte USB ─► HCI ─► L2CAP ─► HID ─► driver do controle
                             (PC: libusb       (hci.c) (l2cap.c) (hid.c)  (ds4.c)
                              360: Usbd*)                                    │
                                                         estado no formato XInput (btpad.h)
                                                                             │
                                          PC: status no terminal │ 360: xinput_hook + vpad
```

---

## Build

### Plugin do Xbox 360 (`xbox360/btpad.xex`)
Requer o **Xbox 360 SDK (XDK)** com a variável `XEDK` apontando para a raiz do SDK:

```bat
cd xbox360
set XEDK=C:\Program Files (x86)\Microsoft Xbox 360 SDK
build_plugin.bat
```

Saída: `xbox360\btpad.xex`.

### Versão de PC (`btpad.exe` — Windows / MSYS2 UCRT64)
Use o ambiente **UCRT64** do [MSYS2](https://www.msys2.org/):

```bash
pacman -S --needed mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-libusb mingw-w64-ucrt-x86_64-pkgconf make
make            # gera btpad.exe e copia libusb-1.0.dll
make usbdesc    # opcional: ferramenta para inspecionar descritores USB
```

### Preparar o dongle no PC (WinUSB)
O `btpad.exe` envia HCI direto pelo libusb, então no Windows o dongle precisa usar o driver **WinUSB** (use um dongle separado do Bluetooth interno):
1. Se o Windows exibir erro código 31, desative o Bluetooth interno no Gerenciador de Dispositivos.
2. Troque o driver do dongle para WinUSB via **Zadig** (`Options → List All Devices → WinUSB → Replace Driver`) ou pelo **Gerenciador de Dispositivos** (`Atualizar driver → Procurar no computador → Permitir que eu escolha → WinUsb Device`).
3. Rode `.\btpad.exe` (ou `.\btpad.exe pair` / `.\btpad.exe VID:PID`). Teclas: **p** busca por 30 s, **q** sai. No T4n Lite em modo DS4: **B + Home** (ou segurar **Capture + Home por 3 s** para forçar pareamento).

---

## Estrutura do repositório

| Caminho | O que tem |
|---|---|
| `core/btpad.h`, `bt_internal.h` | API da pilha (`btpad_platform_t`, estado XInput) e definições internas |
| `core/hci.c` | HCI: inicialização, busca, conexão, autenticação, criptografia e chaves |
| `core/l2cap.c` | L2CAP mínimo: canais HID (`0x11`/`0x13`) e SDP (`0x01`) |
| `core/sdp.c` | SDP: lê VID/PID via Device ID e responde às consultas do controle |
| `core/hid.c` | HID host: slots 1–4, escolha de driver por VID/PID e remontagem de pacotes |
| `core/ds4.c` | Driver DualShock 4 (botões, analógicos, gatilhos, vibração, cor) |
| `pc/main.c` | Executável de PC com libusb, arquivo `linkkeys.bin` e interface no terminal |
| `pc/usbdesc.c` | Utilitário para inspecionar descritores USB |
| `xbox360/usbd.h` | API USB do kernel (`Usbd*`) obtida por engenharia reversa do kernel 17559 |
| `xbox360/usb_transport.c`, `.h` | Driver USB do console para dongles `E0/01/01` e reenumeração no boot |
| `xbox360/xinput_hook.c`, `.h` | Desvio de `XamInput*` no `xam.xex`, publicação thread-safe, leitura de controles originais e vibração |
| `xbox360/vpad.c`, `.h` | Controle virtual `0x6000000n`, interceptação de thunks `XInputd*`, jogador vinculado e Home/SysReq |
| `xbox360/plugin.c` | Ponto de entrada (`DllMain`), thread em CPU 5, trava de segurança, pareamento no console, notificações (`XNotifyQueueUI`), log e loop principal |
| `xbox360/build_plugin.bat`, `xex.xml` | Script e configuração de build do `btpad.xex` no XDK |
| `PLANO.md` | Notas técnicas, engenharia reversa do Xbox 360 17559 e próximos passos |

---

## Limitações e próximos passos

- **Refinamentos no controle virtual (`vpad.c`):** usar ID derivado do endereço Bluetooth (em vez de por slot) e repassar `SetRingOfLight` diretamente pelo thunk `XInputd*`.
- **Novos drivers de controle:** apenas o protocolo **DS4** está implementado; **Switch Pro (`057E:2009`)**, **DualSense**, **8BitDo** e **BLE (HOGP)** (Xbox Series / Xbox One mais novos) estão planejados.
- **Outros kernels:** endereços de thunks/ponteiros em `vpad.c` são para o **retail `17559`** (os hooks `XamInput*` em `xinput_hook.c` já resolvem por ordinal).

---

## Projeto relacionado

**[usbdsec-multi](https://github.com/manoel0810/usbdsec-multi):** fork do [UsbdSecPatch](https://github.com/InvoxiPlayGames/UsbdSecPatch) que elimina o *takeover* e permite múltiplos controles USB com fio de terceiros ao mesmo tempo no Xbox 360 17559, nascido da engenharia reversa do pareamento controle → jogador feita neste projeto.

---

## Licença

[MIT](LICENSE). O `btpad.exe` utiliza o [libusb](https://libusb.info/) (LGPL-2.1) como DLL dinâmica (`libusb-1.0.dll`), não incluída no repositório.
