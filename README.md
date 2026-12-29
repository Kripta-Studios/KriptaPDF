# KriptaPDF · The Return of the King

KriptaPDF es un motor de PDF en C11 de Kripta Studios. Dibuja páginas completas o ventanas en RGBA, extrae texto y permite buscarlo. Deriva de [kret-pdf-engine](https://github.com/no0bie/kret-pdf-engine), de no0bie, y conserva los nombres de su [API en C](include/kret_pdf_engine.h) y de su biblioteca. El [README original](README.kret-pdf-engine.md) describe la base.

## Compilar y comprobar

Desde la raíz, con CMake 3.22 o posterior, un compilador de C11 como GCC o Clang y los archivos de desarrollo de zlib. En macOS y Linux se enlazan también los hilos del sistema y la biblioteca matemática. El proyecto incluye libdeflate 1.24. La última orden requiere Python 3.

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure
python3 tools/comprobar_macros.py
```

Por defecto se genera una biblioteca estática. La prueba `humo` de CTest crea un PDF en memoria y compara sus dos páginas byte a byte con uno y ocho hilos. El script comprueba las macros del [perfil](src/kripta_profile.h) y el límite de 549 condicionales de preprocesador en `src` e `include`.

Para enlazar el motor desde un proyecto que ya define el ejecutable `lector`, coloca el código en `KriptaPDF/` y añade estas líneas a tu `CMakeLists.txt`.

```cmake
add_subdirectory(KriptaPDF)
target_link_libraries(lector PRIVATE kret_pdf_engine::kret_pdf_engine)
```

Incluye `kret_pdf_engine.h`. Como subproyecto se omiten las pruebas del motor. `bp_version()` devuelve `0.1.0`, la versión heredada. La etiqueta de esta edición es `The_Return_of_the_King`. El perfil incluye optimizaciones para macOS arm64, Linux arm64 y x86-64, y Windows x86-64 con MinGW-w64. Para distribuir una compilación Release en otras CPU, revisa `KRET_PDF_NATIVE_ARCH`, activada por defecto.

## Dibujo

El motor puede guardar las operaciones de dibujo en una lista y repartir la página en franjas. Otros hilos pueden preparar fuentes e imágenes por adelantado. Guardar imágenes repetidas para reutilizarlas consume memoria. En imágenes giradas o sesgadas se calcula la cobertura de los bordes. Al reducir imágenes de un bit, cada muestra puede ponderarse por el área que ocupa.

Para los campos y las anotaciones `FreeText` sin apariencia propia hay un repertorio de letras latinas, griegas y cirílicas. Si falta una letra, puede omitirse el valor entero de un campo o aparecer un recuadro en una anotación. Los visores que superponen los valores de los campos pueden ocultarlos en el motor con `bp_hide_field_values`.

## Grupos de transparencia anidados

Al superponer dos tramas finas, mezclar sus colores medios puede borrar el contraste. [EXACTO](src/kripta_formulario_momentos.inc) estima el color que se obtendría al fundir punto a punto y promediar después. Guarda la media y la variación del color y la opacidad. **Es una aproximación.** Supone que el detalle del fondo y el de la nueva capa son independientes. No conserva todas las relaciones entre canales ni entre color y opacidad.

**La decisión se toma para toda la página antes de pintar el primer grupo candidato. Entran todos los grupos candidatos o ninguno.** El motor lee los formularios sin aprovechar lecturas anteriores. Examina el grupo entero a su escala, incluso si se pide una ventana. Así, aceptar un grupo no cambia el presupuesto ordinario de los siguientes según el recorte.

- Se necesitan al menos cuatro niveles útiles. Cuentan la hoja y las fusiones de una copia sobre otra con `Difference`, `Darken` o `Lighten`. Un envoltorio por sí solo no suma. Un nivel sí puede contar aunque las copias no lleguen a tocarse.
- Se descartan configuraciones no admitidas y copias con riesgo de coincidir. Para los grupos visibles se comparan ambos métodos con una fusión punto a punto en una cuadrícula de 8 × 8 zonas por formulario compuesto y hasta 48 solapes pequeños adicionales, buscados hasta tres niveles por debajo. Si la prueba no muestra una reducción del error cuadrático conjunto o falla algún control, se dibuja como antes. El muestreo puede pasar por alto una coincidencia local.
- Cada colocación consume presupuesto, incluso fuera de la vista. La primera de cada grupo a cada escala paga también la prueba. Si un plan no cabe, se reducen las muestras por eje desde un máximo de ocho hasta la mitad del valor inicial. Si aún no cabe, toda la página sigue el método habitual.
- Con lados `L ≥ S` en píxeles, se presupuestan `320 × L × min(L, 2S)` puntos, con un mínimo de 32 × 2²⁰ y un máximo de 192 × 2²⁰. Por grupo se permiten hasta 160 × 2²⁰ puntos y **168 MiB estimados** para las texturas simultáneas y el dibujo asociado. El proceso puede consumir más. Un presupuesto explícito de memoria inferior a 192 MiB desactiva esta vía.

### Resultados frente a la base anterior a EXACTO

En tres vistas del fractal y nueve del infinito, el error medio en niveles frente a la referencia de la arena bajó de 2,762 a 0,293 y de 0,417 a 0,130, respectivamente. También mejoraron 22 de 32 estampas sintéticas a 400 px. **Fuera de la arena no hemos encontrado ningún documento real que use esta vía.**

En un Apple M6 a 1.008 px con ocho hilos, mediana de nueve dibujos, medimos estos costes. Los intervalos corresponden a tres vistas del infinito.

| Figura | Tiempo por dibujo | Tiempo de CPU | Pico de memoria |
|---|---:|---:|---:|
| Fractal | 0,04 → 0,24 s | 0,16 → 1,40 s | 83 → 178 MiB |
| Infinito | 0,13 → 0,26–0,28 s | 0,72–0,75 → 1,64–1,71 s | 140–152 → 261–282 MiB |

En la prueba hostil `bbox_repetida`, con 111.700 colocaciones de un formulario vacío, la imagen es idéntica. Frente a la versión publicada `6368e9c7`, se ejecutan un 14 % menos de instrucciones (×0,86) y se usa menos memoria. Frente a la base de desarrollo `f979c44c`, se ejecuta un 5,7 % más de instrucciones (×1,057), equivalente a unos 1,5 ms adicionales según nuestra estimación.

En otra prueba con muchos grupos pequeños, el mayor aumento observado fue de 0,25 s de CPU. Parte de la lectura previa se repite con cada operador `gs`. En la serie sintética `c_` se perdió la mejora de los prototipos. Los 28 dibujos a 160 y 400 px coinciden con la base.

Frente a la versión que usa la arena (`235fad5`), el fractal pasó de 0,04 a 0,24 s y de 86 a 178 MiB. El infinito pasó de 0,11–0,12 a 0,26–0,28 s y de 155–164 a 261–282 MiB.

En dos rosetas sintéticas de 24 y 48 sectores a 400 px empeoró el error del peor bloque, de 1,655 a 4,6275 y de 2,9525 a 8,925 niveles. También subió el error medio en ambas. En `f_8_4` a 400 px el peor bloque pasó de 2,7130 a 3,1987, aunque la media bajó de 0,27537 a 0,26990. En 6 de 96 anillos sintéticos (`t_`), al menos un bloque de 4 × 4 empeoró más de 8 niveles, con un máximo de 16. En Linux ARM con GCC, el tiempo de CPU de los documentos pequeños de la prueba que usan esta vía pasó de 14–124 a 165–781 ms.

Si la escala de una ventana no corresponde a una página de lados enteros, un empate de redondeo muy ajustado puede cambiar la decisión. Al colocar un grupo, el rectángulo de trabajo puede crecer una fila o una columna. No hemos compilado esta versión sin franjas.

## Límites que pueden cambiar el dibujo

**Grupos knockout.** Cada objeto debe sustituir a los anteriores donde los cubre, incluso si es transparente. [La estimación previa](src/kripta_grupos_cota.inc) incluye la página y sus anotaciones. Entre los topes están 1 MiB de contenido contando repeticiones, 4.096 llamadas a formularios, 16.384 recursos y 512 estados gráficos abiertos. Los grupos y las formas tienen presupuestos separados de 16 veces el área de la página cada uno.

Si se supera un tope o el motor no puede acotar el trabajo, aproxima la forma con el alfa. El fondo de un grupo interior puede incluir objetos anteriores y cambiar el color. También puede ocurrir con grupos dentro de máscaras suaves, patrones o glifos Type 3. La página y sus ventanas pueden diferir. Calcular las formas de imágenes o mallas grandes cuesta tiempo. En una prueba de desarrollo con 50 MB de imágenes, el dibujo pasó de 0,8 a 2,2 s.

**Mallas.** Una [malla de tipo 4, 6 o 7](src/kripta_mallas_4_6_7.inc) puede quedar incompleta después de 2²⁴ triángulos. También se corta si al comprobar el siguiente tramo lleva al menos 2²⁷ visitas **y** las cajas de los triángulos suman más de 2²⁸ píxeles. Cuenta al menos una visita por fila recorrida. Una ventana puede mostrar lo que se perdió en la página completa. El motor avisa del corte. El tipo 5 tiene un tratamiento distinto.

**Formularios que heredan el color.** Si se agota el [presupuesto de lectura o de píxeles](src/kripta_herencia_cuenta.inc), los formularios siguientes pueden perder el color heredado sin aviso. Una página completa puede agotar el presupuesto antes que sus ventanas. Ocurrió en `sueltos_1500_0006` a 1.584 px al comparar la página con cuatro ventanas en `f979c44c`.

**Ventanas y coste de los grupos knockout.** En la base `f979c44c` frente a la publicada `6368e9c7`, la página de `ciclo_0006` se mantuvo igual, pero sus ventanas empeoraron. Es un documento inválido con un grupo que se dibuja a sí mismo. A 1.000 px la diferencia máxima respecto al recorte pasó de 1 a 38 niveles. En `mme_agota_0003` y `mmn_agota_0003` se ejecutaron un 13–14 % más de instrucciones a 600 px y un 19–20 % más a 1.000 px.

**Hilos.** Con un hilo y con varios, algunos píxeles pueden diferir en un nivel de color. En `singularidad_guiones` fueron entre uno y seis píxeles. Ya ocurría en la publicada. También se observó en `h_Lum_2_3` en la base.

### Fallos conocidos de versiones anteriores

La [versión publicada](https://github.com/Kripta-Studios/KriptaPDF/blob/6368e9c7/README.md) documentó los casos siguientes. No hemos vuelto a comprobarlos todos en esta edición. Las cifras son las de aquellas pruebas.

- Con muchos formularios anidados de distintos colores, una página podía tardar minutos. Con miles de colores, el tiempo pasó de 1–2 a 10–13 s. Con 9.000 formularios distintos pasó de 2,5–2,9 a 12–14 s.
- Volver a una página con cientos de formularios podía costar tanto como abrirla. En dos artículos científicos tardó 0,6 y 0,3 s con cuatro hilos.
- Con muchos formularios, el dibujo podía depender del orden de las páginas y las líneas finas podían perder nitidez. Al agotar el presupuesto de transparencia, cambiar los hilos también podía cambiar el dibujo.
- Sin memoria libre, el proceso terminó de forma inesperada en seis de ocho documentos con muchos niveles anidados.
- Podían verse rayas entre tiras de una imagen. En formularios anidados que recortan texto, dibujar una ventana podía costar casi tanto como dibujar la página.

## Uso de la API

Al pedir una ventana, expresa `vx0`, `vy0`, `vx1` y `vy1` como fracciones de la página ya girada, desde arriba a la izquierda. Para reproducir la escala de la página completa, calcula el lado corto a la escala del largo. Si difiere del lado corto redondeado en menos de un píxel y más de `10⁻⁹` veces su medida redondeada, usa esa longitud sin redondear al dividir. En los demás casos usa las dimensiones de salida de la página completa.

Comprueba el retorno de `bp_render_page` y consulta `bp_render_incomplete()` en el mismo hilo antes del siguiente dibujo. Si falta memoria, el motor puede reintentar con un hilo, fallar dejando una página parcial o devolver cero con un dibujo simplificado. El aviso también cubre los cortes de mallas indicados arriba. No detecta todos los límites de trabajo. Si falla una reserva concreta al dibujar texto con Helvetica sin incrustar, el texto puede cambiar hasta 255 niveles en los dibujos siguientes del mismo proceso, incluso al reabrir el documento. Ocurría ya en la base.

`KRET_PDF_THREADS` admite de 1 a 64 hilos. `KRET_PDF_MEM_MB` permite ajustar presupuestos internos a partir de 8 MiB. El consumo total puede ser mayor. Las imágenes Flate y sin comprimir tienen una cuenta de descompresión aparte de 8 GiB por página.

## Comprobaciones de esta versión

En 2.168 PDF reales y de prueba obtuvimos los mismos bytes que antes de incorporar EXACTO. En otro ensayo en Mac ARM64 con Clang, 125.984 llamadas con peticiones de 1, 2, 4 y 8 hilos dieron los mismos bytes al repetir la misma vista y variar el orden. El motor puede serializar los dibujos pequeños. En 520 ventanas estrechas y desplazadas, las diferencias de más de un nivel frente al recorte de referencia pasaron de 5.043 píxeles a cero. Son resultados de esas muestras. Hay diferencias previas entre ventanas y páginas y entre repeticiones en otros documentos.

## Licencia y procedencia

[AGPL-3.0-only](LICENSE). La base es kret-pdf-engine v0.1.0 con aportaciones posteriores del mismo proyecto. Hay adaptaciones de Quijote 2 y GraimitoPDF bajo MIT, libdeflate bajo MIT y stb_image bajo MIT o dominio público. [NOTICE](NOTICE) detalla las procedencias, las licencias y las condiciones sobre nombres y logotipos. Conserva los avisos y los textos de [LICENSES](LICENSES) y [COPYING.libdeflate](COPYING.libdeflate).
