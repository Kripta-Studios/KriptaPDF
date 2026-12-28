/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de cerrar dos documentos a la vez en un proceso que aún no ha usado el malloc de glibc (Kripta Studios): es lo que pasa con ASan o
 * con otro gestor de memoria. bp_close llama a malloc_trim, y glibc se prepara en la primera llamada sin esperar a los demás hilos: el
 * segundo encontraba sus listas a medias y el proceso se caía. Solo cuenta la primera vez de cada proceso, así que se repite en muchos. Sin
 * saneadores, el malloc de glibc ya está listo y pasa también sin el arreglo. Sale con 0 si va bien. */
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include <pthread.h>
#if defined(__linux__)
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "prueba.h"

enum { HILOS = 2, PROCESOS = 100 };

static pdf documento;
static int han_llegado;

static void *cerrar(void *arg) {
    __atomic_fetch_add(&han_llegado, 1, __ATOMIC_RELAXED);
    while (__atomic_load_n(&han_llegado, __ATOMIC_RELAXED) < HILOS) {}
    bp_close((bp_doc *)arg);
    return NULL;
}

/* Abre HILOS documentos y los cierra a la vez; devuelve si se han abierto y cerrado todos. */
static bool una_vez(void) {
    bp_doc *d[HILOS];
    pthread_t h[HILOS];
    char error[256];
    han_llegado = 0;
    for (int k = 0; k < HILOS; k++) {
        d[k] = bp_open_memory((const uint8_t *)documento.t.b, documento.t.n, error, sizeof(error));
        if (!d[k]) return false;
    }
    for (int k = 0; k < HILOS; k++) {
        if (pthread_create(&h[k], NULL, cerrar, d[k])) exit(2);
    }
    for (int k = 0; k < HILOS; k++) pthread_join(h[k], NULL);
    return true;
}

int main(void) {
    pdf_objeto(&documento, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&documento, "<< /Type /Pages /Count 1 /Kids [3 0 R] >>");
    pdf_objeto(&documento, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 64 64] /Resources << >> >>");
    pdf_acabar(&documento);
#if defined(__linux__)
    int caen = 0;
    for (int i = 0; i < PROCESOS; i++) {
        const pid_t p = fork();
        if (p < 0) exit(2);
        if (p == 0) _exit(una_vez() ? 0 : 3);
        int estado = 0;
        if (waitpid(p, &estado, 0) != p) exit(2);
        caen += !WIFEXITED(estado) || WEXITSTATUS(estado) != 0;
    }
    COMPROBAR(caen == 0, "%d de %d procesos no cierran bien dos documentos a la vez", caen, PROCESOS);
#else
    for (int i = 0; i < PROCESOS; i++) COMPROBAR(una_vez(), "vuelta %d: no se abre el documento", i);
#endif
    pdf_liberar(&documento);
    return resultado("cerrar_a_la_vez");
}
