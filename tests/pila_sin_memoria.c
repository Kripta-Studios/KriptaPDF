/* SPDX-License-Identifier: AGPL-3.0-only */
/* Con la memoria virtual agotada no se cae (Kripta Studios): la pila del hilo principal de Linux crece según se usa, y con ulimit -v
 * puede no poder; y en un hilo con poca puede no haber para otro que tenga de sobra. Se abre un PDF, se deja un poco más de memoria de la
 * que ya se usa y se pide todo lo que se le puede pedir, un proceso por cada poco más. Puede dar error, pero no caer; y cuando sobra
 * memoria, sale bien. También con otro hilo del programa que gasta lo que queda y lo suelta, sin parar, mientras se dibuja. */
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define ANALIZADOR 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define ANALIZADOR 1
#endif
#endif

#include "prueba.h"

#if defined(__linux__) && !defined(ANALIZADOR)
#include <pthread.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

enum { NIVELES = 40, LADO = 100 };

static void acotar(long kb) {
    long pag = 0;
    FILE *f = fopen("/proc/self/statm", "r");
    if (!f || fscanf(f, "%ld", &pag) != 1) _exit(3);
    fclose(f);
    struct rlimit r;
    if (getrlimit(RLIMIT_AS, &r) != 0) _exit(3);
    r.rlim_cur = (rlim_t)pag * (rlim_t)sysconf(_SC_PAGESIZE) + (rlim_t)kb * 1024u;
    if (setrlimit(RLIMIT_AS, &r) != 0) _exit(3);
}

/* Lo que hace cada proceso; 0 si todo ha salido bien, 1 si algo da error. */
static int pedir_todo(const pdf *p, long kb, bool abierto, int hilos) {
    static uint8_t im[LADO * LADO * 4];
    char err[128];
    bp_doc *d = abierto ? bp_open_memory((const uint8_t *)p->t.b, p->t.n, err, sizeof(err)) : NULL;
    acotar(kb);
    if (!d && !(d = bp_open_memory((const uint8_t *)p->t.b, p->t.n, err, sizeof(err)))) return 1;
    bp_render_opts o = {0};
    o.num_threads = hilos;
    bp_page_box caja;
    bp_text_span *t = NULL;
    bp_search_hit *e = NULL;
    int n = 0, mal = 0;
    mal |= bp_page_info(d, 0, &caja);
    mal |= bp_render_page(d, 0, LADO, LADO, &o, im);
    if (bp_extract_text(d, 0, &t, &n) == 0) bp_free_text_spans(t, n);
    else mal = 1;
    if (bp_search_text(d, "a", &e, &n, 9) == 0) bp_free_search_hits(e);
    else mal = 1;
    bp_close(d);
    return mal != 0;
}

typedef struct { const pdf *p; long kb; bool abierto; int hilos, r; } pedido;
static void *pedir_en_hilo(void *arg) {
    pedido *q = arg;
    q->r = pedir_todo(q->p, q->kb, q->abierto, q->hilos);
    return NULL;
}
static int pedir(const pdf *p, long kb, int caso) {
    pedido q = {p, kb, (caso & 1) == 0, caso & 2 ? 4 : 1, 3};
    pthread_attr_t a;
    pthread_t h;
    if (caso < 4) return pedir_todo(q.p, q.kb, q.abierto, q.hilos);
    if (pthread_attr_init(&a) != 0 || pthread_attr_setstacksize(&a, (size_t)(caso < 8 ? 640 : 1024) << 10) != 0) return 3;
    if (pthread_create(&h, &a, pedir_en_hilo, &q) != 0) return 3;
    pthread_join(h, NULL);
    pthread_attr_destroy(&a);
    return q.r;
}

static void *gastar(void *arg) {
    enum { TROZO = 64 << 10, TROZOS = 256 };
    static void *t[TROZOS];
    for (;;) {
        int n = 0;
        while (n < TROZOS && (t[n] = mmap(NULL, TROZO, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0)) != MAP_FAILED) n++;
        while (n > 0) munmap(t[--n], TROZO);
    }
    return arg;
}
/* Con el documento abierto y el tope puesto, y el otro hilo gastando: 0 o 1, como pedir_todo. */
static int pedir_gastando(const pdf *p, long kb) {
    static uint8_t im[LADO * LADO * 4];
    char err[128];
    bp_doc *d = bp_open_memory((const uint8_t *)p->t.b, p->t.n, err, sizeof(err));
    if (!d) return 1;
    pthread_t h;
    if (pthread_create(&h, NULL, gastar, NULL) != 0) return 3;
    acotar(kb);
    bp_render_opts o = {0};
    o.num_threads = 1;
    return bp_render_page(d, 0, LADO, LADO, &o, im) != 0;
}

int main(void) {
    pdf p = {0};
    pdf_objeto(&p, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&p, "<< /Type /Pages /Count 1 /Kids [3 0 R] /MediaBox [0 0 100 100] >>");
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /Contents 4 0 R /Resources << /XObject << /F 5 0 R >> >> >>");
    pdf_contenido(&p, "0.9 0.8 0.7 rg 0 0 100 100 re f /F Do");
    for (int i = 0; i < NIVELES; i++) {
        char c[128];
        snprintf(c, sizeof(c), "0.%d 0 0.5 rg %d 10 30 60 re f %s", i % 10, i, i + 1 < NIVELES ? "/F Do" : "");
        pdf_flujo(&p, c, strlen(c), "/Type /XObject /Subtype /Form /BBox [0 0 100 100] %s /Resources << /XObject << /F %d 0 R >> >>",
                  i % 3 ? "" : "/Group << /S /Transparency >>", 6 + i);
    }
    pdf_acabar(&p);
    int bien = 0, error = 0;
    for (int caso = 0; caso < 12; caso++) { /* cuatro en el hilo principal y ocho en hilos con poca pila */
        for (long kb = 0; kb <= 12288; kb += caso >= 4 ? 1024 : kb < 1024 ? 64 : 512) {
            fflush(stdout);
            const pid_t h = fork();
            if (h == 0) _exit(pedir(&p, kb, caso));
            int e = 0;
            if (h < 0 || waitpid(h, &e, 0) != h) return 2;
            COMPROBAR(WIFEXITED(e) && WEXITSTATUS(e) <= 1, "caso %d, con %ld KB más: señal %d, salida %d", caso, kb,
                      WIFSIGNALED(e) ? WTERMSIG(e) : 0, WIFEXITED(e) ? WEXITSTATUS(e) : -1);
            bien += WIFEXITED(e) && WEXITSTATUS(e) == 0;
            error += WIFEXITED(e) && WEXITSTATUS(e) == 1;
        }
    }
    for (int i = 0; i < 200; i++) {
        fflush(stdout);
        const pid_t h = fork();
        if (h == 0) _exit(pedir_gastando(&p, 2048 + 64 * (i % 100)));
        int e = 0;
        if (h < 0 || waitpid(h, &e, 0) != h) return 2;
        COMPROBAR(WIFEXITED(e) && WEXITSTATUS(e) <= 1, "gastando otro hilo, vuelta %d: señal %d, salida %d", i, WIFSIGNALED(e) ? WTERMSIG(e) : 0,
                  WIFEXITED(e) ? WEXITSTATUS(e) : -1);
    }
    printf("pila_sin_memoria: %d bien y %d con error\n", bien, error);
    COMPROBAR(pedir(&p, 1 << 20, 3) == 0, "con 1 GB de más, da error");
    pdf_liberar(&p);
    return resultado("pila_sin_memoria");
}
#else
int main(void) {
    printf("pila_sin_memoria: no se puede probar aquí\n");
    return 0;
}
#endif
