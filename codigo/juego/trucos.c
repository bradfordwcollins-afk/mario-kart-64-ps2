#include <ultra64.h>
#include <juego/definiciones.h>
#include "juego/trucos.h"

u16 trucos_items = TRUCOS_ITEMS_TODOS;
s32 truco_caparazon_verde_irrompible;
s32 truco_salto_lunar;
s32 truco_karts_rapidos;
s32 truco_caparazones_rapidos;
s32 cursor_trucos;

const char* trucos_nombres[CANTIDAD_TRUCOS] = {
    "GREEN SHELL", "TRIPLE GREEN", "RED SHELL", "TRIPLE RED", "BLUE SHELL",
    "BANANA", "BANANA BUNCH", "FAKE BOX", "MUSHROOM", "TRIPLE SHROOM",
    "GOLD SHROOM", "STAR", "LIGHTNING", "BOO", "NO BREAK GREEN",
    "MOON JUMP", "FAST KARTS", "FAST SHELLS", "ITEMS ALL ON", "RESET ALL",
};

const s8 trucos_item[CANTIDAD_TRUCOS] = {
    ITEM_CAPARAZON_VERDE, TRIPLE_ITEM_CAPARAZON_VERDE, ITEM_CAPARAZON_ROJO, TRIPLE_ITEM_CAPARAZON_ROJO,
    AZUL_ITEM_CAPARAZON_ESPINOSO, ITEM_BANANA, GRUPO_BANANA_ITEM, ITEM_CAJA_ITEM_FALSA, HONGO_ITEM,
    ITEM_TRIPLE_HONGO, ITEM_SUPER_HONGO, ESTRELLA_ITEM, RAYO_ITEM, ITEM_BOO,
    TRUCO_IRROMPIBLE, TRUCO_SALTO_LUNAR, TRUCO_KARTS_RAPIDOS, TRUCO_CAPARAZONES_RAPIDOS,
    TRUCO_ITEMS_TODOS, TRUCO_RESET_TODO,
};

s32* puntero_truco(s32 codigo) {
    switch (codigo) {
        case TRUCO_IRROMPIBLE:
            return &truco_caparazon_verde_irrompible;
        case TRUCO_SALTO_LUNAR:
            return &truco_salto_lunar;
        case TRUCO_KARTS_RAPIDOS:
            return &truco_karts_rapidos;
        case TRUCO_CAPARAZONES_RAPIDOS:
            return &truco_caparazones_rapidos;
    }
    return NULL;
}

f32 factor_caparazones(void) {
    return truco_caparazones_rapidos ? TRUCO_FACTOR_CAPARAZONES : 1.0f;
}

s32 trucos_activos(void) {
    return trucos_items != TRUCOS_ITEMS_TODOS || truco_caparazon_verde_irrompible || truco_salto_lunar ||
           truco_karts_rapidos || truco_caparazones_rapidos;
}

/* Los items sin fila (el doble champinon, que no sale en las cajas) siempre valen */
s32 item_permitido(s32 item) {
    s32 i;

    for (i = 0; i < CANTIDAD_TRUCOS; i++) {
        if (trucos_item[i] == item) {
            return (trucos_items & (1u << item)) != 0;
        }
    }
    return 1;
}
