# KriptaPDF

Motor de renderizado de PDF en C11, de Kripta Studios, preparado para [PDF Arena](https://github.com/devruso-php-caca/pdf-arena).

**KriptaPDF es una obra derivada de [kret-pdf-engine](https://github.com/no0bie/kret-pdf-engine), de no0bie.** El mérito de la base (parser, filtros, intérprete de contenidos, rasterizador y compilador de funciones PostScript) es de su autor. Nuestro trabajo son las capas de rendimiento y exactitud que se añaden encima, más algunas piezas adaptadas de una versión posterior de kret-pdf-engine. Todo se detalla en [NOTICE](NOTICE). Se distribuye bajo la misma licencia, **AGPL-3.0-only** ([LICENSE](LICENSE)).

El README original de kret-pdf-engine, con la arquitectura del motor y la API en C, está en [README.kret-pdf-engine.md](README.kret-pdf-engine.md). Los nombres internos (`kret_pdf_engine`, `bp_*`) se mantienen para no romper la API ni los adaptadores.

## Qué añade

Todas las aportaciones van detrás de macros `KRIPTA_*`, activadas por plataforma en `src/kripta_profile.h` y descritas en [KX.md](KX.md) y [STACK.md](STACK.md). Con `-DKRIPTA_BASELINE` se compila el comportamiento de kret-pdf-engine v0.1.0. Entre ellas:

- detección de ciclos exacta, por igualdad de bits, en las funciones PostScript tipo 4, sin tolerancias;
- núcleos NEON con reducción perezosa para recurrencias modulares con clave;
- rasterizador por acumulación de área para trazados con muchísimos bordes activos, que se activa solo por coste;
- recorte por franjas, árbol de páginas indexado al abrir, object streams por adelantado y libdeflate 1.24 incluida;
- comprobaciones de límites en el JIT, los espacios de color indexados y las filas PNG.

Ninguna optimización mira el nombre del fichero, la semilla ni la forma concreta de un documento: se deciden por la geometría o el coste del contenido.

## Compilar

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

Se enlaza como el objetivo CMake `kret_pdf_engine::kret_pdf_engine` (`FetchContent` o `find_package`). Solo depende de `zlib`, `libm` y `pthreads`; libdeflate va incluida en `third_party/`.

Variables de entorno que lee el motor: `KRET_PDF_THREADS` (número de hilos) y `KRET_PDF_MEM_MB` (límite de memoria).

## Créditos y licencia

- kret-pdf-engine, © no0bie, AGPL-3.0-only: la base (v0.1.0) y el código adaptado de la etiqueta `arena-5f0974a`.
- libdeflate 1.24, © Eric Biggers y colaboradores, MIT (`COPYING.libdeflate`).
- Ideas acreditadas en NOTICE a sus autores.
- Aportaciones de Kripta Studios, AGPL-3.0-only.
