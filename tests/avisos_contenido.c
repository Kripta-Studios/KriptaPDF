/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los avisos entre los hilos que leen un /Contents en muchos flujos con texto (Kripta Studios). El que espera sitio puede
 * ayudar antes con el texto, y para eso suelta el cerrojo: si el aviso que esperaba llega entonces y no vuelve a mirarlo, duerme para
 * siempre y el dibujo no acaba. Para que ocurra a menudo, aquí el hilo que suelta un cerrojo, usa otro y vuelve al primero tarda
 * 20 ms en volver: en Linux se cuelga casi siempre; en macOS, muy pocas veces. También se comprueba que el dibujo sea el de un solo
 * hilo. Sale con 0 si todo va bien. */
#if !defined(_GNU_SOURCE)
#define _GNU_SOURCE 1
#endif
#include "prueba.h"
#include <pthread.h>
#include <zlib.h>

#if defined(__SANITIZE_THREAD__) || defined(__SANITIZE_ADDRESS__)
#define VIGILADA 1 /* cada dibujo cuesta varias veces más */
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer) || __has_feature(address_sanitizer)
#define VIGILADA 1
#endif
#endif
#if defined(_WIN32) || defined(__SANITIZE_THREAD__)
#define SIN_PAUSAS 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define SIN_PAUSAS 1
#endif
#endif
#ifdef VIGILADA
#define DIBUJOS 4
#else
#define DIBUJOS 20
#endif

#ifndef SIN_PAUSAS
#include <dlfcn.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>
typedef int (*con_cerrojo)(pthread_mutex_t *);
static con_cerrojo coger, soltar;
static volatile int pausas;
static _Thread_local bool principal; /* el que repite el contenido */
static _Thread_local const void *sueltos[2]; /* los dos últimos cerrojos que ha soltado este hilo; el último, el 1 */
__attribute__((constructor)) static void buscar(void) {
    *(void **)&coger = dlsym(RTLD_NEXT, "pthread_mutex_lock");
    *(void **)&soltar = dlsym(RTLD_NEXT, "pthread_mutex_unlock");
}
int pthread_mutex_unlock(pthread_mutex_t *m) {
    if (!soltar) buscar();
    sueltos[0] = sueltos[1];
    sueltos[1] = m;
    return soltar(m);
}
int pthread_mutex_lock(pthread_mutex_t *m) {
    if (!coger) buscar();
    if (pausas && !principal && sueltos[0] == m && sueltos[1] != m) nanosleep(&(struct timespec){0, 20000000}, NULL);
    return coger(m);
}
static void colgado(int sin_uso) {
    (void)sin_uso;
    static const char aviso[] = "FALLO: el dibujo no acaba\navisos_contenido: FALLA\n";
    if (write(2, aviso, sizeof(aviso) - 1) < 0) _exit(2);
    _exit(1);
}
#endif

enum { LADO = 200, FLUJOS = 24, PX = LADO * LADO * 4 };

static unsigned azar(unsigned *s) { return (*s = *s * 1103515245u + 12345u) >> 16; }

/* n bytes: rótulos entre comentarios que no se comprimen. Las bandas, sin las que no se adelanta texto, piden 16 MiB comprimidos. */
static void meter(pdf *p, size_t n, unsigned s) {
    texto d = {0};
    while (d.n < n) {
        for (int k = 0; k < 40; k++) {
            const unsigned x = azar(&s) % LADO, y = azar(&s) % LADO, c = azar(&s) % 10;
            poner(&d, "BT /F 8 Tf 1 0 0 1 %u %u Tm (Kripta %u) Tj ET\n", x, y, c);
        }
        hacer_sitio(&d, 3001);
        d.b[d.n++] = '%';
        for (int k = 0; k < 3000; k++) d.b[d.n++] = (char)(33 + azar(&s) % 94);
        d.b[d.n++] = '\n';
    }
    uLongf m = compressBound((uLong)d.n);
    Bytef *z = (Bytef *)malloc(m);
    if (!z || compress2(z, &m, (const Bytef *)d.b, (uLong)d.n, 1) != Z_OK) exit(2);
    pdf_flujo(p, (const char *)z, m, "/Filter /FlateDecode");
    free(z);
    free(d.b);
}

int main(void) {
    static uint8_t uno[PX], px[PX];
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    texto lista = {0};
    for (int i = 0; i < FLUJOS; i++) poner(&lista, "%d 0 R ", 4 + i);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents [%s] /Resources << /Font << /F << /Type /Font"
                   " /Subtype /Type1 /BaseFont /Helvetica >> >> >> >>", LADO, LADO, lista.b);
    unsigned s = 101;
    for (int i = 0; i < FLUJOS; i++) {
        const size_t n = azar(&s) % 3 == 0 ? 200000 + azar(&s) * 10 : 1000000 + azar(&s) * 20;
        meter(&p, n, s + (unsigned)i);
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, LADO, LADO, 1, uno);
#ifndef SIN_PAUSAS
    signal(SIGALRM, colgado);
    principal = true;
    pausas = 1;
#endif
    for (int i = 0; i < DIBUJOS; i++) {
#ifndef SIN_PAUSAS
        alarm(240);
#endif
        dibujar(d, 0, LADO, LADO, 8, px);
        COMPROBAR(memcmp(px, uno, PX) == 0, "el dibujo %d con 8 hilos no es el de uno", i + 1);
    }
#ifndef SIN_PAUSAS
    alarm(0);
    pausas = 0;
#endif
    bp_close(d);
    pdf_liberar(&p);
    free(lista.b);
    return resultado("avisos_contenido");
}
