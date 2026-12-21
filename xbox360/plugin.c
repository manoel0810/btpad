/*
 * btpad: plugin de sistema do Dashlaunch.
 *
 * Roda a pilha Bluetooth do btpad numa thread propria com o dongle USB
 * ligado pelo transporte do kernel (usb_transport.c), publica o estado
 * dos controles (xinput_hook.c) e registra controles virtuais no xam
 * (vpad.c) com suporte a botoes, analogicos, gatilhos e botao Home/Guide.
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
#include "xinput_hook.h"
#include "vpad.h"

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
LONG  XexGetModuleHandle(PCSTR name, PHANDLE handle);
LONG  XexGetProcedureAddress(HANDLE module, DWORD ordinal, PVOID *address);
#ifdef __cplusplus
}
#endif

/* ---------------- configuracao ---------------- */

/* Caminho do HD. A 1a versao criou o link so em "\??\" (espaco dos jogos),
 * mas a thread do plugin e de sistema e enxerga "\System??\": o link nunca
 * apareceu e a thread desistiu sem log (visto no console em 21/12/2026).
 * Agora o link e criado nos dois espacos e varias raizes sao testadas. */
#define LINK_TARGET    "\\Device\\Harddisk0\\Partition1"
static const char *const k_links[] = { "\\System??\\btpadhdd:", "\\??\\btpadhdd:" };
static const char *const k_roots[] = { "btpadhdd:", "Hdd:", "HDD:", "\\Device\\Harddisk0\\Partition1" };

static char F_DIR[64], F_DISABLED[80], F_LOCK[80], F_LOG[80], F_KEYS[80], F_KEYS_PC[80], F_NOHOOK[80], F_NOVPAD[80];

/* Diagnostico em memoria, para ler pelo XBDM (getmem) quando nao houver log.
 * Comeca com "BTPD" para ser achado varrendo o modulo. */
typedef struct {
    char  magic[4];          /* "BTPD" */
    ULONG stage;             /* ate onde a thread chegou (ver DIAG_*) */
    LONG  link_status[2];    /* retorno do ObCreateSymbolicLink para cada nome */
    LONG  root_index;        /* raiz do HD que funcionou (-1 = nenhuma) */
    ULONG last_error;        /* GetLastError da ultima falha de arquivo */
    ULONG exception;         /* codigo da excecao capturada (0 = nenhuma) */
    ULONG heartbeat;         /* incrementa no laco principal */
    char  root[64];          /* raiz escolhida */
} bt_diag_t;
#define DIAG_THREAD   1      /* thread comecou */
#define DIAG_LINKS    2      /* links criados (ver link_status) */
#define DIAG_HDD      3      /* achou o HD */
#define DIAG_LOG      4      /* log aberto */
#define DIAG_GUARD    5      /* trava conferida: vai rodar */
#define DIAG_INERT    6      /* trava mandou ficar inerte */
#define DIAG_USB      7      /* driver USB registrado */
#define DIAG_RESCAN   8      /* dentro do pedido de nova enumeracao */
#define DIAG_HOOK     9      /* instalando os desvios de entrada */
#define DIAG_VPAD     10     /* instalando o controle virtual */
#define DIAG_NOHDD    90     /* desistiu: HD nao apareceu */
#define DIAG_EXC      99     /* excecao */
bt_diag_t g_btpad_diag = { { 'B', 'T', 'P', 'D' }, 0, { 0, 0 }, -1, 0, 0, 0, { 0 } };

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

/* O log e aberto, gravado e fechado a cada linha: com ele aberto o tempo
 * todo, o XBDM (getfile) recusava ler ("access denied"), visto no console. */
static int g_log_ok;

static void log_append(const char *buf, DWORD n)
{
    DWORD done;
    HANDLE h = CreateFileA(F_LOG, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    SetFilePointer(h, 0, NULL, FILE_END);
    WriteFile(h, buf, n, &done, NULL);
    FlushFileBuffers(h);           /* o log tem que sobreviver a um travamento */
    CloseHandle(h);
}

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
    int n;
    va_list ap;
    n = _snprintf(buf, sizeof(buf) - 1, "[%8lu] ", (unsigned long)GetTickCount());
    va_start(ap, fmt);
    n += _vsnprintf(buf + n, sizeof(buf) - 1 - n, fmt, ap);
    va_end(ap);
    if (n < 0 || n > (int)sizeof(buf) - 1) n = (int)sizeof(buf) - 1;
    buf[n] = 0;
    DbgPrint("btpad: %s", buf);
    if (g_log_ok) log_append(buf, (DWORD)n);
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
    if (h == INVALID_HANDLE_VALUE)   /* aceita tambem o arquivo copiado do PC com o nome original */
        h = CreateFileA(F_KEYS_PC, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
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

/* ---------------- notificacoes do Xbox (XNotifyQueueUI) ---------------- */

/* XNotifyQueueUI executado direto numa thread ExCreateThread falha com
 * 8007000E (E_OUTOFMEMORY) porque XMsgProcessRequest roda in-process quando
 * KeGetCurrentProcessType()==2 e exige XamTaskGetCurrentTask()!=NULL (TLS).
 * Agendar via XamTaskSchedule roda dentro do wrapper de task do XAM. */
#define XNOTIFY_ORD        656     /* XNotifyQueueUI no xam.xex */
#define XAMTASK_SCHED_ORD  431     /* XamTaskSchedule (0x01AF) */
#define XAMTASK_CLOSE_ORD  433     /* XamTaskCloseHandle (0x01B1) */
#define XNOTIFY_TYPE_XBOX  34      /* 0x22: icone Xbox/perfil, aceita texto livre */
#define XNOTIFY_WAIT_MS    600     /* espera atribuicao de jogador antes de notificar */

typedef DWORD (WINAPI *xnotify_ui_fn)(DWORD type, DWORD user, DWORD priority,
                                      LPCWSTR text, ULONGLONG param);
typedef struct { DWORD dwFlags; DWORD dwStackSize; } xam_task_attr_t;
typedef LONG (WINAPI *xam_task_cb_t)(LPVOID param);
typedef LONG (WINAPI *xam_task_sched_fn)(xam_task_cb_t cb, LPVOID param,
                                         const xam_task_attr_t *attr, PHANDLE task);
typedef VOID (WINAPI *xam_task_close_fn)(HANDLE task);

typedef struct {
    volatile LONG state;           /* 0=livre, 1=em andamento, 2=concluido */
    DWORD         user;
    LONG          result;
    char          label[96];
    wchar_t       wmsg[96];
} notify_job_t;

static xnotify_ui_fn g_xnotify_fn;
static notify_job_t  g_notify_jobs[8];

static const char *short_mode_name(const char *drv_name)
{
    static const struct { const char *full; const char *short_name; } map[] = {
        { "DualShock 4", "DS4" },
    };
    int k;
    if (!drv_name || !drv_name[0]) return "HID";
    for (k = 0; k < (int)(sizeof(map) / sizeof(map[0])); k++)
        if (!strcmp(drv_name, map[k].full)) return map[k].short_name;
    return drv_name;
}

static LONG WINAPI notify_task_cb(LPVOID param)
{
    notify_job_t *j = (notify_job_t *)param;
    j->result = (LONG)g_xnotify_fn(XNOTIFY_TYPE_XBOX, j->user, 1, j->wmsg, 0ULL);
    __lwsync();
    j->state = 2;
    return 0;
}

static void send_notify_text(int player, const char *text)
{
    static xam_task_sched_fn sched_fn;
    static xam_task_close_fn close_fn;
    static int tried;
    static const xam_task_attr_t attr = { 2, 0 }; /* 2 = task dedicada com TLS valido */
    notify_job_t *j = NULL;
    HANDLE task = NULL;
    LONG sr;
    int k;

    if (!tried) {
        HANDLE xam = NULL;
        PVOID a_not = NULL, a_sch = NULL, a_cls = NULL;
        tried = 1;
        if (XexGetModuleHandle("xam.xex", &xam) >= 0 && xam &&
            XexGetProcedureAddress(xam, XNOTIFY_ORD, &a_not) >= 0 && a_not &&
            XexGetProcedureAddress(xam, XAMTASK_SCHED_ORD, &a_sch) >= 0 && a_sch &&
            XexGetProcedureAddress(xam, XAMTASK_CLOSE_ORD, &a_cls) >= 0 && a_cls) {
            g_xnotify_fn = (xnotify_ui_fn)a_not;
            sched_fn = (xam_task_sched_fn)a_sch;
            close_fn = (xam_task_close_fn)a_cls;
        } else {
            log_line("notify: exports do xam (XNotify/XamTask) indisponiveis\n");
        }
    }
    if (!g_xnotify_fn || !sched_fn || !close_fn || !text) return;

    for (k = 0; k < (int)(sizeof(g_notify_jobs) / sizeof(g_notify_jobs[0])); k++) {
        if (g_notify_jobs[k].state == 0) { j = &g_notify_jobs[k]; break; }
    }
    if (!j) {
        log_line("notify: fila ocupada; aviso descartado\n");
        return;
    }

    j->user = (player >= 0 && player < BTPAD_MAX_PADS) ? (DWORD)player : 0xFF;
    strncpy(j->label, text, sizeof(j->label) - 1);
    j->label[sizeof(j->label) - 1] = 0;
    for (k = 0; j->label[k] && k < (int)(sizeof(j->wmsg) / sizeof(j->wmsg[0])) - 1; k++)
        j->wmsg[k] = (wchar_t)(unsigned char)j->label[k];
    j->wmsg[k] = 0;
    for (k = 0; j->label[k]; k++)
        if (j->label[k] == '\n') j->label[k] = ' ';

    j->result = 0;
    __lwsync();
    j->state = 1;
    sr = sched_fn(notify_task_cb, j, &attr, &task);
    if (sr < 0) {
        j->state = 0;
        log_line("notify: XamTaskSchedule falhou (%08lX) para \"%s\"\n",
                 (unsigned long)sr, j->label);
        return;
    }
    if (task) close_fn(task);
}

static void send_pad_notify(int connected, const char *mode, int player)
{
    char msg[96];
    if (player >= 0 && player < BTPAD_MAX_PADS) {
        _snprintf(msg, sizeof(msg) - 1,
                  connected ? "Bluetooth (%s) conectado\nJogador %d"
                            : "Bluetooth (%s) desconectado\nJogador %d",
                  mode, player + 1);
    } else {
        _snprintf(msg, sizeof(msg) - 1,
                  connected ? "Bluetooth (%s) conectado"
                            : "Bluetooth (%s) desconectado",
                  mode);
    }
    msg[sizeof(msg) - 1] = 0;
    send_notify_text(player, msg);
}

/* ---------------- pareamento no console ---------------- */

#define PAIR_COMBO_BTN   (BTPAD_LEFT_SHOULDER | BTPAD_RIGHT_SHOULDER | BTPAD_BACK)
#define TRIG_COMBO_BTN   (BTPAD_LEFT_SHOULDER | BTPAD_RIGHT_SHOULDER | BTPAD_START)
#define PAIR_HOLD_MS     1000
#define PAIR_POLL_MS     50
#define PAIR_FIRST_SEC   45
#define PAIR_NORMAL_SEC  30

static int bt_combo_held(uint16_t mask, int *slot_out)
{
    int i;
    if (!bt_usb_is_up()) return 0;
    for (i = 0; i < BTPAD_MAX_PADS; i++) {
        btpad_state_t st;
        if (btpad_get_state(i, &st) && (st.pad.buttons & mask) == mask) {
            if (slot_out) *slot_out = i;
            return 1;
        }
    }
    return 0;
}

static unsigned pad_conn_mask(void)
{
    unsigned m = 0;
    int i;
    if (!bt_usb_is_up()) return 0;
    for (i = 0; i < BTPAD_MAX_PADS; i++) {
        btpad_state_t st;
        if (btpad_get_state(i, &st)) m |= 1u << i;
    }
    return m;
}

static int pairing_combo_held(int hooked, int vpad)
{
    int i;
    if (bt_combo_held(PAIR_COMBO_BTN, NULL)) return 1;
    if (hooked) {
        for (i = 0; i < BTPAD_MAX_PADS; i++) {
            btpad_gamepad_t gp;
            if (vpad && vp_has_user(i)) continue;
            if (xh_read_real(i, &gp) && (gp.buttons & PAIR_COMBO_BTN) == PAIR_COMBO_BTN)
                return 1;
        }
    }
    return 0;
}

static void pairing_tick(int hooked, int vpad, unsigned long gen)
{
    static int was_ready, was_pairing, toast_active;
    static unsigned start_mask;
    static DWORD last_poll, combo_t0;
    static int combo_fired;
    DWORD now = GetTickCount();
    int up = bt_usb_is_up();
    int ready = up && btpad_is_ready();
    int pairing = up && btpad_is_pairing();

    if (!ready) {
        was_ready = 0;
        was_pairing = 0;
        toast_active = 0;
    } else if (!was_ready) {
        was_ready = 1;
        if (g_nkeys == 0 || gen > 1) {
            uint32_t secs = (g_nkeys == 0) ? PAIR_FIRST_SEC : PAIR_NORMAL_SEC;
            start_mask = pad_conn_mask();
            btpad_start_pairing(secs);
            pairing = btpad_is_pairing();
            if (pairing) {
                toast_active = 1;
                log_line("pareamento automatico (%s, %u s)\n",
                         g_nkeys == 0 ? "sem chaves salvas" : "dongle reconectado",
                         (unsigned)secs);
                send_notify_text(-1, "Bluetooth: procurando controle\nColoque em modo de pareamento");
            }
        }
    }

    if (now - last_poll >= PAIR_POLL_MS) {
        last_poll = now;
        if (pairing_combo_held(hooked, vpad)) {
            if (!combo_t0) combo_t0 = now | 1;
            if (!combo_fired && now - combo_t0 >= PAIR_HOLD_MS) {
                combo_fired = 1;
                if (!ready) {
                    send_notify_text(-1, "Bluetooth: dongle nao esta pronto");
                } else if (!pairing) {
                    start_mask = pad_conn_mask();
                    btpad_start_pairing(PAIR_NORMAL_SEC);
                    pairing = btpad_is_pairing();
                    if (pairing) {
                        toast_active = 1;
                        log_line("pareamento iniciado por atalho (LB+RB+Back)\n");
                        send_notify_text(-1, "Bluetooth: procurando controle\nColoque em modo de pareamento");
                    }
                } else {
                    toast_active = 0;
                    btpad_stop_pairing();
                    pairing = 0;
                    send_notify_text(-1, "Bluetooth: pareamento cancelado");
                }
            }
        } else {
            combo_t0 = 0;
            combo_fired = 0;
        }
    }

    if (was_pairing && !pairing && toast_active) {
        if (pad_conn_mask() == start_mask)
            send_notify_text(-1, "Bluetooth: pareamento encerrado\nNenhum controle encontrado");
        toast_active = 0;
    }
    was_pairing = pairing;
}

static void trig_mode_tick(int hooked, int vpad)
{
    static DWORD last_poll, combo_t0;
    static int combo_fired;
    DWORD now = GetTickCount();
    int slot = -1;

    if (now - last_poll < PAIR_POLL_MS) return;
    last_poll = now;

    if (bt_combo_held(TRIG_COMBO_BTN, &slot)) {
        if (!combo_t0) combo_t0 = now | 1;
        if (!combo_fired && now - combo_t0 >= PAIR_HOLD_MS) {
            int max_mode = !btpad_get_trig_max();
            int p = -1;
            combo_fired = 1;
            btpad_set_trig_max(max_mode);
            if (slot >= 0) {
                if (vpad) p = vp_player(slot);
                if (p < 0 && hooked) p = xh_user(slot);
            }
            log_line("modo dos gatilhos: %s (LB+RB+Start)\n",
                     max_mode ? "maximo 0/255" : "curva");
            send_notify_text(p, max_mode ? "Bluetooth: gatilhos\nModo rapido (toque = 255)"
                                         : "Bluetooth: gatilhos\nModo curva (analogico)");
        }
    } else {
        combo_t0 = 0;
        combo_fired = 0;
    }
}

static void notify_tick(int hooked, int vpad)
{
    static int was_conn[BTPAD_MAX_PADS];
    static int pending[BTPAD_MAX_PADS];
    static DWORD pending_t0[BTPAD_MAX_PADS];
    static int last_player[BTPAD_MAX_PADS] = { -1, -1, -1, -1 };
    static char last_mode[BTPAD_MAX_PADS][24];
    DWORD now = GetTickCount();
    int i;

    for (i = 0; i < (int)(sizeof(g_notify_jobs) / sizeof(g_notify_jobs[0])); i++) {
        if (g_notify_jobs[i].state == 2) {
            __lwsync();
            log_line("notify: \"%s\" (user=%lu) -> %08lX\n",
                     g_notify_jobs[i].label, (unsigned long)g_notify_jobs[i].user,
                     (unsigned long)g_notify_jobs[i].result);
            g_notify_jobs[i].state = 0;
        }
    }

    for (i = 0; i < BTPAD_MAX_PADS; i++) {
        btpad_state_t st;
        int c = bt_usb_is_up() && btpad_get_state(i, &st);
        int p = -1;
        if (vpad) p = vp_player(i);
        if (p < 0 && hooked) p = xh_user(i);

        if (c) {
            if (!was_conn[i]) {
                if (!pending[i]) { pending[i] = 1; pending_t0[i] = now; }
                if (p >= 0 || !hooked || now - pending_t0[i] >= XNOTIFY_WAIT_MS) {
                    const char *m = short_mode_name(st.name);
                    strncpy(last_mode[i], m, sizeof(last_mode[i]) - 1);
                    last_mode[i][sizeof(last_mode[i]) - 1] = 0;
                    last_player[i] = p;
                    was_conn[i] = 1;
                    pending[i] = 0;
                    send_pad_notify(1, last_mode[i], last_player[i]);
                }
            } else if (p >= 0) {
                last_player[i] = p;
            }
        } else {
            pending[i] = 0;
            if (was_conn[i]) {
                was_conn[i] = 0;
                send_pad_notify(0, last_mode[i], last_player[i]);
                last_player[i] = -1;
            }
        }
    }
}

/* ---------------- thread principal ---------------- */

static int trig_band(uint8_t v)
{
    if (v >= 250) return 3;
    if (v >= 120) return 2;
    if (v > 0)    return 1;
    return 0;
}

static void log_pads(void)
{
    static uint16_t last_btn[BTPAD_MAX_PADS];
    static int      last_conn[BTPAD_MAX_PADS];
    static int      last_lt[BTPAD_MAX_PADS], last_rt[BTPAD_MAX_PADS];
    int i;
    for (i = 0; i < BTPAD_MAX_PADS; i++) {
        btpad_state_t st;
        int c = btpad_get_state(i, &st);
        int lt_b, rt_b;
        if (c && !last_conn[i]) {
            risk_begin(RISK_PAD_MS, "controle conectado\r\n");
            last_btn[i] = 0xFFFF;   /* forca registrar o estado inicial */
            last_lt[i] = 0;
            last_rt[i] = 0;
        }
        lt_b = c ? trig_band(st.pad.left_trigger) : 0;
        rt_b = c ? trig_band(st.pad.right_trigger) : 0;
        if (c && (st.pad.buttons != last_btn[i] ||
                  (lt_b != last_lt[i] && lt_b != 1) ||
                  (rt_b != last_rt[i] && rt_b != 1))) {
            log_line("P%d btn=%04X LX=%d LY=%d RX=%d RY=%d LT=%u RT=%u\n", i + 1, st.pad.buttons,
                     st.pad.thumb_lx, st.pad.thumb_ly, st.pad.thumb_rx, st.pad.thumb_ry,
                     st.pad.left_trigger, st.pad.right_trigger);
            last_btn[i] = st.pad.buttons;
            last_lt[i] = lt_b;
            last_rt[i] = rt_b;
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
    DWORD last_stats = 0, last_assign = 0;
    int hooked = 0, vpad = 0;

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
    g_btpad_diag.stage = DIAG_USB;
    log_line("driver USB registrado; esperando um dongle Bluetooth (classe E0/01/01)\n");

    /* Dongle ja plugado ao ligar: foi enumerado antes do registro e ficou
     * "nao reconhecido". Pede ao kernel para reapresenta-lo. */
    Sleep(1500);                              /* o registro entra por DPC */
    if (bt_usb_generation() == 0) {
        int ok;
        log_line("nenhum dongle ainda; pedindo ao kernel nova enumeracao das portas sem dono\n");
        g_btpad_diag.stage = DIAG_RESCAN;
        ok = bt_usb_rescan(10000);
        g_btpad_diag.stage = DIAG_USB;
        log_line("nova enumeracao: %s\n", ok ? "varredura terminou" : "sem resposta em 10 s");
    }

    /* Desvio das funcoes de entrada do xam (publicacao de estado e fallback).
     * Ainda dentro do trecho de risco do inicio. "nohook" desliga esta parte. */
    if (file_exists(F_NOHOOK)) {
        log_line("%s existe: desvio de entrada desligado (so o log)\n", F_NOHOOK);
    } else {
        int n;
        g_btpad_diag.stage = DIAG_HOOK;
        n = xh_install(log_line);
        g_btpad_diag.stage = DIAG_USB;
        hooked = n > 0;
        log_line("desvio de entrada: %d de 3 funcoes\n", n);
    }

    /* Controle virtual ligado ao jogador pelo xam (habilita botao Home/Guide).
     * Depende do xinput_hook (que publica o estado). "novpad" desliga esta camada. */
    if (hooked) {
        if (file_exists(F_NOVPAD)) {
            log_line("%s existe: controle virtual desligado\n", F_NOVPAD);
        } else {
            g_btpad_diag.stage = DIAG_VPAD;
            vpad = vp_install(log_line);
            g_btpad_diag.stage = DIAG_USB;
        }
    }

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
        if (hooked) {
            int i;
            for (i = 0; i < BTPAD_MAX_PADS; i++) {
                btpad_state_t st;
                uint8_t strong, weak;
                int c = bt_usb_is_up() && btpad_get_state(i, &st);
                xh_publish(i, c, &st);
                if (c && ((vpad && vp_take_rumble(i, &strong, &weak)) ||
                          xh_take_rumble(i, &strong, &weak)))
                    btpad_set_rumble(i, strong, weak);
            }
            if (vpad) xh_set_external(vp_tick(log_line));
            if (GetTickCount() - last_assign >= 250) {
                last_assign = GetTickCount();
                xh_assign_tick(log_line);
            }
        }
        pairing_tick(hooked, vpad, gen);
        trig_mode_tick(hooked, vpad);
        notify_tick(hooked, vpad);
        risk_tick();
        g_btpad_diag.heartbeat++;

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

static void set_paths(const char *root)
{
    _snprintf(F_DIR, sizeof(F_DIR) - 1, "%s\\btpad", root);
    _snprintf(F_DISABLED, sizeof(F_DISABLED) - 1, "%s\\disabled", F_DIR);
    _snprintf(F_LOCK, sizeof(F_LOCK) - 1, "%s\\boot.lock", F_DIR);
    _snprintf(F_LOG, sizeof(F_LOG) - 1, "%s\\btpad.log", F_DIR);
    _snprintf(F_KEYS, sizeof(F_KEYS) - 1, "%s\\keys.bin", F_DIR);
    _snprintf(F_KEYS_PC, sizeof(F_KEYS_PC) - 1, "%s\\linkkeys.bin", F_DIR);
    _snprintf(F_NOHOOK, sizeof(F_NOHOOK) - 1, "%s\\nohook", F_DIR);
    _snprintf(F_NOVPAD, sizeof(F_NOVPAD) - 1, "%s\\novpad", F_DIR);
}

static void make_links(void)
{
    int i;
    BT_STRING link, target;
    target.Buffer = (PCHAR)LINK_TARGET;
    target.Length = target.MaximumLength = (USHORT)strlen(LINK_TARGET);
    for (i = 0; i < 2; i++) {
        link.Buffer = (PCHAR)k_links[i];
        link.Length = link.MaximumLength = (USHORT)strlen(k_links[i]);
        g_btpad_diag.link_status[i] = (LONG)ObCreateSymbolicLink(&link, &target);
    }
}

/* Procura uma raiz em que a pasta btpad exista (ou possa ser criada). */
static int find_root(void)
{
    int i;
    for (i = 0; i < (int)(sizeof(k_roots) / sizeof(k_roots[0])); i++) {
        DWORD a;
        set_paths(k_roots[i]);
        CreateDirectoryA(F_DIR, NULL);            /* ja existir nao e erro aqui */
        a = GetFileAttributesA(F_DIR);
        if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY)) {
            g_btpad_diag.root_index = i;
            strncpy(g_btpad_diag.root, k_roots[i], sizeof(g_btpad_diag.root) - 1);
            return 1;
        }
        g_btpad_diag.last_error = GetLastError();
    }
    return 0;
}

static DWORD g_init_cpu_prev = 0xFFFFFFFFUL;
static int   g_init_prio = 0;
static int   g_init_prio_ok = 0;

static void plugin_main(void)
{
    DWORD t0 = GetTickCount();

    make_links();
    g_btpad_diag.stage = DIAG_LINKS;

    /* Sem HD nao ha trava, entao nao ha plugin. */
    while (!find_root()) {
        if (GetTickCount() - t0 > HDD_WAIT_MS) {
            g_btpad_diag.stage = DIAG_NOHDD;
            DbgPrint("btpad: sem HD; inerte\n");
            return;
        }
        Sleep(500);
    }
    g_btpad_diag.stage = DIAG_HDD;

    {   /* recria o log vazio a cada inicializacao */
        HANDLE h = CreateFileA(F_LOG, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL, NULL);
        if (h == INVALID_HANDLE_VALUE) g_btpad_diag.last_error = GetLastError();
        else { CloseHandle(h); g_log_ok = 1; g_btpad_diag.stage = DIAG_LOG; }
    }
    log_line("btpad iniciado (raiz %s; cpu_prev=%lu prio=%d ok=%d)\n",
             g_btpad_diag.root, (unsigned long)g_init_cpu_prev, g_init_prio, g_init_prio_ok);

    if (!guard_check()) { g_btpad_diag.stage = DIAG_INERT; return; }
    g_btpad_diag.stage = DIAG_GUARD;
    run();
}

static DWORD WINAPI plugin_thread(LPVOID param)
{
    (void)param;
    g_btpad_diag.stage = DIAG_THREAD;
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
        g_btpad_diag.stage = DIAG_EXC;
        g_btpad_diag.exception = code;
        if (g_usb_registered_guard) bt_usb_shutdown();
        if (F_DIR[0]) disable_self(why);   /* so se ja achou o HD */
        log_line("EXCECAO %08lX: plugin desligado (%s criado)\n", (unsigned long)code, F_DISABLED);
    }
    return 0;
}

/* ExCreateThread: bit 0 = suspensa (CREATE_SUSPENDED=0x4 do winbase nao vale aqui),
 * bit 1 = processo de sistema, bits [31:24] = mascara de CPU (1 << 5 -> CPU 5). */
#define BT_EX_SUSPENDED 0x00000001u
#define BT_EX_SYSTEM    0x00000002u
#define BT_EX_CPU5      (1u << (24 + 5))

BOOL APIENTRY DllMain(HANDLE hInst, DWORD reason, LPVOID reserved)
{
    (void)hInst; (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        /* Nada arriscado aqui: so cria a thread. Toda a logica (inclusive a
         * trava) roda nela, depois que o HD estiver montado. */
        HANDLE h = NULL;
        DWORD tid = 0;
        ExCreateThread(&h, 0, &tid, (VOID *)XapiThreadStartup, plugin_thread, NULL,
                       BT_EX_SYSTEM | BT_EX_SUSPENDED | BT_EX_CPU5);
        if (h) {
            g_init_cpu_prev = XSetThreadProcessor(h, 5);
            g_init_prio_ok = SetThreadPriority(h, THREAD_PRIORITY_HIGHEST) ? 1 : 0;
            g_init_prio = GetThreadPriority(h);
            ResumeThread(h);
            CloseHandle(h);
        }
    }
    return TRUE;
}
