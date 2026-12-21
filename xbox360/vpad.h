/*
 * Controle virtual ligado a um jogador no Xbox 360.
 *
 * Cada controle Bluetooth ganha um handle proprio 0x6000000n (nibble 6, que
 * o kernel recusa de forma limpa em todo XInputd*). O btpad liga esse handle
 * a um jogador pelo callback de vinculo que o xam registrou no kernel
 * (DrvSetUserBindingCallback) e reescreve os thunks de import do xam para
 * XInputdReadState e XInputdGetCapabilities: os handles nibble 6 sao
 * respondidos pelo btpad, o resto segue para o destino anterior do thunk
 * (o kernel, ou outro plugin que ja tenha desviado, como o guia360).
 */
#ifndef BTPAD_VPAD_H
#define BTPAD_VPAD_H

#include "../core/btpad.h"

typedef void (*vp_log_fn)(const char *fmt, ...);

/* Instala os desvios dos thunks. 1 = pronto para ligar controles. */
int  vp_install(vp_log_fn log);

/* Thread do plugin, a cada volta: liga/desliga os controles no xam conforme
 * conectam/saem. Devolve uma mascara dos slots ligados (bit n = slot n). */
unsigned vp_tick(vp_log_fn log);

/* Jogador (0 a 3) atribuido pelo xam ao slot; -1 se nao vinculado. */
int      vp_player(int slot);
/* 1 se o usuario (0 a 3) pertence a algum controle virtual vinculado. */
int      vp_has_user(int user);
/* Vibracao pedida pelo sistema/jogo ao controle virtual no slot. 1 = mudou. */
int      vp_take_rumble(int slot, uint8_t *strong, uint8_t *weak);

#endif
