/* SPDX-License-Identifier: AGPL-3.0-only */
/* Una página con muchas fotos muy reducidas (Kripta Studios). En la lista de la página, al llegar otra, la de antes suelta sus muestras y
 * se queda en las celdas ya sumadas (bp_ld_sumar_imagenes, bp_imagen_plan_sumar): no están enteras todas a la vez. Tiene que salir lo mismo
 * que con 1 hilo, que las pinta según llegan: en gris (el JPEG, en RGB; la otra, en un canal), RGB e indexada, con /Decode, en espejo, translúcidas, cortadas por un recorte o por
 * el borde, unas encima de otras, grandes y pequeñas mezcladas, por ventanas, si la lista tiene poco sitio y si no hay memoria para las
 * celdas. */
#include "prueba.h"

#if defined(__APPLE__)
#include <libproc.h>
#include <unistd.h>
#elif !defined(_WIN32)
#include <sys/resource.h>
#endif

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define CON_SANEADOR 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define CON_SANEADOR 1
#endif
#endif

#if defined(__GLIBC__) && !defined(CON_SANEADOR)
#include <errno.h>
#define SIN_CELDAS 1
void *__libc_malloc(size_t n);
/* Las reservas de más de desde y menos de hasta bytes, que es lo que ocupan las celdas de una imagen (6 por canal, y un peso por fila), se
 * cuentan y, con negar, no hay memoria para ellas. */
static size_t desde, hasta;
static int negar, vistas;
void *malloc(size_t n) {
    if (n > desde && n < hasta) {
        __atomic_fetch_add(&vistas, 1, __ATOMIC_RELAXED);
        if (negar) {
            errno = ENOMEM;
            return NULL;
        }
    }
    return __libc_malloc(n);
}
#endif

extern size_t bp_ld_copias_max; /* kripta_lienzo.inc: lo que puede guardar la lista */

enum { LADO = 1000, FOTOS = 12, MEDIDAS = 8, IMAGENES = FOTOS + MEDIDAS, PAGINAS = 6 };

/* 0 con un saneador, que pone su propia memoria: ahí no se mira. En macOS, ru_maxrss cuenta también lo que ya se ha soltado. */
static double pico_mib(void) {
#if defined(_WIN32) || defined(CON_SANEADOR)
    return 0.0;
#elif defined(__APPLE__)
    struct rusage_info_v4 r;
    if (proc_pid_rusage(getpid(), RUSAGE_INFO_V4, (rusage_info_t *)&r) != 0) return 0.0;
    return (double)r.ri_lifetime_max_phys_footprint / 1048576.0;
#else
    struct rusage r;
    getrusage(RUSAGE_SELF, &r);
    return (double)r.ru_maxrss / 1024.0;
#endif
}

/* n bytes para RunLengthDecode: tramos de 128 iguales, y uno de cada siete con 128 distintos. */
static void foto(pdf *p, int w, int h, int comps, uint32_t r, const char *resto) {
    texto t = {0};
    for (size_t n = (size_t)w * (size_t)h * (size_t)comps, i = 0; i < n; i += 128) {
        r = r * 1664525u + 1013904223u;
        uint8_t b[129] = {129, (uint8_t)(r >> 24)};
        const bool distintos = r >> 8 & 1u && i / 128u % 7u == 0;
        for (int k = 0; distintos && k < 128; k++) b[1 + k] = (uint8_t)((r >> 16) + (uint32_t)(k * k));
        if (distintos) b[0] = 127;
        anadir(&t, b, distintos ? 129 : 2);
    }
    anadir(&t, "\x80", 1);
    pdf_flujo(p, t.b, t.n, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /Filter /RunLengthDecode %s", w, h, resto);
    free(t.b);
}

/* Un JPEG gris de lado x lado que solo trae su primer bloque: tras él tocaría un reinicio y viene el final, así que leerlo no cuesta. */
static void jpeg_corto(pdf *p, int lado, uint8_t nivel) {
    texto t = {0};
    uint8_t b[128];
    anadir(&t, "\xff\xd8\xff\xdb\x00\x43\x00", 7);
    for (int i = 0; i < 64; i++) anadir(&t, &nivel, 1); /* el primer bloque queda más o menos claro */
    const uint8_t sof[13] = {0xff, 0xc0, 0, 11, 8, (uint8_t)(lado >> 8), (uint8_t)lado, (uint8_t)(lado >> 8), (uint8_t)lado, 1, 1, 0x11, 0};
    anadir(&t, sof, sizeof(sof));
    const size_t n = de_hex("ffc400150001010000000000000000000000000000" "0005"
                            "ffc40014100100000000000000000000000000000000" "ffdd00040001" "ffda0008010100003f00" "3f" "ffd9", b, sizeof(b));
    anadir(&t, b, n);
    pdf_flujo(p, t.b, t.n, "/Type /XObject /Subtype /Image /Width %d /Height %d /BitsPerComponent 8 /Filter /DCTDecode /ColorSpace /DeviceGray", lado, lado);
    free(t.b);
}

static pdf documento(void) {
    static const char *const mezcla[PAGINAS - 2] = {
        /* primero la grande, y detrás otras cada vez más pequeñas; y al revés */
        "q 250 0 0 190 330 390 cm /I17 Do Q q 560 0 0 170 20 200 cm /I0 Do Q q 300 0 0 -180 10 200 cm /I12 Do Q q 200 0 0 150 300 20 cm /I13 Do Q q 90 0 0 70 480 90 cm /I14 Do Q"
        " q 260 0 0 190 -60 -30 cm /I15 Do Q q 230 0 0 190 420 450 cm /I16 Do Q",
        "/H gs q 90 0 0 70 480 90 cm /I14 Do Q q -230 0 0 190 420 450 cm /I16 Do Q q 260 0 0 190 -60 -30 cm /I15 Do Q 0.2 0.6 0.3 rg 100 100 300 90 re f"
        " q -200 0 0 210 230 380 cm /I17 Do Q q 300 0 0 -180 10 200 cm /I12 Do Q q 200 0 0 150 300 20 cm /I13 Do Q q 280 0 0 270 20.3 180.7 cm /I1 Do Q q 270.4 0 0 280.1 310 290 cm /I2 Do Q",
        /* no se suman: una poco reducida, que en celdas ocupa más; y una que se repite, que sigue guardada entera */
        "q 600 0 0 600 0 0 cm /I18 Do Q q 240 0 0 240 20 20 cm /I19 Do Q q 240 0 0 240 330 20 cm /I19 Do Q q 100 0 0 75 250 400 cm /I0 Do Q"
        " q 200 0 0 150 30 300 cm /I1 Do Q",
        /* con recortes, de ejes y curvo, y con un modo de fusión */
        "q 30 40 310 260 re W n 300 0 0 270 100 100 cm /I3 Do Q q 300 60 m 300 400 580 400 580 60 c h W n 300 0 0 300 290 50 cm /I4 Do Q"
        " /M gs q 260 0 0 280 200 300 cm /I12 Do Q q 270 0 0 260 20 320 cm /I5 Do Q q 400 0 0 200 150 10 cm /I13 Do Q",
    };
    pdf p = {0};
    texto nombres = {0}, c = {0}, encima = {0};
    for (int i = 0; i < IMAGENES; i++) poner(&nombres, " /I%d %d 0 R", i, 3 + 2 * PAGINAS + i);
    for (int i = 0; i < FOTOS; i++) poner(&c, "q 200 0 0 150 %d %d cm /I%d Do Q ", i % 3 * 200, i / 3 * 150, i);
    /* doce translúcidas, cada una encima de las de antes, y una de color entre medias; y una reducida 40 veces, que no va a la lista: antes de
     * pintarla se pintan sus filas de lo que hay, unas de muestras y otras de celdas (bp_bg1_vaciar_filas) */
    for (int i = 0; i < FOTOS; i++) poner(&encima, "/H gs q %d 0 0 280 %d %d cm /I%d Do Q %s", i % 2 ? -300 : 300, i % 2 ? 310 + 20 * i : 10 + 20 * i, 5 + 25 * i, i, i == 5 ? "q 350 0 0 260 120 150 cm /I12 Do Q " : i == 3 || i == 8 ? "q 60 0 0 60 170 210 cm /I11 Do Q " : "");
    anadir(&nombres, "", 1);
    anadir(&c, "", 1);
    anadir(&encima, "", 1);
    pdf_arbol(&p, PAGINAS, 3, 2);
    for (int i = 0; i < PAGINAS; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 600] /Contents %d 0 R /Resources << /ExtGState << /H << /ca 0.6 >> /M << /BM /Multiply >> >>"
                       " /XObject <<%s >> >> >>", 4 + 2 * i, (char *)nombres.b);
        pdf_contenido(&p, i == 0 ? (char *)c.b : i == 1 ? (char *)encima.b : mezcla[i - 2]);
    }
    for (int i = 0; i < FOTOS; i++) jpeg_corto(&p, 4000, (uint8_t)(3 + i));
    foto(&p, 1700, 1100, 3, 5u, "/ColorSpace /DeviceRGB");
    foto(&p, 1300, 900, 3, 6u, "/ColorSpace /DeviceRGB /Decode [1 0 0.2 0.9 0 1]");
    foto(&p, 640, 480, 3, 7u, "/ColorSpace /DeviceRGB");
    foto(&p, 2100, 1500, 1, 8u, "/ColorSpace [/Indexed /DeviceRGB 3 <FF2000 00A0FF 104010 F0F0F0>]");
    foto(&p, 1500, 1500, 4, 9u, "/ColorSpace /DeviceCMYK");
    foto(&p, 1450, 1050, 1, 10u, "/ColorSpace /DeviceGray");
    foto(&p, 1700, 1700, 3, 11u, "/ColorSpace /DeviceRGB");
    foto(&p, 1300, 1300, 3, 12u, "/ColorSpace /DeviceRGB");
    free(c.b);
    free(encima.b);
    free(nombres.b);
    pdf_acabar(&p);
    return p;
}

/* La página i por ventanas de 1000 x 300, que van por la lista: con 4 hilos lo mismo que con uno y, si entera, que en la página px. */
static void ventanas(const pdf *p, int i, const uint8_t *px, bool entera) {
    enum { ALTO = 300 };
    const size_t n = (size_t)LADO * ALTO * 4u;
    uint8_t *v[2] = {(uint8_t *)malloc(n), (uint8_t *)malloc(n)};
    if (!v[0] || !v[1]) exit(2);
    for (int y = 0; y + ALTO <= LADO; y += 175) {
        for (int k = 0; k < 2; k++) {
            bp_render_opts o = {0};
            o.num_threads = k ? 4 : 1;
            o.use_viewport = 1;
            o.vx1 = 1.0;
            o.vy0 = (double)y / LADO;
            o.vy1 = (double)(y + ALTO) / LADO;
            bp_doc *d = pdf_abrir(p);
            COMPROBAR(bp_render_page(d, i, LADO, ALTO, &o, v[k]) == 0, "página %d: no dibuja la ventana %d", i + 1, y);
            bp_close(d);
        }
        COMPROBAR(memcmp(v[0], v[1], n) == 0, "página %d, ventana %d: con 4 hilos no sale lo mismo que con uno", i + 1, y);
        COMPROBAR(!entera || memcmp(v[1], px + (size_t)y * LADO * 4u, n) == 0, "página %d, ventana %d: no sale lo que en la página", i + 1, y);
    }
    free(v[0]);
    free(v[1]);
}

int main(void) {
    const size_t n = (size_t)LADO * LADO * 4u, era = bp_ld_copias_max;
    pdf p = documento();
    uint8_t *px = (uint8_t *)malloc(n), *otra = (uint8_t *)malloc(n);
    if (!px || !otra) exit(2);
    /* Doce grises de 4.000 x 4.000 en 333 x 250: 183 MiB de muestras; con una entera, la que se lee y las celdas, menos de 60. Lo primero: el
     * pico es el de todo el proceso. */
    memset(px, 0, n);
    const double antes = pico_mib();
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, LADO, LADO, 4, px);
    bp_close(d);
    const double mas = pico_mib() - antes;
    printf("doce fotos: %.0f MiB\n", mas);
    COMPROBAR(mas < 110.0, "doce fotos de 4000 x 4000 en una página piden %.0f MiB", mas);
    /* Otra vez, con el documento abierto: desde la segunda se guardan, y las que se quitan para guardar otras también sueltan sus muestras. */
    d = pdf_abrir(&p);
    dibujar(d, 0, LADO / 8, LADO / 8, 4, otra);
    dibujar(d, 0, LADO, LADO, 4, otra);
    bp_close(d);
    const double vuelta = pico_mib() - antes;
    printf("doce fotos otra vez: %.0f MiB\n", vuelta);
    COMPROBAR(vuelta < 230.0, "al volver a dibujar doce fotos de 4000 x 4000 se piden %.0f MiB", vuelta);
    COMPROBAR(memcmp(px, otra, n) == 0, "al volver a dibujar doce fotos no sale lo mismo");
    for (int i = 0; i < PAGINAS; i++) {
        d = pdf_abrir(&p);
        memset(px, 0, n);
        dibujar(d, i, LADO, LADO, 1, px);
        bp_close(d);
        for (int k = 0; k < 6; k++) {
            const int hilos = 2 << k % 3;
            bp_ld_copias_max = k < 3 ? era : (size_t)20 << 20;
            d = pdf_abrir(&p);
            memset(otra, 0, n);
            dibujar(d, i, LADO, LADO, hilos, otra);
            bp_close(d);
            COMPROBAR(memcmp(px, otra, n) == 0, "página %d: con %d hilos%s no sale lo mismo que con uno", i + 1, hilos, k < 3 ? "" : " y poco sitio");
        }
        bp_ld_copias_max = era;
        ventanas(&p, i, px, i != PAGINAS - 1); /* con los recortes de la última, dos píxeles cambian un nivel, también sin la lista */
    }
#if defined(SIN_CELDAS)
    for (int k = 1; k <= 4; k *= 4) { /* sin memoria para las celdas, cada foto sigue con sus muestras */
        d = pdf_abrir(&p);
        memset(otra, 0, n);
        if (k == 4) desde = 1498000, hasta = 1517000, negar = 1; /* 333 o 334 por 250 a 252; un JPEG gris se lee en RGB */
        dibujar(d, 0, LADO, LADO, k, k == 1 ? px : otra);
        desde = hasta = 0;
        bp_close(d);
    }
    COMPROBAR(vistas > 0, "ninguna reserva de celdas ha fallado");
    COMPROBAR(memcmp(px, otra, n) == 0, "sin memoria para las celdas no sale lo mismo");
    static const struct { size_t desde, hasta; const char *cual; } nunca[] = {
        {18000000, 18100000, "poco reducida"}, {2880000, 2930000, "que se repite"}}; /* 1000 x 1000 y 400 x 400, en RGB */
    for (int k = 0; k < 2; k++) {
        vistas = negar = 0;
        d = pdf_abrir(&p);
        desde = nunca[k].desde;
        hasta = nunca[k].hasta;
        dibujar(d, PAGINAS - 2, LADO, LADO, 4, otra);
        desde = hasta = 0;
        bp_close(d);
        COMPROBAR(vistas == 0, "se suma una %s: %d reservas", nunca[k].cual, vistas);
    }
#endif
    free(px);
    free(otra);
    pdf_liberar(&p);
    return resultado("imagen_celdas");
}
