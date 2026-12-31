/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prioridad de los hilos del motor (Kripta Studios). En macOS cada hilo tiene una clase QoS, y pthread_create no pasa la del
 * que llama: si la aplicación dibuja en un hilo con prioridad alta, los nuestros nacerían con la normal y, con la máquina
 * ocupada, harían esperar al suyo. Aquí la heredan. Lo contrario también cuenta: una miniatura que se dibuja en segundo
 * plano no debe quitar núcleos a lo que mira el usuario. Solo cambia dónde y cuándo corren los hilos, no qué calculan. En
 * los demás sistemas no hace nada: en Linux el hilo nuevo ya hereda la política y la prioridad.
 *
 * bp_render_page dibuja con la clase «lo ha pedido el usuario y espera el resultado» (USER_INITIATED) si quien llama tiene la
 * normal, que es no haber dicho nada: con la máquina ocupada, con la normal una página enorme tardaba diez veces más, y una
 * corriente, el doble. Nunca pasa de ahí, no toca la de quien ha elegido otra (una de segundo plano, tampoco) y se deshace al
 * acabar. */
#pragma once

#include <pthread.h>
#include "sistema/kripta_reserva.h" /* bp_hilo_lanzar */

#if defined(__APPLE__)
#include <pthread/qos.h>
static inline int bp_hilo_clase(void) { return (int)qos_class_self(); }
/* Pone la clase en el hilo que llama. La de un hilo sin clase (QOS_CLASS_UNSPECIFIED) no se puede poner: se queda como está. */
static inline void bp_hilo_poner_clase(int clase) { (void)pthread_set_qos_class_self_np((qos_class_t)clase, 0); }
/* Lo de arriba: bp_hilo_subir al empezar y bp_hilo_volver, con lo que ha devuelto, al acabar. */
typedef struct bp_hilo_antes {
    qos_class_t clase; /* QOS_CLASS_UNSPECIFIED: no se ha tocado */
    int relativa;
} bp_hilo_antes;
static inline bp_hilo_antes bp_hilo_subir(void) {
    bp_hilo_antes a = {QOS_CLASS_UNSPECIFIED, 0};
    if (pthread_get_qos_class_np(pthread_self(), &a.clase, &a.relativa) != 0 || a.clase != QOS_CLASS_DEFAULT ||
        pthread_set_qos_class_self_np(QOS_CLASS_USER_INITIATED, 0) != 0) {
        a.clase = QOS_CLASS_UNSPECIFIED;
    }
    return a;
}
static inline void bp_hilo_volver(bp_hilo_antes a) {
    if (a.clase != QOS_CLASS_UNSPECIFIED) (void)pthread_set_qos_class_self_np(a.clase, a.relativa);
}
/* Para un hilo nuestro que ayuda con un trabajo largo y se puede retrasar: va detrás de los demás de su clase. Con más hilos que
 * núcleos, si no, puede parar durante milisegundos al que tiene lo que esperan todos. */
static inline void bp_hilo_ir_detras(void) { (void)pthread_set_qos_class_self_np(qos_class_self(), -10); }
/* pthread_create con la clase del que llama. attr: NULL o los atributos que pide el sitio. */
static inline int bp_hilo_crear(pthread_t *th, pthread_attr_t *attr, void *(*fn)(void *), void *arg) {
    pthread_attr_t propio, *a = attr ? attr : &propio;
    if (attr == NULL && pthread_attr_init(&propio) != 0) return bp_hilo_lanzar(th, NULL, fn, arg);
    (void)pthread_attr_set_qos_class_np(a, qos_class_self(), 0);
    int rc = bp_hilo_lanzar(th, a, fn, arg);
    if (attr == NULL) pthread_attr_destroy(&propio);
    return rc;
}
/* KP16: clase «interactiva» para el hilo que compila una función grande y para los que hacen trozos. Sin ella el planificador
 * les da menos núcleos rápidos. Los del grupo persistente vuelven en el reparto siguiente a la de quien lo pide. */
static inline void kp16_qos_alta(void) {
    if (qos_class_self() != QOS_CLASS_USER_INTERACTIVE) pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
}
#else
static inline int bp_hilo_clase(void) { return 0; }
static inline void bp_hilo_poner_clase(int clase) { (void)clase; }
typedef int bp_hilo_antes;
static inline bp_hilo_antes bp_hilo_subir(void) { return 0; }
static inline void bp_hilo_volver(bp_hilo_antes a) { (void)a; }
static inline void bp_hilo_ir_detras(void) {}
static inline int bp_hilo_crear(pthread_t *th, pthread_attr_t *attr, void *(*fn)(void *), void *arg) {
    return bp_hilo_lanzar(th, attr, fn, arg);
}
static inline void kp16_qos_alta(void) {}
#endif
