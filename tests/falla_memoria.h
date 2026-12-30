/* SPDX-License-Identifier: AGPL-3.0-only */
/* Para las pruebas de falta de memoria (Kripta Studios): con `activo`, la petición número `cual` de `menor` bytes o más no se concede, y
 * `cuenta` lleva las que van. Con glibc y macOS, y sin los analizadores, que traen sus propias reservas: si no, FALLA_MEMORIA es 0. */
#ifndef FALLA_MEMORIA_H
#define FALLA_MEMORIA_H
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define ANALIZADOR 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define ANALIZADOR 1
#endif
#endif

#include <stdbool.h>
#include <stdlib.h>

#if (defined(__GLIBC__) || defined(__APPLE__)) && !defined(ANALIZADOR)
#define FALLA_MEMORIA 1
#include <errno.h>
/* Los nombres van entre paréntesis porque son macros en kripta_reserva.h. */
#if defined(__APPLE__)
#include <malloc/malloc.h>
#define PEDIR(n) malloc_zone_malloc(malloc_default_zone(), n)
#define LIMPIO(a, b) malloc_zone_calloc(malloc_default_zone(), a, b)
#define OTRO(p, n) malloc_zone_realloc(malloc_default_zone(), p, n)
#else
void *__libc_malloc(size_t n);
void *__libc_calloc(size_t a, size_t b);
void *__libc_realloc(void *p, size_t n);
#define PEDIR(n) __libc_malloc(n)
#define LIMPIO(a, b) __libc_calloc(a, b)
#define OTRO(p, n) __libc_realloc(p, n)
#endif

static int activo, cuenta, cual, seguidas; /* con seguidas, tampoco las que van detrás */
static size_t menor = 64; /* las más chicas ni se cuentan */

static bool falla(size_t n) {
    if (!__atomic_load_n(&activo, __ATOMIC_RELAXED) || n < menor) return false;
    const int k = __atomic_fetch_add(&cuenta, 1, __ATOMIC_RELAXED);
    if (k != cual && !(seguidas && k > cual)) return false;
    errno = ENOMEM;
    return true;
}

void *(malloc)(size_t n) { return falla(n) ? NULL : PEDIR(n); }
void *(calloc)(size_t a, size_t b) { return falla(a * b) ? NULL : LIMPIO(a, b); }
void *(realloc)(void *p, size_t n) { return falla(n) ? NULL : OTRO(p, n); }
#else
#define FALLA_MEMORIA 0
#endif
#endif
