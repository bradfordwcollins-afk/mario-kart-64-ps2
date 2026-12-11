/* Texturas HD de un pack de GLideN64: carga de los paquetes y busqueda. Formato y API en
   incluir/graficos/texturas_hd.h; la sustitucion la hace memoria_texturas (preparar_textura).

   La RAM libre (encima de la ROM) se usa de dos maneras:
   - en los menus: HDMENU.BIN (menus y pantallas de inicio) y HDFONDO.BIN (fondos);
   - en carrera:   HDHUD.BIN y HDITEM.BIN arriba del todo, debajo HDPnn.BIN (pista) y, desde abajo, los
                   HDKn.BIN de los karts: primero los humanos y luego los de la CPU mientras quepan.
                   Los karts de los humanos van a 2x (HDKDn.BIN) si con ellos siguen cabiendo todos
                   los demas a 1x; si no, a 1x. */
#include <kernel.h>
#include <stdio.h>
#include <string.h>

#include <ultra64.h>
#include <juego/decodificacion.h>
#include <zlib.h>

#include "graficos/texturas_hd.h"
#include "sistema/sistema_ps2.h"

extern s8 cantidad_jugador;
extern s8 selecciones_personaje[];
extern s32 seleccion_modo;

/* RAM libre: de la ROM (+64 KB de relleno de su ultimo trozo) a la zona de la pila. */
#ifndef HD_FIN_RAM
#define HD_FIN_RAM   0x01F00000u
#endif
#define HD_SECTOR    2048u
#define MAX_KARTS_HD 8
#define TAMANIO_TAMANIOS 1024 /* tabla hash de (fmt, siz, w, h) */
#define MAX_IMAGEN   (1024 + 256 * 256)
#define MODO_GRAN_PREMIO 0
#define KART_DOBLE 8 /* en querer/kart_cargado: el kart a 2x */
/* Hueco fijo para HDPnn.BIN (el mas grande, DK's Jungle Parkway, son 67 KB): asi cambiar de pista no
   mueve los karts ni cambia cuales van a 2x a mitad de un Gran Premio. */
#define HUECO_PISTA (72u * 1024u)

typedef struct {
    u8 *base;          /* NULL: vacio */
    u32 reservado;     /* bytes ocupados en la RAM (sectores enteros) */
    const EntradaHd *tabla;
    u32 n;
    const u32 *clut;   /* CLUT compartida o NULL */
} Paquete;

enum { MODO_NADA, MODO_MENUS, MODO_CARRERA };

static int modo = MODO_NADA;
static Paquete paquete_menu;
static Paquete paquete_fondos;
static Paquete paquete_hud;
static Paquete paquete_items;
static Paquete paquete_pista;
static s32 pista_cargada = -1;
static Paquete paquete_kart[MAX_KARTS_HD];
static s8 kart_cargado[MAX_KARTS_HD] = { -1, -1, -1, -1, -1, -1, -1, -1 };
static u32 tamanios[TAMANIO_TAMANIOS]; /* 0: vacio */
static int activas;
static u32 generacion = 1;
/* HD_SUAVIZAR (karts a 1x ampliados a 2x) en los karts de la CPU se quita en pantalla partida con
   CPU (Gran Premio de 2 jugadores): ahi los 8 karts se dibujan dos veces y a 2x llenaban el atlas
   de texturas. Los de los humanos se amplian siempre. */
static int suavizar_activo = 1;
static int karts_humanos; /* paquete_kart[0 .. karts_humanos-1] son los de los jugadores humanos */
static u8 imagen[MAX_IMAGEN] __attribute__((aligned(64)));

static inline uintptr_t alinear(uintptr_t v, uintptr_t a)
{
    return (v + a - 1) & ~(a - 1);
}

static uintptr_t inicio_ram(void)
{
    return alinear((uintptr_t) __rom_end + 0x10000, 64);
}

static int validar(Paquete *p, u32 bytes)
{
    const u8 *b = p->base;
    u32 n, total, clut;

    if (bytes < 16 || memcmp(b, "HDT1", 4) != 0) {
        return 0;
    }
    memcpy(&n, b + 4, 4);
    memcpy(&total, b + 8, 4);
    memcpy(&clut, b + 12, 4);
    if (total > bytes || 16 + n * sizeof(EntradaHd) > total || (clut != 0 && clut + 1024 > total)) {
        return 0;
    }
    p->tabla = (const EntradaHd *) (b + 16);
    p->n = n;
    p->clut = clut ? (const u32 *) (b + clut) : NULL;
    return 1;
}

/* Lee nombre (tam bytes, o se pregunta si es < 0) en destino, sin pasar de limite. */
static int cargar_tam(Paquete *p, const char *nombre, s32 tam, uintptr_t destino, uintptr_t limite)
{
    u32 reservar;

    memset(p, 0, sizeof(*p));
    if (tam < 0) {
        tam = leer_archivo_disco_ps2(nombre, NULL, 0);
    }
    if (tam <= 0) {
        return 0; /* sin paquete: texturas originales */
    }
    reservar = (u32) alinear((u32) tam, HD_SECTOR);
    if (destino < inicio_ram() || destino + reservar > limite) {
        registrar("texturas HD: %s (%u KB) no cabe", nombre, (unsigned) (reservar / 1024));
        return 0;
    }
    p->base = (u8 *) destino;
    if (leer_archivo_disco_ps2(nombre, p->base, reservar) != tam || !validar(p, (u32) tam)) {
        registrar("texturas HD: %s no se pudo cargar", nombre);
        memset(p, 0, sizeof(*p));
        return 0;
    }
    p->reservado = reservar;
    registrar("texturas HD: %s, %u texturas, %u KB", nombre, (unsigned) p->n, (unsigned) (reservar / 1024));
    return 1;
}

static int cargar(Paquete *p, const char *nombre, uintptr_t destino, uintptr_t limite)
{
    return cargar_tam(p, nombre, -1, destino, limite);
}

/* Carga nombre pegado al final de [.., limite); devuelve el principio (o limite si no hay). */
static uintptr_t cargar_arriba(Paquete *p, const char *nombre, uintptr_t limite)
{
    s32 tam = leer_archivo_disco_ps2(nombre, NULL, 0);

    memset(p, 0, sizeof(*p));
    if (tam <= 0) {
        return limite;
    }
    if (alinear((u32) tam, HD_SECTOR) > limite - inicio_ram()) {
        registrar("texturas HD: %s no cabe", nombre);
        return limite;
    }
    if (!cargar_tam(p, nombre, tam, limite - alinear((u32) tam, HD_SECTOR), limite)) {
        return limite;
    }
    return (uintptr_t) p->base;
}

static inline u32 clave_tamanio(u32 fmt, u32 siz, u32 w, u32 h)
{
    return 0x80000000u | fmt | (siz << 3) | (w << 5) | (h << 18);
}

static void anotar_tamanios(const Paquete *p)
{
    u32 i;

    for (i = 0; p->base != NULL && i < p->n; i++) {
        const EntradaHd *e = &p->tabla[i];
        u32 clave = clave_tamanio(e->fmt, e->siz, e->w, e->h), r;

        if (e->escala == 0) {
            continue;
        }
        for (r = (clave * 0x9E3779B1u) >> 22; tamanios[r] != 0 && tamanios[r] != clave; r = (r + 1) & (TAMANIO_TAMANIOS - 1)) {
        }
        tamanios[r] = clave;
    }
}

static void recalcular(void)
{
    int i;

    memset(tamanios, 0, sizeof(tamanios));
    generacion++;
    activas = paquete_menu.base != NULL || paquete_fondos.base != NULL || paquete_hud.base != NULL || paquete_items.base != NULL ||
              paquete_pista.base != NULL;
    anotar_tamanios(&paquete_menu);
    anotar_tamanios(&paquete_fondos);
    anotar_tamanios(&paquete_hud);
    anotar_tamanios(&paquete_items);
    anotar_tamanios(&paquete_pista);
    for (i = 0; i < MAX_KARTS_HD; i++) {
        anotar_tamanios(&paquete_kart[i]);
        activas |= paquete_kart[i].base != NULL;
    }
}

static void soltar_carrera(void)
{
    int i;

    memset(&paquete_hud, 0, sizeof(Paquete));
    memset(&paquete_items, 0, sizeof(Paquete));
    memset(&paquete_pista, 0, sizeof(Paquete));
    pista_cargada = -1;
    for (i = 0; i < MAX_KARTS_HD; i++) {
        memset(&paquete_kart[i], 0, sizeof(Paquete));
        kart_cargado[i] = -1;
    }
}

void texturas_hd_entrar_menus(void)
{
    if (modo == MODO_MENUS || !rom_ps2_cargada()) {
        return; /* ya esta, o se espera a que la ROM acabe de llegar (no se para el arranque) */
    }
    modo = MODO_MENUS;
    soltar_carrera();
    if (inicio_ram() < HD_FIN_RAM) {
        uintptr_t k = inicio_ram();

        if (cargar(&paquete_menu, "HDMENU.BIN", k, HD_FIN_RAM)) {
            k += paquete_menu.reservado;
        }
        cargar(&paquete_fondos, "HDFONDO.BIN", k, HD_FIN_RAM);
    }
    recalcular();
}

/* Bytes que ocupa en la RAM HDKn.BIN (o HDKDn.BIN, a 2x); 0 si no esta en el disco. Se pregunta
   una vez por archivo. */
static u32 tamanio_kart(s8 kart, int doble)
{
    static s32 tam[2][8];
    int c = kart & 7;

    if (tam[doble][c] == 0) {
        char nombre[16];
        s32 t;

        snprintf(nombre, sizeof(nombre), doble ? "HDKD%d.BIN" : "HDK%d.BIN", c);
        t = leer_archivo_disco_ps2(nombre, NULL, 0);
        tam[doble][c] = t > 0 ? t : -1;
    }
    return tam[doble][c] > 0 ? (u32) alinear((u32) tam[doble][c], HD_SECTOR) : 0;
}

void texturas_hd_preparar_carrera(s32 id_circuito)
{
    s8 querer[MAX_KARTS_HD];
    int humanos = cantidad_jugador, humanos_validos, n = 0, i, c, cambio_karts = 0, cambio_pista = 0;
    uintptr_t ini = inicio_ram(), fin = HD_FIN_RAM, k;
    char nombre[16];

    if (ini >= fin) {
        return;
    }
    if (modo != MODO_CARRERA) {
        /* Los menus dejan la RAM: HUD e items van arriba del todo y no se mueven en toda la partida */
        modo = MODO_CARRERA;
        memset(&paquete_menu, 0, sizeof(Paquete));
        memset(&paquete_fondos, 0, sizeof(Paquete));
        soltar_carrera();
        cambio_karts = 1;
        cargar_arriba(&paquete_items, "HDITEM.BIN", cargar_arriba(&paquete_hud, "HDHUD.BIN", fin));
    }
    if (paquete_hud.base != NULL) {
        fin = (uintptr_t) paquete_hud.base;
    }
    if (paquete_items.base != NULL) {
        fin = (uintptr_t) paquete_items.base;
    }

    /* Karts: los humanos primero; en el Gran Premio, despues los de la CPU */
    humanos = humanos < 1 ? 1 : humanos > 4 ? 4 : humanos;
    for (i = 0; i < humanos; i++) {
        if (selecciones_personaje[i] >= 0 && selecciones_personaje[i] < 8) {
            querer[n++] = selecciones_personaje[i];
        }
    }
    humanos_validos = n;
    karts_humanos = n;
    {
        int s = !(seleccion_modo == MODO_GRAN_PREMIO && humanos_validos >= 2);

        if (s != suavizar_activo) {
            suavizar_activo = s;
            generacion++; /* lo ya decodificado cambia de tamano */
        }
    }
    if (seleccion_modo == MODO_GRAN_PREMIO) {
        for (c = 0; c < 8; c++) {
            for (i = 0; i < n && querer[i] != c; i++) {
            }
            if (i == n && n < MAX_KARTS_HD) {
                querer[n++] = (s8) c;
            }
        }
    }
    /* La pista, en su hueco debajo del HUD; los karts, de ahi para abajo */
    if (fin - ini < HUECO_PISTA) {
        return;
    }
    if (id_circuito != pista_cargada) {
        s32 tam;

        pista_cargada = id_circuito;
        cambio_pista = 1;
        memset(&paquete_pista, 0, sizeof(Paquete));
        snprintf(nombre, sizeof(nombre), "HDP%02d.BIN", (int) id_circuito);
        tam = leer_archivo_disco_ps2(nombre, NULL, 0);
        if (tam > 0 && alinear((u32) tam, HD_SECTOR) <= HUECO_PISTA) {
            cargar_tam(&paquete_pista, nombre, tam, fin - alinear((u32) tam, HD_SECTOR), fin);
        } else if (tam > 0) {
            registrar("texturas HD: %s no cabe en el hueco de la pista", nombre);
        }
    }
    fin -= HUECO_PISTA;

    /* Los karts de los humanos pasan a 2x, en orden, mientras todos los demas sigan cabiendo a 1x */
    {
        u32 total = 0;

        for (i = 0; i < n; i++) {
            total += tamanio_kart(querer[i], 0);
        }
        for (i = 0; i < humanos_validos; i++) {
            u32 t1 = tamanio_kart(querer[i], 0), t2 = tamanio_kart(querer[i], 1);

            if (t1 != 0 && t2 != 0 && total - t1 + t2 <= fin - ini) {
                querer[i] |= KART_DOBLE;
                total += t2 - t1;
            }
        }
    }
    for (i = 0; i < MAX_KARTS_HD; i++) {
        if ((i < n ? querer[i] : -1) != kart_cargado[i]) {
            cambio_karts = 1;
        }
    }
    if (!cambio_karts && !cambio_pista) {
        return; /* nada que cargar: la cache de texturas sigue valiendo */
    }

    if (cambio_karts) {
        k = ini;
        for (i = 0; i < MAX_KARTS_HD; i++) {
            memset(&paquete_kart[i], 0, sizeof(Paquete));
            kart_cargado[i] = i < n ? querer[i] : -1;
            if (i >= n) {
                continue;
            }
            if (querer[i] & KART_DOBLE) {
                snprintf(nombre, sizeof(nombre), "HDKD%d.BIN", (int) (querer[i] & 7));
                if (cargar(&paquete_kart[i], nombre, k, fin)) {
                    k += paquete_kart[i].reservado;
                    continue;
                }
            }
            snprintf(nombre, sizeof(nombre), "HDK%d.BIN", (int) (querer[i] & 7));
            if (cargar(&paquete_kart[i], nombre, k, fin)) {
                k += paquete_kart[i].reservado;
            }
        }
    }
    recalcular();
}

int texturas_hd_activas(void)
{
    return activas;
}

u32 texturas_hd_generacion(void)
{
    return generacion;
}

int texturas_hd_hay_tamanio(u32 fmt, u32 siz, u32 w, u32 h)
{
    u32 clave = clave_tamanio(fmt, siz, w, h), r;

    for (r = (clave * 0x9E3779B1u) >> 22; tamanios[r] != 0; r = (r + 1) & (TAMANIO_TAMANIOS - 1)) {
        if (tamanios[r] == clave) {
            return 1;
        }
    }
    return 0;
}

static const EntradaHd *buscar_en(const Paquete *p, u32 crc, u32 fmt, u32 siz, u32 crc_paleta, int con_paleta,
                                  const EntradaHd **comodin)
{
    u32 lo = 0, hi = p->n;

    if (p->base == NULL) {
        return NULL;
    }
    while (lo < hi) {
        u32 m = (lo + hi) / 2;

        if (p->tabla[m].crc < crc) {
            lo = m + 1;
        } else {
            hi = m;
        }
    }
    for (; lo < p->n && p->tabla[lo].crc == crc; lo++) {
        const EntradaHd *e = &p->tabla[lo];

        if (e->escala == 0 || e->fmt != fmt || e->siz != siz) {
            continue;
        }
        if (!con_paleta) {
            if (e->banderas & HD_SIN_PALETA) {
                return e;
            }
        } else if (e->banderas & HD_COMODIN) {
            if (*comodin == NULL) {
                *comodin = e;
            }
        } else if (!(e->banderas & HD_SIN_PALETA) && e->crc_paleta == crc_paleta) {
            return e;
        }
    }
    return NULL;
}

static const Paquete *paquete_n(int i)
{
    switch (i) {
        case 0: return &paquete_menu;
        case 1: return &paquete_fondos;
        case 2: return &paquete_hud;
        case 3: return &paquete_items;
        case 4: return &paquete_pista;
        default: return &paquete_kart[i - 5];
    }
}
#define CANTIDAD_PAQUETES (5 + MAX_KARTS_HD)

const EntradaHd *texturas_hd_buscar(u32 crc, u32 fmt, u32 siz, u32 crc_paleta, int con_paleta)
{
    const EntradaHd *comodin = NULL, *e;
    int i;

    for (i = 0; i < CANTIDAD_PAQUETES; i++) {
        if ((e = buscar_en(paquete_n(i), crc, fmt, siz, crc_paleta, con_paleta, &comodin)) != NULL) {
            return e;
        }
    }
    return comodin;
}

static const Paquete *paquete_de(const EntradaHd *e)
{
    int i;

    for (i = 0; i < CANTIDAD_PAQUETES; i++) {
        const Paquete *p = paquete_n(i);

        if (p->base != NULL && e >= p->tabla && e < p->tabla + p->n) {
            return p;
        }
    }
    return NULL;
}

/* Deflate crudo de una imagen entera. El z_stream se reutiliza: zlib solo reserva su estado
   (unos 40 KB del monton) la primera vez. */
static int inflar(const u8 *orig, u32 largo, u8 *dest, u32 tam)
{
    static z_stream zs;
    static int listo;

    if (!listo) {
        memset(&zs, 0, sizeof(zs));
        if (inflateInit2(&zs, -15) != Z_OK) {
            return 0;
        }
        listo = 1;
    } else if (inflateReset(&zs) != Z_OK) {
        return 0;
    }
    zs.next_in = (Bytef *) orig;
    zs.avail_in = largo;
    zs.next_out = dest;
    zs.avail_out = tam;
    return inflate(&zs, Z_FINISH) == Z_STREAM_END && zs.total_out == tam;
}

/* Se amplia a 2x: siempre los karts de los humanos (pocas texturas aunque la pantalla vaya
   partida) y los de la CPU salvo con suavizar_activo a 0. */
static int suavizar_entrada(const EntradaHd *e)
{
    int i;

    if (!(e->banderas & HD_SUAVIZAR)) {
        return 0;
    }
    if (suavizar_activo) {
        return 1;
    }
    for (i = 0; i < karts_humanos && i < MAX_KARTS_HD; i++) {
        const Paquete *p = &paquete_kart[i];

        if (p->base != NULL && e >= p->tabla && e < p->tabla + p->n) {
            return 1;
        }
    }
    return 0;
}

u32 texturas_hd_escala(const EntradaHd *e)
{
    return (u32) e->escala * (suavizar_entrada(e) ? 2u : 1u);
}

#define MAX_SUAVIZAR (128 * 128)
static u32 base_suavizar[MAX_SUAVIZAR];

/* Mezcla 9-3-3-1 de cuatro texels opacos, dos canales por multiplicacion (rojo|azul y verde|alfa:
   255 * 16 cabe en 16 bits). Igual que dividir cada canal entre 16 redondeando. */
static inline u32 mezcla_9331(u32 a, u32 b, u32 c, u32 d)
{
    u32 rb = (a & 0x00FF00FFu) * 9 + ((b & 0x00FF00FFu) + (c & 0x00FF00FFu)) * 3 + (d & 0x00FF00FFu) + 0x00080008u;
    u32 ga = ((a >> 8) & 0x00FF00FFu) * 9 + (((b >> 8) & 0x00FF00FFu) + ((c >> 8) & 0x00FF00FFu)) * 3 +
             ((d >> 8) & 0x00FF00FFu) + 0x00080008u;

    return ((rb >> 4) & 0x00FF00FFu) | (((ga >> 4) & 0x00FF00FFu) << 8);
}

/* Cuarto de texel de borde: solo los vecinos opacos, con sus pesos */
static u32 mezcla_parcial(const u32 v[4])
{
    static const u32 w4[4] = { 9, 3, 3, 1 };
    u32 r = 0, g = 0, b = 0, a = 0, peso = 0, q;

    for (q = 0; q < 4; q++) {
        if (v[q] >> 24) {
            r += (v[q] & 0xFF) * w4[q];
            g += ((v[q] >> 8) & 0xFF) * w4[q];
            b += ((v[q] >> 16) & 0xFF) * w4[q];
            a += (v[q] >> 24) * w4[q];
            peso += w4[q];
        }
    }
    if (peso == 0) {
        return 0;
    }
    return ((r + peso / 2) / peso) | (((g + peso / 2) / peso) << 8) | (((b + peso / 2) / peso) << 16) |
           (((a + peso / 2) / peso) << 24);
}

/* Amplia a 2x una imagen CT32 (alfa 0 = transparente):
   - el borde (la mascara de alfa) con EPX/Scale2x, que redondea las escaleras;
   - el color, bilineal (pesos 9-3-3-1) solo con los vecinos opacos, sin oscurecer los bordes.
   El interior (el texel y sus 8 vecinos opacos, casi todos) va por un camino corto. */
static void suavizar_2x(const u32 *o, u32 w, u32 h, u32 *d, u32 paso)
{
    u32 x, y;

    for (y = 0; y < h; y++) {
        const u32 *fa = o + (y ? y - 1 : 0) * w, *fc = o + y * w, *fb = o + (y + 1 < h ? y + 1 : y) * w;
        u32 *d0 = d + (y * 2) * paso, *d1 = d0 + paso;

        for (x = 0; x < w; x++) {
            u32 xm = x ? x - 1 : 0, xp = x + 1 < w ? x + 1 : x;
            u32 p = fc[x], A = fa[x], B = fc[xp], C = fc[xm], D = fb[x];
            u32 AC = fa[xm], AB = fa[xp], DC = fb[xm], DB = fb[xp];

            if ((p >> 24) && (A >> 24) && (B >> 24) && (C >> 24) && (D >> 24) && (AC >> 24) && (AB >> 24) && (DC >> 24) &&
                (DB >> 24)) {
                d0[x * 2] = mezcla_9331(p, C, A, AC);
                d0[x * 2 + 1] = mezcla_9331(p, B, A, AB);
                d1[x * 2] = mezcla_9331(p, C, D, DC);
                d1[x * 2 + 1] = mezcla_9331(p, B, D, DB);
                continue;
            }
            {
                int P = (p >> 24) != 0, a = (A >> 24) != 0, b = (B >> 24) != 0, c = (C >> 24) != 0, dd = (D >> 24) != 0;
                int m[4];
                u32 v[4], k;
                u32 cerca = P ? p : (a ? A : b ? B : c ? C : D);

                m[0] = (c == a && c != dd && a != b) ? a : P;
                m[1] = (a == b && a != c && b != dd) ? b : P;
                m[2] = (dd == c && dd != b && c != a) ? c : P;
                m[3] = (b == dd && b != a && dd != c) ? dd : P;
                for (k = 0; k < 4; k++) {
                    u32 *t = (k >> 1 ? d1 : d0) + x * 2 + (k & 1);
                    u32 r;

                    if (!m[k]) {
                        *t = 0;
                        continue;
                    }
                    v[0] = p;
                    v[1] = (k & 1) ? B : C;
                    v[2] = (k >> 1) ? D : A;
                    v[3] = (k >> 1) ? ((k & 1) ? DB : DC) : ((k & 1) ? AB : AC);
                    r = mezcla_parcial(v);
                    *t = r ? r : cerca;
                }
            }
        }
    }
}

int texturas_hd_descomprimir(const EntradaHd *e, u32 *destino, u32 paso, u32 alto, u32 blanco)
{
    const Paquete *p = paquete_de(e);
    const u8 *comp, *idx;
    u32 clut[256];
    u32 w = (u32) e->w * e->escala, h = (u32) e->h * e->escala;
    u32 cabecera = (e->banderas & HD_CLUT_COMPARTIDA) ? 0 : 1024;
    int suavizar = suavizar_entrada(e);
    u32 sw = suavizar ? w * 2 : w, sh = suavizar ? h * 2 : h; /* tamano final */
    u32 tam, i, x, y;

    if (p == NULL || paso < sw || alto < sh || e->desplazamiento + e->largo > p->reservado || e->largo < 16 ||
        (suavizar && w * h > MAX_SUAVIZAR)) {
        return 0;
    }
    comp = p->base + e->desplazamiento;
    tam = cabecera + w * h;
    if (tam > MAX_IMAGEN) {
        return 0;
    }
    if (e->banderas & HD_DEFLATE) {
        if (!inflar(comp, e->largo, imagen, tam)) {
            return 0;
        }
    } else {
        if (memcmp(comp, "MIO0", 4) != 0) {
            return 0;
        }
        if ((((u32) comp[4] << 24) | ((u32) comp[5] << 16) | ((u32) comp[6] << 8) | comp[7]) < tam) {
            return 0;
        }
        mio0decode((u8 *) comp, imagen);
    }
    if (cabecera) {
        memcpy(clut, imagen, 1024);
    } else if (p->clut != NULL) {
        memcpy(clut, p->clut, 1024);
    } else {
        return 0;
    }
    idx = imagen + cabecera;
    if (suavizar) {
        for (i = 0; i < w * h; i++) {
            base_suavizar[i] = clut[idx[i]];
        }
        suavizar_2x(base_suavizar, w, h, destino, paso);
    } else {
        for (y = 0; y < h; y++) {
            u32 *fila = destino + y * paso;

            for (x = 0; x < w; x++) {
                fila[x] = clut[*idx++];
            }
        }
    }
    for (y = 0; y < sh; y++) {
        u32 *fila = destino + y * paso;

        if (blanco) {
            for (x = 0; x < sw; x++) {
                fila[x] |= 0x00FFFFFFu;
            }
        }
        for (x = sw; x < paso; x++) {
            fila[x] = fila[sw - 1]; /* relleno: se repite el borde */
        }
    }
    for (y = sh; y < alto; y++) {
        memcpy(destino + y * paso, destino + (sh - 1) * paso, paso * sizeof(u32));
    }
    return 1;
}

/* GLideN64 lee palabras de 32 bits de una RDRAM con los bytes de cada palabra invertidos: en
   una posicion alineada es el u32 big endian de los datos del N64. */
static inline u32 palabra_rdram(const u8 *d, u32 o)
{
    if ((o & 3) == 0) {
        return ((u32) d[o] << 24) | ((u32) d[o + 1] << 16) | ((u32) d[o + 2] << 8) | d[o + 3];
    }
    return (u32) d[o ^ 3] | ((u32) d[(o + 1) ^ 3] << 8) | ((u32) d[(o + 2) ^ 3] << 16) | ((u32) d[(o + 3) ^ 3] << 24);
}

u32 texturas_hd_rice_crc(const u8 *datos, u32 w, u32 h, u32 siz, u32 paso)
{
    u32 bytes_linea = (w << siz) >> 1;
    u32 crc = 0, fila = 0;
    s32 y;

    if (bytes_linea < 4 || h == 0) {
        return 0; /* GLideN64 leeria fuera del bloque */
    }
    /* El cambio de orden de bytes de la RDRAM va por direccion absoluta: una fila que no empieza
       en multiplo de 4 (65 texels de 16 bits = 130 bytes) se lee desalineada. */
    for (y = (s32) h - 1; y >= 0; y--) {
        u32 esi = 0;
        s32 x;

        for (x = (s32) bytes_linea - 4; x >= 0; x -= 4) {
            esi = palabra_rdram(datos, fila + (u32) x) ^ (u32) x;
            crc = ((crc << 4) | (crc >> 28)) + esi;
        }
        crc += esi ^ (u32) y;
        fila += paso;
    }
    return crc;
}
