/* SPDX-License-Identifier: AGPL-3.0-only */
/* Con un tope de memoria virtual (ulimit -v), un PDF pequeño se abre y se dibuja mientras quede sitio de verdad (Kripta Studios). El motor
 * pedía a glibc 64 MiB de más cada vez que crecía, y para abrir, 640 KiB de pila aunque la que ya había bastara. Cada caso, en un proceso
 * aparte, con el tope puesto desde antes de abrir: con muy poco sitio solo se abre; con más, también se dibuja. Con objetos de 200 niveles
 * y sin sitio para la pila puede dar error, y no caer. Solo en Linux y sin los analizadores. */
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define ANALIZADOR 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define ANALIZADOR 1
#endif
#endif

#include "prueba.h"

#if defined(__linux__) && defined(__GLIBC__) && !defined(ANALIZADOR)
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

enum { LADO = 200 };

static bool topar(int kib) {
    long paginas = 0;
    FILE *f = fopen("/proc/self/statm", "r");
    if (!f) return false;
    const bool leido = fscanf(f, "%ld", &paginas) == 1;
    fclose(f);
    struct rlimit r;
    if (!leido || getrlimit(RLIMIT_AS, &r) != 0) return false;
    r.rlim_cur = (rlim_t)paginas * (rlim_t)sysconf(_SC_PAGESIZE) + ((rlim_t)kib << 10);
    return setrlimit(RLIMIT_AS, &r) == 0;
}

/* 0, bien; 1, no se abre; 2, el dibujo da error; 3, sale otro; 4, no se ha podido poner el tope; 5, no tiene su página */
static int hijo(const pdf *p, const uint8_t *bueno, int kib, bool dibuja) {
    static uint8_t px[LADO * LADO * 4];
    char err[128] = "";
    if (!topar(kib)) return 4;
    bp_doc *d = bp_open_memory((const uint8_t *)p->t.b, p->t.n, err, sizeof(err));
    if (!d) return 1;
    if (bp_page_count(d) != 1) return 5;
    if (!dibuja) return 0;
    bp_render_opts o = {0};
    o.num_threads = 1;
    if (bp_render_page(d, 0, LADO, LADO, &o, px) != 0) return 2;
    return memcmp(px, bueno, sizeof(px)) == 0 ? 0 : 3;
}

static int salida(const pdf *p, const uint8_t *bueno, int kib, bool dibuja) {
    int st = -1;
    const pid_t q = fork();
    if (q == 0) _exit(hijo(p, bueno, kib, dibuja));
    waitpid(q, &st, 0);
    return WIFEXITED(st) ? WEXITSTATUS(st) : -WTERMSIG(st);
}

static void hacer(pdf *p, int niveles) {
    pdf_objeto(p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(p, "<< /Type /Pages /Count 1 /Kids [3 0 R] >>");
    texto t = {0};
    poner(&t, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R /PieceInfo ");
    for (int i = 0; i < niveles; i++) poner(&t, "<< /A ");
    poner(&t, "null");
    for (int i = 0; i < niveles; i++) poner(&t, " >>");
    poner(&t, " >>");
    pdf_objeto(p, "%s", t.b);
    free(t.b);
    pdf_contenido(p, "1 0 0 rg 10 10 50 50 re f 0 0 1 RG 3 w 20 80 m 80 20 l S");
    for (int i = 0; i < 3000; i++) pdf_objeto(p, "<< /N %d >>", i);
    pdf_acabar(p);
}

int main(int argc, char **argv) {
    pdf p = {0}, hondo = {0};
    hacer(&p, 0);
    hacer(&hondo, 200);

    static uint8_t bueno[LADO * LADO * 4];
    int tubo[2];
    if (pipe(tubo) != 0) return 1;
    pid_t q = fork(); /* el bueno, también aparte: aquí el motor no se usa y no deja nada ajustado */
    if (q == 0) {
        bp_doc *d = bp_open_memory((const uint8_t *)p.t.b, p.t.n, NULL, 0);
        bp_render_opts o = {0};
        o.num_threads = 1;
        if (!d || bp_render_page(d, 0, LADO, LADO, &o, bueno) != 0) _exit(1);
        for (size_t i = 0; i < sizeof(bueno);) {
            const ssize_t n = write(tubo[1], bueno + i, sizeof(bueno) - i);
            if (n <= 0) _exit(1);
            i += (size_t)n;
        }
        _exit(0);
    }
    close(tubo[1]);
    size_t leido = 0;
    for (ssize_t n; leido < sizeof(bueno) && (n = read(tubo[0], bueno + leido, sizeof(bueno) - leido)) > 0;) leido += (size_t)n;
    int st = 1;
    waitpid(q, &st, 0);
    COMPROBAR(st == 0 && leido == sizeof(bueno), "sin tope, no se dibuja");

    if (argc > 1) { /* tope_virtual KIB...: qué sale con cada tope */
        for (int i = 1; i < argc; i++) {
            const int kib = atoi(argv[i]);
            printf("%d KiB: abrir %d, dibujar %d, hondo %d\n", kib, salida(&p, bueno, kib, false), salida(&p, bueno, kib, true), salida(&hondo, bueno, kib, false));
        }
        return 0;
    }
    static const int ABRIR[] = {128, 512, 1024, 4096}, DIBUJAR[] = {8 << 10, 24 << 10, 48 << 10};
    for (int i = 0; i < 4; i++) {
        const int r = salida(&p, bueno, ABRIR[i], false);
        COMPROBAR(r == 0, "con %d KiB libres no se abre: sale %d", ABRIR[i], r);
    }
    for (int i = 0; i < 3; i++) {
        const int r = salida(&p, bueno, DIBUJAR[i], true);
        COMPROBAR(r == 0, "con %d KiB libres sale %d (1, no abre; 2, error al dibujar; 3, otro dibujo)", DIBUJAR[i], r);
    }
    for (int kib = 64; kib <= 2048; kib += 32) {
        const int r = salida(&hondo, bueno, kib, false);
        COMPROBAR(r == 0 || r == 1, "200 niveles, %d KiB libres: sale %d", kib, r);
    }
    return resultado("tope_virtual");
}
#else
int main(void) {
    puts("tope_virtual: sin glibc o con un analizador no se prueba");
    return 0;
}
#endif
