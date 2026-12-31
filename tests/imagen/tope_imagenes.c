/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de una página con más de 2 GiB de imágenes descomprimidas en muy pocos bytes de fichero (Kripta Studios): una
 * imagen Flate de 8000 x 8000 con su /SMask, pintada doce veces, sale las doce, y también el formulario comprimido que va
 * detrás. Las dos páginas son iguales: el tope empieza de nuevo en cada una. Y lo que el flujo da de más, en una imagen
 * pequeña o entre dos filtros, no se infla cada vez que se pinta. Una página agotada por otras imágenes sigue pintando las
 * Flate, aunque traigan una fila de más. Y de una ASCII85 y Flate no se cuenta dos veces lo que da,
 * pero sí lo que da ASCII85 si Flate no saca nada; lo
 * que lee uno roto detrás de Crypt, no. Con varios hilos, que pintan por franjas, se cuenta lo mismo que con uno. Sale con 0 si todo va bien. */
#include <time.h>
#include <zlib.h>

#include "prueba.h"

enum { LADO = 120, VECES = 12, IMG = SEGUN_SANEADOR(8000, 8000, 2000) }; /* con TSan, a 8000 son más de veinte minutos */

/* Un flujo zlib que da n bytes c. */
static uint8_t *repetido(uint8_t c, size_t n, uLongf *largo) {
    uint8_t *llano = (uint8_t *)malloc(n), *z = (uint8_t *)malloc(*largo = compressBound((uLong)n));
    if (!llano || !z) exit(2);
    memset(llano, c, n);
    if (compress2(z, largo, llano, (uLong)n, 1) != Z_OK) exit(2);
    free(llano);
    return z;
}

/* CPU de pintar veces veces una imagen de 10 x 10 cuyo flujo se infla a 512 MiB. Con cadena, esos 512 MiB los da el
 * primero de dos filtros, y el segundo saca de ellos los 100 bytes de la imagen. */
static double bomba(bool cadena, int veces) {
    enum { GRANDE = 512 << 20 };
    uint8_t *llano = (uint8_t *)calloc(GRANDE, 1), muestras[100] = {0};
    uLongf n = compressBound(GRANDE), m = 1000;
    uint8_t *z = (uint8_t *)malloc(n);
    if (!llano || !z) exit(2);
    if (cadena && compress(llano, &m, muestras, sizeof(muestras)) != Z_OK) exit(2);
    if (compress2(z, &n, llano, GRANDE, 1) != Z_OK) exit(2);
    free(llano);
    texto c = {0};
    for (int i = 0; i < veces; i++) anadir(&c, "q 90 0 0 90 9 9 cm /I Do Q\n", 27);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 120 120] /Contents 4 0 R /Resources << /XObject << /I 5 0 R >> >> >>");
    pdf_flujo(&p, c.b, c.n, "%s", "");
    pdf_flujo(&p, z, n, "/Type /XObject /Subtype /Image /Width 10 /Height 10 /ColorSpace /DeviceGray /BitsPerComponent 8"
                        " /Filter %s", cadena ? "[/FlateDecode /FlateDecode]" : "/FlateDecode");
    free(z);
    free(c.b);
    pdf_acabar(&p);
    static const uint8_t negro[3] = {0, 0, 0};
    static uint8_t px[LADO * LADO * 4];
    bp_doc *d = pdf_abrir(&p);
    const clock_t t0 = clock();
    dibujar(d, 0, LADO, LADO, 1, px);
    const double t = (double)(clock() - t0) / CLOCKS_PER_SEC;
    comprobar_punto(px, LADO, 0, 60, 60, negro, 0);
    bp_close(d);
    pdf_liberar(&p);
    return t;
}

/* CPU de pintar veces veces una imagen cuyo primer filtro, CCITT con solo la marca de fin, da 512 MiB, y el segundo, nada. */
static double bomba_fax(int veces) {
    texto c = {0};
    for (int i = 0; i < veces; i++) anadir(&c, "q 90 0 0 90 9 9 cm /I Do Q\n", 27);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 120 120] /Contents 4 0 R /Resources << /XObject << /I 5 0 R >> >> >>");
    pdf_flujo(&p, c.b, c.n, "%s", "");
    pdf_flujo(&p, "\0\020\001\0\020\001", 6, "/Type /XObject /Subtype /Image /Width 65000 /Height 65000 /ColorSpace /DeviceGray /BitsPerComponent 1"
                          " /Filter [/CCITTFaxDecode /ASCII85Decode] /DecodeParms [<< /K -1 /Columns 65000 /Rows 65000 >> null]");
    free(c.b);
    pdf_acabar(&p);
    static uint8_t px[LADO * LADO * 4];
    bp_doc *d = pdf_abrir(&p);
    const clock_t t0 = clock();
    dibujar(d, 0, LADO, LADO, 1, px);
    const double t = (double)(clock() - t0) / CLOCKS_PER_SEC;
    bp_close(d);
    pdf_liberar(&p);
    return t;
}

/* Doce imágenes RunLength de 14000 x 14000 agotan la página; la Flate CMYK de 10 x 10, con 11 filas, que va detrás sale igual. */
static void tras_agotar(void) {
    enum { RL = 14000, BLOQUES = RL * RL / 128 + 1 };
    char *z = (char *)malloc(2 * BLOQUES + 1);
    if (!z) exit(2);
    for (int i = 0; i < BLOQUES; i++) {
        z[2 * i] = (char)129; /* 128 veces el byte que sigue */
        z[2 * i + 1] = (char)200;
    }
    z[2 * BLOQUES] = (char)128;
    uint8_t muestras[440], f[1000];
    memset(muestras, 255, sizeof(muestras));
    uLongf m = sizeof(f);
    if (compress(f, &m, muestras, sizeof(muestras)) != Z_OK) exit(2);
    texto c = {0};
    for (int i = 0; i < 12; i++) anadir(&c, "q 9 0 0 9 1 1 cm /R Do Q\n", 25);
    anadir(&c, "q 90 0 0 90 20 20 cm /I Do Q\n", 29);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 120 120] /Contents 4 0 R"
                   " /Resources << /XObject << /R 5 0 R /I 6 0 R >> >> >>");
    pdf_flujo(&p, c.b, c.n, "%s", "");
    pdf_flujo(&p, z, 2 * BLOQUES + 1, "/Type /XObject /Subtype /Image /Width %d /Height %d /ColorSpace /DeviceGray"
                                      " /BitsPerComponent 8 /Filter /RunLengthDecode", RL, RL);
    pdf_flujo(&p, f, m, "/Type /XObject /Subtype /Image /Width 10 /Height 10 /ColorSpace /DeviceCMYK /BitsPerComponent 8"
                        " /Filter /FlateDecode");
    free(z);
    free(c.b);
    pdf_acabar(&p);
    static const uint8_t negro[3] = {0, 0, 0};
    static uint8_t px[LADO * LADO * 4];
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, LADO, LADO, 1, px);
    comprobar_punto(px, LADO, 0, 60, 60, negro, 0);
    bp_close(d);
    pdf_liberar(&p);
}

/* 1500 veces una imagen de 1000 x 1000 sin comprimir dentro de Flate y ASCII85: 1,5 GB de muestras, que caben en la página. */
static void a85_y_flate(void) {
    enum { MUESTRAS = 1000 * 1000 };
    char *llano = (char *)calloc(MUESTRAS, 1);
    if (!llano) exit(2);
    for (int i = 0; i < MUESTRAS; i++) llano[i] = (char)(40 + i % 3);
    texto z = zlib_sin_comprimir(llano, MUESTRAS), a = {0}, c = {0};
    free(llano);
    while (z.n % 4) anadir(&z, "", 1);
    for (size_t i = 0; i < z.n; i += 4) {
        const uint8_t *b = (const uint8_t *)z.b + i;
        uint32_t v = (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
        char g[5];
        for (int k = 4; k >= 0; k--, v /= 85) g[k] = (char)(33 + v % 85);
        anadir(&a, g, 5);
    }
    anadir(&a, "~>", 2);
    for (int i = 0; i < 1500; i++) poner(&c, "q %d %d 2 3 re W n 120 0 0 120 0 0 cm /I Do Q\n", 2 * (i % 60), 3 * (i / 60));
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 120 120] /Contents 4 0 R /Resources << /XObject << /I 5 0 R >> >> >>");
    pdf_flujo(&p, c.b, c.n, "%s", "");
    pdf_flujo(&p, a.b, a.n, "/Type /XObject /Subtype /Image /Width 1000 /Height 1000 /ColorSpace /DeviceGray /BitsPerComponent 8"
                            " /Filter [/ASCII85Decode /FlateDecode]");
    free(z.b);
    free(a.b);
    free(c.b);
    pdf_acabar(&p);
    static uint8_t px[LADO * LADO * 4];
    static const uint8_t gris[3] = {41, 41, 41};
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, LADO, LADO, 1, px);
    comprobar_punto(px, LADO, 0, 3, 2, gris, 1);
    comprobar_punto(px, LADO, 0, 117, 73, gris, 1); /* el último trozo */
    bp_close(d);
    pdf_liberar(&p);
}

/* 300 veces una imagen Crypt y Flate de 8 MB que no se puede leer; el formulario comprimido que va detrás sale igual. */
static void tras_crypt(void) {
    enum { ROTA = 8000000 };
    char *z = (char *)calloc(ROTA, 1);
    static const char f[] = "0 0 120 120 re f";
    uint8_t g[200];
    uLongf n = sizeof(g);
    if (!z || compress(g, &n, (const Bytef *)f, sizeof(f) - 1) != Z_OK) exit(2);
    texto c = {0};
    for (int i = 0; i < 300; i++) anadir(&c, "q 90 0 0 90 9 9 cm /I Do Q\n", 27);
    anadir(&c, "/F Do", 5);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 120 120] /Contents 4 0 R"
                   " /Resources << /XObject << /I 5 0 R /F 6 0 R >> >> >>");
    pdf_flujo(&p, c.b, c.n, "%s", "");
    pdf_flujo(&p, z, ROTA, "/Type /XObject /Subtype /Image /Width 10 /Height 10 /ColorSpace /DeviceGray /BitsPerComponent 8"
                           " /Filter [/Crypt /FlateDecode]");
    pdf_flujo(&p, g, n, "/Type /XObject /Subtype /Form /BBox [0 0 120 120] /Filter /FlateDecode");
    free(z);
    free(c.b);
    pdf_acabar(&p);
    static const uint8_t negro[3] = {0, 0, 0};
    static uint8_t px[LADO * LADO * 4];
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, LADO, LADO, 1, px);
    comprobar_punto(px, LADO, 0, 60, 60, negro, 0);
    bp_close(d);
    pdf_liberar(&p);
}

/* CPU de pintar veces veces una imagen que en ASCII85 son 8 MB y en Flate, nada. */
static double a85_sin_flate(int veces) {
    enum { GRUPOS = 2000000 };
    char *a = (char *)malloc(5 * GRUPOS + 2);
    if (!a) exit(2);
    memset(a, '!', 5 * GRUPOS); /* ceros, que no son un flujo de Flate */
    memcpy(a + 5 * GRUPOS, "~>", 2);
    texto c = {0};
    for (int i = 0; i < veces; i++) anadir(&c, "q 90 0 0 90 9 9 cm /I Do Q\n", 27);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 120 120] /Contents 4 0 R /Resources << /XObject << /I 5 0 R >> >> >>");
    pdf_flujo(&p, c.b, c.n, "%s", "");
    pdf_flujo(&p, a, 5 * GRUPOS + 2, "/Type /XObject /Subtype /Image /Width 10 /Height 10 /ColorSpace /DeviceGray /BitsPerComponent 8"
                                     " /Filter [/ASCII85Decode /FlateDecode]");
    free(a);
    free(c.b);
    pdf_acabar(&p);
    static uint8_t px[LADO * LADO * 4];
    bp_doc *d = pdf_abrir(&p);
    const clock_t t0 = clock();
    dibujar(d, 0, LADO, LADO, 1, px);
    const double t = (double)(clock() - t0) / CLOCKS_PER_SEC;
    bp_close(d);
    pdf_liberar(&p);
    return t;
}

/* Una página de w x h pinta lo mismo con 1 hilo y con 4. /R es una imagen de 64 x 48 cuyo primer filtro da 200 MB: caben diez en
 * la página. /P, una de dos colores con los datos de /R de paleta; solo entra en la lista a su tamaño. /G, un grupo tan grande
 * como la página. */
static void como_con_uno(const char *que, int w, int h, const char *pagina) {
    enum { LARGO = 200 << 20, FILAS = 24 };
    uint8_t *llano = (uint8_t *)calloc(LARGO, 1);
    uLongf n = compressBound(LARGO);
    uint8_t *z = (uint8_t *)malloc(n);
    if (!llano || !z) exit(2);
    for (int i = 0; i < FILAS; i++) { /* RunLength: 128 veces el mismo byte */
        llano[2 * i] = 129;
        llano[2 * i + 1] = (uint8_t)(250 - 10 * i); /* sin paleta sale negro */
    }
    llano[2 * FILAS] = 128;
    if (compress2(z, &n, llano, LARGO, 1) != Z_OK) exit(2);
    free(llano);
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /R 5 0 R /G 6 0 R /P 7 0 R >> "
                   "/ExtGState << /A << /ca .5 >> /N << /ca 0 >> >> >> >>", w, h);
    pdf_contenido(&p, pagina);
    pdf_flujo(&p, z, n, "/Type /XObject /Subtype /Image /Width 64 /Height 48 /ColorSpace /DeviceGray"
                        " /BitsPerComponent 8 /Filter [/FlateDecode /RunLengthDecode]");
    free(z);
    pdf_flujo(&p, "0 .5 1 rg 10 10 4000 4000 re f", 30, "/Type /XObject /Subtype /Form /BBox [0 0 %d %d] /Group << /S /Transparency >>", w, h);
    uint8_t puntos[8 * 48];
    for (size_t i = 0; i < sizeof(puntos); i++) puntos[i] = (uint8_t)(i * 37u);
    pdf_flujo(&p, puntos, sizeof(puntos), "/Type /XObject /Subtype /Image /Width 64 /Height 48 /ColorSpace [/Indexed /DeviceGray 255 5 0 R]"
                                          " /BitsPerComponent 1");
    pdf_acabar(&p);
    const size_t px = (size_t)w * (size_t)h * 4u;
    uint8_t *v[2] = {(uint8_t *)malloc(px), (uint8_t *)malloc(px)};
    for (int k = 0; k < 2 && v[0] && v[1]; k++) {
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, 0, w, h, k ? 4 : 1, v[k]);
        bp_close(d);
    }
    COMPROBAR(v[0] && v[1] && memcmp(v[0], v[1], px) == 0, "%s: distinto con 4 hilos", que);
    free(v[0]);
    free(v[1]);
    pdf_liberar(&p);
}

/* Lo que se descodifica cuenta igual si la página se pinta por franjas: también lo que tapa un recorte grande, y una sola vez. */
static void por_franjas(void) {
    texto t = {0};
    poner(&t, "q 5 5 600 500 re W n\n");
    for (int i = 0; i < 11; i++) poner(&t, "q 60 0 0 60 640 550 cm /R Do Q\n");
    poner(&t, "Q q 300 0 0 250 20 20 cm /R Do Q\n");
    como_con_uno("imágenes tapadas por un recorte", 700, 640, t.b);
    free(t.b);
    t = (texto){0};
    poner(&t, "q /A gs /G Do Q\n");
    for (int i = 0; i < 9; i++) poner(&t, "q 600 0 0 600 %d 100 cm /R Do Q\n", 20 * i);
    poner(&t, "q 1000 0 0 900 100 2000 cm /R Do Q\n");
    como_con_uno("imágenes que no caben en la lista", 4096, 4095, t.b);
    free(t.b);
    t = (texto){0};
    for (int i = 0; i < 7; i++) poner(&t, "q 64 0 0 48 %d 550 cm /P Do Q\n", 90 * i);
    como_con_uno("imágenes con una paleta grande", 700, 640, t.b);
    t.n = 0;
    poner(&t, "q /N gs\n");
    for (int i = 0; i < 11; i++) poner(&t, "q 64 0 0 48 %d 400 cm /P Do Q\n", 50 * i);
    poner(&t, "Q q 64 0 0 48 20 20 cm /P Do Q\n");
    como_con_uno("imágenes que no se ven", 700, 640, t.b);
    free(t.b);
}

/* Lo que se dibuja con un solo hilo. */
static void con_un_hilo(void) {
    /* de las treinta y dos veces se inflan cuatro, los 2 GiB de la página; sin contarlo bien, dieciséis o todas */
    for (int cadena = 0; cadena < 2; cadena++) {
        const double una = bomba(cadena, 1), todas = bomba(cadena, 32);
        COMPROBAR(todas <= 10 * una + 0.05, "%s: %.2f s de CPU pintada 32 veces y %.2f una", cadena ? "cadena" : "imagen", todas, una);
    }
    const double una = bomba_fax(1), todas = bomba_fax(32);
    COMPROBAR(todas <= 8 * una + 0.05, "fax: %.2f s de CPU pintada 32 veces y %.2f una", todas, una);
    /* en los 2 GiB de la página caben 268 */
    const double cien = a85_sin_flate(100), mil = a85_sin_flate(1000);
    COMPROBAR(mil <= 5 * cien + 0.05, "ASCII85 sin Flate: %.2f s de CPU pintada 1000 veces y %.2f 100", mil, cien);
    tras_agotar();
    tras_crypt();
    a85_y_flate();
}

int main(void) {
    pdf p = {0};
    pdf_arbol(&p, 2, 3, 1);
    for (int i = 0; i < 2; i++)
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 120 120] /Contents 5 0 R"
                       " /Resources << /XObject << /I 6 0 R /F 8 0 R >> >> >>");
    char c[1024];
    int k = 0;
    for (int i = 0; i < VECES; i++)
        k += snprintf(c + k, sizeof(c) - (size_t)k, "q 28 0 0 28 %d %d cm /I Do Q\n", 1 + 30 * (i % 4), 31 + 30 * (i / 4));
    snprintf(c + k, sizeof(c) - (size_t)k, "/F Do");
    pdf_contenido(&p, c);
    uLongf n;
    uint8_t *z = repetido(0, (size_t)IMG * IMG * 3, &n);
    pdf_flujo(&p, z, n, "/Type /XObject /Subtype /Image /Width %d /Height %d /ColorSpace /DeviceRGB /BitsPerComponent 8"
                        " /Filter /FlateDecode /SMask 7 0 R", IMG, IMG);
    free(z);
    z = repetido(255, (size_t)IMG * IMG, &n);
    pdf_flujo(&p, z, n, "/Type /XObject /Subtype /Image /Width %d /Height %d /ColorSpace /DeviceGray /BitsPerComponent 8"
                        " /Filter /FlateDecode", IMG, IMG);
    free(z);
    static const char f[] = "0 0 120 28 re f";
    n = compressBound(sizeof(f) - 1);
    z = (uint8_t *)malloc(n);
    if (!z || compress(z, &n, (const Bytef *)f, sizeof(f) - 1) != Z_OK) return 2;
    pdf_flujo(&p, z, n, "/Type /XObject /Subtype /Form /BBox [0 0 120 30] /Filter /FlateDecode");
    free(z);
    pdf_acabar(&p);

    static const uint8_t negro[3] = {0, 0, 0}, blanco[3] = {255, 255, 255};
    static uint8_t px[LADO * LADO * 4];
    bp_doc *d = pdf_abrir(&p);
    for (int i = 0; i < 2; i++) {
        dibujar_igual(d, i, LADO, px);
        for (int j = 0; j < VECES; j++) comprobar_punto(px, LADO, i, 15 + 30 * (j % 4), 45 + 30 * (j / 4), negro, 0);
        comprobar_punto(px, LADO, i, 60, 15, negro, 0);
        comprobar_punto(px, LADO, i, 30, 45, blanco, 0);
    }
    bp_close(d);
    pdf_liberar(&p);
    if (SEGUN_SANEADOR(1, 1, 0)) con_un_hilo(); /* TSan busca carreras, y ahí no puede haberlas */
    por_franjas();
    return resultado("tope_imagenes");
}
