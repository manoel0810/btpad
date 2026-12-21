/*
 * Entrega o estado dos controles Bluetooth aos jogos e a dashboard,
 * desviando tres funcoes de entrada do xam.xex:
 *   0x191 XamInputGetState(user, flags, XINPUT_STATE*)
 *   0x190 XamInputGetCapabilities(user, flags, XINPUT_CAPABILITIES*)
 *   0x192 XamInputSetState(user, flags, XINPUT_VIBRATION*, ...)
 * Cada desvio chama a original primeiro: se a porta tem um controle de
 * verdade, ele vence. So quando a original responde "nao conectado"
 * (0x48F) e a porta pertence a um controle Bluetooth, o btpad responde.
 */
#ifndef BTPAD_XINPUT_HOOK_H
#define BTPAD_XINPUT_HOOK_H

#include "../core/btpad.h"

typedef void (*xh_log_fn)(const char *fmt, ...);

/* Instala os desvios. Confere o inicio de cada funcao antes de mexer: se nao
 * for o prologo esperado, aquela funcao nao e desviada. Devolve quantas
 * foram desviadas (0 a 3); GetState e obrigatoria para o resto valer. */
int  xh_install(xh_log_fn log);

/* Thread do plugin: publica o estado de um controle Bluetooth (slot 0-3). */
void xh_publish(int slot, int connected, const btpad_state_t *st);

/* Thread do plugin: distribui as portas (usuarios 0-3) livres entre os
 * controles Bluetooth conectados. Chamar a cada ~250 ms. */
void xh_assign_tick(xh_log_fn log);

/* Thread do plugin: vibracao pedida pelo jogo para o slot. Devolve 1 se
 * mudou desde a ultima chamada. */
int  xh_take_rumble(int slot, uint8_t *strong, uint8_t *weak);

/* Le o estado publicado (qualquer thread). 1 = conectado. */
int  xh_read(int slot, btpad_state_t *out);
/* Slots ligados ao xam pelo controle virtual (bit n = slot n) nao
 * recebem porta direta pelo fallback XamInput. */
void xh_set_external(unsigned mask);
/* Jogador (0 a 3) atribuido pelo fallback XamInput ao slot; -1 se sem porta. */
int  xh_user(int slot);
/* Le o estado de um controle real (original) na porta `user`. 1 = conectado. */
int  xh_read_real(int user, btpad_gamepad_t *out);
/* Torna visivel uma palavra de codigo recem-gravada. */
void xh_flush_word(void *p);

#endif
