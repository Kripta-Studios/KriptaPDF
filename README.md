# KriptaPDF

KriptaPDF es una biblioteca en C11 para dibujar páginas completas o recortes en RGBA, extraer texto y buscarlo. Deriva de [kret-pdf-engine](README.kret-pdf-engine.md) y conserva su [interfaz en C](include/kret_pdf_engine.h).

## Uso

Se necesitan CMake 3.22 o posterior, un compilador de C11 y los archivos de desarrollo de zlib. Estas órdenes generan la biblioteca y ejecutan las pruebas desde la raíz del proyecto.

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure
```

| Plataforma | Qué cambia |
|---|---|
| macOS | bastan las herramientas de línea de órdenes de Xcode y CMake; zlib viene con ellas |
| Linux, x86-64 o ARM de 64 bits | GCC o Clang, y `zlib1g-dev` en Debian y Ubuntu |
| Windows de 64 bits | GCC de [mingw-w64](https://www.mingw-w64.org) con su zlib. No sirve el compilador de Visual Studio. Configura con `-G Ninja` |
| Android, arm64 | el NDK: `-DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 -DKRET_PDF_NATIVE_ARCH=OFF` |

En un proyecto con un ejecutable llamado `lector`, incluye `kret_pdf_engine.h` y añade estas líneas a CMake.

```cmake
add_subdirectory(KriptaPDF)
target_link_libraries(lector PRIVATE kret_pdf_engine::kret_pdf_engine)
```

`bp_version()` conserva el valor heredado `0.1.0`. `The_Return_of_the_King` es la última edición etiquetada; `main` trae mejoras posteriores. Para distribuirla en otras máquinas, revisa `KRET_PDF_NATIVE_ARCH`, activa por defecto.

El motor reparte la página en franjas y puede preparar fuentes e imágenes en paralelo. `KRET_PDF_THREADS` admite de 1 a 64 hilos. `KRET_PDF_MEM_MB` ajusta presupuestos internos a partir de 8 MiB. El consumo total puede superarlos.

Para pedir una ventana, usa fracciones de la página girada desde la esquina superior izquierda. Para que la escala coincida, calcula el lado corto a la escala del largo. Si difiere del redondeado en menos de un píxel y más de 10⁻⁹ veces la medida redondeada, divide por el lado corto sin redondear. En los demás casos usa las dimensiones de salida de la página completa.

Comprueba el retorno de `bp_render_page` y llama a `bp_render_incomplete()` en el mismo hilo antes del siguiente dibujo. Si falta memoria, la página puede quedar parcial o simplificada. Algunos límites se alcanzan sin aviso.

## Estructura

| Carpeta | Contenido |
|---|---|
| `include/` | la API pública, `kret_pdf_engine.h` |
| `src/documento/` | leer el fichero: objetos, referencias cruzadas, cifrado, capas y reparación |
| `src/flujos/` | descomprimir: Flate, predictores y los demás filtros |
| `src/contenido/` | interpretar la página: órdenes, estado, formularios, grupos y anotaciones |
| `src/dibujo/` | rellenos, trazos, recortes y mezcla sobre los píxeles |
| `src/fuentes/` | programas de letra, CMap, medidas y texto |
| `src/imagen/` | imágenes: JBIG2, JPEG 2000, fax, filas y reducciones |
| `src/funciones/` | funciones del PDF y sombreados por fórmula |
| `src/patrones/` | mosaicos y mallas |
| `src/color/` | CMYK, color calibrado y perfiles ICC |
| `src/sistema/` | hilos, memoria, pila y lo propio de cada procesador |
| `src/windows/` | hilos y funciones matemáticas para Windows |
| `tests/` | las pruebas, repartidas por los mismos temas |
| `tools/` | los programas que generan las tablas y el que revisa las macros |
| `third_party/` | libdeflate y stb_image |

Las cabeceras que se quedan en la raíz de `src/` son comunes a todo el motor o las usa [KriptaView](https://github.com/Kripta-Studios/KriptaView). Los ficheros `.inc` son partes de un `.c` y se compilan con él.

## Pruebas

`ctest --test-dir build --output-on-failure` las pasa todas. Para una sola, `-R '^nombre$'`: `tests/<tema>/nombre.c` es la prueba `nombre`. Se compilan solo si KriptaPDF es el proyecto principal. `python3 tools/comprobar_macros.py` revisa que las macros de las fuentes estén en el perfil de compilación.

## Qué cambia en el dibujo

- Se ven anotaciones hasta la número 65.536 y formularios distintos anidados hasta 511 niveles.
- Si no hay memoria para procesar formularios muy profundos, la llamada devuelve un error y conserva lo que pudo dibujar.
- El lector agrupa aristas repetidas en recortes grandes y se salta los enlaces sin dibujo propio.
- Comprueba el final de las imágenes Flate en línea para que un `EI` entre los datos no las corte.
- Los hilos comparten una tabla de colores para fotos de cuatro tintas y pueden reducirlas por filas. Algunas mallas de parches se dibujan en franjas.
- De un JPEG cortado o con el final dañado se pinta lo que se ha podido leer.
- En las mallas de los tipos 6 y 7, dos parches vecinos siguen el mismo borde y ya no dejan ver el fondo entre ellos.
- El motor puede preparar formularios grandes por adelantado y descomprimir en paralelo las partes de una página.
- Miles de órdenes que guardan el mismo estado comparten una copia. Al cerrar una capa oculta se recuperan el color y el recorte de fuera.
- Los mosaicos pequeños toman el color de la parte visible. Si dos figuras se solapan y usan el mismo patrón, se calcula una sola vez por punto.
- En grupos de borrado (`knockout`), la silueta de mosaicos y letras Type 3 se calcula aparte de la opacidad, y cada objeto se compone solo en su caja. Las ventanas comparten la escala de la página para calcular el coste. Antes, con dieciséis objetos del tamaño de la página, el grupo se pintaba como uno corriente. El tope de ahora está en los límites.
- Las rayas muy finas rellenas con `f*` ya no suelen desaparecer según dónde caigan dentro del píxel. Tampoco desaparecen las que tocan el borde de un recorte rectangular. Quedan excepciones, en los límites.
- Una página sale igual con cualquier número de hilos en los PDF de prueba donde antes cambiaba, y una máscara suave grande ya no depende de lo dibujado antes.
- Los trazos, plantillas y rellenos con patrón bajo un recorte se parecen más entre una ventana y la página completa. Los mosaicos de menos de un píxel se pintan con la parte del píxel que cubren. Los recortes también, si no hay nada pintado al lado.
- Al pedir una página por ventanas se aprovecha lo ya leído en las anteriores, y tardan menos.
- El borde de una letra ya no sube a un píxel cuando el PDF pide menos. Antes tapaba los huecos de la letra pequeña cuando un programa simula la negrita así.
- Una letra TrueType dañada se omite en vez de pintarse a medias.
- Donde se pisan las letras de un mismo bloque de texto y alguna es translúcida, solo queda la última, salvo que el PDF pida otra cosa (`/TK false`). Solo en letras de contorno con color liso.
- Una línea de grosor 0 mide un píxel de la página también dentro de un formulario y con escala desigual o inclinada.
- En los mosaicos de celda muy estrecha y larga se ven las bandas, en vez de su color medio.
- Los blancos y comentarios de un contenido no gastan el tope de lo que se descomprime, 512 MiB o 32 veces lo que ocupa, sin pasar de 2 GiB en total.

Al superponer transparencias finas, el motor estima la mezcla punto a punto antes de promediar. A partir de cuatro niveles útiles, lo intenta con todos los grupos candidatos de la página o con ninguno. Comprueba geometría, muestras y coste. Supone que los detalles de las capas son independientes y puede perder coincidencias locales. El fractal, el infinito y el ovillo tardan más. Fuera de la arena no hemos encontrado un documento real que use esta vía.

El oráculo hace ahora las cuentas en el mismo orden que la referencia de la arena, copiado de ella, y deja de promediar los puntos que dependen del redondeo. Así se parece más a esa referencia, pero se aleja del dibujo exacto. En seis sorteos, al preparar `The_Return_of_the_King` (diciembre de 2026), quedó entre un 25 y un 29 % más lejos de él. El error medio pasó de 1,00 a 1,27 niveles. Cuando se pueden separar los ejes, se lleva el centro del píxel a la página y luego al sombreado.

El ovillo usa el presupuesto entero de los rellenos muy densos. Conserva más detalle que al reducirlo a un cuarto y tarda más que en `235fad5`.

## Límites conocidos

- Con `3 Tr` el texto Type 3 es invisible, según [ISO 32000-1:2008, §9.3.6 y tabla 106](https://opensource.adobe.com/dc-acrobat-sdk-docs/standards/pdfstandards/pdf/PDF32000_2008.pdf#page=254). PDFKit lo muestra.
- Un objeto comprimido de más de 8 MiB de texto que supera 512 MiB al analizarlo se trata como nulo. El límite es por objeto. Doce objetos enormes consumieron entre 3 y 6 GB. Muchos objetos menores pueden sumar más.
- Con 63 o más estados ya abiertos, una capa oculta puede verse. Más allá de 48 niveles de formularios pueden faltar letras Type 3 y máscaras suaves. La mezcla de grupos profundos es aproximada.
- En los detalles finos empeoraron dos rosetas y una zona de `f_8_4` a 400 píxeles. En 6 de 96 anillos el error local aumentó hasta 16 niveles. Los 168 MiB previstos por grupo son una estimación.
- Los recortes con muchas rayas finas tardan más. Una raya de entre un cuarto de píxel y uno puede salir más gruesa. Los de entre 1 y 6 píxeles aún pierden precisión en el borde.
- Una raya de menos de un píxel puede faltar si se rellena y se traza a la vez o si se usa `f*` con más de 1.000 rectángulos.
- Una raya muy fina que cae justo fuera de un recorte rectangular puede verse tenue si el trazado tiene más figuras.
- Una raya de puntos hecha con imágenes de menos de un píxel y medio transparentes puede no verse a algunos tamaños.
- Las letras Type 3 y las rellenas con un mosaico o un sombreado aún se oscurecen donde se pisan si son translúcidas.
- El tope de los grupos de borrado es por página, y cada objeto gasta como si ocupara el grupo entero, por pequeño que sea. Si ocupa la página, a partir de unos 250 objetos se pinta como uno corriente, y una ventana puede salir distinta de la página. Con cientos de objetos grandes tarda más: algunos PDF fabricados gastan hasta el doble de instrucciones que en `235fad5`.
- Una línea de grosor 0 que cruza la celda de un mosaico de hasta 8 píxeles de ancho y más de 4.096 de largo sale entre 1,1 y 3,9 veces más gruesa.
- Si antes del `BT` se ponen `/AIS true` y una máscara suave con opacidad 1, y dentro un `gs` solo pone `/AIS false`, una letra opaca no se quita de debajo de la siguiente: se mezclan.
- En mosaicos más pequeños que un píxel pueden fallar el color y la opacidad. Las cadenas largas con muchos rellenos pueden tardar más.
- Un JPEG con marcas de reinicio puede perder el resto de la imagen si falta una marca o hay un byte cambiado.
- Una malla muy grande puede quedar cortada, con aviso. Unir los bordes cuesta más tiempo, sobre todo en mallas muy onduladas. Un formulario puede perder el color heredado sin aviso. Una ventana puede diferir de la página completa.
- Los campos sin apariencia pueden perder todo el valor si falta una letra. Las notas pueden mostrar un recuadro. Para superponer valores en el visor, usa `bp_hide_field_values`. Si falla una reserva de memoria al usar Helvetica sin incrustar, el defecto puede persistir hasta cerrar el proceso.

## Agradecimientos

A no0bie, autor de [kret-pdf-engine](https://github.com/no0bie/kret-pdf-engine), la base de este motor. También a los autores de Quijote 2, GraimitoPDF, libdeflate, stb_image, fontTools, ReportLab, las fuentes URW, los CMap y la lista de glifos de Adobe, Compact ICC Profiles, musl, glibc y PDF Arena, de los que lleva código o datos, y a los de otros lectores de PDF Arena que han dado ideas. [NOTICE](NOTICE) detalla qué sale de cada uno.

## Licencia

[AGPL-3.0-only](LICENSE), como kret-pdf-engine. Incluye código de Quijote 2, GraimitoPDF y libdeflate (MIT), stb_image (MIT o dominio público), fuentes URW (AGPL-3.0 con excepción), la Adobe Glyph List y los CMap de Adobe (BSD de 3 cláusulas), tablas de fontTools (MIT), tablas de codificación de ReportLab (BSD de 3 cláusulas) y datos de Compact ICC Profiles (CC0). En Windows se añaden funciones matemáticas de Arm tomadas de musl (MIT), de glibc (LGPL 2.1 o posterior) y de fdlibm (Sun Microsystems, licencia permisiva). El orden de las cuentas del oráculo sale de la referencia de PDF Arena (MIT). Conserva [NOTICE](NOTICE), [LICENSES](LICENSES) y [COPYING.libdeflate](COPYING.libdeflate).
