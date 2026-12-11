#ifndef GRAFICOS_TEXTURAS_HD_H
#define GRAFICOS_TEXTURAS_HD_H

#include <tamtypes.h>

/*
 * Texturas HD sacadas de un pack de GLideN64 (herramientas/texturas_hd.py).
 *
 * En el disco van como HDMENU.BIN (menus), HDFONDO.BIN (fondos), HDHUD.BIN (HUD de carrera), HDITEM.BIN (items), HDPnn.BIN (texturas
 * propias de la pista nn, ver PISTAS en el script) y HDKn.BIN (sprites del kart del personaje n,
 * MARIO..BOWSER). Van a la RAM libre que queda encima de la ROM (de __rom_end a 0x01F00000):
 * en los menus solo HDMENU.BIN; en carrera el resto (ver texturas_hd.c).
 *
 * Formato (little endian):
 *   cabecera, 16 bytes:  "HDT1", u32 entradas, u32 bytes totales, u32 desplazamiento de la
 *                        CLUT compartida (0: cada imagen lleva la suya)
 *   tabla, 24 bytes por entrada, ordenada por crc:
 *       u32 crc          RiceCRC32 de la textura como lo calcula GLideN64
 *       u32 crc_paleta   RiceCRC32 de la paleta (0 si no tiene o si es comodin)
 *       u8  fmt, siz     formato del RDP (G_IM_FMT_*, G_IM_SIZ_*)
 *       u8  escala       texels HD por texel del N64
 *       u8  banderas     HD_COMODIN, HD_SIN_PALETA, HD_CLUT_COMPARTIDA, HD_DEFLATE, HD_SUAVIZAR
 *       u16 w, h         tamano original (el que usa GLideN64 para la clave)
 *       u32 desplazamiento, u32 largo   imagen comprimida (MIO0, o deflate crudo con HD_DEFLATE)
 *                                       desde el principio del archivo
 *   imagen descomprimida: [CLUT de 256 colores CT32 (R | G<<8 | B<<16 | A_GS<<24), salvo con
 *                          HD_CLUT_COMPARTIDA] + (w*escala)*(h*escala) indices de 8 bits.
 *   Entradas con crc 0xFFFFFFFF y escala 0 son relleno: se ignoran.
 */

#define HD_COMODIN         1 /* la paleta no cuenta (#$ en el pack) */
#define HD_SIN_PALETA      2
#define HD_CLUT_COMPARTIDA 4 /* los indices usan la CLUT de la cabecera */
#define HD_DEFLATE         8 /* imagen en deflate crudo (zlib) en vez de MIO0 */
#define HD_SUAVIZAR       16 /* al descomprimir se amplia a 2x (borde EPX, interior bilineal):
                                los karts a 1x, sin gastar RAM */

typedef struct {
    u32 crc, crc_paleta;
    u8 fmt, siz, escala, banderas;
    u16 w, h;
    u32 desplazamiento, largo;
} EntradaHd;

/* Al preparar cada carrera (preparacion_carrera.c): carga los paquetes que falten. */
void texturas_hd_preparar_carrera(s32 id_circuito);

/* En cada frame de los menus (manejador_estado_juego): carga HDMENU.BIN la primera vez. */
void texturas_hd_entrar_menus(void);

/* 1 si hay algun paquete cargado. */
int texturas_hd_activas(void);

/* Cambia cada vez que cambian los paquetes cargados. */
u32 texturas_hd_generacion(void);

/* 1 si algun paquete tiene una textura de ese formato y tamano (filtro rapido). */
int texturas_hd_hay_tamanio(u32 fmt, u32 siz, u32 w, u32 h);

/* Busca la textura; devuelve la entrada o NULL. Con crc_paleta 0 solo valen las sin paleta. */
const EntradaHd *texturas_hd_buscar(u32 crc, u32 fmt, u32 siz, u32 crc_paleta, int con_paleta);

/* Texels del GS por texel del N64 de esa entrada (escala, o el doble si se amplia). */
u32 texturas_hd_escala(const EntradaHd *e);

/* Descomprime la imagen en CT32 (texels del GS, con el alfa ya en la escala del GS) en un bloque
   de paso x alto texels (>= w*escala x h*escala); lo que sobra repite el borde. */
int texturas_hd_descomprimir(const EntradaHd *e, u32 *destino, u32 paso, u32 alto, u32 blanco);

/* RiceCRC32 de GLideN64 sobre datos en el orden de bytes del N64. */
u32 texturas_hd_rice_crc(const u8 *datos, u32 w, u32 h, u32 siz, u32 paso);

#endif
