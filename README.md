# KriptaPDF

**Versión «The Return of the King».**

Motor de renderizado de PDF en C11, de Kripta Studios, preparado para [PDF Arena](https://github.com/devruso-php-caca/pdf-arena).

**KriptaPDF es una obra derivada de [kret-pdf-engine](https://github.com/no0bie/kret-pdf-engine), de no0bie.** El mérito de la base (parser, filtros, intérprete de contenidos, rasterizador y compilador de funciones PostScript) es de su autor. Nuestro trabajo son las capas de rendimiento y exactitud que se añaden encima, más algunas piezas adaptadas de una versión posterior de kret-pdf-engine. Todo se detalla en [NOTICE](NOTICE). Se distribuye bajo la misma licencia, **AGPL-3.0-only** ([LICENSE](LICENSE)).

El README original de kret-pdf-engine, con la arquitectura del motor y la API en C, está en [README.kret-pdf-engine.md](README.kret-pdf-engine.md) (su apartado «With Make» no aplica aquí: KriptaPDF se compila solo con CMake). Los nombres internos (`kret_pdf_engine`, `bp_*`) se mantienen para no romper la API ni los adaptadores.

## Qué añade

Todas las aportaciones van detrás de macros `KRIPTA_*`. Se activan por plataforma en un único sitio, [`src/kripta_profile.h`](src/kripta_profile.h), que también resume qué hace cada una: en Mac arm64 (la build de Arena) y en Linux x86_64 y arm64, todas; en el resto, ninguna de esas. Los puntos de menos de un píxel (PUNTOS) van en todas. Con `-DKRIPTA_BASELINE` se compila el comportamiento de kret-pdf-engine v0.1.0. Entre ellas:

- detección de ciclos exacta, por igualdad de bits, en las funciones PostScript tipo 4, sin tolerancias;
- núcleos NEON con reducción perezosa para recurrencias modulares con clave;
- rasterizador por acumulación de área para trazados con muchísimos bordes activos, que se activa solo por coste;
- recorte por franjas, árbol de páginas indexado al abrir, object streams por adelantado y libdeflate 1.24 incluida;
- comprobaciones de límites en el JIT, los espacios de color indexados y las filas PNG.
- lista de dibujo por franjas: la página se anota primero y se pinta repartida en franjas pequeñas entre los hilos, con el mismo resultado bit a bit (zoom y desplazamiento mucho más rápidos);
- fuentes incrustadas con un lector propio de TrueType, CFF/Type 2, Type 1 y Type0/CID (sin FreeType ni stb_truetype), y una sola ruta para todo el texto;
- más cobertura de ISO 32000: fuentes Type3, imágenes en línea, CCITTFax (Grupos 3 y 4), JBIG2 y JPEG 2000 (descodificadores propios), contenido opcional, sombreados de malla 4, 6 y 7, máscaras de imagen (`/SMask`, `/Mask`), `/Decode` en JPEG y apariencias de anotaciones (`/AP /N`).

### Novedades de «The Return of the King»

- dibujo entre hilos: imágenes, trazos, texto, formularios, grupos, mosaicos y lo que va dentro de un recorte se anotan y se pintan por franjas, también en las páginas con modos de fusión o anotaciones. Los topes de trabajo se gastan casi siempre como con un solo hilo; las excepciones están en los fallos conocidos;
- ventanas: al pedir un trozo de la página, los formularios, los patrones, las imágenes y los recortes se deciden con la página entera, para que el trozo salga como en ella;
- volver a una página: la textura de un formulario sirve también para otras páginas del documento; las imágenes que se repiten se descodifican una vez, y las letras Type 3, una vez por documento;
- primera página: las fuentes y las imágenes se preparan en otros hilos mientras se empieza a dibujar; JPEG, JPEG 2000, JBIG2, CCITTFax, el cifrado AES y los CMap cuestan menos, y un JPEG o un JPEG 2000 grande se reparte entre los hilos;
- varias páginas a la vez del mismo documento: cada una lleva sus propios topes de trabajo, y vaciar las cachés no suelta lo que otra está usando;
- imágenes: las giradas o sesgadas llevan en el borde la cobertura de cada píxel, sin que asome nada entre las tiras o baldosas de una imagen partida; en las de paleta y las plantillas, cada píxel es la media de las muestras que pisa; las rayas hechas con imágenes de menos de un píxel se ven caigan donde caigan; y los perfiles ICC de RGB con tablas dan su color;
- rellenos y trazos: donde se pisan letras de sentidos opuestos hay tinta; entre dos cuadriláteros oblicuos, opacos y seguidos que comparten un lado no asoma el fondo; y en un trazo ancho no cuentan los puntos que no se notan;
- formularios y grupos: si el borde de un formulario va suave o a escalones ya no depende de la página en que se dibujó primero, y en los grupos que funden formularios cada muestra lee el área que cubre;
- fuentes: las TrueType simbólicas toman la letra del código, también con `/Differences`; el japonés, el chino y el coreano sin incrustar se dibujan con la cara del sistema que tiene esas letras, también en vertical; y las TrueType que montan sus letras con instrucciones las ejecutan, con el trabajo acotado;
- estabilidad: más trabajo y memoria en proporción a los datos en guiones, mosaicos, recortes, lecturas repetidas, árboles de páginas, flujos sin final y JPEG progresivos; un object stream cortado no se da por entero; y si falta memoria a mitad de una fuente, una tabla o una máscara, lo que queda a medias no se guarda para las páginas siguientes;
- plataformas: Windows x86-64; en x86-64 y en arm64, las rutas se eligen al ejecutar según la CPU.

### Fallos conocidos de «The Return of the King»

Salvo donde se dice, solo los hemos visto en PDF fabricados para buscar fallos.

Corregido después de la primera publicación (`6c4319c`): con un recorte girado, un formulario sin grupo que se pinta por capas podía perder objetos o salir distinto de una vez a otra y, con menos de 1 GB de memoria, cerrar el programa.

- **muchos formularios anidados de colores distintos:** un PDF así puede tardar varios minutos por página, contra alrededor de un segundo en la versión anterior; en uno de los medidos, de 0,7 a 49 segundos. Ocurre con un solo hilo. Con varios hilos ocurre también si se dibuja con menos de 512×512 píxeles en total, como en las miniaturas; si el contenido de la página ocupa 4 MiB o más; o si el tope de memoria es menor de 192 MB, caso en el que la versión anterior ya tardaba 15 segundos o más. El tiempo crece con las veces que se repite el dibujo, y no se puede cancelar a mitad. Fuera de esos casos, con cuatro hilos o más no llega a eso, pero algunos de estos PDF siguen siendo unas tres veces más lentos la primera vez: de 17 a 59 segundos en uno, con la máquina cargada. El número de hilos se elige con `num_threads` o con `KRET_PDF_THREADS`;
- **miles de colores o de formularios distintos:** si un formulario se repite con miles de colores, la página es más lenta que en la versión anterior también con varios hilos: de 1-2 a 10-13 segundos en los PDF medidos. Con miles de formularios distintos en una página pasa igual: con cuatro hilos, unas cinco veces más lenta (de 2,5-2,9 a 12-14 segundos con 9.000);
- **volver a una página:** si reúne cientos de formularios, volver a ella puede costar lo mismo que la primera vez; en la versión anterior era casi inmediato. Pasa en PDF reales: lo hemos visto en dos artículos científicos; con cuatro hilos, uno pasa de 0,01 a 0,6 segundos y el otro, de menos de 0,01 a 0,3;
- **el orden de las páginas:** en PDF con más de 512 texturas de formularios, o con unos 250 formularios dentro de otros, una página puede salir distinta según cuáles se hayan dibujado antes. La diferencia puede verse. Es menos frecuente que en la versión anterior, pero hay algún PDF que antes salía siempre igual y ahora no;
- **líneas finas en formularios:** en páginas con más de unos 250 formularios repetidos, los de líneas finas pueden salir más borrosos que en la versión anterior. Visto en 16 de 192 PDF fabricados para esta prueba, a 400 píxeles; en ninguno real por ahora;
- **uno o varios hilos:** las páginas que agotan el presupuesto de trabajo de los grupos de transparencia pueden salir distintas con un hilo que con varios. Lo hemos visto en un PDF de las pruebas de PDF.js, que sale mejor con varios, a partir de 1000 píxeles;
- **sin memoria libre:** algunos PDF con muchos niveles anidados cierran el programa si no queda memoria: 6 de los 8 probados. En la versión anterior también caían 6, y más a menudo, pero dos de los de ahora no;
- **imágenes partidas en tiras:** en algunos PDF se ven rayas finas entre las tiras;
- **ventanas con texto que recorta:** pedir un trozo de una página con formularios anidados que recortan texto puede costar casi como la página entera.

### Novedades de «The Two Towers»

- rellenos: en un trazado muy denso, las figuras sueltas se miden aparte de las líneas, con su área exacta;
- sombreados: uno recortado lleva en el borde la cobertura del recorte; `/BBox` recorta también las mallas de los tipos 4, 6 y 7, con el coste de su caja y no el de la página; las de tipo 5 interpolan el color en su espacio o en el valor de su función; y los de función valen en Separation, DeviceN, Indexed y Lab. Donde el resultado depende del último bit de la cuenta, se pinta la media de varios cálculos;
- imágenes: las reducidas pesan el área exacta de cada muestra también con máscara (hasta 15 muestras por píxel y eje); `/Interpolate` en paletas y plantillas; las enormes salen enteras giradas, ampliadas, muy estrechas o con `/Decode`, y muchas en una misma página; cada una se pinta solo dentro de su recorte;
- formatos de imagen: JPEG y JPEG 2000 se descodifican más deprisa, y de un JPEG 2000 solo la parte que se ve; `/Matte`, `/ColorTransform`, JPEG en Indexed, Separation, DeviceN y Lab, clave de color sin teñir las muestras vecinas, JPEG progresivos o cortados, y más casos de CCITT;
- color: DeviceCMYK con el color de las tintas de imprenta, CalGray, CalRGB y Lab, perfiles ICC de matriz y de gris, `DefaultGray`, `DefaultRGB` y `DefaultCMYK`, tinta `/None` y DeviceN de hasta 32 tintas;
- fuentes: codificaciones y charsets Expert de CFF, OpenType con CFF en fuentes simples, CMap incrustados y los predefinidos de la norma, texto Type3 con patrones por color y la cara del sistema que pide el PDF cuando la fuente no va incrustada;
- trazos: grosor en el espacio de usuario también con una CTM que deforma, remates redondos y cuadrados, guiones y puntos con el área que cubren, y una sola composición en los trazos translúcidos;
- patrones de mosaico y texturas: celdas que se pisan, enteras y en orden, patrones dentro de patrones, modos de fusión dentro de la celda, y patrones y formularios que se repiten con un coste acotado;
- recortes: lo que se pinta dentro de un recorte curvo lleva en el borde la parte de cada píxel que cubre. En la junta de dos piezas contiguas, cada una con su recorte curvo, o de los trozos de una imagen recortados con algo que no sea un solo rectángulo, puede verse algo de fondo; y una figura rellena con el mismo trayecto que la recorta sale algo más clara en el borde;
- formularios: el borde de su `/BBox` lleva la cobertura de cada píxel, también en uno dentro de otro;
- transparencia: la página es un grupo aislado, y los formularios sin `/Group` se componen objeto a objeto;
- anotaciones y capas: las de dibujo sin apariencia se dibujan con lo que dice su diccionario, `NoRotate` e `Invisible`, y las capas según su intención y sus estados automáticos;
- estabilidad: JBIG2, diccionarios anchos, tablas de referencias, cadenas de filtros, mallas, patrones, guiones y funciones con el trabajo y la memoria en proporción a los datos;
- plataformas: más rápido en Linux, en x86-64 y en ARM; en macOS, los hilos heredan la prioridad de quien dibuja.

### Novedades de «The Fellowship of the Ring»

- conformidad: cifrado estándar (RC4 y AES), JPEG de cuatro componentes, grupos de transparencia knockout y no aislados, texto rellenado con patrones, `BX`/`EX`, `/CropBox` heredado, `/D` y `/Font` de ExtGState, nombres con `#xx` y números escritos de cualquier forma;
- fidelidad: media por área exacta en los patrones de mosaico y en las imágenes reducidas, grupos con fusiones a 4 × 4 muestras por píxel, texturas de formularios con pirámide, la misma escala en los dos ejes de la página, remates de los guiones de longitud 0 y puntos de menos de un píxel con su cobertura real;
- relleno por rejilla de vueltas (KR) para los trazados con muchísimas aristas activas: el número de vueltas exacto en 4 × 256 muestras por píxel, sin hipótesis sobre cómo se solapan las piezas, y el mismo dibujo con cualquier número de hilos;
- funciones tipo 4: cadenas modulares mixtas en carriles de 16 bits (KP16M, aritmética en ℤ/2¹⁶ℤ con reducción exacta), las de módulo primo reescritas con una sola ronda por paso cuadrático (KP_CANON), los tramos que caben módulo 2¹⁶ (add, sub, mul, and, or, xor, not, desplazamientos y restos por potencias de dos) con una prueba por intervalos y por bits leídos (KP_ANILLO), certificado exacto de órbita interior para los pasos cuadráticos, sombreados que solo pintan una cuenta de vueltas resueltos en vectores y con cuentas cerradas demostradas para la órbita redondeada (KP3) y prueba diferencial de todas las rutas contra el intérprete;
- recortes: máscaras reutilizables limitadas a su caja viva, recortes circulares tratados con su curva y contenido de un solo flujo repartido entre hilos con el mismo dibujo que en serie;
- estabilidad: presupuestos de trabajo por página y por documento en fuentes, flujos, imágenes y discontinuos, y aritmética protegida frente a NaN, infinitos y desbordamientos;
- plataformas: Linux x86-64 (SSE2/AVX2/AVX-512 elegidos al ejecutar) y Linux arm64 con las mismas capas que Mac arm64.

Ninguna optimización mira el nombre del fichero, la semilla ni la forma concreta de un documento: se deciden por la geometría o el coste del contenido.

## Compilar

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

Se enlaza como el objetivo CMake `kret_pdf_engine::kret_pdf_engine` (`FetchContent` o `find_package`). Solo depende de `zlib`, `libm` y `pthreads`; libdeflate 1.24 va incluida en `third_party/`.

Opciones de libdeflate (`cmake/kripta_kx.cmake`; sin red):

- sin opciones: se compila la copia de `third_party/libdeflate` (lo que usa Arena);
- `-DKRIPTA_LIBDEFLATE_HEADER=/ruta/libdeflate.h -DKRIPTA_LIBDEFLATE_LIBRARY=/ruta/libdeflate.a`: otra libdeflate 1.24 estática;
- `-DKRIPTA_LIBDEFLATE_VENDOR=OFF`: sin libdeflate, y por tanto sin el índice K3/K7/K20;
- `-DKRIPTA_REQUIRE_LIBDEFLATE=ON`: error de configuración si no hay libdeflate.

Variables de entorno que lee el motor: `KRET_PDF_THREADS` (número de hilos) y `KRET_PDF_MEM_MB` (límite de memoria).

## Comprobaciones

`ctest --test-dir build` (tras compilar) ejecuta las pruebas de `tests/` (cada una genera sus PDF en memoria y compara rutas equivalentes del motor entre sí o con valores conocidos) y `comprobar_macros`. Dos de ellas:

- `humo` (`tests/humo.c`): abre un PDF de dos páginas generado en memoria, comprueba píxeles conocidos de un rectángulo, que un sombreado con función PostScript tipo 4 no sale de un solo color y que las dos páginas son idénticas con 1 y con 8 hilos;
- `comprobar_macros`: `python3 tools/comprobar_macros.py` comprueba, sin compilar, que `src/kripta_profile.h` es la única fuente de las macros `KRIPTA_*` (nadie más las define, todas están en su lista `#error` y todas se usan), que no queda ninguna `KRIPTA_*` que nada defina, que los comentarios no citan documentos internos y que el número de condicionales de preprocesador no sube de su tope. Sale con 1 si algo falla.

La exactitud y el tiempo se validan con la puerta RGB y las mediciones en frío de PDF Arena.

## Créditos y licencia

- kret-pdf-engine, © no0bie, AGPL-3.0-only: la base (v0.1.0) y el código adaptado de la etiqueta `arena-5f0974a`.
- Quijote 2 v2.0.0, © 2026 Damián Verde (DVerdeV), MIT (`LICENSES/Quijote-MIT.txt`): el Deflate continuo de la imagen gigante (`src/kripta_deflate_tuberia.inc` y `src/kripta_deflate_tuberia_nucleo.inc`) está adaptado de su código, y otras ideas suyas están reimplementadas (detalle en NOTICE).
- libdeflate 1.24, © Eric Biggers y colaboradores, MIT (`COPYING.libdeflate`).
- stb_image, © Sean Barrett, dominio público o MIT (`third_party/README.md`), heredado de kret-pdf-engine.
- Ideas acreditadas en NOTICE a sus autores.
- Aportaciones de Kripta Studios, AGPL-3.0-only.

**Nombres y logotipos.** El código es libre bajo la AGPL-3.0: se puede usar, modificar y redistribuir según esa licencia. La licencia no concede derechos sobre los nombres «Kripta Studios», «KriptaPDF» y «KriptaView» ni sobre sus logotipos e iconos (AGPL-3.0, sección 7, apartado e). Las versiones modificadas deben usar otro nombre y no presentarse como oficiales. Sí se puede, y se agradece, decir que un proyecto deriva de KriptaPDF o es compatible con él, y hay que conservar los avisos de autoría. Los nombres y el código de terceros son de sus autores.
