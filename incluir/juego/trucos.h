#ifndef JUEGO_TRUCOS_H
#define JUEGO_TRUCOS_H

/* Trucos de Opciones > CHEATS. Todos apagados por defecto: con ellos apagados el juego es el original.
   Con -DSMK64_SIN_TRUCOS (make TRUCOS=0) la fila CHEATS no aparece y siguen apagados. */

#include <PR/ultratypes.h>

/* Bit n = el item n (enum ITEMS) puede salir en una caja */
#define TRUCOS_ITEMS_TODOS 0xFFFEu
#define FILAS_TRUCOS 10      /* filas por columna en la pantalla de trucos */
#define CANTIDAD_TRUCOS 20

/* Filas que no son un item */
#define TRUCO_IRROMPIBLE (-1)
#define TRUCO_RESET_TODO (-2)
#define TRUCO_ITEMS_TODOS (-3)
#define TRUCO_SALTO_LUNAR (-4)
#define TRUCO_KARTS_RAPIDOS (-5)
#define TRUCO_CAPARAZONES_RAPIDOS (-6)

#define TRUCO_FACTOR_KARTS 1.08f
#define TRUCO_FACTOR_CAPARAZONES 1.2f

extern u16 trucos_items;
extern s32 truco_caparazon_verde_irrompible;
extern s32 truco_salto_lunar;
extern s32 truco_karts_rapidos;
extern s32 truco_caparazones_rapidos;
extern s32 cursor_trucos;
extern const char* trucos_nombres[CANTIDAD_TRUCOS];
extern const s8 trucos_item[CANTIDAD_TRUCOS];

s32* puntero_truco(s32 codigo);   /* el interruptor de una fila que no es un item, o NULL */
f32 factor_caparazones(void);
s32 trucos_activos(void);         /* algun truco puesto */
s32 item_permitido(s32 item);

#endif
