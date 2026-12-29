/* SPDX-License-Identifier: AGPL-3.0-only */
/* El JPEG grande que se pinta reducido se lee por filas (Kripta Studios): se descodifica hasta sus planos y la caja exacta le pide
 * las filas según las suma, sin que la imagen entera en RGB llegue a existir (bp_pintar_imagen, bp_caja_obrero, stbi_kripta_filas).
 * Ha de salir lo mismo que leyéndola entera, y aquí están las dos formas en un mismo documento: la primera vez que se pinta va por
 * filas; la segunda, como ya se ha visto, entera para guardarla; y la tercera, de la guardada. Con 1, 2, 4 y 8 hilos, con cada nivel
 * de instrucciones, por ventanas (también cuando lo primero que se pide es una ventana), con el color submuestreado y sin
 * submuestrear, en gris, progresivo, en espejo, a media celda, medio fuera de la página y con el flujo cortado. Y la que no se pinta
 * leída entera, porque su RGB no cabe en un int, tampoco por filas. También el de cuatro tintas, y el que dice tenerlas y trae tres. En la lista de la página cuenta por lo que miden sus planos: si
 * caben, la página no se pinta aparte aunque su RGB no quepa; si no, puede entrar una sola, y de las demás se sabe antes de descodificarlas. */
#include "prueba.h"

#if !defined(_WIN32)
#include <sys/resource.h>
#endif

extern size_t bp_ld_copias_max; /* kripta_lienzo.inc: lo que puede guardar la lista */

enum { MEDIDA = 2064, LADO = 600, PAGINAS = 18, IMAGENES = 8 }; /* 4,26 millones de muestras, 3,44 por píxel y eje */

typedef struct salida {
    texto t;
    uint32_t acum;
    int bits;
} salida;

/* Los n bits bajos de v, el más alto primero; detrás de un byte 0xFF va un cero (T.81 B.1.1.5). */
static void bits(salida *s, uint32_t v, int n) {
    for (int i = n - 1; i >= 0; i--) {
        s->acum = s->acum << 1 | (v >> i & 1u);
        if (++s->bits < 8) continue;
        const uint8_t b[2] = {(uint8_t)s->acum, 0};
        anadir(&s->t, b, b[0] == 0xFF ? 2 : 1);
        s->acum = 0;
        s->bits = 0;
    }
}

/* Un JPEG de MEDIDA x MEDIDA con `comps` componentes; si `sub`, las de color a la mitad en los dos ejes. Cada bloque no trae más
 * que su nivel, que cambia de uno a otro sin orden: la diferencia DC es cero («0») o de 16 a 31 con su signo («10» y cinco bits), y
 * detrás va el fin de bloque («0»). Con `parte` < 1000 el barrido se corta ahí, en milésimas, y acaba con su EOI. Si `prog`, es
 * progresivo y no trae más que el primer barrido, el de los niveles, que va sin fin de bloque (T.81 G.1.2.1). El de cuatro lleva la
 * marca de Adobe que dice que son YCCK. */
static texto jpeg(int comps, bool sub, int parte, bool prog) {
    salida s = {0};
    uint8_t cab[128];
    anadir(&s.t, "\xff\xd8", 2);
    if (comps == 4) anadir(&s.t, "\xff\xee\x00\x0e" "Adobe" "\x00\x64\x00\x00\x00\x00\x02", 16);
    anadir(&s.t, "\xff\xdb\x00\x43\x00", 5);
    for (int i = 0; i < 64; i++) anadir(&s.t, "\x08", 1);
    const uint8_t sof[10] = {0xff, (uint8_t)(prog ? 0xc2 : 0xc0), 0, (uint8_t)(8 + 3 * comps), 8, MEDIDA >> 8, MEDIDA & 255,
                             MEDIDA >> 8, MEDIDA & 255, (uint8_t)comps};
    anadir(&s.t, sof, sizeof(sof));
    for (int c = 1; c <= comps; c++) {
        const uint8_t comp[3] = {(uint8_t)c, (uint8_t)(c == 1 && sub ? 0x22 : 0x11), 0};
        anadir(&s.t, comp, sizeof(comp));
    }
    const size_t n = de_hex("ffc400150001010000000000000000000000000000" "0005"
                            "ffc40014100100000000000000000000000000000000", cab, sizeof(cab));
    anadir(&s.t, cab, n);
    const uint8_t sos[4] = {0xff, 0xda, 0, (uint8_t)(6 + 2 * comps)}, fin[3] = {0, (uint8_t)(prog ? 0 : 0x3f), 0};
    anadir(&s.t, sos, sizeof(sos));
    anadir(&s.t, comps == 1 ? "\x01\x01\x00" : comps == 3 ? "\x03\x01\x00\x02\x00\x03\x00" : "\x04\x01\x00\x02\x00\x03\x00\x04\x00",
           comps == 1 ? 3 : comps == 3 ? 7 : 9);
    anadir(&s.t, fin, sizeof(fin));
    const size_t barrido = s.t.n;
    const int lado = sub ? 16 : 8, mcus = (MEDIDA + lado - 1) / lado;
    int nivel[4] = {0};
    uint32_t r = 2463534242u;
    for (int m = 0; m < mcus * mcus; m++) {
        for (int c = 0; c < comps; c++) {
            for (int b = 0; b < (c == 0 && sub ? 4 : 1); b++) {
                r = r * 1664525u + 1013904223u;
                int d = r >> 30 == 0 ? 0 : 16 + (int)(r >> 20 & 15u);
                if (nivel[c] > 90 || (nivel[c] > -90 && (r >> 29 & 1u))) d = -d;
                nivel[c] += d;
                if (d == 0) bits(&s, 0, 1);
                else bits(&s, 0x40u | (uint32_t)(d > 0 ? d : d + 31), 7);
                if (!prog) bits(&s, 0, 1);
            }
        }
    }
    if (s.bits) bits(&s, 0xFFu, 8 - s.bits);
    if (parte < 1000) s.t.n = barrido + (s.t.n - barrido) / 1000u * (size_t)parte;
    anadir(&s.t, "\xff\xd9", 2);
    return s.t;
}

static pdf documento(void) {
    static const char *const contenido[PAGINAS] = {
        "600 0 0 600 0 0 cm /A Do",                                             /* toda la página */
        "600 0 0 600 0 0 cm /B Do",                                             /* sin submuestrear */
        "600 0 0 600 0 0 cm /C Do",                                             /* gris */
        "-431.5 0 0 -300.25 520.25 410.5 cm /A Do",                             /* en espejo, a media celda y con otra proporción */
        "0.3 0.6 0.2 rg 0 0 600 600 re f 1000 0 0 800 -220.5 -160.25 cm /A Do", /* medio fuera */
        "600 0 0 600 0 0 cm /D Do",                                             /* cortado */
        "600 0 0 600 0 0 cm /E Do",                                             /* progresivo */
        /* varias, con algo entre medias: con poco sitio, la primera entra en la lista aunque no quepa, y la siguiente la vacía */
        "q 400 0 0 400 0 200 cm /B Do Q 1 0 0 rg 50 250 300 60 re f q 380 0 0 380 150 20 cm /A Do Q 0 0.5 0 RG 5 w 20 20 m 580 560 l S",
        "q 380 0 0 380 150 20 cm /C Do Q 0 0 1 rg 300 300 90 200 re f q 400 0 0 400 0 200 cm /B Do Q q 250 0 0 250 300 300 cm /E Do Q",
        "q 600 0 0 600 0 0 cm /B Do Q q 100 100 m 500 200 l 300 550 l h W n 0.9 0.8 0.1 rg 0 0 600 600 re f 380 0 0 380 100 100 cm /A Do Q",
        /* más de 16 muestras por píxel, que ya no es de la caja exacta sino de bp_imagen_lejos: en espejo de un lado y del otro, con un eje
         * a más y el otro a menos, bajo un recorte curvo y en unos pocos píxeles */
        "0.9 0.8 0.3 rg 0 0 600 600 re f q 100 0 0 100 20 480 cm /A Do Q q -90.5 0 0 -71.3 300.2 500.7 cm /B Do Q q 400 0 0 33.4 150 400 cm /C Do Q"
        " 60 200 m 60 280 200 280 200 200 c h W n 120 0 0 -110 70 290 cm /E Do",
        "0.2 0.8 0.3 rg 0 0 600 600 re f q 7 0 0 5 100.5 100.25 cm /A Do Q q 40 0 0 500 300 50 cm /B Do Q q 0.4 0 0 90 500 300 cm /C Do Q"
        " 125 0 0 119 -30 540 cm /E Do",
        /* con el color de un CalRGB, que tampoco es de la caja exacta: poco reducida y mucho */
        "600 0 0 600 0 0 cm /F Do",
        "0.2 0.3 0.8 rg 0 0 600 600 re f q -431.5 0 0 -300.25 520.25 410.5 cm /F Do Q 60 0 0 90 500 500 cm /F Do",
        /* cuatro tintas: toda la página, y en espejo, muy reducida, bajo un recorte y con otra encima; y la que dice cuatro y trae tres */
        "600 0 0 600 0 0 cm /G Do",
        "0.2 0.3 0.8 rg 0 0 600 600 re f q -431.5 0 0 -300.25 520.25 410.5 cm /G Do Q q 100 0 0 90 480 480 cm /G Do Q"
        " 60 200 m 60 280 200 280 200 200 c h W n 380 0 0 -380 20 500 cm /G Do",
        "q 400 0 0 400 0 200 cm /G Do Q 1 0 0 rg 50 250 300 60 re f q 380 0 0 380 150 20 cm /A Do Q 250 0 0 250 300 300 cm /G Do",
        "600 0 0 600 0 0 cm /H Do",
    };
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 3, 2);
    for (int i = 0; i < PAGINAS; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /XObject <<"
                       " /A %d 0 R /B %d 0 R /C %d 0 R /D %d 0 R /E %d 0 R /F %d 0 R /G %d 0 R /H %d 0 R >> >> >>", LADO, LADO, 4 + 2 * i, 3 + 2 * PAGINAS,
                   4 + 2 * PAGINAS, 5 + 2 * PAGINAS, 6 + 2 * PAGINAS, 7 + 2 * PAGINAS, 8 + 2 * PAGINAS, 9 + 2 * PAGINAS, 10 + 2 * PAGINAS);
        pdf_contenido(&p, contenido[i]);
    }
    for (int i = 0; i < IMAGENES; i++) {
        texto j = jpeg(i == 2 ? 1 : i == 6 ? 4 : 3, i != 1, i == 3 ? 600 : 1000, i == 4);
        pdf_flujo(&p, j.b, j.n, "/Type /XObject /Subtype /Image /ColorSpace %s /Width %d /Height %d /BitsPerComponent 8"
                  " /Filter /DCTDecode", i == 2 ? "/DeviceGray" : i >= 6 ? "/DeviceCMYK" : i == 5 ? "[/CalRGB << /WhitePoint [0.95 1 1.09] /Gamma [2.2 1.8 2] >>]" : "/DeviceRGB", MEDIDA, MEDIDA);
        free(j.b);
    }
    pdf_acabar(&p);
    return p;
}

static void ventana(bp_doc *d, int pagina, int x0, int y0, int x1, int y1, uint8_t *px) {
    bp_render_opts o = {0};
    o.num_threads = 4;
    o.use_viewport = 1;
    o.vx0 = (double)x0 / LADO;
    o.vx1 = (double)x1 / LADO;
    o.vy0 = (double)y0 / LADO;
    o.vy1 = (double)y1 / LADO;
    COMPROBAR(bp_render_page(d, pagina, x1 - x0, y1 - y0, &o, px) == 0, "página %d: no dibuja la ventana", pagina + 1);
}

static void caso(const pdf *p, int pagina) {
    const size_t n = (size_t)LADO * LADO * 4u;
    uint8_t *px = (uint8_t *)malloc(n), *otra = (uint8_t *)malloc(n);
    if (!px || !otra) exit(2);
    for (int hilos = 1; hilos <= 8; hilos *= 2) {
        bp_doc *d = pdf_abrir(p);
        for (int v = 0; v < 3; v++) { /* por filas, entera y guardada */
            uint8_t *q = hilos == 1 && v == 0 ? px : otra;
            memset(q, 0, n);
            dibujar(d, pagina, LADO, LADO, hilos, q);
            COMPROBAR(q == px || memcmp(px, otra, n) == 0, "página %d: con %d hilos, el dibujo %d no es igual que el primero con uno",
                      pagina + 1, hilos, v + 1);
        }
        bp_close(d);
    }
    size_t pintados = 0;
    for (size_t i = 0; i < n; i += 4) pintados += px[i] != 255 || px[i + 1] != 255 || px[i + 2] != 255;
    COMPROBAR(pintados > n / 4u / 8u, "página %d: solo %zu píxeles con algo", pagina + 1, pintados);

    bp_doc *d = pdf_abrir(p); /* la página por filas y luego sus ventanas, que ya la cogen entera */
    comprobar_ventanas(d, pagina, LADO, 150);
    bp_close(d);

    d = pdf_abrir(p); /* y las ventanas antes que la página: la primera, por filas */
    static const int v[3][4] = {{130, 75, 471, 392}, {0, 300, 600, 600}, {333, 0, 600, 257}};
    for (int i = 0; i < 3; i++) {
        const int w = v[i][2] - v[i][0], h = v[i][3] - v[i][1];
        ventana(d, pagina, v[i][0], v[i][1], v[i][2], v[i][3], otra);
        int distintas = 0;
        for (int y = 0; y < h; y++) {
            const uint8_t *de_pagina = px + ((size_t)(v[i][1] + y) * LADO + (size_t)v[i][0]) * 4u;
            distintas += memcmp(otra + (size_t)y * (size_t)w * 4u, de_pagina, (size_t)w * 4u) != 0;
        }
        COMPROBAR(distintas == 0, "página %d: la ventana %d, pedida antes que la página, tiene %d filas distintas", pagina + 1,
                  i + 1, distintas);
    }
    bp_close(d);

    d = pdf_abrir(p);
    dibujar_igual(d, pagina, LADO, otra);
    COMPROBAR(memcmp(px, otra, n) == 0, "página %d: distinta al repetirla", pagina + 1);
    bp_close(d);
    free(px);
    free(otra);
}

/* Un JPEG gris de lado x lado que solo trae su primer bloque: tras él tocaría un reinicio y viene el final, así que leerlo no cuesta. */
static texto jpeg_corto(int lado) {
    texto t = {0};
    uint8_t b[128];
    anadir(&t, "\xff\xd8\xff\xdb\x00\x43\x00", 7);
    for (int i = 0; i < 64; i++) anadir(&t, "\x08", 1);
    const uint8_t sof[13] = {0xff, 0xc0, 0, 11, 8, (uint8_t)(lado >> 8), (uint8_t)lado, (uint8_t)(lado >> 8), (uint8_t)lado, 1, 1, 0x11, 0};
    anadir(&t, sof, sizeof(sof));
    const size_t n = de_hex("ffc400150001010000000000000000000000000000" "0005"
                            "ffc40014100100000000000000000000000000000000" "ffdd00040001" "ffda0008010100003f00" "3f" "ffd9", b, sizeof(b));
    anadir(&t, b, n);
    return t;
}

/* Tres bytes por muestra de 26.755 x 26.755, y uno más, no caben en un int: stbi_load_from_memory no la da y no se pinta. La de MEDIDA,
 * hecha igual, sí. Las dos van por filas; se mira una ventana de 64 x 64 del centro. */
static void sin_sitio(void) {
    static const int lados[2] = {26755, MEDIDA}, paginas[2] = {2000, LADO};
    for (int i = 0; i < 2; i++) {
        pdf p = {0};
        pdf_arbol(&p, 1, 3, 2);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 600] /Contents 4 0 R /Resources << /XObject << /A 5 0 R >> >> >>");
        pdf_contenido(&p, "600 0 0 600 0 0 cm /A Do");
        texto j = jpeg_corto(lados[i]);
        pdf_flujo(&p, j.b, j.n, "/Type /XObject /Subtype /Image /ColorSpace /DeviceGray /Width %d /Height %d /BitsPerComponent 8"
                  " /Filter /DCTDecode", lados[i], lados[i]);
        free(j.b);
        pdf_acabar(&p);
        bp_doc *d = pdf_abrir(&p);
        static uint8_t px[64 * 64 * 4];
        memset(px, 255, sizeof(px));
        bp_render_opts o = {0};
        o.num_threads = 1;
        o.use_viewport = 1;
        o.vx0 = o.vy0 = 0.5;
        o.vx1 = o.vy1 = 0.5 + 64.0 / paginas[i];
        bp_render_page(d, 0, 64, 64, &o, px); /* con la imagen que no se puede leer, da igual lo que devuelva */
        int pintados = 0;
        for (size_t k = 0; k < sizeof(px); k += 4) pintados += px[k] != 255;
        COMPROBAR(pintados == (i == 0 ? 0 : 64 * 64), "gris de %d x %d: %d píxeles pintados", lados[i], lados[i], pintados);
        bp_close(d);
        pdf_liberar(&p);
    }
}

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define CON_SANEADOR 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define CON_SANEADOR 1
#endif
#endif

/* 0 con un saneador, que pone su propia memoria: ahí no se mira. */
static double pico_mib(void) {
#if defined(_WIN32) || defined(CON_SANEADOR)
    return 0.0;
#else
    struct rusage r;
    getrusage(RUSAGE_SELF, &r);
#if defined(__APPLE__)
    return (double)r.ru_maxrss / 1048576.0;
#else
    return (double)r.ru_maxrss / 1024.0;
#endif
#endif
}

/* Un JPEG gris de 6.000 x 6.000: 34 MiB de planos, y su RGB, 103. Con sitio para 64 en la lista, y también con 8, donde no caben ni
 * los planos, la página va por ella, y su superficie de 2.600 x 2.600 en coma flotante, que son otros 103, no se escribe. Va lo
 * primero: el pico es el de todo el proceso. */
static void en_la_lista(int sitio) {
    enum { GRANDE = 2600 };
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 2);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 600] /Contents 4 0 R /Resources << /XObject << /A 5 0 R >> >> >>");
    pdf_contenido(&p, "600 0 0 600 0 0 cm /A Do");
    texto j = jpeg_corto(6000);
    pdf_flujo(&p, j.b, j.n, "/Type /XObject /Subtype /Image /ColorSpace /DeviceGray /Width 6000 /Height 6000 /BitsPerComponent 8 /Filter /DCTDecode");
    free(j.b);
    pdf_acabar(&p);
    uint8_t *px = (uint8_t *)malloc((size_t)GRANDE * GRANDE * 4u);
    if (!px) exit(2);
    memset(px, 255, (size_t)GRANDE * GRANDE * 4u);
    const size_t era = bp_ld_copias_max;
    bp_ld_copias_max = (size_t)sitio << 20;
    const double antes = pico_mib();
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, GRANDE, GRANDE, 4, px);
    bp_close(d);
    const double mas = pico_mib() - antes;
    COMPROBAR(mas < 90.0, "con sitio para %d MiB, el JPEG de 6000 x 6000 pide %.0f", sitio, mas);
    COMPROBAR(px[0] != 255 && px[(size_t)GRANDE * GRANDE * 4u - 4u] != 255, "el JPEG de 6000 x 6000 no se pinta entero");
    bp_ld_copias_max = era;
    free(px);
    pdf_liberar(&p);
}

/* Un gris de 9.000 x 9.000 en 300 x 300, 30 muestras por píxel: 77 MiB de planos y poco más. Entero en RGB serían otros 232. */
static void muy_reducido(void) {
    static uint8_t px[LADO / 2 * (LADO / 2) * 4];
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 2);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 600] /Contents 4 0 R /Resources << /XObject << /A 5 0 R >> >> >>");
    pdf_contenido(&p, "600 0 0 600 0 0 cm /A Do");
    texto j = jpeg_corto(9000);
    pdf_flujo(&p, j.b, j.n, "/Type /XObject /Subtype /Image /ColorSpace /DeviceGray /Width 9000 /Height 9000 /BitsPerComponent 8 /Filter /DCTDecode");
    free(j.b);
    pdf_acabar(&p);
    memset(px, 255, sizeof(px));
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, LADO / 2, LADO / 2, 4, px);
    bp_close(d);
    const double pico = pico_mib();
    printf("muy reducido: %.0f MiB\n", pico);
    COMPROBAR(pico < 200.0, "el JPEG de 9000 x 9000 en 300 x 300 pide %.0f MiB", pico);
    COMPROBAR(px[0] != 255 && px[sizeof(px) - 4u] != 255, "el JPEG de 9000 x 9000 no se pinta entero");
    pdf_liberar(&p);
}

/* Dos grises de 9.000 x 9.000, de 77 MiB de planos, con sitio para 8 en la lista. Entra el primero, y antes de leer el otro, llegue por
 * donde llegue, se suelta: no están los dos a la vez. Un caso por camino; quien cambie la regla (bp_ld_admite_grande) o añada otro, aquí. */
#define ROMBO "0.5 0 m 1 0.5 l 0.5 1 l 0 0.5 l h W n "
static const struct { const char *que, *orden; double tope; } GRANDES[] = { /* de menos a más: el pico es el de todo el proceso. Con -, sin la primera */
    {"suelta", "/B Do", 300.0},
    {"sombreado y suelta", "/S sh /B Do", 300.0},
    {"tras un recorte girado", ROMBO "/B Do", 300.0},
    {"tras un recorte de ejes", "0.1 0.1 0.8 0.8 re W n /B Do", 300.0},
    {"letra Type 3", "BT /T 1 Tf (a) Tj ET", 300.0},
    {"anotación", "", 385.0},
    {"grupo", "/F Do", 385.0},
    {"en línea en un grupo con alfa", "/H gs /L Do", 385.0},
    {"grupo tras un recorte de ejes", "0.1 0.1 0.8 0.8 re W n /F Do", 385.0},
    {"mosaico", "/Pattern cs /P scn 0 0 1 1 re f", 395.0},
    {"mosaico tras un recorte de ejes", "0.1 0.1 0.8 0.8 re W n /Pattern cs /P scn 0 0 1 1 re f", 395.0},
    {"mosaico tras un recorte girado", ROMBO "/Pattern cs /P scn 0 0 1 1 re f", 400.0},
    {"trazo de mosaico", "/Pattern CS /P SCN 0.5 w 0.2 0.2 m 0.8 0.5 l 0.2 0.8 l S", 505.0},
    {"relleno y trazo de mosaico", "/Pattern cs /P scn /Pattern CS /P SCN 0.1 w /H gs 0.2 0.2 0.6 0.6 re B", 625.0},
    {"máscara suave", "/G gs 0 0 1 1 re f", 705.0},
    {"grupo con máscara suave", "/G gs /V Do", 705.0},
    {"con /SMask", "/M Do", 860.0},
    {"tras una con /SMask", "-/M Do /B Do", 860.0},
};
static void dos_grandes(void) {
    enum { GRANDE = 2600, LADO_JPEG = 9000, CASOS = sizeof(GRANDES) / sizeof(GRANDES[0]), A = 3 + 2 * CASOS, B, F, V, P, T, C, L, M, S };
    pdf p = {0};
    pdf_arbol(&p, CASOS, 3, 2);
    for (int i = 0; i < CASOS; i++) {
        const bool anotacion = !GRANDES[i].orden[0];
        char c[240], notas[160] = "";
        if (anotacion) snprintf(notas, sizeof(notas), "/Annots [<< /Type /Annot /Subtype /Stamp /F 4 /Rect [30 30 570 570] /AP << /N %d 0 R >> >>]", F);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 600] /Contents %d 0 R %s /Resources << /XObject << /A %d 0 R /B %d 0 R /F %d 0 R /V %d 0 R /L %d 0 R /M %d 0 R >>"
                       " /Pattern << /P %d 0 R >> /Font << /T %d 0 R >> /ExtGState << /H << /ca 0.5 /CA 0.5 >> /G << /SMask << /S /Luminosity /G %d 0 R >> >> >>"
                       " /Shading << /S << /ShadingType 2 /ColorSpace /DeviceGray /Coords [0 0 1 1] /Function << /FunctionType 2 /Domain [0 1] /N 1 >> >> >> >> >>",
                   4 + 2 * i, notas, A, B, F, V, L, M, P, T, F);
        const bool sola = GRANDES[i].orden[0] == '-';
        snprintf(c, sizeof(c), "600 0 0 600 0 0 cm %s 0.9 0 0 0.9 0.05 0.05 cm %s", sola ? "" : "/A Do", GRANDES[i].orden + sola);
        pdf_contenido(&p, c);
    }
    texto j = jpeg_corto(LADO_JPEG);
    for (int i = 0; i < 2; i++)
        pdf_flujo(&p, j.b, j.n, "/Type /XObject /Subtype /Image /ColorSpace /DeviceGray /Width %d /Height %d /BitsPerComponent 8 /Filter /DCTDecode %s",
                  LADO_JPEG, LADO_JPEG, i ? "/Intent /Perceptual" : "");
    pdf_flujo(&p, "/B Do", 5, "/Type /XObject /Subtype /Form /BBox [0 0 1 1] /Group << /S /Transparency /I true >> /Resources << /XObject << /B %d 0 R >> >>", B);
    pdf_flujo(&p, "0 0 1 1 re f", 12, "%s", "/Type /XObject /Subtype /Form /BBox [0 0 1 1] /Group << /S /Transparency /I true >> /Resources << >>");
    pdf_flujo(&p, "540 0 0 540 0 0 cm /B Do", 24, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 540 540] /XStep 540 /YStep 540"
              " /Resources << /XObject << /B %d 0 R >> >>", B);
    pdf_objeto(&p, "<< /Type /Font /Subtype /Type3 /FontBBox [0 0 1 1] /FontMatrix [1 0 0 1 0 0] /CharProcs << /a %d 0 R >> /FirstChar 97 /LastChar 97 /Widths [1]"
                   " /Encoding << /Type /Encoding /Differences [97 /a] >> /Resources << /XObject << /B %d 0 R >> >> >>", C, B);
    pdf_contenido(&p, "1 0 d0 /B Do");
    texto l = {0}; /* este JPEG no pesa nada: lo que pesaría uno de verdad (bp_ld_puede_llevar_imagen), en blancos */
    poner(&l, "%70000s BI /W %d /H %d /BPC 8 /CS /G /F /DCT ID ", "", LADO_JPEG, LADO_JPEG);
    anadir(&l, j.b, j.n);
    poner(&l, "\nEI");
    pdf_flujo(&p, l.b, l.n, "%s", "/Type /XObject /Subtype /Form /BBox [0 0 1 1] /Group << /S /Transparency /I true >> /Resources << >>");
    free(l.b);
    pdf_flujo(&p, j.b, j.n, "/Type /XObject /Subtype /Image /ColorSpace /DeviceGray /Width %d /Height %d /BitsPerComponent 8 /Filter /DCTDecode /SMask %d 0 R",
              LADO_JPEG, LADO_JPEG, S);
    free(j.b);
    pdf_flujo(&p, "\xff\x80\x40\xff", 4, "%s", "/Type /XObject /Subtype /Image /ColorSpace /DeviceGray /Width 2 /Height 2 /BitsPerComponent 8");
    pdf_acabar(&p);
    uint8_t *px = (uint8_t *)malloc((size_t)GRANDE * GRANDE * 4u);
    if (!px) exit(2);
    const size_t era = bp_ld_copias_max;
    for (int i = -1; i < CASOS; i++) {
        bp_ld_copias_max = (size_t)8 << 20;
        bp_doc *d = pdf_abrir(&p);
        dibujar(d, i < 0 ? 0 : i, GRANDE, GRANDE, 4, px);
        if (i < 0) dibujar(d, 1, GRANDE, GRANDE, 4, px); /* dos páginas seguidas */
        bp_close(d);
        bp_ld_copias_max = era;
        const char *que = i < 0 ? "dos páginas" : GRANDES[i].que;
        const double tope = i < 0 ? 300.0 : GRANDES[i].tope, pico = pico_mib();
        printf("dos grandes, %s: %.0f MiB\n", que, pico);
        COMPROBAR(pico < tope, "dos JPEG de 9000 x 9000, %s: %.0f MiB", que, pico);
    }
    free(px);
    pdf_liberar(&p);
}

/* Con sitio para 5 MiB caben los planos del gris (4,1) y no los otros (6,1 y 12,2), que entran de uno en uno. */
static void con_poco_sitio(const pdf *p) {
    static uint8_t px[LADO * LADO * 4], otra[LADO * LADO * 4];
    const size_t era = bp_ld_copias_max;
    for (int i = 0; i < PAGINAS; i++) {
        bp_doc *d = pdf_abrir(p);
        dibujar(d, i, LADO, LADO, 4, px);
        bp_close(d);
        bp_ld_copias_max = (size_t)5 << 20;
        d = pdf_abrir(p);
        dibujar(d, i, LADO, LADO, 4, otra);
        bp_close(d);
        bp_ld_copias_max = era;
        COMPROBAR(memcmp(px, otra, sizeof(px)) == 0, "página %d: con poco sitio en la lista sale distinta", i + 1);
    }
}

int main(void) {
    en_la_lista(64);
    en_la_lista(8);
    muy_reducido();
    dos_grandes();
    pdf p = documento();
    for (int i = 0; i < PAGINAS; i++) caso(&p, i);
    con_poco_sitio(&p);
    pdf_liberar(&p);
    sin_sitio();
    return resultado("jpeg_por_filas");
}
