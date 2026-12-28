# Resident Evil 4 (Nightjar) en macOS con Apple Silicon

Rama experimental basada en [Resident-Evil-4-Native-Port](https://github.com/st4rwhx/Resident-Evil-4-Native-Port).

No incluye el juego ni código generado a partir de tu disco. Necesitas tu propia copia.
Proyecto no afiliado a Capcom ni a Nintendo.

## Estado

Probado en un MacBook Pro M1 de 8 GB:

- El motor y el recompilador compilan desde esta rama.
- En una compilación local (no desde este clon), el juego arranca a 30 fps, su ritmo original.
- El teclado responde en esa compilación, todavía con fallos. El ratón no está verificado.
- Gráficos: OpenGL 4.1, que macOS ejecuta sobre Metal.

Sin verificar: generar y arrancar el juego desde un clon limpio.

## Limitaciones

- El enganche del teclado solo vale para el `main.dol` USA comercial
  (SHA-1 `5aa5385172d976aa1d9348553b1a3fbc2f5d9622`), en `0x8007B9B8`.
- Se probó con código generado usando símbolos del prototipo debug. Con símbolos
  correctos las llamadas pueden ser directas y el enganche dejaría de actuar;
  en ese caso hay que añadir `PADRead` a `hle_natives`.

## Compilar el motor

Requiere las Command Line Tools de Xcode y CMake.

    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build -j 4

## Configuración

`config/re4_usa.example.toml` es una plantilla. Cambia las rutas por las tuyas.
El archivo de símbolos no se incluye.

## Créditos

- [st4rwhx](https://github.com/st4rwhx): Nightjar, el port original.
- [adonis-singh](https://github.com/adonis-singh/re4): la decompilación en la que se basa.

Consulta `LICENSE` y `LEGAL.md`.

Esta copia retira la decompilación, las capturas y los iconos del repositorio original.
