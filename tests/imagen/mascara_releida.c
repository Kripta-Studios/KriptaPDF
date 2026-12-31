/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de que una máscara suave no cambia porque su ExtGState se vuelva a leer (Kripta Studios). Cuatro objetos llevan la misma, que es
 * un grupo knockout y gasta de lo que la página tiene para ellos. Entre uno y otro se nombran mil estados más: en la caché de recursos no
 * caben, y el de la máscara se lee otra vez. Tiene que salir lo mismo que sin ellos, con 1 y con 8 hilos. Y dos máscaras
 * distintas con el mismo nombre, cada una en sus recursos, no se confunden. */
#include "pares.h"

enum { OTROS = 1000 };

int main(void) {
    static const char dibujo[] = "q 0.986 0.169 -0.169 0.986 4 -6 cm /K gs 0.3 0.65 0.8 rg 49 73 57 32 re f Q\n",
                      grupo[] = "/T gs 0.5 0.2 0.05 rg 5 12 80 70 re f 0.9 0.8 0.2 rg 20 5 60 85 re f 0.1 0.7 0.9 rg 10 30 85 40 re f 0.7 0.9 0.4 rg 0 10 95 75 re f";
    static const par_objeto objetos[] = {
        {"/Type /XObject /Subtype /Form /BBox [-3 1 98 93] /Matrix [0.9885 0.1513 -0.1513 0.9885 4 -4] /Group << /S /Transparency /CS /DeviceRGB /K true >>"
         " /Resources << /ExtGState << /T << /ca 0.787 >> >> >>", grupo}, /* 3 */
        {"/Type /ExtGState /SMask << /Type /Mask /S /Luminosity /G 3 0 R >>", NULL}, /* 4 */
        {"/Type /ExtGState /LW 1", NULL}, /* 5 */
        {"/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Group << /S /Transparency /CS /DeviceGray >>", "0.9 g 0 0 40 100 re f 0.4 g 40 0 60 100 re f"}, /* 6 */
        /* 7 a 10: el mismo nombre con otra máscara, escrito en los recursos de cada formulario; y lo mismo con nombres distintos */
#define HOJA(nombre, m) {"/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << /ExtGState << /" nombre \
                         " << /SMask << /Type /Mask /S /Luminosity /G " m " 0 R >> >> >> >>", \
                         "/" nombre " gs 0.8 0.1 0.2 rg 5 5 60 80 re f 0.1 0.2 0.7 rg 30 40 65 50 re f"}
        HOJA("K", "3"), HOJA("K", "6"), HOJA("KA", "3"), HOJA("KB", "6"),
    };
    texto recursos = {0}, seguidos = {0}, entre = {0};
    poner(&recursos, "/ExtGState << /K 4 0 R");
    for (int i = 0; i < OTROS; i++) poner(&recursos, " /E%d 5 0 R", i);
    poner(&recursos, " /D << /SMask << /Type /Mask /S /Luminosity /G 6 0 R >> >> /D2 << /SMask << /Type /Mask /S /Luminosity /G 3 0 R >> >> >>"
                     " /XObject << /F7 7 0 R /F8 8 0 R /F9 9 0 R /F10 10 0 R >>");
    texto sueltos = {0}, mezcla = {0}; /* dos directos y uno citado, por turno, con y sin estados entre medias */
    for (int k = 0; k < 2; k++) {
        for (int j = 0; j < 3; j++) {
            static const char *const n[3] = {"D", "K", "D2"};
            for (int v = 0; v < 2; v++) poner(v ? &mezcla : &sueltos, "q /%s gs 0.%d 0.3 0.6 rg %d %d 45 30 re f Q\n", n[j], 2 + 3 * j, 5 + 20 * j, 8 + 35 * k + 7 * j);
            for (int i = 0; i < OTROS; i++) poner(&mezcla, "/E%d gs\n", i);
        }
    }
    for (int k = 0; k < 4; k++) {
        poner(&seguidos, "%s", dibujo);
        poner(&entre, "%s", dibujo);
        for (int i = 0; i < OTROS; i++) poner(&entre, "/E%d gs\n", i);
    }
    const par pares[] = {{"cuatro veces la misma, con mil estados entre medias", seguidos.b, entre.b, 1000, 0},
                         {"lo mismo, en pequeño", seguidos.b, entre.b, 300, 0},
                         {"dos formularios con el mismo nombre y otra máscara", "/F7 Do 0.7 0 0 0.7 25 5 cm /F8 Do", "/F9 Do 0.7 0 0 0.7 25 5 cm /F10 Do", 300, 0},
                         {"tres máscaras por turno, dos escritas en los recursos", sueltos.b, mezcla.b, 300, 0}};
    pares_correr("mascara_releida", recursos.b, objetos, (int)(sizeof(objetos) / sizeof(objetos[0])), pares, (int)(sizeof(pares) / sizeof(pares[0])));
    free(recursos.b);
    free(seguidos.b);
    free(entre.b);
    free(sueltos.b);
    free(mezcla.b);
    return fallos != 0;
}
