/*
 * btpad: plugin de sistema do Dashlaunch (fase 2).
 *
 * Roda a pilha Bluetooth do btpad numa thread propria, com o dongle USB
 * ligado pelo transporte (usb_transport.c). Por enquanto so registra no
 * log os controles e os botoes (objetivo da fase 2); a injecao nos jogos
 * e a fase 3.
 *
 * TRAVA DE SEGURANCA (pasta Hdd:\btpad\ no HD interno):
 *   - "disabled" existe        -> o plugin nao faz nada nesta inicializacao.
 *   - "boot.lock" existe ao ligar -> a inicializacao anterior travou ou
 *     caiu durante um trecho de risco. O plugin vira "disabled" (com o
 *     motivo dentro) e nao faz nada. Assim o console nunca fica preso num
 *     ciclo de travamentos: o maximo e UMA inicializacao ruim.
 *   - Trechos de risco (com "boot.lock" gravado): do inicio ate 60 s depois
 *     de registrar o driver USB, 60 s depois de cada dongle conectado e
 *     30 s depois de cada controle conectado. Passado o trecho sem problema,
 *     o "boot.lock" e apagado.
 *   - Excecao na thread do plugin: grava "disabled" com o codigo e para.
 *   - Sem HD (ou sem conseguir gravar a trava): o plugin nao faz nada.
 *   Para religar: apagar Hdd:\btpad\disabled (FTP ou gerenciador de
 *   arquivos). O plugin continua carregado, so inerte, entao o console
 *   inicia normalmente para isso.
 *
 * Arquivos: Hdd:\btpad\btpad.log (log, recriado a cada inicializacao),
 *           Hdd:\btpad\keys.bin (chaves de pareamento, mesmo formato do PC).
 *
 * Os pontos marcados [?] dependem de detalhes a confirmar no console.
 */
#include <xtl.h>
#include <stdio.h>
#include <stdarg.h>
#include "../core/btpad.h"
#include "usb_transport.h"

/* ---------------- kernel (simbolos no xboxkrnl.lib/xapilib.lib) ---------------- */

typedef struct { USHORT Length; USHORT MaximumLength; PCHAR Buffer; } BT_STRING;

#ifdef __cplusplus
extern "C" {
#endif
LONG  ObCreateSymbolicLink(BT_STRING *Link, BT_STRING *Target);
LONG  ObDeleteSymbolicLink(BT_STRING *Link);
DWORD ExCreateThread(PHANDLE Handle, DWORD StackSize, LPDWORD ThreadId, VOID *ApiThreadStartup,
                     LPTHREAD_START_ROUTINE Start, LPVOID Param, DWORD CreationFlags);
VOID  XapiThreadStartup(VOID (__cdecl *Start)(VOID *), VOID *Param);
ULONG DbgPrint(const char *fmt, ...);
#ifdef __cplusplus
}
#endif

/* ---------------- configuracao ---------------- */

#define LINK_NAME      "\\??\\btpadhdd:"
#define LINK_TARGET    "\\Device\\Harddisk0\\Partition1"
#define DIR            "btpadhdd:\\btpad"
#define F_DISABLED     DIR "\\disabled"
#define F_LOCK         DIR "\\boot.lock"
#define F_LOG          DIR "\\btpad.log"
#define F_KEYS         DIR "\\keys.bin"

#define HDD_WAIT_MS    60000   /* espera o HD montar */
#define RISK_START_MS  60000   /* trecho de risco do inicio */
#define RISK_DONGLE_MS 60000   /* depois de cada dongle conectado */
#define RISK_PAD_MS    30000   /* depois de cada controle conectado */
#define TICK_MS        2

#define MAX_KEYS       16

#ifndef INVALID_FILE_ATTRIBUTES
#define INVALID_FILE_ATTRIBUTES ((DWORD)-1)
#endif

/* ---------------- arquivos ---------------- */

static HANDLE g_log = INVALID_HANDLE_VALUE;

static int file_exists(const char *path)
{
    return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
}

static int file_write(const char *path, const void *data, DWORD len)
{
    DWORD done = 0;
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    WriteFile(h, data, len, &done, NULL);
    FlushFileBuffers(h);           /* a trava precisa estar no disco antes do trecho de risco */
    CloseHandle(h);
    return done == len;
}

static void log_line(const char *fmt, ...)
{
    char buf[256];
    DWORD done;
    int n;
    va_list ap;
    n = _snprintf(buf, sizeof(buf) - 1, "[%8lu] ", (unsigned long)GetTickCount());
    va_start(ap, fmt);
    n += _vsnprintf(buf + n, sizeof(buf) - 1 - n, fmt, ap);
    va_end(ap);
    if (n < 0 || n > (int)sizeof(buf) - 1) n = (int)sizeof(buf) - 1;
    buf[n] = 0;
    DbgPrint("btpad: %s", buf);
    if (g_log != INVALID_HANDLE_VALUE) {
        WriteFile(g_log, buf, (DWORD)n, &done, NULL);
        FlushFileBuffers(g_log);   /* o log tem que sobreviver a um travamento */
    }
}

/* O nucleo loga com "\n" no fim; o log_line ja prefixa o tempo. */
static void core_log(const char *fmt, ...)
{
    char buf[200];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(buf, sizeof(buf) - 1, fmt, ap);
    va_end(ap);
    buf[sizeof(buf) - 1] = 0;
    log_line("%s", buf);
}

/* ---------------- trava de seguranca ---------------- */

static DWORD g_risk_until;   /* 0 = sem trecho de risco aberto */
static int   g_locked;       /* boot.lock gravado */

/* Abre (ou estende) um trecho de risco. Devolve 0 se nao conseguiu gravar
 * a trava: nesse caso, o chamador nao deve seguir com a parte arriscada. */
static int risk_begin(DWORD ms, const char *why)
{
    DWORD until = GetTickCount() + ms;
    if (!g_locked) {
        if (!file_write(F_LOCK, why, (DWORD)strlen(why))) return 0;
        g_locked = 1;
    }
    if (!g_risk_until || (LONG)(until - g_risk_until) > 0) g_risk_until = until;
    return 1;
}

static void risk_tick(void)
{
    if (g_locked && (LONG)(GetTickCount() - g_risk_until) >= 0) {
        DeleteFileA(F_LOCK);
        g_locked = 0;
        g_risk_until = 0;
        log_line("trava liberada (trecho de risco passou sem problema)\n");
    }
}

static void disable_self(const char *reason)
{
    file_write(F_DISABLED, reason, (DWORD)strlen(reason));
    DeleteFileA(F_LOCK);
    g_locked = 0;
}

/* Devolve 1 se o plugin pode rodar nesta inicializacao. */
static int guard_check(void)
{
    if (file_exists(F_DISABLED)) {
        log_line("DESLIGADO: existe %s. Apague o arquivo para religar.\n", F_DISABLED);
        return 0;
    }
    if (file_exists(F_LOCK)) {
        disable_self("A inicializacao anterior travou ou caiu num trecho de risco "
                     "(boot.lock ficou no disco). Apague este arquivo para religar.\r\n");
        log_line("DESLIGADO: a inicializacao anterior nao terminou o trecho de risco. "
                 "Criado %s.\n", F_DISABLED);
        return 0;
    }
    return 1;
}

/* ---------------- chaves de pareamento ---------------- */

typedef struct { uint8_t addr[6]; uint8_t key[16]; } keyrec_t;
static keyrec_t g_keys[MAX_KEYS];
static int      g_nkeys;

static void keys_load_file(void)
{
    DWORD got = 0;
    HANDLE h = CreateFileA(F_KEYS, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    ReadFile(h, g_keys, sizeof(g_keys), &got, NULL);
    CloseHandle(h);
    g_nkeys = (int)(got / sizeof(keyrec_t));
}

static int key_load(void *ctx, const uint8_t a[6], uint8_t k[16])
{
    int i;
    (void)ctx;
    for (i = 0; i < g_nkeys; i++)
        if (!memcmp(g_keys[i].addr, a, 6)) { memcpy(k, g_keys[i].key, 16); return 1; }
    return 0;
}

static void key_save(void *ctx, const uint8_t a[6], const uint8_t k[16])
{
    int i;
    (void)ctx;
    for (i = 0; i < g_nkeys; i++)
        if (!memcmp(g_keys[i].addr, a, 6)) break;
    if (i == g_nkeys) {
        if (g_nkeys < MAX_KEYS) g_nkeys++;
        else { memmove(g_keys, g_keys + 1, sizeof(keyrec_t) * (MAX_KEYS - 1)); i = MAX_KEYS - 1; }
    }
    memcpy(g_keys[i].addr, a, 6);
    memcpy(g_keys[i].key, k, 16);
    file_write(F_KEYS, g_keys, sizeof(keyrec_t) * g_nkeys);
}

static uint32_t now_ms(void *ctx) { (void)ctx; return (uint32_t)GetTickCount(); }

/* ---------------- thread principal ---------------- */

static void log_pads(void)
{
    static uint16_t last_btn[BTPAD_MAX_PADS];
    static int      last_conn[BTPAD_MAX_PADS];
    int i;
    for (i = 0; i < BTPAD_MAX_PADS; i++) {
        btpad_state_t st;
        int c = btpad_get_state(i, &st);
        if (c && !last_conn[i]) {
            risk_begin(RISK_PAD_MS, "controle conectado\r\n");
            last_btn[i] = 0xFFFF;   /* forca registrar o estado inicial */
        }
        if (c && st.pad.buttons != last_btn[i]) {
            log_line("P%d btn=%04X LX=%d LY=%d RX=%d RY=%d LT=%u RT=%u\n", i + 1, st.pad.buttons,
                     st.pad.thumb_lx, st.pad.thumb_ly, st.pad.thumb_rx, st.pad.thumb_ry,
                     st.pad.left_trigger, st.pad.right_trigger);
            last_btn[i] = st.pad.buttons;
        }
        last_conn[i] = c;
    }
}

static int g_usb_registered_guard;

static void run(void)
{
    btpad_platform_t plat = { bt_usb_send_cmd, bt_usb_send_acl, key_load, key_save,
                              now_ms, core_log, NULL };
    unsigned long gen = 0;
    DWORD last_stats = 0;

    keys_load_file();
    log_line("%d chave(s) de pareamento em %s\n", g_nkeys, F_KEYS);

    if (!risk_begin(RISK_START_MS, "inicio do plugin (registro do driver USB)\r\n")) {
        log_line("nao consegui gravar %s; por seguranca, nao vou rodar\n", F_LOCK);
        return;
    }
    if (bt_usb_init() != 0) {
        log_line("sem memoria para o transporte USB\n");
        return;
    }
    g_usb_registered_guard = 1;
    log_line("driver USB registrado; esperando um dongle Bluetooth (classe E0/01/01)\n");

    for (;;) {
        unsigned long g = bt_usb_generation();
        if (g != gen) {                       /* dongle novo: reinicia a pilha */
            gen = g;
            risk_begin(RISK_DONGLE_MS, "dongle conectado\r\n");
            log_line("dongle conectado (geracao %lu); iniciando a pilha\n", g);
            btpad_init(&plat);
        }
        if (bt_usb_is_up()) {
            bt_usb_poll();
            btpad_tick();
            bt_usb_poll();                    /* envia o que o tick pediu */
            log_pads();
        }
        risk_tick();

        if (GetTickCount() - last_stats >= 30000) {
            bt_usb_stats_t s;
            last_stats = GetTickCount();
            bt_usb_get_stats(&s);
            log_line("usb: evt=%lu acl_in=%lu cmd=%lu acl_out=%lu rx_drop=%lu tx_drop=%lu "
                     "erros=%lu ultimo=%08lX\n", s.evt_in, s.acl_in, s.cmd_out, s.acl_out,
                     s.rx_drop, s.tx_drop, s.usb_err, (unsigned long)s.last_err);
        }
        Sleep(TICK_MS);
    }
}

static void plugin_main(void)
{
    BT_STRING link, target;
    DWORD t0 = GetTickCount();

    link.Buffer = (PCHAR)LINK_NAME;   link.Length = link.MaximumLength = (USHORT)strlen(LINK_NAME);
    target.Buffer = (PCHAR)LINK_TARGET; target.Length = target.MaximumLength = (USHORT)strlen(LINK_TARGET);
    ObCreateSymbolicLink(&link, &target);

    /* Sem HD nao ha trava, entao nao ha plugin. */
    while (!file_exists("btpadhdd:\\")) {
        if (GetTickCount() - t0 > HDD_WAIT_MS) { DbgPrint("btpad: sem HD; inerte\n"); return; }
        Sleep(500);
    }
    CreateDirectoryA(DIR, NULL);
    g_log = CreateFileA(F_LOG, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS,
                        FILE_ATTRIBUTE_NORMAL, NULL);
    log_line("btpad iniciado\n");

    if (!guard_check()) return;
    run();
}

static DWORD WINAPI plugin_thread(LPVOID param)
{
    (void)param;
    /* Toda a thread fica protegida, inclusive o que roda antes da trava
     * existir no disco (link do HD, espera do HD). Uma excecao aqui vira
     * "disabled" (se o HD ja estiver acessivel) e a thread termina. */
    __try {
        plugin_main();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        char why[96];
        DWORD code = GetExceptionCode();
        _snprintf(why, sizeof(why) - 1, "Excecao %08lX na thread do btpad.\r\n", (unsigned long)code);
        why[sizeof(why) - 1] = 0;
        if (g_usb_registered_guard) bt_usb_shutdown();
        disable_self(why);
        log_line("EXCECAO %08lX: plugin desligado (%s criado)\n", (unsigned long)code, F_DISABLED);
    }
    return 0;
}

BOOL APIENTRY DllMain(HANDLE hInst, DWORD reason, LPVOID reserved)
{
    (void)hInst; (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        /* Nada arriscado aqui: so cria a thread. Toda a logica (inclusive a
         * trava) roda nela, depois que o HD estiver montado. */
        HANDLE h = NULL;
        DWORD tid = 0;
        ExCreateThread(&h, 0, &tid, (VOID *)XapiThreadStartup, plugin_thread, NULL,
                       0x2 | CREATE_SUSPENDED);   /* 0x2: thread de sistema, como nos plugins conhecidos [?] */
        if (h) {
            ResumeThread(h);
            CloseHandle(h);
        }
    }
    return TRUE;
}
