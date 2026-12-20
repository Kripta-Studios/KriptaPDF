/* SPDX-License-Identifier: AGPL-3.0-only */
/* Q1_PSMEM (Kripta Studios, 2026-12-19). Obra derivada de Kret-PDF-Engine v0.1.0 (no0bie).
 * src/bp_ps.c lo incluye solo con KRIPTA_Q1_PSMEM. */
#ifndef KRIPTA_Q1_PS_INC
#define KRIPTA_Q1_PS_INC

#ifdef KRIPTA_Q1_PSMEM
/* Q1_PSMEM (Kripta Studios, 2026-12-19; contra_q2_q1/RESULTADO_Q1.md §3.2). Memoria del AST de
 * programas de tipo 4 grandes. En K0 la pila de trabajo (scr) crece por realloc doblando (cada
 * crecimiento estrena páginas y copia lo anterior) y, al cerrar el procedimiento raíz, sus nodos se
 * copian otra vez a un trozo nuevo de la arena: en un programa de 1,6 MB son ~8,7 MB de páginas
 * nuevas (fallos de página) para 2,4 MB de nodos. Aquí scr se reserva una vez como un trozo de la
 * arena con sitio para len + 2 nodos (cota segura: cada nodo apilado consume al menos un byte del
 * programa, así que ps_scr_push nunca necesita crecer; las páginas que no se tocan no cuestan), y
 * al cerrar el raíz ese trozo pasa a la arena tal cual (sus nodos son los del raíz, desde la
 * posición 0): sin copia. Los nodos, su orden y sus valores son los de K0; solo cambia dónde
 * viven. Solo con Q1_PSM_MIN_PROG <= len <= Q1_PSM_MAX_PROG y una scr vacía; si la reserva falla,
 * ruta de K0. */
#define Q1_PSM_MIN_PROG 65536u
#define Q1_PSM_MAX_PROG (8u * 1024u * 1024u)
typedef struct q1_psm_estado {
    int activo;
    ps_ast_chunk *trozo;   /* el de scr mientras no pase a la arena */
} q1_psm_estado;
static _Thread_local q1_psm_estado q1_psm;

/* En el '}' del procedimiento raíz (depth 0, base 0). true si ha entregado el trozo. */
static bool q1_psm_entregar(ps_ast_node *out_proc, ps_ast_arena *arena, ps_ast_scratch *scr) {
    ps_ast_chunk *t = q1_psm.trozo;
    if (!t || scr->items != t->data) return false;
    int count = scr->len;
    t->used = count;
    t->cap = count;          /* la arena no reparte nada más de este trozo */
    t->next = arena->head;
    arena->head = t;
    if (count > 0) {
        out_proc->u.proc.items = t->data;
        out_proc->u.proc.len = count;
    }
    q1_psm.trozo = NULL;
    scr->items = NULL;
    scr->len = 0;
    scr->cap = 0;
    return true;
}
#endif

#endif
