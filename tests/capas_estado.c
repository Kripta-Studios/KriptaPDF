/* SPDX-License-Identifier: AGPL-3.0-only */
/* El estado de las capas (Kripta Studios; ISO 32000-1, 8.11): la intención de cada grupo y de la configuración (8.11.2.3),
 * los estados automáticos de /AS para ver (8.11.4.4) y las pertenencias que ocultan con todos los grupos encendidos
 * (tabla 99). Cada contenido, contra el mismo sin lo que se oculta. */
#include "pares.h"

#define FONDO "1 0.8 0 rg 0 0 100 100 re f 0 0 0.6 rg 5 5 20 90 re f "
#define EN(x, c) "/OC /" c " BDC 0 0.4 0.2 rg " x " 10 10 70 re f EMC "
#define SE_VE(x) "0 0.4 0.2 rg " x " 10 10 70 re f "

#define FORMA "/Type /XObject /Subtype /Form /BBox [0 0 100 100] "

int main(void) {
    static const par_objeto objetos[] = {
        {"/Type /OCG /Name (a)", NULL},
        {"/Type /OCG /Name (b) /Intent /Design /Usage << /View << /ViewState /OFF >> >>", NULL},
        {"/Type /OCG /Name (c) /Intent [/Design /View] /Usage << /View << /ViewState /ON >> /Print << /PrintState /OFF >> >>", NULL},
        {"/Type /OCMD /OCGs [3 0 R 4 0 R] /P /AllOff", NULL},
        {"/Type /OCMD /OCGs 5 0 R /P /AnyOff", NULL},
        {"/Type /OCMD /VE [/Not 3 0 R]", NULL},
        {"/Type /OCMD /OCGs [4 0 R] /P /AllOff", NULL},
        {FORMA "/Resources << /Properties << /Z 8 0 R >> >>", SE_VE("30") EN("50", "Z") SE_VE("70")},
        {FORMA "/OC 6 0 R", SE_VE("50")},
        {"/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 50 50] /XStep 50 /YStep 50"
         " /Resources << /Properties << /Z 6 0 R >> >>", "0 0.4 0.2 rg 5 5 20 40 re f /OC /Z BDC 30 5 10 40 re f EMC"},
    };
    static const char recursos[] = "/Properties << /A 3 0 R /B 4 0 R /C 5 0 R >> /XObject << /F 10 0 R /G 11 0 R >>";
    static const char pertenencias[] = "/Properties << /A 3 0 R /AllOff 6 0 R /AnyOff 7 0 R /Not 8 0 R >> /XObject << /F 10 0 R /G 11 0 R >>"
                                       " /Pattern << /P 12 0 R >>";
    const int no = (int)(sizeof(objetos) / sizeof(objetos[0]));

    /* sin nada apagado: solo ocultan las pertenencias */
    pares_catalogo = "/OCProperties << /OCGs [3 0 R 4 0 R 5 0 R] /D << >> >>";
    char *la = pares_largo("1 1 m 2 2 l n ", FONDO SE_VE("30"));
    char *lb = pares_largo("1 1 m 2 2 l n ", FONDO EN("30", "A") EN("50", "Not"));
    const par todas[] = {
        {"AllOff", FONDO SE_VE("30"), FONDO EN("30", "A") EN("50", "AllOff"), 100, 0},
        {"AnyOff", FONDO SE_VE("30"), FONDO EN("30", "A") EN("50", "AnyOff"), 100, 0},
        {"Not", FONDO SE_VE("30"), FONDO EN("30", "A") EN("50", "Not"), 100, 0},
        {"en largo", la, lb, 100, 0},
    };
    pares_correr("todas encendidas", pertenencias, objetos, no, todas, 4);
    free(la);
    free(lb);
    /* que lo vea un formulario o una celda, y no la página */
    const par dentro[] = {
        {"en un formulario", FONDO SE_VE("30") SE_VE("70"), FONDO "/F Do", 100, 0},
        {"un formulario con /OC", FONDO SE_VE("30"), FONDO SE_VE("30") "/G Do", 100, 0},
    };
    pares_correr("dentro de un formulario", "/XObject << /F 10 0 R /G 11 0 R >>", objetos, no, dentro, 2);
    const par celda[] = {
        {"en una celda", FONDO "0 0.4 0.2 rg 5 5 20 40 re 55 5 20 40 re 5 55 20 40 re 55 55 20 40 re f",
         FONDO "/Pattern cs /P scn 0 0 100 100 re f", 100, 0},
    };
    pares_correr("en una celda", "/Pattern << /P 12 0 R >>", objetos, no, celda, 1);

    /* b es de diseño, y para ver no cuenta; c es de las dos cosas */
    pares_catalogo = "/OCProperties << /OCGs [3 0 R 4 0 R 5 0 R] /D << /OFF [4 0 R 5 0 R] >> >>";
    const par ver[] = {
        {"de otra intención", FONDO SE_VE("30") SE_VE("50"), FONDO EN("30", "A") EN("50", "B") EN("70", "C"), 100, 0},
        {"una pertenencia sin grupos que cuenten", FONDO SE_VE("30"), FONDO EN("30", "D"), 100, 0},
    };
    pares_correr("intención de ver", "/Properties << /A 3 0 R /B 4 0 R /C 5 0 R /D 9 0 R >>", objetos, no, ver, 2);
    pares_catalogo = "/OCProperties << /OCGs [3 0 R 4 0 R 5 0 R] /D << /Intent /Design /OFF [3 0 R 4 0 R] >> >>";
    const par disena[] = {{"diseño", FONDO SE_VE("30") SE_VE("70"), FONDO EN("30", "A") EN("50", "B") EN("70", "C"), 100, 0}};
    pares_correr("intención de diseñar", recursos, objetos, no, disena, 1);
    pares_catalogo = "/OCProperties << /OCGs [3 0 R 4 0 R 5 0 R] /D << /Intent [] /OFF [3 0 R 4 0 R 5 0 R] >> >>";
    const par ninguna[] = {{"ninguna", FONDO SE_VE("30") SE_VE("50") SE_VE("70"), FONDO EN("30", "A") EN("50", "B") EN("70", "C"), 100, 0}};
    pares_correr("sin intenciones", recursos, objetos, no, ninguna, 1);

    /* /AS: b se apaga y c se enciende; a, sin /Usage, se queda como estaba; el de imprimir no se mira */
    pares_catalogo = "/OCProperties << /OCGs [3 0 R 4 0 R 5 0 R] /D << /Intent [/View /Design] /OFF [5 0 R] /AS ["
                     "<< /Event /View /Category [/View] /OCGs [3 0 R 4 0 R 5 0 R] >> << /Event /Print /Category [/Print] /OCGs [5 0 R] >>] >> >>";
    const par automaticas[] = {{"automáticas", FONDO SE_VE("30") SE_VE("70"), FONDO EN("30", "A") EN("50", "B") EN("70", "C"), 100, 0}};
    pares_correr("estados automáticos", recursos, objetos, no, automaticas, 1);
    pares_catalogo = "/OCProperties << /OCGs [3 0 R 4 0 R 5 0 R] /D << /Intent /All /OFF [] /AS ["
                     "<< /Event /View /Category [/View /Print] /OCGs [5 0 R] >> << /Event /View /Category [/View] /OCGs [5 0 R] >>] >> >>";
    const par dudosas[] = {{"un apagado basta", FONDO SE_VE("30") SE_VE("50"), FONDO EN("30", "A") EN("50", "B") EN("70", "C"), 100, 0}};
    pares_correr("dos categorías", recursos, objetos, no, dudosas, 1);
    printf("capas_estado: %s\n", fallos ? "FALLA" : "ok");
    return fallos != 0;
}
