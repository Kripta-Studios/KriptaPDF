/* SPDX-License-Identifier: AGPL-3.0-only */
/* Sin cargador de POSIX en Windows: solo lo pide src/funciones/kripta_ps_gpu_metal.inc para buscar Metal, que aquí no existe, y sin él
 * la CPU lo hace todo, como en Linux. */
#ifndef KRIPTA_DLFCN_WINDOWS_H
#define KRIPTA_DLFCN_WINDOWS_H
#define RTLD_LAZY 0
#define RTLD_NOW 0
#define RTLD_LOCAL 0
#define RTLD_GLOBAL 0
static inline void *dlopen(const char *ruta, int modo) { (void)ruta; (void)modo; return (void *)0; }
static inline void *dlsym(void *h, const char *nombre) { (void)h; (void)nombre; return (void *)0; }
static inline int dlclose(void *h) { (void)h; return 0; }
#endif
