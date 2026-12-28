/* SPDX-License-Identifier: AGPL-3.0-only */
/* Una página no se queda a medias sin decirlo cuando falta memoria para un plano (Kripta Studios): grupos, máscaras suaves, patrones,
 * sombreados, relleno y trazo juntos con opacidad, capas ocultas, recortes e imágenes giradas o repetidas. Falla una reserva, o todas desde una, mientras se dibuja: primero, de las del tamaño de un plano; después, de todas (letras, trazados, mallas y lo demás). Si bp_render_page da 0 y
 * bp_render_incomplete también, el dibujo es el de siempre (sin guardar una textura en 8 bits, a dos niveles como mucho). Con varios hilos,
 * una sola que falle no se nota: la página se repite con uno. Después, ya con memoria, el mismo documento la dibuja bien. Como en sin_memoria.c, solo con glibc y sin los analizadores. Sale con 0 si todo va bien. */
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define ANALIZADOR 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define ANALIZADOR 1
#endif
#endif

#include "prueba.h"

#if defined(__GLIBC__) && !defined(ANALIZADOR)
#include <errno.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

void *__libc_malloc(size_t n);
void *__libc_calloc(size_t a, size_t b);
void *__libc_realloc(void *p, size_t n);

enum { LADO = 150, GRANDE = LADO * LADO };

static int activo, cuenta, cual, seguidas;
static size_t minimo = GRANDE;

static bool falla(size_t n) {
    if (n < minimo || !__atomic_load_n(&activo, __ATOMIC_RELAXED)) return false;
    const int i = __atomic_fetch_add(&cuenta, 1, __ATOMIC_RELAXED);
    if (i != cual && !(seguidas && i > cual)) return false;
    errno = ENOMEM;
    return true;
}

void *malloc(size_t n) { return falla(n) ? NULL : __libc_malloc(n); }
void *calloc(size_t a, size_t b) { return falla(b && a > SIZE_MAX / b ? SIZE_MAX : a * b) ? NULL : __libc_calloc(a, b); }
void *realloc(void *p, size_t n) { return falla(n) ? NULL : __libc_realloc(p, n); }

/* Los relojes que mira el motor: el de pared avanza pared segundos cada vez que se le pregunta, y el de la CPU del proceso, cpu; si es
 * negativo, no se sabe. Así da igual lo cargada que esté la máquina: con cuatro hilos, cada página tarda 4 x pared. */
static int pared = 1, cpu;
int clock_gettime(clockid_t c, struct timespec *t) {
    static long pasado[2];
    if (c != CLOCK_MONOTONIC && c != CLOCK_PROCESS_CPUTIME_ID) return (int)syscall(SYS_clock_gettime, c, t);
    const int paso = c == CLOCK_MONOTONIC ? pared : cpu;
    if (paso < 0) {
        errno = EINVAL;
        return -1;
    }
    t->tv_sec = 1000 + __atomic_add_fetch(&pasado[c == CLOCK_MONOTONIC], paso, __ATOMIC_RELAXED);
    t->tv_nsec = 0;
    return 0;
}

static const char *const PAGINAS[] = {
    "0.2 0.6 0.9 rg 0 0 100 60 re f /G Do /H Do", /* un grupo aislado y otro que no */
    "0.9 0.8 0.1 rg 0 0 100 50 re f /K Do",       /* knockout */
    "/M gs 1 0 0 rg 5 5 90 90 re f 0 0 1 RG 7 w 10 10 m 90 80 l S /F Do /N gs 0 g 0 0 9 9 re f", /* máscara suave */
    "q 20 15 60 70 re W n /M gs /G Do Q q 10 10 70 70 re W n /M gs /S sh Q",
    "/Pattern cs /P scn 10 10 80 80 re f /Pattern CS /P SCN 6 w 5 95 m 95 5 l S /M gs 0 0 60 60 re f",
    "/A gs 1 0 0 rg 0 0.4 0 RG 9 w 20 20 60 60 re B /S sh",
    "/OC /L BDC 1 0 0 rg 0 0 100 90 re f q 0 0 1 rg 9 9 50 50 re f Q EMC 0 0.5 0 rg 10 10 30 30 re f", /* una capa oculta */
    "q /OC /L BDC 1 0 0 rg 0 0 100 90 re f Q 0 0 1 rg 9 9 50 50 re f EMC 0 0.5 0 rg 10 10 30 30 re f", /* el Q cierra su q dentro */
    "10 10 m 90 20 l 60 90 l h W n 5 40 m 95 45 l 50 5 l h W n 1 0 0 rg 0 0 100 100 re f /S sh",
    "10 10 m 90 20 l 60 90 l h W n q 60 20 -20 60 25 10 cm /I Do Q",
    "q 60 20 -20 60 25 10 cm 0 0 1 1 re W n /I Do Q",
    "BT /T 24 Tf 5 60 Td (Kripta) Tj 0 -30 Td (letras) Tj ET 2 w [5 3] 0 d 5 5 m 20 90 80 -40 95 95 c S",
    "/Y sh",
    "/H Do", "/O Do", /* grupos no aislados sobre la página en blanco, el segundo con bordes de recorte */
    "/A gs /V Do", "/A gs /W Do", /* y sobre nada */
    /* la misma imagen a trozos: la de la máscara, sola y por turnos con la otra */
    "q 0 0 50 50 re W n 90 0 0 90 5 5 cm /J Do Q q 50 0 50 50 re W n 90 0 0 90 5 5 cm /J Do Q q 0 50 50 50 re W n 90 0 0 90 5 5 cm /J Do Q "
    "q 50 50 50 50 re W n 90 0 0 90 5 5 cm /J Do Q",
    "q 0 0 50 50 re W n 90 0 0 90 5 5 cm /I Do Q q 50 0 50 50 re W n 90 0 0 90 5 5 cm /J Do Q q 0 50 50 50 re W n 90 0 0 90 5 5 cm /I Do Q "
    "q 50 50 50 50 re W n 90 0 0 90 5 5 cm /J Do Q",
    "/R gs 1 0 0 rg 5 5 90 90 re f /U gs 0 0 1 rg 20 0 50 60 re f", /* la misma máscara, con otra dentro, desde dos diccionarios */
};
enum { N = sizeof(PAGINAS) / sizeof(PAGINAS[0]) };

static void formulario(pdf *p, const char *grupo, const char *contenido) {
    pdf_flujo(p, contenido, strlen(contenido), "/Type /XObject /Subtype /Form /BBox [0 0 100 100] %s /Resources 3 0 R", grupo);
}

static void hacer(pdf *p) {
    const int n0 = 18;
    texto k = {0};
    for (int i = 0; i < N; i++) poner(&k, " %d 0 R", n0 + 2 * i);
    pdf_objeto(p, "%s", "<< /Type /Catalog /Pages 2 0 R /OCProperties << /OCGs [12 0 R] /D << /OFF [12 0 R] >> >> >>");
    pdf_objeto(p, "<< /Type /Pages /Count %d /Kids [%s ] >>", N, k.b);
    free(k.b);
    pdf_objeto(p, "<< /Properties << /L 12 0 R >> /XObject << /G 4 0 R /H 5 0 R /K 6 0 R /F 7 0 R /I 13 0 R /V 14 0 R /O 15 0 R /W 16 0 R /J %d 0 R >> /Pattern << /P 9 0 R >> /Shading << /S 10 0 R /Y %d 0 R >> /Font << /T << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> >> "
                  "/ExtGState << /M << /SMask << /S /Luminosity /G 8 0 R >> >> /N << /SMask /None >> /A << /ca 0.5 /CA 0.5 >> /X << /BM /Multiply /ca 0.7 >> "
                  "/R << /SMask << /S /Luminosity /G 17 0 R >> >> /U << /SMask << /S /Luminosity /G 17 0 R >> >> >> >>", n0 + 2 * N + 1, n0 + 2 * N);
    static const char dentro[] = "/X gs 1 0 0 rg 10 10 60 60 re f 0 0.7 0.3 rg 40 30 55 60 re f";
    formulario(p, "/Group << /S /Transparency /I true >>", dentro);
    formulario(p, "/Group << /S /Transparency >>", dentro);
    formulario(p, "/Group << /S /Transparency /K true >>", dentro);
    formulario(p, "", "0 0.5 0 rg 20 0 30 100 re f 0 0 50 40 re f");
    formulario(p, "/Group << /S /Transparency /CS /DeviceGray >>", "1 g 0 0 100 100 re f 0.4 g 30 0 40 100 re f");
    static const char celda[] = "/X gs 0.8 0 0.8 rg 0 0 5 9 re f 0 0.6 1 rg 3 2 6 5 re f";
    pdf_flujo(p, celda, strlen(celda), "%s", "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 9 9] /XStep 10 /YStep 10 /Resources 3 0 R");
    pdf_objeto(p, "<< /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 100 0] /Extend [true true] /Function 11 0 R >>");
    pdf_objeto(p, "<< /FunctionType 2 /Domain [0 1] /C0 [1 1 0] /C1 [0 0 1] /N 1 >>");
    pdf_objeto(p, "<< /Type /OCG /Name (oculta) >>");
    uint8_t rgb[40 * 40 * 3];
    for (int i = 0; i < (int)sizeof(rgb); i++) rgb[i] = (uint8_t)(i * 7 % 200);
    pdf_flujo(p, rgb, sizeof(rgb), "/Type /XObject /Subtype /Image /Width 40 /Height 40 /ColorSpace /DeviceRGB /BitsPerComponent 8");
    formulario(p, "/Group << /S /Transparency /I true >>", "/H Do");
    formulario(p, "/Group << /S /Transparency >>", "10 10 m 90 20 l 60 90 l h W n /X gs 1 0 0 rg 0 0 100 60 re f 0 0.7 0.3 rg 40 30 55 60 re f");
    formulario(p, "/Group << /S /Transparency /I true >>", "/O Do");
    formulario(p, "/Group << /S /Transparency /CS /DeviceGray >>", "/M gs 0.9 g 0 0 100 70 re f 0.6 g 20 40 50 50 re f");
    for (int i = 0; i < N; i++) {
        pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents %d 0 R /Resources 3 0 R >>", n0 + 2 * i + 1);
        pdf_contenido(p, PAGINAS[i]);
    }
    static const uint8_t malla[] = {0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 255, 0, 0, 128, 255, 0, 0, 255, 0, 255, 255, 255, 255, 0};
    pdf_flujo(p, malla, sizeof(malla), "/ShadingType 4 /ColorSpace /DeviceRGB /BitsPerCoordinate 8 /BitsPerComponent 8 /BitsPerFlag 8 /Decode [0 100 0 100 0 1 0 1 0 1]");
    pdf_flujo(p, rgb, sizeof(rgb), "/Type /XObject /Subtype /Image /Width 40 /Height 40 /ColorSpace /DeviceRGB /BitsPerComponent 8 /SMask %d 0 R", n0 + 2 * N + 2);
    pdf_flujo(p, rgb, 40 * 40, "/Type /XObject /Subtype /Image /Width 40 /Height 40 /ColorSpace /DeviceGray /BitsPerComponent 8");
    pdf_acabar(p);
}

static bool igual(const uint8_t *a, const uint8_t *b) {
    for (int i = 0; i < LADO * LADO * 4; i++) {
        if (abs(a[i] - b[i]) > 2) return false;
    }
    return true;
}

static int dibuja(bp_doc *d, int pagina, int hilos, uint8_t *px) {
    bp_render_opts o = {0};
    o.num_threads = hilos;
    return bp_render_page(d, pagina, LADO, LADO, &o, px);
}

/* La página se repite con un hilo si no es cara: que haya tardado por esperar no cuenta, salvo que sea mucho, y si la CPU no se sabe manda el reloj. */
static void cuando_se_repite(void) {
    static const struct { int pared, cpu; bool repite; } R[] = {{0, 0, true}, {0, 3, true}, {1, 0, true}, {1, 2, true}, {1, 3, false}, {1, -1, false}, {6, 0, false}};
    static uint8_t px[LADO * LADO * 4];
    enum { PAGINA = 4 };
    pdf p = {0};
    hacer(&p);
    minimo = GRANDE;
    seguidas = 0;
    for (size_t k = 0; k < sizeof(R) / sizeof(R[0]); k++) {
        pared = R[k].pared;
        cpu = R[k].cpu;
        int avisan = 0, fallan = 0;
        for (cual = 0;; cual++) {
            bp_doc *d = pdf_abrir(&p);
            cuenta = 0;
            __atomic_store_n(&activo, 1, __ATOMIC_RELAXED);
            (void)dibuja(d, PAGINA, 4, px);
            __atomic_store_n(&activo, 0, __ATOMIC_RELAXED);
            const bool ya = cuenta <= cual;
            fallan += !ya;
            avisan += bp_render_incomplete() != 0;
            bp_close(d);
            if (ya) break;
        }
        COMPROBAR(R[k].repite ? avisan == 0 : avisan > 0, "%d s de reloj y %d de CPU: avisan %d de %d, y la página %s repetirse", 4 * pared, cpu, avisan, fallan,
                  R[k].repite ? "tenía que" : "no tenía que");
    }
    pared = 1;
    cpu = 0;
    pdf_liberar(&p);
}

/* Lo que una página no pudo cargar no lo hereda la siguiente, aunque el objeto de su fuente se llame casi como una cara del sistema: falla
 * la lectura del programa, el objeto 1024, y después se dibuja otra página con Helvetica. */
static void seguidas_con_otra_fuente(void) {
    static uint8_t bueno[LADO * LADO * 4], px[LADO * LADO * 4];
    static const uint8_t ceros[3000];
    enum { PROGRAMA = 1024 };
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Count 2 /Kids [3 0 R 4 0 R] /MediaBox [0 0 100 100] >>");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /Contents 5 0 R /Resources << /Font << /T << /Type /Font /Subtype /TrueType /BaseFont /Rara "
                   "/FirstChar 65 /LastChar 65 /Widths [500] /FontDescriptor << /Type /FontDescriptor /FontName /Rara /Flags 34 /FontFile2 %d 0 R >> >> >> >> >>", PROGRAMA);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /Contents 5 0 R /Resources << /Font << /T << /Type /Font /Subtype /Type1 /BaseFont /Helvetica >> >> >> >>");
    pdf_contenido(&p, "BT /T 60 Tf 20 20 Td (A) Tj ET");
    while (p.n < PROGRAMA - 1) pdf_objeto(&p, "null");
    pdf_flujo(&p, ceros, sizeof(ceros), "/Length1 %d", (int)sizeof(ceros));
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    COMPROBAR(dibuja(d, 1, 1, bueno) == 0, "con memoria, la página de Helvetica no se dibuja");
    bp_close(d);
    minimo = 1;
    for (int vuelta = 0; vuelta < 4; vuelta++) { /* la que falla lleva un número par en una vuelta e impar en la otra: se dibujan de dos en dos.
                                                  * Con seguidas tampoco hay memoria para apuntar qué falló: el choque solo se ve cuando falla una */
        seguidas = vuelta / 2;
        if (vuelta > 0) {
            d = pdf_abrir(&p);
            (void)dibuja(d, 0, 1, px);
            bp_close(d);
        }
        for (cual = 0;; cual++) {
            d = pdf_abrir(&p);
            cuenta = 0;
            __atomic_store_n(&activo, 1, __ATOMIC_RELAXED);
            (void)dibuja(d, 0, 1, px);
            __atomic_store_n(&activo, 0, __ATOMIC_RELAXED);
            const bool ya = cuenta <= cual;
            COMPROBAR(dibuja(d, 1, 1, px) == 0 && !bp_render_incomplete() && igual(px, bueno),
                      "vuelta %d: a la página de antes le faltó memoria en la reserva %d, y la de Helvetica no sale como siempre", vuelta, cual);
            bp_close(d);
            if (ya) break;
        }
    }
    pdf_liberar(&p);
}

/* Si no se puede abrir ningún fichero más, la cara del sistema no es que no esté: se dice, y cuando se puede sale la de siempre. */
static void sin_descriptores(void) {
    static uint8_t bueno[LADO * LADO * 4], px[LADO * LADO * 4];
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /Resources << /Font << /T << /Type /Font /Subtype /Type1 "
                   "/BaseFont /Helvetica >> >> >> >>");
    pdf_contenido(&p, "BT /T 60 Tf 10 20 Td (Rg) Tj ET");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    COMPROBAR(dibuja(d, 0, 1, bueno) == 0, "con descriptores, la página de Helvetica no se dibuja");
    bp_close(d);
    struct rlimit antes, nada;
    COMPROBAR(getrlimit(RLIMIT_NOFILE, &antes) == 0, "getrlimit");
    for (int hilos = 1; hilos <= 4; hilos += 3) {
        d = pdf_abrir(&p);
        nada = antes;
        nada.rlim_cur = 0;
        COMPROBAR(setrlimit(RLIMIT_NOFILE, &nada) == 0, "setrlimit");
        const int r = dibuja(d, 0, hilos, px);
        const bool falto = bp_render_incomplete() != 0;
        COMPROBAR(setrlimit(RLIMIT_NOFILE, &antes) == 0, "setrlimit");
        COMPROBAR(falto || (r == 0 && igual(px, bueno)), "sin descriptores, %d hilos: da %d, no sale igual y no lo dice", hilos, r);
        COMPROBAR(dibuja(d, 0, hilos, px) == 0 && !bp_render_incomplete() && igual(px, bueno), "ya con descriptores, %d hilos: no sale como siempre", hilos);
        bp_close(d);
    }
    pdf_liberar(&p);
}

int main(void) {
    static uint8_t bueno[LADO * LADO * 4], px[LADO * LADO * 4];
    pdf p = {0};
    hacer(&p);
    int casos = 0, errores = 0, dudosos = 0;
    for (int g = 0; g < 2 * N; g++) {
        minimo = g < N ? GRANDE : 1;
        const int pag = g % N;
        bp_doc *d = pdf_abrir(&p);
        COMPROBAR(dibuja(d, pag, 1, bueno) == 0, "con memoria, la página %d no se dibuja", pag);
        bp_close(d);
        for (int hilos = 1; hilos <= 4; hilos += 3) {
            for (seguidas = 0; seguidas < 2; seguidas++) {
                for (cual = 0;; cual += minimo == 1 ? 1 + cual / 40 : 1) { /* las pequeñas son miles: cada vez más espaciadas */
                    d = pdf_abrir(&p);
                    cuenta = 0;
                    memset(px, 7, sizeof(px));
                    __atomic_store_n(&activo, 1, __ATOMIC_RELAXED);
                    const int r = dibuja(d, pag, hilos, px);
                    __atomic_store_n(&activo, 0, __ATOMIC_RELAXED);
                    const bool ya = cuenta <= cual;
                    casos++;
                    errores += r != 0;
                    const bool falto = bp_render_incomplete() != 0;
                    dudosos += r == 0 && falto;
                    COMPROBAR(falto || (r == 0 && igual(px, bueno)), "página %d, reservas de %zu o más, %d hilos, falla la reserva %d%s: da %d, no sale igual y no lo dice", pag,
                              minimo, hilos, cual, seguidas ? " y las que siguen" : "", r);
                    COMPROBAR(!falto || hilos == 1 || seguidas, "página %d, reservas de %zu o más, %d hilos, falla solo la reserva %d: se nota", pag, minimo, hilos, cual);
                    COMPROBAR(dibuja(d, pag, hilos, px) == 0 && !bp_render_incomplete() && igual(px, bueno),
                              "página %d, reservas de %zu o más, %d hilos, falló la reserva %d%s: ya con memoria, no sale como siempre", pag, minimo, hilos, cual,
                              seguidas ? " y las que siguen" : "");
                    bp_close(d);
                    if (ya) break;
                }
            }
        }
    }
    pdf_liberar(&p);
    cuando_se_repite();
    seguidas_con_otra_fuente();
    sin_descriptores();
    printf("%d casos; %d dan error y %d avisan\n", casos, errores, dudosos);
    return resultado("dibujo_sin_memoria");
}
#else
int main(void) {
    puts("dibujo_sin_memoria: sin glibc o con un analizador no se prueba");
    return 0;
}
#endif
