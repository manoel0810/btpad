# btpad: plano técnico e referência (Xbox 360 RGH)

## 1. Objetivo e estado atual (21/12/2026)

Plugin de sistema carregado pelo Dashlaunch (`btpad.xex`) que usa um dongle USB
Bluetooth genérico para conectar até 4 controles Bluetooth e entregá-los ao
Xbox 360 como controles nativos. Também conta com uma versão de PC (`btpad.exe`)
sobre libusb para desenvolvimento e pareamento inicial.

**Estado em 21/12/2026 — funcional no console (kernel retail `2.0.17559.0`):**
- **Pilha Bluetooth (`core/`) validada no PC e no Xbox 360:** HCI, L2CAP, SDP
  (Device ID + servidor mínimo), pareamento SSP *just works* e PIN `0000`,
  reconexão automática por Home/PS, até 4 jogadores e driver DualShock 4
  (botões, analógicos, gatilhos, vibração e barra de luz).
- **Transporte USB no kernel (`xbox360/usb_transport.c`, `usbd.h`):** registra
  driver para classe `E0/01/01` e reenumera dongles já plugados no boot
  (`UsbdTitleDriverResetAllUnrecognizedPorts`). Validado em hardware com o dongle
  **Barrot Bluetooth 6.0 (`33FA:0012`)** (`rx_drop=0`, `tx_drop=0`, `erros=0`).
- **Entrega aos jogos e ao sistema (`xinput_hook.c` + `vpad.c` + `plugin.c`):**
  - hooks por ordinal em `XamInputGetCapabilities` (`0x190`), `XamInputGetState`
    (`0x191`) e `XamInputSetState` (`0x192`);
  - controle virtual com handle `0x6000000n` vinculado ao jogador pelo
    `DrvSetUserBindingCallback` (`0x816D9060`), interceptação dos thunks
    `XInputd*` do `xam.xex` (com retomada/encadeamento automático sobre o
    `guia360.xex`), repasse de vibração em `WriteState`/`FFSetRumble` e suporte ao
    botão **Home/Guide** via `DrvSetSysReqCallback` (toque curto abre o Guide;
    segurar por 2 s abre a tela de desligar);
  - notificações nativas (`XNotifyQueueUI`, ordinal `656`) disparadas via
    `XamTaskSchedule` (ordinal `431`) para eventos de pareamento, alternância do
    modo de gatilhos e conexão/desconexão de controles, exibindo Bluetooth, modo
    de operação (`DS4`) e jogador atribuído (`Jogador N`, com quadrante aceso);
  - pareamento direto no Xbox 360 sem depender do PC: auto-busca (45 s) quando
    `Hdd:\btpad\keys.bin` está vazio (`g_nkeys == 0`), replug do dongle
    (`gen > 1`, 30 s) ou atalho **`LB + RB + Back` por 1 s** em qualquer controle
    conectado (Bluetooth ou original via `xh_read_real`), com negociação limpa
    de chave nova no `Inquiry` (`EV_LINK_KEY_REQUEST`) e gravação direta em
    `Hdd:\btpad\keys.bin`;
  - modos de gatilho configuráveis em tempo real pelo atalho **`LB + RB + Start`
    por 1 s** em controles Bluetooth: **curva analógica** (`isqrt(v * 255)`, padrão
    ao iniciar) ou **modo rápido (`toque = 255`)** (qualquer valor `> 0` envia `255`);
    e centro exato dos analógicos (`0x80 -> 0`) em `core/ds4.c`;
  - thread do plugin em **CPU 5** com `THREAD_PRIORITY_HIGHEST`, corrigindo a
    inanição na CPU 2 que impedia os botões de responder dentro do Guide e da
    tela de desligar.

---

## 2. Arquitetura

```
Controle BT ─► dongle USB ─► transporte USB ─► HCI ─► L2CAP ─► HID ─► driver (ds4.c, ...)
                             (PC: libusb       (hci.c) (l2cap.c) (hid.c)        │
                              360: Usbd*)                      btpad_state_t (layout XInput)
                                                                                 │
                                              PC: terminal │ 360: xinput_hook.c + vpad.c
```

- **Núcleo (`core/`):** C puro, sem `malloc`, sem dependência de sistema
  operacional, com estado global fixo e execução em único fluxo. Lê/grava todos
  os protocolos em little-endian explícito para rodar sem alteração no PowerPC
  big-endian do 360. Toda interface de sistema passa por `btpad_platform_t` em
  `core/btpad.h`.
- **Console (`xbox360/`):**
  - `usb_transport.c`: callbacks do `Usbd` rodam em DPC e só movem dados para os
    buffers circulares em memória física (`XPhysicalAlloc`); `bt_usb_poll()`
    drena e envia a partir da thread do plugin.
  - `plugin.c`: cria a thread de sistema com `ExCreateThread` usando
    `BT_EX_SYSTEM | BT_EX_SUSPENDED | BT_EX_CPU5` (`0x1` = suspensa no kernel;
    `CREATE_SUSPENDED = 0x4` do `winbase.h` não vale em `ExCreateThread`),
    ajusta `XSetThreadProcessor(h, 5)` + `SetThreadPriority(h, THREAD_PRIORITY_HIGHEST)`,
    monta os links simbólicos (`\System??\btpadhdd:` e `\??\btpadhdd:`), gerencia a
    trava `boot.lock`/`disabled`, registra o USB, gerencia os atalhos no controle
    (`pairing_tick` com `LB + RB + Back` e `trig_mode_tick` com `LB + RB + Start`),
    dispara notificações (`notify_tick` com fila assíncrona via `XamTaskSchedule`)
    e roda o loop de 2 ms.
  - `xinput_hook.c`: desvios de prólogo (`mflr r12; bl __savegprlr_N; stwu ...`)
    com trampolim único (evitando fusão do `/OPT:ICF`), seqlock para publicação
    de estado, leitura de porta atribuída (`xh_user`) e leitura de controles
    originais (`xh_read_real`); sempre chama o original primeiro para nunca tomar
    a porta de um controle original.
  - `vpad.c`: vincula controles ao `xam` com handle nibble `6` (`0x60000000|i`),
    guarda o jogador devolvido (`vp_player` / `vp_has_user`), intercepta os
    thunks `XInputd*` do `xam` (incluindo `vp_write_state` e `vp_ff_rumble`
    para vibração via `vp_take_rumble`), monitora e retoma thunks sobrescritos
    por outros plugins (`guia360.xex`) e dispara `SysReq` ao pressionar ou
    segurar o botão Home (`0x0400`).

---

## 3. Hardware de referência e notas operacionais

### Dongles Bluetooth
| Dongle | Chip | Observação |
|---|---|---|
| **Barrot Bluetooth 6.0** (`33FA:0012`) | Barrot | **Testado no PC e no 360.** HCI padrão, sem firmware. Alguns eventos trazem 1 byte extra após pacote completo (já descartado em `btpad_usb_event_in`). No Windows exige desativar o Bluetooth interno (código 31) e aplicar WinUSB via Gerenciador de Dispositivos. |
| TP-Link UB400 | CSR8510 A10 | HCI padrão, sem firmware externo. |
| TP-Link UB500 | RTL8761B | Requer carga de firmware na inicialização (ainda não implementado). |
| TP-Link Archer T3U (AC1300) | Realtek RTL8812BU | **Apenas Wi-Fi** (sem Bluetooth). |

### Controle de teste: GameSir T4n Lite (e segundo GameSir)
| Modo | Combinação (desligado) | Luz | VID:PID no SDP | Suporte no `btpad` |
|---|---|---|---|---|
| **DS4** | B + Home (forçar pareamento: Capture + Home 3 s) | Azul | `054C:09CC` (DS4 v2) | **Funcional no PC e no 360** (`ds4.c`) |
| NS Pro (Switch) | Y + Home | Vermelha | `057E:2009` | Identificado pelo SDP; falta driver dedicado |
| Android | A + Home | Amarela | — | Ainda sem driver HID genérico |
| 2.4G (dongle) | X + Home | Verde | — | Não usa Bluetooth |

Observações confirmadas:
- Cada modo usa endereço Bluetooth próprio (ex. no T4n Lite: DS4 = `94:E5:9A:C0:3C:47`,
  Switch = `E6:73:6C:C3:03:05`; segundo GameSir DS4 = `E6:73:6C:C4:03:05`).
- Em modo DS4, já envia relatório completo `0x11` sozinho, ignora `GET_FEATURE 0x02`
  (time out ignorado sem impacto) e aceita vibração via relatório de saída `0x11` com CRC.
- Os dois GameSir consultam o servidor SDP local (PSM `0x0001`) ao reconectar; com a resposta
  "nenhum serviço" (`core/sdp.c`), passam a abrir os canais HID sem timeout.

### Trava de segurança e arquivos em `Hdd:\btpad\`
- **`boot.lock`:** gravado com flush antes dos trechos de risco (60 s no boot/driver USB,
  60 s ao conectar dongle, 30 s ao conectar controle). Se permanecer no disco ao ligar, o
  plugin cria `disabled` e fica inerte no próximo boot.
- **`disabled`:** mantém o plugin inerte para o console subir normalmente e permitir apagar o
  arquivo via FTP ou gerenciador de arquivos.
- **`nohook` / `novpad`:** desligam apenas a camada de hook/controle virtual para diagnóstico.
- **Diagnóstico `BTPD` em memória (`g_btpad_diag`):** struct com assinatura `"BTPD"` no
  módulo carregado (`0x91E40000`), legível via XBDM caso o log em HD ainda não tenha sido aberto.

---

## 4. Base técnica — Xbox 360 Kernel Retail `2.0.17559.0` e `xam.xex`

Todos os endereços abaixo foram verificados em `dumps/xboxkrnl_17559.bin` (alinhado em
`0x80040000`), `xam_unpacked.bin` (alinhado em `0x815F0000`) e leituras ao vivo via XBDM
em console Corona RGH (`192.168.3.6`).  
*(Nota histórica: o arquivo antigo `dumps/xam_17559.bin` saiu deslocado em `-0x68000`; use
sempre `xam_unpacked.bin` para referência do `xam.xex`.)*

### 4.1 API USB do kernel (`xboxkrnl.exe` / `xbox360/usbd.h`)

| Ordinal | Função | Endereço 17559 | Notas |
|---|---|---|---|
| `0x2F3` | `UsbdRegisterDriverObject` | `0x800D90B0` | Registra objeto na lista `0x801A8048` |
| `0x2F4` | `UsbdUnregisterDriverObject` | `0x800D90F8` | Remove registro do driver |
| `0x2E4` | `UsbdAddDeviceComplete` | `0x800D69D8` | Chamado ao aceitar/rejeitar dispositivo |
| `0x2EF` | `UsbdRemoveDeviceComplete` | `0x800D80E8` | Chamado após fechar endpoints na remoção |
| `0x2F7` | `UsbdGetDeviceDescriptor` | `0x800D83C0` | Lê descritor USB do dispositivo |
| `0x2E8` | `UsbdGetEndpointDescriptor` | `0x800D83E0` | Lê descritor de endpoint |
| `0x2E9` | `UsbdIsDeviceAuthenticated` | `0x800D8748` | Checagem de segurança (patch 1 do UsbdSecPatch) |
| `0x2EA` | `UsbdOpenDefaultEndpoint` | `0x800D8180` | Abre endpoint de controle (EP0) |
| `0x2EB` | `UsbdOpenEndpoint` | `0x800D81A0` | Abre interrupt/bulk (`bInterval`, maxpacket nativo) |
| `0x2EC` | `UsbdQueueAsyncTransfer` | `0x800D8278` | Recebe `(dev, urb)` com endpoint em `urb+0x08` |
| `0x2E5` | `UsbdCancelAsyncTransfer` | `0x800D82E8` | Cancela URB (status `0xC0000120`) |
| `0x2ED`/`0x2EE` | `UsbdQueueCloseDefaultEndpoint` / `Endpoint` | `0x800D81F8` / `0x800D8238` | Fechamento assíncrono em cadeia |
| `0x37C` | `UsbdResetEndpoint` | `0x800D81C8` | Reset de endpoint |
| `0x2F6` | `UsbdResetDevice` | `0x800D8B58` | Reset de dispositivo |
| `0x2E6`/`0x2E7` | `UsbdGetDeviceSpeed` / `Topology` | `0x800D8528` / `0x800D8600` | Velocidade e topologia |
| `0x37A`/`0x37B` | `UsbdTitleDriverResetAllUnrecognizedPorts` / `SetUnrecognizedPort` | `0x800D9BB8` / `0x800D95E8` | Reenumera portas marcadas em `0x801A7FA0` |
| `0x37D`/`0x37E` | `UsbdSetTimer` / `UsbdCancelTimer` | `0x800D92D8` / `0x800D9240` | Timers internos do Usbd |

Detalhes críticos confirmados no hardware:
- **`URB+0x10` (Flags):** precisa ser `1` nas leituras (interrupt/bulk IN). Com `0`, o OHCI/EHCI
  (`0x800DC8B8`) não habilita *buffer rounding*, todo pacote curto vira `0xC0050003` e o
  kernel reseta o dongle (~25 s por ciclo).
- **Reenumeração no boot (`0x800D9BB8`):** contexto `0x1000` bytes em memória física com
  `KEVENT` em `+0x1C`; acorda os dispositivos que foram enumerados antes do carregamento do
  plugin (~8,4 s após o boot, terminando em ~84 ms).

### 4.2 Threads do kernel e escalonamento (`ExCreateThread`)
- `ExCreateThread` (`0x80065F40`, ord `13`) usa:
  - bit `0x01` = criada suspensa (e **não** `CREATE_SUSPENDED = 0x04` do `winbase.h`);
  - bit `0x02` = processo de sistema (`KPROCESS = 0x801A57A0`, faixa de prioridade `[2..9]`,
    base `5`);
  - bits `[31:24]` = máscara de afinidade passada a `KeSetAffinityThread` (sem máscara, herda a
    CPU do carregador — CPU 2).
- `XSetThreadProcessor` e `SetThreadPriority` do `xapilib.lib` chamam respectivamente
  `KeSetAffinityThread` (ord `151`, `0x80070378`) e `KeSetBasePriorityThread` (ord `153`,
  `0x80070A38`). *(Nota: ordinal `162`, `0x80070BB0`, é `KeSetPriorityClassThread`, que
  alterna classe base `5`/`13`.)*
- Na CPU 2 (`0x801B2100`), threads de UI do `xam` (`0x816B9668`) rodam em prioridade `6` e `7`,
  causando inanição em threads `pri=5` durante a exibição do Guide e da tela de desligar (o
  que congelava o `btpad` por >10 s e causava `rx_drop`). Movendo para a **CPU 5** com
  `THREAD_PRIORITY_HIGHEST` (`pri=7`), o plugin não sofre preempção da UI nem compete com
  drivers de kernel (`pri=14/17/25`).

### 4.3 `Wgc`, `xam.xex` e modelo de vínculo controle → jogador
1. **Despacho de `XInputd*` no kernel (`XInputdReadState` `0x800F6C20`):** despacha pelo
   nibble alto do handle (`1` = RF sem fio `0x800EE380`, `2` = USB/WGC `0x800FA090`, `3` =
   `0x800F8210`, `5` = `0x800F67F0`). Qualquer outro nibble (incluindo **`6`**, usado pelo
   `btpad`) retorna `0xC0000001` limpo.
2. **Tabela de usuários do `xam` (`0x81AA3D90`, 4 × `0x40`):** `FUN_816d8cd8` (`0x816D8CD8`,
   chamada por `0x816D9060` registrado em `DrvSetUserBindingCallback` `0x80189EB0`) compara
   o ID de 32 bits em `piVar8[0]` e guarda o handle em `piVar8[3]`. Se o ID já existir,
   reaproveita/sobrescreve o mesmo jogador (*takeover*); IDs novos ocupam jogadores livres.
   *(Foi essa investigação que originou também o Patch 3 em `usbdsec-multi`: `NOP` em
   `0x800F9278` dentro de `WgcBindToUser` para forçar `r27 = r29` único por dispositivo USB.)*
3. **Thunks de import no `xam` (`xam_unpacked` / ao vivo):**
   - `XamInput*`: `0x190` `GetCapabilities` (`0x816F2E70`), `0x191` `GetState` (`0x816F14E8`),
     `0x192` `SetState` (`0x816F1740`).
   - Thunks `XInputd*` interceptados em `vpad.c`: `ReadState` (`0x81A73044`),
     `GetCapabilities` (`0x81A73034`), `GetDeviceStats` (`0x81A73014`), `SetRingOfLight`
     (`0x81A72ED4`), `Notify` (`0x81A72EF4`), `PowerDownDevice` (`0x81A73004`),
     `WriteState` (`0x81A73054`), `SendStayAlive` (`0x81A73064`), `RawState` (`0x81A73094`),
     `Control` (`0x81A730A4`), `FFDeviceControl` (`0x81A72E84`), `FFSetRumble`
     (`0x81A73114`), `FFSetDeviceGain` (`0x81A73124`), `GetDevicePid` (`0x81A72354`).
   - `guia360.xex` (`0x91A00000`) sobrescreve `0x81A73044` ~15 s após o boot apontando para
     `0x91A13830` (chamando `0x800F6C20` via endereço salvo); o `guard_thunks()` do `vpad.c`
     reinstala o `btpad` na frente e encadeia para o `guia360`.
4. **Botão Home / SysReq:**
   - `Wgc` (`0x800F94A0..0x800F95B0` + timer `0x800F8DA8`) chama o ponteiro em `0x80189EAC`
     (`0x816F09E8` no `xam`) com `(handle, 0, 0)` ao soltar antes de 2 s (Guide) ou
     `(handle, 0, 1)` após segurar por 2 s (tela de desligar).
   - O worker do `xam` (`0x816F0410`) consulta `XInputdGetDeviceStats` (`0x81A73014`, layout
     0x1C bytes com barramento `0x20000000` em `+0xC`) e o `hud.xex`/`guia360.xex` passam a
     ler o estado via `XamInputGetKeystrokeEx` (`0x816F4AE0` → `0x816F3608`) / `ReadState`.

### 4.4 Notificações do sistema (`XNotifyQueueUI` e `XamTask`)
- **`XNotifyQueueUI` (`ord 656` / `0x290` em `0x816AAC08`):** encaminha para
  `XNotifyQueueUIEx` (`0x816A9DE8`, `ord 664`) → `XMsgProcessRequest(0xFE, 0x21013, ...)`
  (`0x816A3128`) com 5 argumentos `(dwType, dwUserIndex, dwPriority, pwszStringParam, qwParam)`.
- **Motivo do erro `0x8007000E` (`E_OUTOFMEMORY`) em chamadas diretas de plugin:** quando
  `KeGetCurrentProcessType() == 2` (thread de sistema criada via `ExCreateThread`),
  `XMsgProcessRequest` roda *in-process* (`0x816A2F88`) na própria thread chamadora e chega
  a `0x816AA070`, que verifica `XamTaskGetCurrentTask()` (`0x816B8098`, via TLS). Sem TLS
  de task válido, `0x816AA0E0` retorna `NULL` direto e `0x816AAC70` devolve `0x8007000E`.
- **Solução aplicada (`plugin.c`):** agendar o callback via `XamTaskSchedule` (`ord 431` em
  `0x816BA440`, `attrs = { dwFlags = 2, dwStackSize = 0 }`) + `XamTaskCloseHandle`
  (`ord 433` em `0x816B7B80`), que executa dentro do wrapper `0x816B9668` com TLS válido
  (confirmado ao vivo com retorno `00000000`).
- **Tipos e quadrante do jogador (tabela em `0x815F82B0`):** o tipo `19` (`0x13`,
  `ico_32x_controller.png`) usa string fixa (`str_id = 0x94`); tipos com `str_id = 0x42`
  (`"%s"`), como `34` (`0x22`, `xam://signed_in.png`), `14` (`0x0E`,
  `xam://ico_32x_prefPlayW.png`) ou fallback `xam://generic.png`, exibem texto livre UTF-16
  (`pwszStringParam`, aceitando `\n`). Passar `dwUserIndex` entre `0` e `3` acende
  `Indicator1..4` (`1 << dwUserIndex` em `0x816ABFFC` → `0x816A9968`).

---

## 5. Próximos passos

### Console (`xbox360/`)
1. **ID estável por endereço Bluetooth no `vpad.c`:** trocar `0xB7B70000 | slot` por um ID de
   32 bits único derivado do `bdaddr` do controle (ex.: hash/4 bytes inferiores) para garantir
   que o mesmo controle recupere o mesmo jogador mesmo conectando em ordem diferente.
2. **Luz do anel pelo controle virtual (`vpad.c`):** repassar `SetRingOfLight` dos
   handles `0x6000000n` para alinhar LEDs/cor caso o jogador mude dinamicamente
   (vibração via `WriteState` / `FFSetRumble` já está implementada).
3. **Limpeza de diagnóstico:** reduzir logs periódicos de `vpad` em uso normal (mantendo
   erros, conexões e alertas de `dt >= 1500 ms`).
4. **Compatibilidade multi-kernel / resolução dinâmica:** se houver demanda além do retail
   `17559`, resolver ponteiros e thunks do `xam` dinamicamente em vez de endereços fixos.

### Novos controles e dongles (`core/` e `xbox360/`)
1. **Switch Pro Controller (`057E:2009` -> `core/switchpro.c`):**
   - enviar subcomando `0x03` = `0x30` (modo completo 60 Hz com analógicos de 12 bits);
   - mapear A/B, X/Y e ZL/ZR (digital → `0`/`255`), calibração SPI (subcomando `0x10`, centro
     inicial ~2048), LED de jogador (`0x30`) e HD rumble simples proporcional aos gatilhos.
2. **DualSense (`054C:0CE6` / `0DF2`) e 8BitDo:** drivers dedicados ligados à tabela `models[]`
   de `core/hid.c`.
3. **Dongles com firmware (ex.: RTL8761B / TP-Link UB500):** carga de firmware na inicialização
   HCI quando o dongle exigir.
4. **BLE (GATT / HOGP):** suporte a controles Xbox Series / Xbox One S com firmware BLE.
