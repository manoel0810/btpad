/*
 * ESBOCO do plugin de Xbox 360 (fases 2 e 3). NAO COMPILA AINDA.
 *
 * Mostra onde cada peca vai se encaixar. Precisa do XDK, como o
 * UsbdSecPatch (build_plugin.bat: cl.exe + link.exe + imagexex.exe).
 * Itens marcados CONFIRMAR sao suposicoes a verificar por engenharia
 * reversa do xboxkrnl.exe / xam.xex.
 */
#include <xtl.h>
#include "../core/btpad.h"

/* ------------------------------------------------------------------
 * Fase 2: transporte USB no console.
 *
 * O nucleo precisa so de 4 coisas do driver USB do kernel (Usbd*):
 *   1. ser avisado quando um dispositivo classe E0/01/01 e conectado;
 *   2. control transfer de classe (bmRequestType 0x20) -> comandos HCI;
 *   3. bulk OUT -> ACL;
 *   4. interrupt IN e bulk IN sempre pendentes -> btpad_usb_event_in()
 *      e btpad_usb_acl_in().
 *
 * O plugin de Wi-Fi/Bluetooth que ja existe resolveu exatamente isso:
 * e a referencia principal. Pistas do UsbdSecPatch: o kernel exporta
 * UsbdGetEndpointDescriptor, UsbdIsDeviceAuthenticated (ordinal 745 a
 * partir do kernel 13604), e o driver de controles se chama Wgc*
 * (WgcAddDevice, WgcBindToUser).
 * ------------------------------------------------------------------ */

static int  usbd_send_cmd(void *ctx, const uint8_t *buf, int len);  /* TODO */
static int  usbd_send_acl(void *ctx, const uint8_t *buf, int len);  /* TODO */
static int  hdd_key_load(void *ctx, const uint8_t a[6], uint8_t k[16]);      /* TODO: Hdd:\btpad\keys.bin */
static void hdd_key_save(void *ctx, const uint8_t a[6], const uint8_t k[16]); /* TODO */
static uint32_t tick_ms(void *ctx) { (void)ctx; return GetTickCount(); }
static void dbg_log(const char *fmt, ...) { /* TODO: DbgPrint + arquivo de log */ }

/* ------------------------------------------------------------------
 * Fase 3: injecao no XInput.
 *
 * Os jogos leem o controle por XInputGetState -> XamInputGetState
 * (xam.xex). Desviando essa funcao, devolvemos o estado do btpad nas
 * portas livres.
 *
 * CONFIRMAR: ordinal 401 e a assinatura abaixo.
 * ------------------------------------------------------------------ */

typedef DWORD (*XamInputGetState_t)(DWORD user, DWORD flags, PXINPUT_STATE state);
static XamInputGetState_t orig_XamInputGetState; /* trampolim */

static DWORD hook_XamInputGetState(DWORD user, DWORD flags, PXINPUT_STATE state)
{
    DWORD r = orig_XamInputGetState(user, flags, state);
    if (r == ERROR_SUCCESS)
        return r;                          /* porta ja tem controle real */

    btpad_state_t bt;
    /* TODO: mapear porta -> slot btpad considerando controles reais */
    if (user < BTPAD_MAX_PADS && btpad_get_state((int)user, &bt)) {
        state->dwPacketNumber = bt.packet;
        memcpy(&state->Gamepad, &bt.pad, sizeof(XINPUT_GAMEPAD)); /* mesmo layout */
        /* btpad usa little-endian do PC; o 360 e big-endian, mas os campos
         * sao preenchidos campo a campo pelo nucleo, entao estao certos. */
        return ERROR_SUCCESS;
    }
    return r;
}

/* Thread do sistema: roda a pilha. */
static DWORD WINAPI btpad_thread(LPVOID p)
{
    btpad_platform_t plat = { usbd_send_cmd, usbd_send_acl, hdd_key_load, hdd_key_save,
                              tick_ms, dbg_log, NULL };
    (void)p;
    /* TODO: esperar o dongle aparecer, depois: */
    btpad_init(&plat);
    for (;;) {
        btpad_tick();
        Sleep(2);
    }
}

BOOL APIENTRY DllMain(HANDLE hInst, DWORD reason, LPVOID reserved)
{
    if (reason == DLL_PROCESS_ATTACH) {
        /* 1. XexGetModuleHandle("xam.xex") + XexGetProcedureAddress(401)
         * 2. instalar o desvio (patch de branch nas primeiras instrucoes,
         *    copiando-as para o trampolim orig_XamInputGetState)
         * 3. ExCreateThread(btpad_thread) */
    }
    return TRUE;
}
