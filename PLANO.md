# btpad: controles Bluetooth no Xbox 360 RGH

## Objetivo

Um plugin de sistema (carregado pelo Dashlaunch, como o UsbdSecPatch) que usa um
dongle USB Bluetooth genérico para conectar até 4 controles Bluetooth
(DualShock 4, DualSense, Switch Pro, 8BitDo...) e os entrega ao console como
controles de Xbox 360.

## Descoberta importante: o Archer T3U não tem Bluetooth

O TP-Link Archer T3U AC1300 usa o chip Realtek **RTL8812BU**, que é só Wi-Fi.
A versão com Bluetooth desse chip é a RTL8822BU, usada em outros modelos.
Para este projeto é preciso um dongle Bluetooth:

| Dongle | Chip | Observação |
|---|---|---|
| **TP-Link UB400** (recomendado) | CSR8510 A10 | Funciona sem firmware. É o mais simples de começar. |
| TP-Link UB500 | RTL8761B | Precisa carregar firmware na inicialização (fase futura). |
| Dongles "CSR 4.0" genéricos e baratos | clones de CSR | Muitos são falsificados e instáveis. Evitar. |

O Wi-Fi do T3U continua útil para o plugin do outro desenvolvedor. Os dois
dongles podem conviver no console.

## Controle de teste: GameSir T4n Lite

Modos de conexão segundo o manual oficial (doc.xiaoji.com):

| Modo | Como entrar (desligado) | Luz | Nome no Bluetooth | Para nós |
|---|---|---|---|---|
| **DS4** | B + Home | azul | "Wireless Controller" | **Usar este.** O driver `ds4.c` serve. |
| NS Pro (Switch) | Y + Home | vermelha | (não informado) | Driver Switch Pro, fase 1b |
| Android | A + Home | amarela | "GameSir-Nova Lite" | HID genérico, fase 1b |
| 2.4G (dongle próprio) | X + Home | verde | - | Não interessa |

- Piscando rápido = pareando. Piscando devagar = reconectando. Fixa = conectado.
- Capture + Home por 3 s força o modo de pareamento.
- Pontos de atenção por ser um clone de DS4: ele pode só mandar o relatório
  simples 0x01 (o driver aceita os dois), pode ignorar o CRC ou a cor da barra
  de luz (ele não tem barra de luz, então a cor não deve aparecer) e pode pedir
  PIN em vez de SSP (o código responde "0000").

### Verificado no PC (pareado pelo Bluetooth do Windows, modo DS4)

- Identificação: **VID 054C, PID 09CC**, ou seja, se passa por um DualShock 4 v2
  original da Sony. Nome "Wireless Controller", com registro SDP Device ID.
- Já manda o **relatório completo 0x11** sozinho. Em repouso:
  `11 C0 00 | 80 7F 80 7F | 08 00 xx | 00 00`, com analógicos no centro,
  direcional neutro (8), contador nos bits altos do 3º byte de botões e gatilhos em 0.
  É exatamente o layout que o `ds4.c` lê.
- **Não responde ao GET_FEATURE 0x02** (tempo esgotado). O driver ignora a resposta, então não atrapalha.
- **A vibração funciona** com o relatório de saída 0x11 com CRC, no mesmo formato que o `ds4.c` monta (confirmado: vibrou).

## Arquitetura

```
Controle BT ─► dongle USB ─► transporte USB ─► HCI ─► L2CAP ─► HID ─► driver do controle
                             (PC: libusb       (hci.c) (l2cap.c) (hid.c)  (ds4.c, ...)
                              360: Usbd*)                                    │
                                                         estado no formato XInput (btpad.h)
                                                                             │
                                               PC: imprime na tela │ 360: hook XamInputGetState
```

O núcleo (`core/`) é C puro, sem sistema operacional, sem malloc, com estado
global fixo e um único "thread". Ele lê os bytes de protocolo explicitamente em
little-endian, então funciona no PowerPC big-endian do 360 sem mudanças.
Tudo que depende da plataforma passa por `btpad_platform_t`.

## Fases

### Fase 1: pilha Bluetooth no PC (esqueleto pronto, falta compilar e testar)
- [x] HCI: inicialização, busca, conexão, SSP "just works", PIN legado, chaves salvas
- [x] L2CAP: canais HID de controle e de interrupção, nas duas direções
- [x] HID host com 4 slots de jogador
- [x] Driver DualShock 4: botões, analógicos, gatilhos, rumble, cor por jogador
- [x] Compila sem avisos (MSYS2 UCRT64, gcc 16.2) e roda: detecta adaptadores e pula os que não respondem
- [x] **Testado em 21/12/2026:** o T4n Lite pareou pelo dongle Barrot (`33FA:0012`, no WinUSB)
  no modo DS4, como jogador 1. Botões, analógicos e gatilhos mudam na tela, e a vibração
  responde aos gatilhos.
- [x] Reconexão sozinha (21/12/2026): `btpad.exe` sem `pair` + só Home → volta como jogador 1.
  Foram precisas duas correções na conexão de entrada: (1) o host passou a pedir autenticação
  e criptografia, como na saída; (2) se o controle não abrir os canais HID em 1 s depois da
  criptografia, o host abre (o T4n Lite espera o host; o DS4 original abre sozinho).
- [x] Dois controles ao mesmo tempo (21/12/2026): T4n Lite (`94:E5:9A:C0:3C:47`, reconectado
  só com Home) como jogador 1 e um segundo GameSir (`E6:73:6C:C4:03:05`, pareado com **p**)
  como jogador 2, os dois no driver DS4. As entradas chegam separadas por jogador. Cada busca
  pareia um controle, então o segundo precisa de um novo **p**.
- [x] Vibração separada por controle (21/12/2026): os gatilhos de cada um vibram só aquele controle.
- [x] Reconexão sozinha do segundo controle (21/12/2026): voltou como jogador 2 só com Home.
- **Pronto quando:** dois DS4 ao mesmo tempo, que reconectam sozinhos ao apertar PS.
  **✅ FASE 1 CONCLUÍDA em 21/12/2026.**

**Pendências pequenas vistas no teste (não bloqueiam):**
- ~~Ao reconectar, o segundo GameSir abriu o **PSM 0x0001 (SDP)**, e nós o recusamos.~~
  **Resolvido em 21/12/2026** (`core/sdp.c`): respondemos "nenhum serviço". Depois disso o
  GameSir passou a abrir os canais HID sozinho, sem precisar do host.
- Os controles às vezes caem uma vez (motivo 0x13) logo depois de ficar prontos e reconectam
  sozinhos em seguida. Observar se isso se repete.
- ~~No PC, a linha de estado com dois controles fica maior que a largura do terminal, e o `\r`
  não a sobrescreve direito (a tela fica poluída).~~ **Resolvido em 21/12/2026:** agora é um
  bloco com uma linha por controle, redesenhado no lugar com ANSI só quando muda (inclui RX/RY).

**Notas do teste de 21/12/2026:**
- **Dongle Barrot Bluetooth 6.0 (`33FA:0012`):** HCI padrão, sem firmware para carregar. No
  Windows ele deu o erro 31 enquanto o Bluetooth interno estava ativo, porque o Windows só
  aceita um rádio. Com o interno desativado, ele funcionou. O Zadig não o listou; o WinUSB foi
  instalado pelo Gerenciador de Dispositivos ("Atualizar driver" → escolher da lista → "WinUsb
  Device").
- Alguns chips Barrot anexam um byte extra depois de certos eventos HCI. O
  `btpad_usb_event_in` agora descarta o que sobra no pacote USB depois de um evento completo.
- **T4n Lite:** cada modo tem um endereço Bluetooth próprio (DS4 = `94:E5:9A:C0:3C:47`, Switch =
  `E6:73:6C:C3:03:05`). B + Home piscava devagar porque tentava reconectar ao pareamento antigo
  (o PC). **Capture + Home por 3 s** força o pareamento.
- **No modo Switch (Y + Home)**, o controle pareou e abriu o HID, mas o código o tratou como
  DS4, e o controle desconectou sozinho (motivo 0x13). Isso confirma que identificar o tipo de
  controle (SDP Device ID, fase 1b) é necessário antes de aceitar outros modos.
  **Atualização (21/12/2026, com o SDP):** ver "Modo Switch identificado" na fase 1b.

### Fase 1b: mais controles
- [x] Ler o SDP Device ID (VID/PID) para escolher o driver automaticamente. **Feito em
  21/12/2026** (`core/sdp.c` + tabela de modelos em `core/hid.c`). Depois da criptografia o
  host abre o PSM 0x0001, faz um Service Search Attribute (UUID 0x1200, atributos
  0x0201..0x0205) e lê VendorID/ProductID/VendorIDSource. Na saída (pareamento), o HID só
  abre depois do SDP; na entrada, o HID espera o SDP para escolher o driver. Falha ou 1,5 s sem
  resposta: segue sem VID/PID (DS4). Testado: os dois GameSir em modo DS4 respondem
  `054C:09CC` (DualShock 4 v2, fonte USB-IF).
- **Modo Switch identificado (21/12/2026):** o GameSir em Y + Home (endereço
  `E6:73:6C:C3:03:05`, chave já salva em `linkkeys.bin`) responde ao SDP como
  **`057E:2009` = Switch Pro Controller** (VID fonte USB-IF). Ele também consulta o nosso SDP e
  abre os canais HID sozinho. Com a resposta ao SDP, **não cai mais** (antes caía com 0x13),
  mas, sem driver próprio, é lido como DS4 e todas as entradas ficam em 0. Isso confirma que
  ele fala o protocolo do Switch Pro e serve de controle de teste para esse driver.
- Driver Switch Pro (`core/switchpro.c`, ligado a `057E:2009` na tabela de `hid.c`), adiado:
  - pedir o modo completo (subcomando `0x03` = `0x30`) para receber relatórios `0x30` a 60 Hz,
    com analógicos de 12 bits; ao conectar, ele manda só o relatório simples `0x3F`;
  - mapear para XInput (A/B e X/Y trocados; ZL/ZR digitais viram 0/255);
  - calibração dos analógicos lida por SPI (subcomando `0x10`); para começar, centro fixo ~2048;
  - LED do jogador (subcomando `0x30`) e HD rumble simples proporcional aos gatilhos.
- Drivers para DualSense e 8BitDo (modo Switch ou DInput).
- Depois: BLE (GATT/HOGP) para controles Xbox Series e Xbox One com firmware novo.
  É o maior bloco de trabalho e fica para o final.

### Fase 2: transporte USB no console
- Estudar o plugin de Wi-Fi/BT que já existe. **É a peça mais importante para
  reaproveitar:** ele já fala com dongles USB pelo driver do kernel.
- **API USB do kernel levantada (21/12/2026, offline, no `dumps/xboxkrnl_17559.bin`):** o
  XDK não tem headers `Usbd*`, mas o kernel exporta um driver USB completo. Endereços no 17559
  (resolvidos com `ferramentas/find_exports.py`; os três marcados ✓ batem com o que já tínhamos
  visto o `WgcAddDevice` usar, o que valida a resolução):

  | Ordinal | Função | 17559 |
  |---|---|---|
  | 0x2F3 | `UsbdRegisterDriverObject` | 0x800D90B0 |
  | 0x2F4 | `UsbdUnregisterDriverObject` | 0x800D90F8 |
  | 0x2E4 | `UsbdAddDeviceComplete` | 0x800D69D8 |
  | 0x2EF | `UsbdRemoveDeviceComplete` | 0x800D80E8 |
  | 0x2F7 | `UsbdGetDeviceDescriptor` | 0x800D83C0 |
  | 0x2E8 | `UsbdGetEndpointDescriptor` ✓ | 0x800D83E0 |
  | 0x2E9 | `UsbdIsDeviceAuthenticated` ✓ | 0x800D8748 |
  | 0x2EA | `UsbdOpenDefaultEndpoint` | 0x800D8180 |
  | 0x2EB | `UsbdOpenEndpoint` | 0x800D81A0 |
  | 0x2EC | `UsbdQueueAsyncTransfer` ✓ (o pedido vendor `0xC0/0x01` do Wgc sai por aqui) | 0x800D8278 |
  | 0x2E5 | `UsbdCancelAsyncTransfer` | 0x800D82E8 |
  | 0x2ED / 0x2EE | `UsbdQueueCloseDefaultEndpoint` / `UsbdQueueCloseEndpoint` | 0x800D81F8 / 0x800D8238 |
  | 0x37C | `UsbdResetEndpoint` | 0x800D81C8 |
  | 0x2F6 | `UsbdResetDevice` | 0x800D8B58 |
  | 0x2E6 / 0x2E7 | `UsbdGetDeviceSpeed` / `UsbdGetDeviceTopology` | 0x800D8528 / 0x800D8600 |
  | 0x37A / 0x37B | `UsbdTitleDriverResetAllUnrecognizedPorts` / `UsbdTitleDriverSetUnrecognizedPort` | 0x800D9BB8 / 0x800D95E8 |
  | 0x37D / 0x37E | `UsbdSetTimer` / `UsbdCancelTimer` | 0x800D92D8 / 0x800D9240 |

  **Consequência:** o próprio driver de controles (`Wgc*`) é um exemplo vivo de driver USB do
  kernel: registra-se, recebe o dispositivo em `WgcAddDevice`, lê descritores, abre endpoints e
  manda transferências com `UsbdQueueAsyncTransfer` (a URB fica em `slot+0x6C`). Dá para tirar
  dele as assinaturas e as estruturas (objeto de driver, URB, callback de conclusão) sem
  depender do plugin de terceiros. O dongle BT é classe `E0/01/01`, que nenhum driver do kernel
  reivindica; o btpad registraria o próprio driver para essa classe.
- [x] **`xbox360/usbd.h` escrito (21/12/2026)**, por engenharia reversa offline do dump (Wgc,
  driver de armazenamento e enumeração do Usbd). Compila com o `cl.exe` do XDK, com os offsets
  conferidos por `C_ASSERT`. O `xboxkrnl.lib` do XDK já tem os símbolos de importação de todos
  os `Usbd*`; faltavam só os protótipos. O que se descobriu:
  - **Enumeração:** para cada interface de um dispositivo novo, o Usbd consulta **primeiro a
    lista dos drivers registrados** (`0x801A8048`), chamando `Match(ifdesc, devdesc, self)` de
    cada um; só se ninguém quiser cai nos drivers internos (tabela por classe: `FF/5D/01` → Wgc
    etc.). Se nada servir: `UsbdTitleDriverSetUnrecognizedPort(dev, 1)` e
    `UsbdAddDeviceComplete(dev, 0xC0000001)`.
  - **Objeto de driver:** `+0x00` LIST_ENTRY, `+0x08` flags (internos: `0x0002cc00`, cc ≈
    classe), `+0x0C` AddDevice(dev), `+0x10` RemoveDevice(dev), `+0x14` Match, `+0x18`
    callback opcional. O AddDevice chama `UsbdAddDeviceComplete(dev, 0)` e abre os endpoints.
  - **Endpoints:** `UsbdOpenDefaultEndpoint(dev, &ep)`;
    `UsbdOpenEndpoint(dev, tipo 2/3, bEndpointAddress, maxpacket nativo, bInterval, &ep)`.
  - **URB** (≥ 0x28 bytes): `+0x04` conclusão `(urb, status)`, `+0x08` **endpoint de
    destino** (corrigido depois: não é contexto), `+0x10` flags (1 no interrupt IN do Wgc),
    `+0x14` buffer, `+0x18` tamanho, `+0x1C` bytes transferidos, `+0x20` setup packet
    (little-endian). Cancelada = `0xC0000120`. A URB não tem contexto: os drivers a embutem
    na própria estrutura.
  - **Correção (21/12/2026, ao estudar a remoção):** `UsbdQueueAsyncTransfer(dispositivo, urb)`
    e `UsbdQueueClose[Default]Endpoint(dispositivo, urb)` recebem o **dispositivo**, com o
    endpoint em `urb+0x08`; o `+0` do dispositivo é o **contexto do driver**. Na remoção, o Wgc
    e o armazenamento fecham os endpoints em cadeia (cada conclusão fecha o próximo; o padrão
    por último) e terminam com `UsbdRemoveDeviceComplete(dev)`.
  - Marcados `[?]` no header: `Flags` do objeto e da URB, `RemoveDeviceComplete`, o callback
    `+0x18` e as funções de timer.
- [x] **Transporte escrito (21/12/2026): `xbox360/usb_transport.c` + `.h`.**
  - `Match`: interface 0 com classe `E0/01/01`, um dongle por vez (a interface 1, SCO, fica
    sem dono).
  - `AddDevice`: confere os 3 endpoints, `UsbdAddDeviceComplete(dev, 0)`, abre o padrão, o
    interrupt IN (eventos) e os bulk IN/OUT (ACL), e deixa 1 URB de eventos (64 B) e 2 de ACL
    (1024 B) sempre na fila, reenviadas na conclusão.
  - Conclusões (DPC) só copiam os bytes para uma fila circular de 16 KB; a thread do plugin
    chama `bt_usb_poll()`, que entrega a fila a `btpad_usb_event_in`/`btpad_usb_acl_in` e envia
    a fila de saída: comandos HCI por control `0x20/0x00` no endpoint padrão, ACL pelo bulk OUT,
    uma URB de cada tipo por vez, na ordem.
  - `RemoveDevice`: cancela as URBs e fecha os endpoints em cadeia, como o Wgc; a última
    conclusão chama `UsbdRemoveDeviceComplete`. `bt_usb_generation()` muda a cada dongle novo,
    para o plugin reiniciar a pilha.
  - Buffers e URBs em `XPhysicalAlloc`. Envio pela thread com o IRQL elevado a DPC
    (`KeRaiseIrqlToDpcLevel`), já que os drivers do kernel enviam de DPC.
  - **Compila e linka com o XDK:** núcleo inteiro + transporte, sem avisos em `/W3`, e um
    stub de DLL linkado contra `xboxkrnl.lib`/`xapilib.lib` (todos os `Usbd*` resolvem).
  - A confirmar no console (`[?]` no código): `Flags` da URB, cache dos buffers de DMA,
    envio com IRQL elevado, cancelar antes de fechar e o `Flags` do objeto de driver.
- [x] **Plugin escrito (21/12/2026): `xbox360/plugin.c`**, com `build_plugin.bat` e `xex.xml`
  (base `0x91E40000`, diferente da do UsbdMultiPatch, `0x91DF0000`, para os dois conviverem).
  **Gera `xbox360/btpad.xex` (36 KB) com o XDK.** O `DllMain` só cria a thread; a thread monta
  o link `btpadhdd:` → `\Device\Harddisk0\Partition1`, espera o HD, abre o log, confere a
  trava, registra o driver USB, reinicia a pilha a cada dongle novo, roda `bt_usb_poll` +
  `btpad_tick` a cada 2 ms e registra no log os controles e cada mudança de botões (o objetivo
  da fase 2). Chaves em `Hdd:\btpad\keys.bin` (mesmo formato do `linkkeys.bin` do PC), log em
  `Hdd:\btpad\btpad.log` (recriado a cada inicialização, com flush a cada linha para sobreviver
  a um travamento) e estatísticas do USB a cada 30 s.
- **TRAVA DE SEGURANÇA** (pedida pelo usuário: o console nunca pode ficar preso tentando
  carregar o plugin, o que obrigaria a tirar o HD para editar o `launch.ini`):
  - `Hdd:\btpad\disabled` existe → o plugin fica carregado, mas **inerte** nessa inicialização.
  - `Hdd:\btpad\boot.lock` existe ao ligar → a inicialização anterior travou ou caiu num
    **trecho de risco**. O plugin cria `disabled` (com o motivo dentro), apaga o `boot.lock` e
    fica inerte. Ou seja: **no máximo uma inicialização ruim**, nunca um ciclo.
  - Trechos de risco (com o `boot.lock` gravado e com flush **antes** da parte arriscada): do
    início até 60 s depois de registrar o driver USB, 60 s depois de cada dongle conectado e
    30 s depois de cada controle conectado. Passado o trecho sem problema, o `boot.lock` é
    apagado. Se não conseguir gravar a trava, o plugin não roda.
  - Exceção na thread (a thread inteira está num `__try`, inclusive o que vem antes da trava):
    cria `disabled` com o código da exceção e para.
  - Sem HD: o plugin fica inerte (sem trava não há plugin).
  - **Para religar:** apagar `Hdd:\btpad\disabled` por FTP ou por um gerenciador de arquivos.
    Como o plugin fica inerte, o console inicia normalmente para isso.
  - **Limite conhecido:** um travamento fora dos trechos de risco (por exemplo, minutos depois,
    com o controle já em uso) não é pego pela trava. Desligar o console numa inicialização
    normal dentro dos primeiros 60 s também desliga o plugin (basta apagar o `disabled`).
- [x] **FASE 2 FECHADA NO CONSOLE (21/12/2026):** com o T4n (DS4, `94:E5:9A:C0:3C:47`), o
  `btpad.log` mostrou o dongle pronto, a reconexão com a chave copiada do PC, o SDP (`054C:09CC`),
  o HID aberto pelo controle, "pronto como jogador 1" e cada botão (`P1 btn=...`), com
  `acl_in` subindo, sem erros USB e sem resets. A trava abriu e liberou os trechos como previsto.
  O jogo ainda não recebe nada (isso é a fase 3). Três correções saíram dos testes:
  - **Caminho do HD:** o link só em `\??\` não aparecia para a thread do plugin, que desistia
    sem log. Agora o link é criado em `\System??\` e em `\??\`, e várias raízes são testadas
    (funcionou `btpadhdd:`). Um bloco de diagnóstico `BTPD` em `g_btpad_diag` (lido pelo XBDM
    com `getmem` em `0x91E51048`) mostra até onde a thread chegou.
  - **Log legível pelo XBDM:** com o log aberto o tempo todo, o `getfile` dava "access
    denied". Agora ele é aberto, gravado e fechado a cada linha.
  - **`URB+0x10` (Flags) = "buffer rounding" do TD (bit 18): aceita pacote curto.** Achado no
    kernel (`0x800DC8B8`: `Flags != 0` → `oris 4` na palavra 0 do último TD). Com 0 no ACL IN,
    todo pacote menor que o buffer virava erro `0xC0050003` e o kernel resetava o dongle (~25 s
    por ciclo). Toda leitura usa 1.
  - **Pendência:** um dongle **já plugado na inicialização** não é visto: ele é enumerado antes
    de o plugin registrar o driver (~6 s), fica "não reconhecido" e o kernel não o oferece de
    novo. Por ora é preciso replugar. Próximo estudo: forçar uma nova enumeração ao registrar.
  - **RESOLVIDO (21/12/2026, testado no console: o dongle plugado ao ligar foi reenumerado
    8,4 s após ligar, 84 ms depois do pedido, e o controle conectou sem replugar):** `UsbdTitleDriverResetAllUnrecognizedPorts`
    (0x37A, `0x800D9BB8`), lido no dump: recebe um contexto do chamador (~0xF84 bytes, com
    buffers de DMA), percorre a árvore lendo descritores e chama o `Match` dos drivers listados
    em `ctx+0xF40` (contador em `ctx+0xF80`; com 0 nada é removido), e **reseta as portas da
    tabela de "não reconhecidos" (`0x801A7FA0`)**, o que reenumera esses dispositivos. Avisa o
    fim por `KeSetEvent` no KEVENT de `ctx+0x1C`. O plugin espera 1,5 s depois do registro e,
    se não houver dongle, chama `bt_usb_rescan` (contexto em memória física, KEVENT montado à
    mão e conferido por polling, chamada em DISPATCH_LEVEL). Estágio 8 no diagnóstico `BTPD`.
- **Primeiro teste no console (só com a liberação do usuário):**
  1. Copiar `btpad.xex` para o HD e adicioná-lo como plugin no `launch.ini` do Dashlaunch.
  2. Ligar **sem** o dongle: o `btpad.log` deve mostrar "driver USB registrado" e, 60 s
     depois, "trava liberada". Isso testa o carregamento e o registro do driver sozinhos.
  3. Plugar o dongle: "dongle conectado", a inicialização do HCI ("Dongle pronto") e as
     estatísticas do USB com eventos chegando.
  4. Ligar um controle já pareado no PC: copiar o `linkkeys.bin` do PC para
     `Hdd:\btpad\keys.bin` antes, e o log deve mostrar "pronto como jogador 1" e as linhas
     `P1 btn=...` mudando. **Isso fecha a fase 2.**
- Implementar `usbd_send_cmd`, `usbd_send_acl` e as leituras sempre pendentes.
- Guardar as chaves de pareamento no HD.
- **Pronto quando:** o console pareia um DS4 e registra no log os botões apertados.

### Fase 3: injeção via XamInputGetState
- [x] **FUNCIONOU NO CONSOLE (21/12/2026):** os três desvios instalados (prólogos conferidos),
  o T4n (DS4) foi para a porta 2 (a 1 estava com um controle de verdade) e controla a
  dashboard, sem erros nem travamento. **Falta o botão Home/Guide:** ele não passa pelo
  `XamInputGetState`; o sistema detecta o Guide por outro caminho interno do xam (próximo
  estudo, ou fase 4).
- **Estudo do Guide (21/12/2026, offline, sem conclusão ainda):**
  - No xam, só duas funções chamam o `XInputdReadState`: o `XamInputGetState` e
    `0x816F28A8`, que só mede inatividade (sticks perto do centro, gatilhos ≤ 0x40) para o
    descanso de tela. Nenhuma das duas trata o Guide.
  - **`DrvSetSysReqCallback` (kernel `0x8012BA58`, guardado em `0x80189EAC`; conferido ao vivo)**: o xam registra
    `0x816F09E8`. O kernel o chama por `0x8012BB88(handle, tipo, apertado)`; o Wgc chama
    `(0x20000000|slot, 0, 1)` e, depois de um timer de 2 s, `(…, 0, 0)`. No xam,
    `0x816F06E8` converte handle → usuário (`0x816D8AA8`; tipo `0xFF` = qualquer) e
    `0x816F0368` guarda tudo e acorda uma thread. Essa thread (`0x816F0410`) chama
    `XInputdGetDeviceStats(handle)` (sem dispositivo de verdade: `0x48F`, nada acontece) e
    abre uma caixa com 2 ou 3 opções (3 quando o handle é `0x10000000`, o sem fio). **Isto é
    o "segurar o Guide → desligar controle/console", não o Guide curto.**
  - Conclusão parcial: os dois caminhos vistos exigem um **handle de dispositivo de verdade
    no kernel**. O Guide curto (abrir o menu do Guide, que é o `hud.xex`) ainda não foi
    localizado; o mais provável é que dependa do mesmo vínculo handle ↔ usuário, ou seja, da
    fase 4.
- [x] **Escrito (21/12/2026): `xbox360/xinput_hook.c`.**
  Lido no `xam_unpacked` (17559), offline:
  - `0x191` = `0x816F14E8` **XamInputGetState(user, flags, XINPUT_STATE\*)**: zera os 16
    bytes, acha o dispositivo do usuário (`0x816D8A58`); sem dispositivo devolve `0x48F`
    (ERROR_DEVICE_NOT_CONNECTED); com dispositivo chama o `XInputdReadState` do kernel.
  - `0x190` = `0x816F2E70` **GetCapabilities(user, flags, XINPUT_CAPABILITIES\*)** (zera 0x14).
  - `0x192` = `0x816F1740` **SetState(user, flags, XINPUT_VIBRATION\*, r6, r7, r8)** →
    `XInputdWriteState`.
  - As três começam com `mflr r12; bl __savegprlr_N; stwu r1,-X(r1); li/mr`.
  **Desvio:** o endereço vem do export (`XexGetProcedureAddress`), o prólogo é conferido
  antes de mexer (se não bater, aquela função não é desviada). As 4 instruções viram
  `lis/ori/mtctr/bctr` para o nosso código; um trampolim refaz as 4 originais (o `bl` vira
  salto absoluto) e volta para `func+16`. Cada desvio chama a original primeiro: **um
  controle de verdade sempre vence**; só com `0x48F` numa porta que pertence a um controle
  Bluetooth o btpad responde. A thread do plugin publica o estado (seqlock), distribui as
  portas livres a cada 250 ms (a mais baixa sem controle de verdade) e aplica a vibração que
  o jogo pede. **`Hdd:\btpad\nohook` desliga só a fase 3.** Estágio 9 do `BTPD` = instalando
  (o bloco agora fica em `0x91E52058`). Cuidado registrado: trampolins separados e idênticos
  eram fundidos pelo `/OPT:ICF`; agora é uma área só.
- Desviar `XamInputGetState` (xam.xex, ordinal a confirmar) e preencher as portas livres.
- Combinar o pareamento com o menu do Guide ou com uma tecla no Dashlaunch.
- **Pronto quando:** um jogo comercial funciona com DS4, junto com controles originais.

### Fase 4: controle virtual de verdade
- **Motivo confirmado pelo usuário (21/12/2026):** com o UsbdMultiPatch, controles com fio de
  terceiros (caminho Wgc) têm o botão Home funcionando. Ou seja, o Guide vem junto com um
  handle de verdade ligado a um jogador.
- **Estudo (21/12/2026, offline + leituras XBDM):**
  - **Leitura de estado do Wgc:** `XInputdReadState(handle, &pacote, &gamepad, …)` (kernel
    `0x800F6C20`) despacha pelo nibble alto do handle: `1` = sem fio (`0x800EE380`), `2` = Wgc
    USB (`0x800FA090`), `3` (`0x800F8210`), `5` (`0x800F67F0`); **qualquer outro devolve
    `0xC0000001` limpo**. O do Wgc pega o slot `0x801A9500 + idx*0x148` (idx < 7), trava em
    `slot+4`, copia 64 bytes do relatório USB atual (`slot+0xD4`/`+0xD8`, alternados pelo byte
    `slot+0xAA`), pacote em `slot+0xB0`, e converte o relatório do 360 com fio (botões em +2,
    gatilhos +4/+5, sticks +6..+0xC, little-endian). Os outros exports `XInputd*` têm o mesmo
    despacho por nibble.
  - **Vínculo com o jogador:** callback do `DrvSetUserBindingCallback`, guardado em
    `0x80189EB0` = **xam `0x816D9060`** (lido ao vivo). O Wgc liga com
    `(id, 0x20000000|slot, 0, 0, &jogador)` (`0x800F9298`; o byte devolvido vira a luz do
    anel) e desliga com `(0, handle, 0, 1, NULL)` (`0x800F9ED4`). No xam (`0x816D8CD8`), só os
    nibbles `4` e `7` têm tratamento especial.
  - **SysReq** (segurar o Guide) em `0x80189EAC` = xam `0x816F09E8` (lido ao vivo).
  - **Outro plugin já desvia o `XInputdReadState`:** o thunk do xam em `0x81A73044` está
    reescrito ao vivo para `0x91A13830`, dentro do `guia360.xex` (carregado em `0x91A00000`), que
    chama o original por um ponteiro. Ou seja, reescrever os thunks de import do xam funciona
    no console, e o btpad precisa encadear com esse plugin, não sobrescrevê-lo.
- **Desenho proposto (a testar):** um **handle virtual com nibble `6`** por controle Bluetooth
  (`0x60000000|n`). O kernel recusa esse nibble de forma limpa em todo `XInputd*`, então um
  chamador que o btpad não cubra recebe erro, não um travamento. O btpad:
  1. reescreve os thunks de import `XInputd*` do xam (ReadState, GetCapabilities, WriteState,
     GetDeviceStats, SetRingOfLight, …) para os seus desvios, que respondem pelos handles
     nibble 6 e repassam o resto para o destino anterior do thunk (encadeando com o guia360);
  2. liga cada controle ao xam pelo callback de vínculo (`id` único e estável por controle,
     por exemplo derivado do endereço Bluetooth) e desliga quando ele sai;
  3. aposenta os desvios da fase 3 (o `XamInputGetState` do jogador passa a achar o handle e
     chegar ao `XInputdReadState` desviado);
  4. depois: luz do anel → cor da barra do DS4, vibração, e o Guide (que deve funcionar
     sozinho se o sistema ler o bit `0x0400` pelo handle).
  **Primeiro experimento:** só ligar um handle virtual e desviar o thunk do `ReadState`, com o
  log mostrando o jogador devolvido pelo xam.
- [x] **Experimento escrito (21/12/2026): `xbox360/vpad.c`, ainda não testado no console.**
  Reescreve os thunks do xam `0x81A73044` (ReadState) e `0x81A73034` (GetCapabilities),
  conferindo o formato `lis/addi|ori/mtctr/bctr` e guardando o destino anterior (o guia360, no
  caso do ReadState) para repassar o que não for nibble 6. Ao conectar, liga o controle pelo
  ponteiro de `0x80189EB0` com `(0xB7B70000|slot, 0x6000000|slot, 0, 0, &jogador)` e loga o
  jogador; ao sair, desliga com `(0, handle, 0, 1, NULL)`. O GetCapabilities responde como o
  do Wgc (tipo gamepad, VID/PID `054C:09CC`, id). Um controle ligado deixa de receber porta
  pela fase 3 (`xh_set_external`). `Hdd:\btpad\novpad` desliga só a fase 4; estágio 10 do
  `BTPD` = instalando. Pendências conhecidas: o id ainda é por slot (não pelo endereço
  Bluetooth), sem vibração, luz do anel e `GetDeviceStats` pelo caminho novo.
- **1º teste no console (21/12/2026):** os dois thunks foram desviados e o xam **aceitou o
  vínculo: jogador 2** (o 1 é o controle original). Mas o controle ficou mudo: o guia360
  regravou o thunk do ReadState **depois** do btpad (ao vivo: `0x81A73044` → `0x91A13830`), e o
  desvio dele chama o kernel direto (original guardado em `0x91A566E0` = `0x800F6C20`), que
  recusa o nibble 6. O GetCapabilities continuou no btpad. **Correção:** a cada volta o btpad
  confere os thunks e, se outro plugin os regravou, se reinstala na frente, repassando para
  ele (sem laço, porque o guia360 chama o kernel por endereço fixo). Log:
  "thunk ReadState foi regravado por outro plugin; retomando".
- **2º teste (21/12/2026):** retomada funcionou (o guia360 regravou aos ~15 s), controle
  responde como jogador 2. Home ainda mudo, porque ninguém avisava o xam.
- **Como o Wgc avisa o Home** (kernel `0x800F94A0..0x800F95B0` e timer `0x800F8DA8`): bit
  `0x0400` apertou → arma timer de 2 s; soltou antes → cancela e chama o SysReq
  (`0x8012BB88` → ponteiro em `0x80189EAC`) com `(handle, 0, 0)`; o timer venceu → `(handle,
  0, 1)` (segurar = aviso de desligar). O xam (`0x816F06E8` → `0x816F0368` → worker
  `0x816F0410`) chama então `XInputdGetDeviceStats(handle, 0, stats, &flag)` (thunk
  `0x81A73014`, kernel `0x800F6D50` → Wgc `0x800FA370`); se falhar, desiste com `0x48F`.
  Estrutura do Wgc (0x1C bytes): `+0` estado, `+4` = 4, `+8` = 3, `+0xC` = barramento
  (`0x20000000` com fio; o xam compara com `0x10000000` para escolher as opções), `+0x10`.
- **Correção:** o btpad repete essa lógica do Home no seu laço e chama o SysReq com o handle
  virtual, e desvia também o thunk do `GetDeviceStats` (responde como com fio). Log: "Home
  apertado (Guide)" / "Home segurado (desligar)".
- **3º teste (21/12/2026):** Home e Home segurado abrem as telas certas, mas **com a tela do
  Guide ou a de desligar aberta, nenhum botão responde.** O xam deve usar outro caminho
  nessas telas. **Build de diagnóstico:** desvia também os outros thunks `XInputd*` do xam
  (SetRingOfLight, Notify, PowerDownDevice, WriteState, SendStayAlive, RawState, Control,
  FF*, GetDevicePid); para o handle virtual, as escritas devolvem 0 e o resto segue como
  antes. O log resume a cada segundo quais chegam com o handle virtual, de onde (endereço
  de retorno) e quando o ReadState para de chegar.
- Registrar um dispositivo virtual no driver de controles do kernel (`Wgc*`:
  `WgcAddDevice`, `WgcBindToUser`, os mesmos que o UsbdSecPatch modifica).
- Ganhos: botão Guide, luzes do anel, login de perfil e o dashboard tratam como
  controle real.

## O que sabemos do UsbdSecPatch (código MIT)

- Ele não cria controles. Só modifica o kernel:
  `UsbdIsDeviceAuthenticated` passa a retornar sempre 1 (ordinal 745 a partir do
  kernel 13604), e uma checagem de interface em `WgcAddDevice` é pulada.
- Os patches são globais. O código não limita nada a um controle, então o limite
  de um que você viu provavelmente vem do adaptador.
- A técnica (escrever instruções PowerPC direto na memória, com `ppcasm.h`) e o
  build com o XDK servem de modelo para o nosso plugin.
- `WgcAddDevice` é o ponto de entrada dos controles USB no kernel, por isso é o
  alvo da fase 4.

## Teste de amanhã (fase 1)

**Ambiente já pronto:** MSYS2 em `C:\msys64` (UCRT64 com gcc 16.2 e libusb 1.0.30),
`btpad.exe` compilado sem avisos, e Zadig em `ferramentas\zadig.exe`.
Para recompilar depois de mudar o código, no terminal **MSYS2 UCRT64**: `cd` até `btpad` e `make`.

1. Remover o "Wireless Controller" dos dispositivos Bluetooth do Windows.
2. Plugar o dongle e abrir `ferramentas\zadig.exe` → Options → List All Devices →
   escolher o dongle (**não** o adaptador interno, VID 13D3 PID 3610) → WinUSB →
   Replace Driver. Isso tira o dongle do Bluetooth do Windows.
   Para desfazer: Gerenciador de Dispositivos → desinstalar o dispositivo → replugar.
   O Bluetooth interno deste PC (AzureWave/MediaTek 13D3:3610) não serve: o
   programa o detecta, vê que ele não responde e o pula sozinho, sem alterar nada nele.
3. Na pasta `btpad`, rodar `.\btpad.exe`. Ele deve mostrar
   "Adaptador Bluetooth: VID .... PID .... ... OK, usando este".
   Para forçar um adaptador específico: `.\btpad.exe VID:PID`.
4. Apertar **p** e, com o T4n Lite desligado, apertar
   **B + Home** até a luz azul piscar rápido.
5. Conferir na tela: endereço do dongle, "controle encontrado", "Pareado",
   "pronto como jogador 1", botões e analógicos mudando, e vibração ao apertar L2/R2.
6. Fechar e abrir de novo, apertar só Home e ver se ele reconecta sozinho (sem **p**).

Se algo falhar, os logs na tela mostram em qual etapa
(HCI → ACL → autenticação → L2CAP → HID) parou.

## Investigação: o "um controle por vez" do UsbdSecPatch

**Sintoma relatado:** com o T4n Lite com fio funcionando, plugar um segundo
controle de terceiros em outra porta USB faz o primeiro parar. O novo assume o
mesmo número de jogador (1 a 4) do anterior.

**O que o patch faz** (código lido): força `UsbdIsDeviceAuthenticated` a retornar 1
e, em `WgcAddDevice`, troca por um salto incondicional o desvio que vem logo
depois de `UsbdGetEndpointDescriptor(device, 0, 3, 1)`. Ou seja, ele **pula um trecho
inteiro** do registro do controle, não só uma checagem.

**Hipóteses**, da mais provável para a menos provável:

1. **Identidade repetida.** O trecho pulado (ou a autenticação, que nunca
   acontece) é onde o kernel obtém algo único do controle: dados da interface de
   segurança, um número de série ou um ID derivado. Sem isso, todo controle de
   terceiros fica com a mesma identidade (zero ou um padrão), e o `Wgc` acha que
   o segundo é o primeiro reconectado. Aí ele religa o mesmo jogador ao novo
   dispositivo. Isso bate exatamente com o "aponta para o novo endereço como se
   fosse o anterior".
2. **Pista forte para a hipótese 1:** no devkit, o UsbdSecPatch precisa desativar
   uma assertiva dentro de `WgcBindToUser` para controles de terceiros funcionarem.
   Então o próprio kernel considera inválido o estado em que esses controles chegam
   na hora de ligar o controle a um jogador. No retail a assertiva não existe, mas
   o estado inválido continua lá.
3. **Clones idênticos no USB.** Controles XInput genéricos costumam usar
   VID/PID 045E:028E e não ter número de série. Se o kernel usa algo do USB para
   diferenciar os controles, dois clones parecem o mesmo aparelho.

**O que isso significa para o btpad:**
- **Fase 3 (hook do XamInputGetState): não é afetada.** Não passamos pelo `Wgc`,
  e nós mesmos decidimos qual controle Bluetooth vai em qual porta.
- **Fase 4 (controle virtual no Wgc): seria afetada.** Cada controle virtual vai
  precisar de uma identidade única, então entender esse bug é pré-requisito.
- Bônus: ao achar o campo repetido, dá para corrigir o próprio UsbdSecPatch, que
  é MIT, e permitir vários controles com fio de terceiros.

### Análise do kernel do console (feita, via xbdebug + Capstone)

Console: **Corona (Slim) RGH, kernel retail 2.0.17559.0**, IP 192.168.3.6, XBDM
ativo. Copiei o kernel da memória (`dumps\xboxkrnl_17559.bin`, 0x80040000, 1,7 MB)
e desmontei com `ferramentas\kanalyze.py` (PowerPC BE). Ferramenta de leitura do
console: `ferramentas\xbdm.ps1` (só leitura; não usei nenhum ponto de parada ainda).

**`WgcAddDevice` fica em ~0x800F9820–0x800F9B80.** O que ela faz com cada controle:
1. `UsbdGetEndpointDescriptor(device, 0, 3, 1)` e `(…, 0, 3, 0)` (em 0x800D83E0).
2. Em **0x800F98E0 há o patch do UsbdSecPatch, já ativo**: o original recusava o
   controle quando esse descritor faltava (carregava `0xC0000001` e saía); o patch
   troca por `b 0x800F98F0`, pulando a recusa. Ou seja, o "trecho de interface que
   firmwares customizados não têm" é a **interface 3 de segurança** que falta nos GameSir.
3. Lê **idVendor** (desc+8) e **idProduct** (desc+0xA) do descritor de dispositivo.
   Há uma **tabela fixa de VID/PID** no kernel: 0x1430 (RedOctane/Guitar Hero) e
   0x24C6 (PowerA). O GameSir (0x3537) não está nela, então cai no caminho genérico.
4. **Caminho genérico (0x800F9A38):** varre os **4 slots** em **0x801B9500**, cada um
   de **0x148 bytes** (0x801B9500..0x801B9A20), e pega **o primeiro slot cujo campo
   em offset 0 é zero** (vazio). Depois zera o slot e grava:
   - offset 0: ponteiro do objeto do dispositivo (marca "ocupado");
   - offset 0x9C: idVendor; 0x9E: idProduct; 0xA0: bcdDevice; 0xA3: índice do slot.
   - **Não grava número de série nem nenhum ID único por aparelho.**

Confirmei ao vivo: com nenhum controle no Xbox, 0x801B9500 está todo zero.

**Conclusão parcial:** no nível do slot do Wgc, a identidade guardada é
VID/PID/bcdDevice + ponteiro do dispositivo. Os dois dongles GameSir têm VID igual
e PID diferente (1040 e 1098), então **no slot eles seriam distinguíveis**. Isso
empurra a causa do "takeover" para a etapa seguinte, a vinculação ao jogador
(`WgcBindToUser`) ou para o emparelhamento feito na camada Usbd antes de chegar aqui.
Falta localizar `WgcBindToUser` e ver qual campo ela usa para casar controle ↔ jogador.

### Medição com os dois dongles no Xbox (feita)

Base correta da tabela: **0x801A9500** (erro de conta antes). Com os dois dongles
ligados no console, li os 4 slots:

| Slot | offset 0 | VID (0x9C) | PID (0x9E) | bcdDevice (0xA0) | índice (0xA3) |
|---|---|---|---|---|---|
| 0 (0x801A9500) | ocupado (E1EC7560) | 3537 | 1040 | 0100 | 00 |
| 1 (0x801A9648) | ocupado (E1EC75E0) | 3537 | 1098 | 0100 | 01 |
| 2, 3 | vazios | — | — | — | — |

**Os dois dongles ocupam slots separados, com PIDs corretos (1040 e 1098).** Logo,
**a colisão NÃO está no registro do dispositivo.** Isso refuta a hipótese 1.

Observação do usuário, confirmada: o **controle sem fio genuíno não está nesta
tabela**. Ele usa o receptor interno (caminho autenticado), separado dos controles
USB. Por isso ele não briga com os dongles; os dongles brigam só entre si.

### Mapa do kernel (desmontado de `dumps/xboxkrnl_17559.bin`)

Funções que tocam a tabela de slots (achadas com `kanalyze.py xref 0x801A9500`):
0x800F99B0–0x800F9A40 (`WgcAddDevice`), e 0x800F9F7C, 0x800FA0C0, 0x800FA1BC,
0x800FA2F4, 0x800FA3A0, 0x800FA458, 0x800FA5C8.

- **`WgcAddDevice`** (~0x800F9820): patch do UsbdSecPatch em 0x800F98E0 (ativo);
  escolhe o primeiro slot vazio; grava VID/PID/bcdDevice/índice; **não grava id único**.
- **Leitor de estado** (0x800FA090): recebe um índice (valida < 7), vai a
  `slot = 0x801A9500 + índice*0x148` e monta a estrutura XInput. É o lado-kernel do
  `XamInputGetState`, o ponto que nosso hook da fase 3 cobre.

**Conclusão:** o kernel guarda os controles em slots distintos e lê por índice. A
tradução "slot do kernel → número de jogador (0-3, anel de luz)" é feita pelo
**xam.xex**. A colisão dos dongles está nessa tradução do xam.

### Estado do xam e limite do próximo passo

Copiei o xam para `dumps/xam_17559.bin` (0x815F0000, 6,3 MB; ~0x68000 paginado).
**(Depois descoberto: o dump saiu deslocado em −0x68000. Para ler o xam, use
`D:\XBOX 360 - Firmeware Emulator\xam_unpacked\xam_unpacked.bin`, que está alinhado em
0x815F0000. Se usar este dump, some 0x68000 a cada endereço rotulado.)**
Mas o xam chama o kernel por **tabela de imports do XEX** (não por endereço direto),
então achar a função exata do mapeamento usuário→dispositivo exige **interpretar a
tabela de imports/exports do XEX** — um trabalho bem maior.

Custo x benefício: para o btpad, as **fases 1 a 3 não dependem disso** (nós mesmos
damos o número de jogador no hook). O mapeamento do xam só importa para a fase 4 e
para uma eventual correção do UsbdSecPatch. Então vale **pausar a investigação aqui**
e retomar o xam junto da fase 4, quando o dongle Bluetooth já estiver em mãos.

Se quisermos seguir no xam agora, o caminho é: (1) um parser do cabeçalho XEX para
resolver imports/exports por ordinal; (2) achar os exports XamInput (ex.: ordinal
401 = XamInputGetState); (3) desmontar o handler de conexão de dispositivo e ver qual
campo vira o índice de usuário. Posso montar esse parser se você quiser.

> **⚠ ATENÇÃO: as seções daqui até "CORREÇÃO DEFINITIVA DO TAKEOVER" estão SUPERADAS.**
> Ficam só como histórico. Elas se baseiam no `dumps/xam_17559.bin`, que está **deslocado
> em −0x68000** (o byte rotulado X é, na verdade, o do endereço X+0x68000; conferido
> comparando com `xam_unpacked.bin`). Por isso, as conclusões abaixo sobre o xam estão
> **erradas**: handler `0x816F11B0`, id de 8 bytes em `+6`, origem XSM3, cave
> `0x81A0C0E0` e "ordinais caindo no meio de função". O modelo válido está em
> **"MODELO DE PAREAMENTO CONTROLE → JOGADOR"**, mais abaixo.

### Avanço com o repositório do emulador (D:\XBOX 360 - Firmeware Emulator)

O projeto `xenon-emu` (Rust) tem o que faltava: `src/loader/xex.rs` (parser de XEX),
`src/kernel/exports/xam_names.rs` (ordinais→nomes do xam, do Xenia) e `src/kernel/xam/input.rs`
(HLE do input). De lá tirei os ordinais: **0x190 GetCapabilities, 0x191 GetState,
0x192 SetState**. O emulador emula o xam (não roda o código real), então para o
mapeamento interno controle→jogador foi preciso o xam.xex real.

Montei `ferramentas/xex_export.py`: lê a tabela de exports (em `security_info+0x160`)
e resolve ordinal→endereço. Tabela do xam 17559: base VA 0x81A73D34, imagebase 0x815F,
count 0xB4A (2890), ordinal_base 1. Endereços resolvidos (lidos ao vivo, pois caem em
região paginada do dump):
- **XamInputGetCapabilities = 0x816F2E70**
- **XamInputGetState = 0x816F14E8**
- **XamInputSetState = 0x816F1740**

Desmontei a região da `XamInputGetState`: aparece **um laço de comparação de um id de
8 bytes** do dispositivo (0x816F1540–0x1568, compara `[dev+0x20]` com `[outro+6]`) e
**manipulação de lista encadeada** de dispositivos (unlink em 0x816F14A4). É
consistente com "casar controle↔jogador por identificador" — e com o id vazio dos
clones. **Em aberto:** o endereço do export caiu no meio da função; falta achar o
prólogo real (varrer para trás por `mflr`/`stwu`) e seguir o `bl 0x816EF348` para
confirmar qual campo decide o jogador. Só então dá para cravar a causa.

Ferramentas de RE prontas (só leitura): `ferramentas/xbdm.ps1` (lê o console),
`ferramentas/kanalyze.py` (desmonta PPC: dis/xref/calls/strings), `ferramentas/xex_export.py`
(resolve ordinais). Dumps em `dumps/`.

### Resultado e limite da análise do xam (feito)

Teste de sanidade: os três ordinais de input, resolvidos pela tabela do xam em disco,
caem **todos no meio de funções** (usam r31/r23 já montados): GetCaps→0x816F2E70,
GetState→0x816F14E8, SetState→0x816F1740. Logo, **o `console_flash\xam.xex` é de um
build diferente do 17559 que roda no console** — os offsets ficam poucos bytes
adiantados. (A tabela de exports do build em disco: VA 0x81A73D34, imagebase 0x815F,
count 0xB4A, base 1.)

Mesmo assim o resultado converge: os três endereços caem **dentro de uma única função
que começa em 0x816F11B0** (prólogo real, achado varrendo para trás por `mflr`/`stwu`).
Essa função:
- **compara um identificador de 8 bytes** do dispositivo (ex.: 0x816F1540 e 0x816F1740:
  `[estrutura+0x20]` vs `[outra+6]`, byte a byte; no acerto segue, no erro pula);
- gerencia uma **lista encadeada** de controles (unlink em 0x816F14A4);
- chama `0x816EF348` no caminho de "dispositivo casado".

**Conclusão fundamentada (não 100% provada):** a vinculação controle↔jogador usa um
id de 8 bytes. Controles genuínos têm id único; com a autenticação pulada, os clones
ficam com id zerado/igual, casam entre si e caem no mesmo jogador — daí o "takeover".

**Para cravar o id (se quisermos):** obter o xam.xex do build 17559 exato (extrair do
NAND vivo ou do update certo) e refazer a resolução, OU ler, ao vivo, a tabela de
exports do próprio build carregado (achar sua VA varrendo a imagem por
`...0000815F <count> 00000001`). Nenhum dos dois é necessário para as fases 1-3.

### xam.xex 17559 exato obtido, e análise do fork do UsbdSecPatch

Baixei o xam.xex do build 17559 (J-Runner-with-Extras-Files/xeBuild/17559/xl_both)
para `dumps/disk_xam/xam_17559.xex`. Ele dá o **mesmo** export_table VA (0x81A73D34),
então o build em disco nunca foi o problema. A resolução dos ordinais 400-410 continua
caindo no meio de funções (nenhum começa com `mflr`), provável efeito de prólogos
compartilhados entre as funções de input. Resolução exata do símbolo: ainda em aberto.

**Diferença dos dois slots dos dongles (medida, ao vivo):** só diferem em VID/PID
(0x98), ponteiros internos e um contador em 0xAC. O campo em 0x20 é a constante 0x20
nos dois. **O slot do kernel não guarda um id único de 8 bytes.** Logo o id que o xam
compara (em `[estrutura+0x20]`) **não nasce no slot** — vem da autenticação (pulada) ou
de algo que esses dongles não têm (ex.: número de série, que é 0 nos dois).

**Viabilidade do fork (atualizar o UsbdSecPatch para injetar id único):**
- **Em princípio, sim.** Um plugin do Dashlaunch roda no kernel e pode injetar dados e
  corrigir código (no kernel ou no xam). O UsbdSecPatch já faz esse tipo de patch.
- **Porém**, um patch simples só no `WgcAddDevice` (escrever um id no slot) **não basta**,
  porque o xam não lê o id do slot. O id precisa ser injetado no ponto em que o xam o
  obtém.
- **Dois caminhos concretos:**
  1. **Serial sintético:** patchar o tratamento de descritores USB no kernel para
     reportar um **número de série único** por dongle sem serial (derivado do endereço
     USB do dispositivo, que é único por porta). Se o id de 8 bytes do xam vier do
     serial, resolve. É o caminho mais limpo e no estilo do UsbdSecPatch.
  2. **Id de autenticação sintético:** achar a função do kernel que o xam chama para
     obter o id/resultado da autenticação e patchá-la para devolver um valor único por
     dispositivo em vez de zero.
- **Falta 1 peça de RE:** confirmar de onde o xam puxa o id (serial x autenticação).
  Só então o patch fica certeiro. É um passo de engenharia reversa, não um chute.

**Esboço do fork** (quando a peça estiver confirmada): um repositório `usbdsec-multi`
derivado do UsbdSecPatch (MIT), somando aos dois patches atuais um terceiro que injeta
o id único. Mesmo toolchain (XDK, `build_plugin.bat`), mesmos pontos de entrada já
mapeados (`WgcAddDevice` 0x800F9820; autenticação via ordinal 745).

### EXPERIMENTO DECISIVO (18/12/2026): origem do id confirmada

Sequência ao vivo, só leitura: com o controle A ligado (slot 0 ocupado, ptr E1EBFA60),
conectei o B. Releitura imediata: **A continua no slot 0 intacto, B entra no slot 1**
(ptr E1EBF410), PIDs distintos (1040 e 1098). Mas, fisicamente: o sem-fio genuíno fica
no **jogador 1 (anel 1)**, o **B no jogador 2 (anel 2)** e **o A morre**.

Disassembly completo do `WgcAddDevice` (entry 0x800F9828):
- chama `UsbdIsDeviceAuthenticated` (0x800D8748) p/ interfaces 2 e 0x82 (o que o
  UsbdSecPatch força a passar);
- lê VID/PID do descritor do dispositivo (r25+8 / r25+0xA);
- VIDs 0x1430 (RedOctane) e 0x24C6 (PowerA) têm slots FIXOS; qualquer outro (GameSir
  0x3537) cai no laço genérico em 0x800F9A38 = **primeiro slot vazio** (0-3);
- preenche o slot: ptr(0), VID(0x9C), PID(0x9E), bcdDevice(0xA0), flags(0xA2),
  índice do slot(0xA3), bytes de endpoint; aloca buffers por índice. **NÃO grava id
  único.**

**Conclusão (bem fundamentada):**
- O número de jogador/anel **não** é o índice do slot (slots 0 e 1, mas ambos clones →
  jogador 2) **nem** o PID (PIDs diferentes e ainda colidem).
- Argumento que crava: **dois controles genuínos idênticos (mesmo VID/PID) funcionam
  como jogadores separados.** Isso só é possível se a chave de vínculo for **por
  unidade**, não por modelo. O único dado por-unidade que o genuíno tem e o clone não
  é o **serial/certificado da autenticação de segurança** (XSM3). O bypass pula o
  handshake → esse id fica zero/vazio e **idêntico em todos os clones** → mesmo jogador.
- Portanto a **origem do id é a autenticação de segurança do controle**, não o slot do
  kernel nem o VID/PID.

**Isso valida o fork, com duas estratégias possíveis:**
- **Estratégia A (injetar id):** no caminho de bypass, sintetizar um serial único por
  dongle (derivado do endereço/porta USB, que o kernel conhece e é único por dongle) e
  colocá-lo onde o vínculo lê o id.
- **Estratégia B (vincular por slot):** como o slot do kernel JÁ distingue cada dongle
  (índice em 0xA3, único), patchar o passo de vínculo para usar o índice do slot em vez
  do id compartilhado. Pode ser mais simples e dispensa sintetizar serial.

**Função de vínculo ENCONTRADA (18/12/2026):** xam 0x816F11B0 é o handler de chegada de
controle (prólogo real: mflr/bl savegpr/stwu -0x100). Faz dedup por um **id de 8 bytes**:
compara `[dispositivo_registrado+0x20]` com `[registro_de_conexão (r23)+6]`, percorre lista
encadeada, e em caso de igualdade **desvincula o antigo** (0x816F14A4) e põe o novo no
lugar. `r23` = registro de conexão WGC (tipo em +0, PID em +0xe, id de 8 bytes em +6).
Esse é o takeover: B chega com o mesmo id (zero) do A → xam trata como reconexão → desliga A.

**`WgcAddDevice` NÃO tem chamador por `bl`** (varredura do dump): é chamado por ponteiro
(driver registrado via UsbdRegisterDriverObject). O registro de conexão é montado no
kernel (camada WGC) e entregue ao xam por callback.

**DESENHO DO FORK (limpo, independe de serial x XSM3):** injetar no kernel um id de 8
bytes **único** no campo +6 do registro de conexão WGC para dispositivos que chegam sem
id (clones), derivado da porta/endereço USB (único por dongle). Único ponto de injeção,
estilo UsbdSecPatch. xam passa a ver A e B como dispositivos distintos → jogadores
distintos.

**Ponto de injeção FIXADO (xam, não kernel):** o handler de chegada do xam é
`0x816F11B0` (tratado quando `[registro+0]==0x658`), chamado pelo dispatcher `0x816ECA80`
(que recebe o registro em r7/arg4 e o tamanho em r8). O id de 8 bytes do que chega está em
`[registro+6]` e é comparado, no laço `0x816F1540-0x816F1568`, contra
`[dispositivo_registrado+0x20]`; igual → desvincula o antigo e põe o novo no mesmo jogador.
Nos clones esse +6 é zero. Hook: no cave `0x81A0C0E0` (em `.text` do xam — confirmado
executável pelas seções do xam desempacotado em `D:\...\xam_unpacked`: `.text`
`0x81670000`-`0x81A76A88`), troca-se só o `mflr r12` de `0x816F11B0` por `b cave`; o cave,
se `[r7+6]` (8 bytes)==0, grava `0xB7AD0000_000000NN` (contador na `.data` do plugin),
reexecuta `mflr r12` e volta a `0x816F11B4`. A ~3,25 MB, o cave está ao alcance de `b`
direto (sem trampolim). **Opcodes escritos e validados por disassembly (capstone).**

**Code cave ESCRITO e validado** em `../usbdsec-multi/UsbdMultiPatchPlugin.cpp`
(`InstallMultiControllerPatch`), com os novos encoders em `ppcasm.h`. `ENABLE_MULTICONTROLLER_PATCH`
segue 0: falta só testar em hardware (xam residente no DllMain, `.text` gravável, cave
realmente livre, intrínsecos de flush). **OpenXDK não serve (é Xbox original, x86);** precisa
do XDK 360 oficial (XEDK) ou cross-GCC PowerPC. O xam desempacotado confirmou os ordinais de
input e que `0x816F11B0`/`0x816ECA80` etc. estão todos no `.text`.

**Esqueleto do fork criado em `../usbdsec-multi/`** (18/12/2026): derivado do UsbdSecPatch
(MIT), espelha a estrutura real (plugin `.cpp` com DllMain + POKEs, `ppcasm.h`,
`build_plugin.bat`+`xex.xml` para o XDK, variante XeBuild `.s`+`build_patch`). Mantém os
dois patches originais (17559: UsbdIsDeviceAuthenticated 0x800D8748; WgcAddDevice 0x800F98E0
`b +0x10`) e adiciona o PATCH 3 (id único por dongle) como stub guardado por
`ENABLE_MULTICONTROLLER_PATCH` (0 = idêntico ao original). Nota técnica registrada: o
plugin carrega em 0x91DF0000 (~299 MB do kernel, fora do alcance de `b` único), então o
patch 3 precisa de code cave + trampolim (lis/ori/mtctr/bctr), não um POKE estático. Único
TODO: fixar `WGC_IDFILL_HOOK_17559` e o registrador do ponteiro do registro de conexão.

**Endereços-chave 17559 confirmados** (resolução do kernel validada: `UsbdIsDeviceAuthenticated`
= 0x800D8748, idêntico ao UsbdSecPatch):
- `XInputdReadState` 0x800F6C20 — mapeia jogador→slot direto via 0x800FA090
- `XInputdGetCapabilities` 0x800F6BB8
- `XInputdGetFailedConnectionOrBind` 0x800F6DC0
- `XInputdGetDevicePid` 0x800F6E38
- array de slots 0x801A9500 (4 × 0x148); buffers aux 0x801ED680/0x801ED730/0x801ED6A0
- xam 17559 exato salvo em `dumps/disk_xam/xam_17559.xex`

### CORREÇÃO DEFINITIVA DO TAKEOVER (18/12/2026, via `xam_unpacked` + kernel + XBDM ao vivo)

Após o teste em hardware manter o takeover, a inspeção de `xam_unpacked` junto ao console
via XBDM revelou dois fatos decisivos:
1. O `UsbdMultiPatch.xex` anterior estava com `ENABLE_MULTICONTROLLER_PATCH 0` e apontava para
   `0x816F11B0` / cave `0x81A0C0E0` por um deslocamento de `-0x68000` em `dumps/xam_17559.bin`
   (`0x816F11B0` no dump era `0x817591B0` no xam real, função de rede/XNet `"NETq"`, e
   `0x81A0C0E0` era código ativo do xam).
2. **Causa raiz real confirmada:**
   - Em `WgcAddDevice` (`0x800F9DCC`–`0x800F9E14`), o kernel envia o request USB vendor
     `0xC0 0x01` (4 bytes) e grava o resultado em `slot->0xB4` (`&0x801ED680[slot]`).
   - Medido ao vivo no console: tanto o slot 0 (`0x801ED680`) quanto o slot 1 (`0x801ED684`)
     receberam a **mesma constante não-nula `0x1E1E1E1E`** retornada pelos dois dongles GameSir.
   - Em `WgcBindToUser` (`0x800F91C8`), o kernel lê `r27 = *slot->0xB4` e calcula o fallback
     único `r29 = 0x800D8560(usb_dev)`. Como `0x1E1E1E1E != 0`, o desvio em `0x800F9278`
     (`bne cr6, 0x800F9280`) pula o `mr r27, r29` (`0x800F927C`) e envia `r3 = 0x1E1E1E1E`
     para `DrvUserBindingCallback` (`0x8012BBD0` → XAM `0x816D9060` → `FUN_816d8cd8` em `0x816D8CD8`).
   - No XAM (`0x816D8CD8`), a tabela de 4 usuários (`0x81AA3D90`) armazena `0x1E1E1E1E` em
     `piVar8[0]` (confirmado ao vivo em `0x81AA3DD0`, usuário 1, handle `0x20000000`).
     O segundo clone chega com o mesmo `0x1E1E1E1E` e sobrescreve o handle desse jogador.
3. **Solução aplicada em `usbdsec-multi`:** `POKE_NOP(0x800F9278)` em `WgcBindToUser`
   (kernel retail 17559), forçando `mr r27, r29` sempre (`ENABLE_MULTICONTROLLER_PATCH 1`).
   Recompilado com XEDK (`UsbdMultiPatch.xex`, 16.384 bytes).
4. **Validado em hardware (18/12/2026):** controle sem fio genuíno no **anel 1**
   (`0x90FE5150`, handle `0x10000000`) + dois dongles GameSir simultâneos nos **anéis 2 e 3**
   (`0xE1EBFA50` / `0x20000000` e `0xE1EBF3F0` / `0x20000001`), confirmado ao vivo via XBDM
   com `0x800F9278 = 60000000` e `0x801ED680/84` ainda em `0x1E1E1E1E`. Ver
   `REGISTRO_ESTUDO_E_ALTERACOES.md`.

### MODELO DE PAREAMENTO CONTROLE → JOGADOR (base de conhecimento, kernel retail 17559)

Validado em hardware e conferido no `dumps/xboxkrnl_17559.bin`, que está alinhado. Esta é a
referência para o fork e para a fase 4 do btpad.

**1. Registro (kernel, `WgcAddDevice` 0x800F9828).** O kernel põe o dispositivo num slot de
`0x801A9500` (4 × 0x148). Os campos que importam são: `+0` ponteiro do dispositivo USB,
`+0x9C/0x9E` VID/PID, `+0xA3` índice do slot e `+0xB4` ponteiro para `0x801ED680[slot]`
(o ID de 32 bits). No fim (0x800F9DCC–0x800F9E14), o kernel monta o setup em `slot+0x6C+0x20`
(`bmRequestType 0xC0`, `bRequest 0x01`, `wValue/wIndex 0`, `wLength 4`). O buffer é
`0x801ED680[slot]` e o callback de conclusão é `0x800F9768`. A requisição sai por
`0x800D8278`. O genuíno responde com um serial único; os GameSir respondem `0x1E1E1E1E`.

**2. Escolha da identidade (kernel, `WgcBindToUser` 0x800F91C8, r31 = slot):**
- `slot+0x98` bit 0x20 ligado → já vinculado, sai.
- `r27 = *(slot+0xB4)` (o ID da requisição vendor).
- `r29 = 0x800D8560(*slot)`: se `(dev[0xB] & 7) == 5`, devolve
  `tabela_hc[dev[8] & 3]->0x40 + dev[0xD]*16` (entrada por controlador USB + endereço);
  senão, devolve o próprio `dev`. Nos dois casos o valor é **único por aparelho físico**.
- `0x800F9268`: se `slot+0x94 != 0` (a URB vendor ainda está pendente), usa `r29`.
- `0x800F9274/78`: se `r27 != 0`, mantém `r27`; senão, `r27 = r29`. **← Patch 3: NOP em 0x800F9278.**
- `r7` = byte de jogador preferido (`0xFF` = qualquer um; com o bit 0x1000 de `[0x80170000]`
  vira `2 - slot[0xAC]`, e se for ≥ 4 volta a `0xFF`).

**3. Entrega ao xam:** `DrvUserBindingCallback` (`0x8012BBD0`), com `r3 = ID`,
`r4 = 0x20000000 | slot` e `r7 = &preferido`. O callback leva ao xam `0x816D9060`, que chama
`0x816D8CD8`. O `r4` é o **handle do gamepad**: o nibble alto indica o barramento (`0x1` =
sem fio/RF, `0x2` = USB/WGC) e o baixo indica o slot. O mesmo `r27` também é passado ao headset
(`0x80106460`) e ao chatpad (`0x800F7A18`), para que os três fiquem no mesmo jogador.

**4. Vínculo (xam `0x816D8CD8`):** a tabela de usuários fica em `0x81AA3D90` (4 × 0x40):
`[0]` = ID do dispositivo, `[3]` = handle do gamepad, além de uma flag de ativo. Um ID já
presente é tratado como **reconexão**: o xam sobrescreve o handle desse jogador (é o takeover).
Um ID novo pega o primeiro jogador livre (ou o preferido). O jogador/anel é a **posição na
tabela**. Não é o slot do kernel nem o PID.

**Regra de ouro:** cada controle precisa chegar ao xam com um **ID de 32 bits único e estável**
enquanto estiver conectado. Com o Patch 3, os IDs passam a ser os valores físicos
(ex.: `0xE1EBFA50`, `0xE1EBF3F0`). O sem-fio genuíno (`0x90FE5150`, handle `0x10000000`)
vem por outro caminho e não é afetado.

**Efeitos colaterais do Patch 3:** controles **USB genuínos** também passam a ser vinculados
pelo ID físico em vez do serial. Na prática, nada muda enquanto ficam conectados. Ao trocar de
porta, ou ao desplugar e plugar de novo, podem cair em outro jogador. Uma variante mais
restrita (usar `r29` só quando o ID repetir ou for `0x1E1E1E1E`) exigiria um code cave, e o
NOP de 4 bytes resolve o caso real.

**Para a fase 4 do btpad (controle BT como dispositivo WGC):** cada pad virtual precisa de um
ID único e estável (com o Patch 3, já vem do ponteiro físico/virtual do dispositivo). O
handle tem o formato `0x20000000 | slot`. O headset e o chatpad, se emulados, devem herdar o
mesmo ID.

**Descritores USB do T4n Lite com fio** (lidos com `usbdesc 3537:1040`, ferramenta em `pc/usbdesc.c`):

| | T4n Lite | Controle original com fio (referência pública) |
|---|---|---|
| VID:PID | 3537:1040 (GameSir) | 045E:028E (Microsoft) |
| Strings | "2.4G" / "XBOX 360 For Windows" | Microsoft / Controller |
| **Número de série** | **não tem** | tem |
| Interface 0 | FF/5D/01 gamepad XInput (EP 81 IN, EP 02 OUT) | FF/5D/01 gamepad |
| Interface 1 | 03/01/01 HID teclado | FF/5D/03 áudio/headset |
| Interface 2 | 03/00/00 HID genérico (provável configuração/firmware) | FF/5D/02 expansão |
| **Interface 3** | **não existe** | **FF/FD/13 segurança** (o desafio de autenticação) |

Conclusões:
- **Sem número de série e sem interface de segurança:** o kernel não tem de
  onde tirar uma identidade única para esse controle. Isso reforça muito a hipótese 1.
- O T4n Lite só imita a interface 0, a única que os jogos usam. As interfaces
  1 e 2 são HID comuns que o 360 ignora ou que confundem o `WgcAddDevice`. Esse
  provavelmente é o "trecho de interface que firmwares customizados não têm" que o
  patch manda pular.
- Para o experimento com o xbdebug: comparar o que o `WgcAddDevice` grava na
  estrutura do dispositivo quando a interface 3 existe (original) e quando não
  existe (clone).

**O outro controle do teste** (3537:100F, também GameSir) é **praticamente
idêntico** ao T4n Lite: as mesmas strings ("2.4G" / "XBOX 360 For Windows"),
também sem número de série, as mesmas 3 interfaces e o mesmo descritor 0x21 da
interface 0. Só mudam o PID (100F e 1040) e o intervalo de um endpoint HID.

**Os dongles 2.4G** (o que o Xbox realmente vê no teste), lidos com os dois
plugados ao mesmo tempo:

| | Dongle do T4n Lite | Dongle do outro controle |
|---|---|---|
| VID:PID | 3537:1040 (igual ao T4n Lite com fio) | 3537:1098 (com fio ele era 100F) |
| Strings / serial | "2.4G" / "XBOX 360 For Windows", **sem número de série** | idem |
| Interfaces | as mesmas 3, sem interface de segurança | idem |

Ou seja, os dongles se apresentam exatamente como os controles com fio. Para o
Xbox, a situação do teste era: **dois dispositivos idênticos, exceto pelo PID, sem
número de série e sem interface de segurança.**

O que isso indica:
- Os dois só diferem pelo PID. Se o kernel diferenciasse controles por VID/PID,
  eles não colidiriam. **Então a chave que colide não é o VID/PID.** Ela deve vir
  do número de série ou da autenticação/interface de segurança, que os dois não têm.
  Para o kernel, ambos ficam com a mesma identidade "vazia".
- Para confirmar no xbdebug: no `WgcAddDevice`/`WgcBindToUser`, procurar o campo
  que fica igual (provavelmente zero) para os dois GameSir.
- Possível correção para controles com fio (UsbdSecPatch) e caminho para a fase 4:
  gerar uma identidade falsa e única por dispositivo (por exemplo, a partir da
  porta USB ou de um contador) no ponto em que o kernel a leria.

## Riscos

- **Engenharia reversa do Usbd do 360 (fase 2):** depende muito do plugin existente.
- **Latência:** o Bluetooth clássico entrega relatórios a cada ~1 a 4 ms, então dá folga.
  O risco está no agendamento da thread no 360.
- **Estabilidade:** uma falha no plugin derruba o console. Por isso a fase 1 no PC vem antes.
- **XDK:** necessário para compilar plugins (como no UsbdSecPatch).

## Perguntas em aberto

- Quais controles você quer suportar primeiro, além do DS4?
- Qual é o link ou repositório do plugin de Wi-Fi/BT que já existe?
- Qual versão de kernel e dashboard está no console (17559)?
