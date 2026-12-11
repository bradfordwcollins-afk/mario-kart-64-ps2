#!/usr/bin/env python3
"""Genera los paquetes de texturas HD (HDMENU.BIN, HDHUD.BIN, HDP??.BIN, HDK?.BIN) desde un pack de GLideN64.

    texturas_hd.py --pack <carpeta MARIOKART64> [--menus] [--hud] [--items] [--pista luigi_raceway ...]
                   [--kart mario ...] [--escala 2] [--escala-karts 1] [--escala-items 1]
                   [--salida recursos/texturas_hd] [--mio0 build/herramientas/mio0]

Menus y HUD salen enteros de sus carpetas del pack, con el tamano original de mk64.tdb.

Cada textura del juego se busca por su clave de GLideN64 (RiceCRC32 de la textura y de la
paleta), se reduce a <escala> veces su tamano original y se guarda con 256 colores.
Formato de los paquetes: ver incluir/graficos/texturas_hd.h.
"""
import argparse
import glob
import itertools
import os
import re
import struct
import subprocess
import sys
import tempfile

from PIL import Image

RAIZ = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))

PISTAS = [
    'mario_raceway', 'choco_mountain', 'bowsers_castle', 'banshee_boardwalk',
    'yoshi_valley', 'frappe_snowland', 'koopa_troopa_beach', 'royal_raceway',
    'luigi_raceway', 'moo_moo_farm', 'toads_turnpike', 'kalimari_desert',
    'sherbet_land', 'rainbow_road', 'wario_stadium', 'block_fort',
    'skyscraper', 'double_deck', 'dks_jungle_parkway', 'big_donut',
]
# Mismo orden que MARIO..BOWSER en incluir/juego/definiciones.h
KARTS = ['mario', 'luigi', 'yoshi', 'toad', 'donkey_kong', 'wario', 'peach', 'bowser']

# extension del .inc.c -> (fmt, siz) del RDP
FORMATOS = {'rgba16': (0, 2), 'rgba32': (0, 3), 'ia16': (3, 2), 'ia8': (3, 1), 'ia4': (3, 0),
            'i8': (4, 1), 'i4': (4, 0)}

COMODIN = 1      # banderas: la paleta no cuenta (#$ en el pack)
SIN_PALETA = 2   # banderas: textura sin paleta
CLUT_COMPARTIDA = 4  # banderas: solo indices; la CLUT va en la cabecera del paquete
DEFLATE = 8          # banderas: imagen en deflate crudo (zlib, sin cabecera) en vez de MIO0
SUAVIZAR = 16        # banderas: el juego la amplia a 2x al descomprimirla (karts a 1x)
MAX_TEXELS_HD = 256 * 256


# --- Claves de GLideN64 --------------------------------------------------------------

def _palabra(d, o):
    """u32 leido como lo lee GLideN64 en la RDRAM (palabras con los bytes invertidos)."""
    def b(i):
        i ^= 3
        return d[i] if i < len(d) else 0
    return b(o) | b(o + 1) << 8 | b(o + 2) << 16 | b(o + 3) << 24


def rice_crc(datos, w, h, siz, paso=None):
    bytes_ancho = ((w << siz) + 1) >> 1
    paso = bytes_ancho if paso is None else paso
    crc = 0
    mezcla = 0
    for y in range(h - 1, -1, -1):
        fila = (h - 1 - y) * paso
        pos = bytes_ancho - 4
        while pos >= 0:
            mezcla = (pos ^ _palabra(datos, fila + pos)) & 0xFFFFFFFF
            crc = (((crc << 4) | (crc >> 28)) + mezcla) & 0xFFFFFFFF
            pos -= 4
        crc = (crc + ((y ^ mezcla) & 0xFFFFFFFF)) & 0xFFFFFFFF
    return crc


def crc_paleta(datos, w, h, siz, paleta):
    """Clave de la paleta: solo las entradas hasta el indice mas alto que usa la textura."""
    n = (w * h) if siz == 1 else (w * h + 1) // 2
    if siz == 1:
        cimax = max(datos[:n])
    else:
        cimax = max(max(x >> 4, x & 15) for x in datos[:n])
    return rice_crc(paleta, cimax + 1, 1, 2, 512)


def mio0_descomprimir(b):
    assert b[:4] == b'MIO0'
    size, co, uo = struct.unpack('>III', b[4:16])
    out = bytearray()
    bi = 16
    bit = 0
    palabra = 0
    while len(out) < size:
        if bit == 0:
            palabra = struct.unpack('>I', b[bi:bi + 4])[0]
            bi += 4
            bit = 32
        bit -= 1
        if palabra >> bit & 1:
            out.append(b[uo])
            uo += 1
        else:
            v = struct.unpack('>H', b[co:co + 2])[0]
            co += 2
            for _ in range((v >> 12) + 3):
                out.append(out[-((v & 0xFFF) + 1)])
    return bytes(out)


def leer_inc(camino):
    return bytes(int(x, 16) for x in re.findall(r'0x([0-9a-fA-F]{2})', open(camino).read()))


# --- El pack --------------------------------------------------------------------------

def indexar_pack(carpeta):
    """crc -> [(crc_paleta o None si es comodin, fmt, siz, camino)]"""
    indice = {}
    for f in glob.glob(os.path.join(carpeta, '**', '*.png'), recursive=True):
        partes = os.path.basename(f)[:-4].split('#')
        if len(partes) < 4 or partes[0] != 'MARIOKART64':
            continue
        try:
            crc = int(partes[1], 16)
            fmt = int(partes[2])
            siz = int(partes[3].split('_')[0])
        except ValueError:
            continue
        pal = None
        if len(partes) >= 5:
            p = partes[4].split('_')[0]
            if p != '$':
                pal = int(p, 16)
        indice.setdefault(crc, []).append((pal, fmt, siz, f))
    for v in indice.values():
        v.sort(key=lambda e: e[3])
    return indice


def buscar(indice, crc, fmt, siz, pal=None, preferir_comodin=False):
    """Devuelve (camino, comodin) o None."""
    cand = [e for e in indice.get(crc, []) if e[1] == fmt and e[2] == siz]
    if pal is None:
        cand = [e for e in cand if e[0] is None]
        return (cand[0][3], 0) if cand else None
    exacto = [e for e in cand if e[0] == pal]
    comodin = [e for e in cand if e[0] is None]
    if comodin and (preferir_comodin or not exacto):
        return comodin[0][3], 1
    return (exacto[0][3], 0) if exacto else None


# --- Claves de cada conjunto -------------------------------------------------------------

def claves_pista(pista, indice):
    """[(crc, crc_pal, fmt, siz, w, h, banderas, camino)] de las texturas propias de la pista."""
    src = open(os.path.join(RAIZ, 'recursos/pistas', pista, 'texturas.linkonly.c')).read()
    salida = []
    faltan = []
    for simbolo, inc in re.findall(r'u8 (\w+)\[\] = \{\s*#include "([^"]+)"', src):
        ext = inc.split('.')[-3]
        if ext not in FORMATOS:
            continue
        fmt, siz = FORMATOS[ext]
        datos = leer_inc(os.path.join(RAIZ, inc))
        bpp = {0: 0.5, 1: 1, 2: 2, 3: 4}[siz]
        hallado = None
        for w, h in itertools.product([8, 16, 32, 64, 128, 256], repeat=2):
            if w * h * bpp > len(datos):
                continue
            crc = rice_crc(datos, w, h, siz)
            r = buscar(indice, crc, fmt, siz)
            if r:
                hallado = (crc, 0, fmt, siz, w, h, SIN_PALETA, r[0])
                break
        if hallado:
            salida.append(hallado)
        else:
            faltan.append(simbolo)
    return salida, faltan


def claves_kart(kart, indice, ruedas=False):
    """ruedas: guardar la imagen de cada paleta de las ruedas (#crc de la paleta) en vez de la
    comodin (#$). Anima las ruedas en HD pero el paquete ocupa unas 3 veces mas."""
    carpeta = os.path.join(RAIZ, 'recursos/texturas/karts', kart)
    # La TLUT del kart: 0xC0 colores del kart + 0x40 de las ruedas (lista_paletas_jugador);
    # los .bin de algunos personajes traen bytes de mas al final.
    base = open(glob.glob(os.path.join(carpeta, 'paletas', '*_paleta.bin'))[0], 'rb').read()[:0xC0 * 2]
    salida = {}
    faltan = 0
    for f in sorted(glob.glob(os.path.join(carpeta, 'cuadros', '*.mio0'))):
        nombre = os.path.basename(f)[:-5]
        cuadro = mio0_descomprimir(open(f, 'rb').read())
        archivos_rueda = sorted(glob.glob(os.path.join(carpeta, 'paletas', nombre + '_rueda_*.bin')))
        paletas = [base + open(r, 'rb').read() for r in archivos_rueda] or [base + bytes(128)]
        # Mitad de arriba y de abajo (la de abajo empieza en 0x7C0: ver dibujar_kart_y_sombra)
        for desplazamiento in (0, 0x7C0):
            mitad = cuadro[desplazamiento:desplazamiento + 64 * 32]
            crc = rice_crc(mitad, 64, 32, 1)
            for pal in paletas:
                pc = crc_paleta(mitad, 64, 32, 1, pal)
                r = buscar(indice, crc, 2, 1, pc, preferir_comodin=not ruedas)
                if r is None:
                    faltan += 1
                    continue
                camino, comodin = r
                clave = (crc, 0 if comodin else pc, 2, 1, 64, 32, COMODIN if comodin else 0)
                salida[clave] = camino
    return [k + (v,) for k, v in salida.items()], faltan


# Carpetas del pack que van a cada paquete
CARPETAS_MENU = ['Menu', 'Startup']
CARPETAS_HUD = ['HUD']
CARPETAS_ITEMS = ['Projectiles']
# Fondo de la pantalla de titulo y de los menus (y su version de atardecer, la carpeta (Alt))
CARPETAS_FONDOS = ['Background/Default']


def claves_carpetas(pack, carpetas):
    """Todas las texturas de esas carpetas, con el tamano original que da mk64.tdb."""
    tdb = {}
    for l in open(os.path.join(pack, 'mk64.tdb')):
        if ';' in l:
            k, d = l.strip().split(';')
            w, h = d.split('x')
            tdb[k] = (int(w), int(h))
    salida = {}
    sin_tamanio = 0
    for c in carpetas:
        for f in sorted(glob.glob(os.path.join(pack, c, '**', '*.png'), recursive=True)):
            k = os.path.basename(f)[:-4]
            partes = k.split('#')
            if len(partes) < 4 or partes[0] != 'MARIOKART64' or partes[1] == '$':
                continue
            if k not in tdb:
                sin_tamanio += 1
                continue
            w, h = tdb[k]
            crc, fmt, siz = int(partes[1], 16), int(partes[2]), int(partes[3].split('_')[0])
            if len(partes) >= 5:
                p = partes[4].split('_')[0]
                pc, banderas = (0, COMODIN) if p == '$' else (int(p, 16), 0)
            else:
                pc, banderas = 0, SIN_PALETA
            salida.setdefault((crc, pc, fmt, siz, w, h, banderas), f)
    return [k + (v,) for k, v in salida.items()], sin_tamanio


# --- Imagenes -------------------------------------------------------------------------------

def alfa_gs(a):
    return (a * 128 + 127) // 255


def alfa_binario(im):
    """Alfa todo o nada (al 50%), como las texturas RGBA16 del N64: el juego dibuja los menus y el
    HUD con prueba de alfa y sin mezcla, y un borde semitransparente sale opaco (y blanquecino en
    muchas imagenes del pack). Lo transparente queda en negro, como en las texturas originales:
    algunas se dibujan sin mirar el alfa (las caras de la seleccion de personaje, con fondo negro)."""
    import numpy as np
    a = np.asarray(im).astype(np.uint8).copy()
    transparente = a[:, :, 3] < 128
    a[transparente] = 0
    a[~transparente, 3] = 255
    return Image.fromarray(a, 'RGBA')


def cuantizar(im):
    """Imagen RGBA -> CLUT de 256 colores (formato de la cache: R | G<<8 | B<<16 | A_GS<<24) + indices."""
    q = im.quantize(256, method=Image.Quantize.FASTOCTREE, dither=Image.Dither.NONE)
    pal = q.getpalette(rawmode='RGBA') or []
    pal = (pal + [0] * 1024)[:1024]
    clut = b''.join(struct.pack('<I', pal[i * 4] | pal[i * 4 + 1] << 8 | pal[i * 4 + 2] << 16 |
                                alfa_gs(pal[i * 4 + 3]) << 24) for i in range(256))
    return clut + q.tobytes()


def redimensionar(camino, w, h):
    im = Image.open(camino).convert('RGBA')
    # Con alfa premultiplicado para que los bordes no se oscurezcan
    return im.convert('RGBa').resize((w, h), Image.LANCZOS).convert('RGBA')


def clut_compartida(imagenes):
    """Una CLUT para todas las imagenes: indice 0 transparente y 255 colores para lo opaco.
    Devuelve (clut en bytes, imagen P con la paleta para Image.quantize)."""
    import numpy as np
    opacos = []
    for im in imagenes:
        a = np.asarray(im)
        opacos.append(a[a[:, :, 3] >= 128][:, :3])
    px = np.concatenate(opacos) if opacos else np.zeros((1, 3), np.uint8)
    lado = int(np.ceil(np.sqrt(len(px))))
    relleno = np.zeros((lado * lado, 3), np.uint8)
    relleno[:len(px)] = px
    relleno[len(px):] = px[0]
    mosaico = Image.fromarray(relleno.reshape(lado, lado, 3), 'RGB')
    q = mosaico.quantize(255, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
    pal = (q.getpalette() or [])[:255 * 3]
    pal += [0] * (255 * 3 - len(pal))
    clut = struct.pack('<I', 0) + b''.join(
        struct.pack('<I', pal[i * 3] | pal[i * 3 + 1] << 8 | pal[i * 3 + 2] << 16 | 128 << 24) for i in range(255))
    paleta_img = Image.new('P', (1, 1))
    paleta_img.putpalette(pal + [0] * 3)
    return clut, paleta_img


def indices_compartida(im, paleta_img):
    import numpy as np
    q = im.convert('RGB').quantize(palette=paleta_img, dither=Image.Dither.NONE)
    idx = np.asarray(q).astype(np.uint16) + 1
    idx[idx > 255] = 255
    idx[np.asarray(im)[:, :, 3] < 128] = 0
    return idx.astype(np.uint8).tobytes()


def comprimir_deflate(datos):
    """Deflate crudo: ~25% menos que MIO0 en estas imagenes (los 8 karts a 1x caben)."""
    import zlib
    c = zlib.compressobj(9, zlib.DEFLATED, -15, 9)
    return c.compress(datos) + c.flush()


def comprimir(mio0, datos):
    with tempfile.TemporaryDirectory() as d:
        a = os.path.join(d, 'a')
        b = os.path.join(d, 'b')
        open(a, 'wb').write(datos)
        subprocess.run([mio0, '-c', a, b], check=True, stdout=subprocess.DEVNULL)
        return open(b, 'rb').read()


def escribir_paquete(camino, entradas, escala, mio0, compartida=False, binario=False, suavizar=False):
    """entradas: [(crc, crc_pal, fmt, siz, w, h, banderas, png)]
    compartida: una CLUT para todo el paquete (karts: la mitad de RAM que con una por imagen)."""
    entradas = sorted(entradas, key=lambda e: (e[0], e[1], e[2], e[3]))
    entradas = [e for e in entradas if e[4] * e[5] * escala * escala <= MAX_TEXELS_HD] + \
               [e for e in entradas if e[4] * e[5] * escala * escala > MAX_TEXELS_HD]
    cabecera = 16
    tabla = 24 * len(entradas)
    datos = bytearray()
    ya = {}
    filas = []
    desp_clut = 0
    redim = {}
    for crc, pc, fmt, siz, w, h, banderas, png in entradas:
        if w * h * escala * escala <= MAX_TEXELS_HD and (png, w, h) not in redim:
            redim[(png, w, h)] = redimensionar(png, w * escala, h * escala)
    if compartida:
        clut, paleta_img = clut_compartida(list(redim.values()))
        desp_clut = cabecera + tabla
        datos += clut
    for crc, pc, fmt, siz, w, h, banderas, png in entradas:
        if w * h * escala * escala > MAX_TEXELS_HD:
            continue
        clave_img = (png, w * escala, h * escala)
        if clave_img not in ya:
            im = redim[(png, w, h)]
            crudo = indices_compartida(im, paleta_img) if compartida else cuantizar(alfa_binario(im) if binario else im)
            comp = comprimir_deflate(crudo)
            while len(datos) % 16:
                datos.append(0)
            ya[clave_img] = (cabecera + tabla + len(datos), len(comp))
            datos += comp
        desplazamiento, largo = ya[clave_img]
        banderas |= DEFLATE
        if suavizar:
            banderas |= SUAVIZAR
        if compartida:
            banderas |= CLUT_COMPARTIDA
        filas.append(struct.pack('<IIBBBBHHII', crc, pc, fmt, siz, escala, banderas, w, h, desplazamiento, largo))
    # La tabla ya tiene el tamano final aunque se hayan saltado entradas: se rellena.
    while len(filas) < len(entradas):
        filas.append(struct.pack('<IIBBBBHHII', 0xFFFFFFFF, 0xFFFFFFFF, 0xFF, 0xFF, 0, 0, 0, 0, 0, 0))
    total = cabecera + tabla + len(datos)
    with open(camino, 'wb') as f:
        f.write(b'HDT1' + struct.pack('<III', len(entradas), total, desp_clut))
        f.write(b''.join(filas))
        f.write(datos)
    return len(entradas), len(ya), total


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--pack', required=True, help='carpeta MARIOKART64 del pack')
    ap.add_argument('--pista', action='append', default=[], choices=PISTAS)
    ap.add_argument('--kart', action='append', default=[], choices=KARTS + ['todos'])
    ap.add_argument('--menus', action='store_true', help='HDMENU.BIN: menus y pantallas de inicio')
    ap.add_argument('--hud', action='store_true', help='HDHUD.BIN: HUD de carrera')
    ap.add_argument('--items', action='store_true', help='HDITEM.BIN: caparazones y platanos')
    ap.add_argument('--escala-items', type=int, default=2, choices=[1, 2, 4])
    ap.add_argument('--fondos', action='store_true', help='HDFONDO.BIN: fondos de titulo y menus')
    ap.add_argument('--escala-fondos', type=int, default=1, choices=[1, 2, 4],
                    help='1: a 2x un fondo de 320x240 llena el atlas de texturas de los menus')
    ap.add_argument('--escala', type=int, default=2, choices=[1, 2, 4], help='menus, HUD y pistas')
    ap.add_argument('--escala-karts', type=int, default=1, choices=[1, 2, 4],
                    help='karts (1: los 8 casi caben en la RAM libre; 2: solo 2)')
    ap.add_argument('--sin-suavizar', action='store_true',
                    help='los karts a 1x se ven a 1x (sin ampliarlos a 2x en el juego)')
    ap.add_argument('--karts-dobles', action='store_true',
                    help='ademas HDKDn.BIN a 2x, para carreras sin CPU de 1 o 2 jugadores')
    ap.add_argument('--ruedas', action='store_true',
                    help='karts con una imagen por paleta de las ruedas (unas 3 veces mas grandes)')
    ap.add_argument('--salida', default=os.path.join(RAIZ, 'recursos/texturas_hd'))
    ap.add_argument('--mio0', default=os.path.join(RAIZ, 'build/herramientas/mio0'))
    a = ap.parse_args()

    if not os.path.isfile(a.mio0):
        sys.exit('texturas_hd: falta %s (make herramientas)' % a.mio0)
    karts = KARTS if 'todos' in a.kart else a.kart
    os.makedirs(a.salida, exist_ok=True)
    print('indexando %s ...' % a.pack)
    indice = indexar_pack(a.pack)
    print('  %d claves' % len(indice))

    for activo, nombre, carpetas, escala, compartida in (
            (a.menus, 'HDMENU.BIN', CARPETAS_MENU, a.escala, False),
            (a.hud, 'HDHUD.BIN', CARPETAS_HUD, a.escala, False),
            # Pocos colores: una CLUT para todo (129 KB a 2x)
            (a.items, 'HDITEM.BIN', CARPETAS_ITEMS, a.escala_items, True),
            (a.fondos, 'HDFONDO.BIN', CARPETAS_FONDOS, a.escala_fondos, False)):
        if not activo:
            continue
        entradas, sin_tamanio = claves_carpetas(a.pack, carpetas)
        n, imgs, total = escribir_paquete(os.path.join(a.salida, nombre), entradas, escala, a.mio0, compartida,
                                          binario=nombre in ('HDMENU.BIN', 'HDHUD.BIN'))
        print('%-20s %s: %d claves, %d imagenes, %d KB%s' % ('+'.join(carpetas), nombre, n, imgs, total // 1024,
              (', %d sin tamano en mk64.tdb' % sin_tamanio) if sin_tamanio else ''))
    for pista in a.pista:
        entradas, faltan = claves_pista(pista, indice)
        nombre = 'HDP%02d.BIN' % PISTAS.index(pista)
        n, imgs, total = escribir_paquete(os.path.join(a.salida, nombre), entradas, a.escala, a.mio0)
        print('%-20s %s: %d texturas, %d sin HD, %d KB' % (pista, nombre, n, len(faltan), total // 1024))
        if faltan:
            print('    sin HD: ' + ' '.join(faltan))
    for kart in karts:
        entradas, faltan = claves_kart(kart, indice, a.ruedas)
        for prefijo, escala in [('HDK', a.escala_karts)] + ([('HDKD', 2)] if a.karts_dobles else []):
            nombre = '%s%d.BIN' % (prefijo, KARTS.index(kart))
            n, imgs, total = escribir_paquete(os.path.join(a.salida, nombre), entradas, escala, a.mio0, compartida=True,
                                              suavizar=(escala == 1 and not a.sin_suavizar))
            print('%-20s %s: %d claves, %d imagenes, %d sin HD, %d KB' % (kart, nombre, n, imgs, faltan, total // 1024))


if __name__ == '__main__':
    main()
