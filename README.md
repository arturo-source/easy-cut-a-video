# Easy Cut

Quita un trozo de un vídeo ya terminado, o cámbialo de sitio, **sin recodificar**. Abres el vídeo,
lo ves (a ×2 si quieres), marcas el trozo sobre el sonido y guardas. No hay biblioteca de clips ni pistas.

Está hecho con [Blood](https://github.com/anomalyco/blood) y ffmpeg. La ventana es una página que
sirve el propio programa, solo en tu ordenador; nada sale de él.

## Instalar

Necesitas [ffmpeg](https://ffmpeg.org) 5.1 o posterior, Chrome (u otro navegador con H.264) y, para compilar, Blood 0.0.30 y Clang:

```sh
curl -fsSL https://blood-lang.org/install.sh | sh -s -- --version 0.0.30
export PATH="$HOME/.blood/bin:$PATH"
```

En la carpeta de este repositorio:

```sh
blood build -o easycut
```

## Usar

```sh
./easycut               # y eliges el vídeo en la ventana
./easycut final.mp4     # o lo abres directamente
```

1. **Arrastra sobre el sonido** para marcar lo que sobra, o pulsa `I` y `O` mientras lo ves.
   Afina los bordes con ◀ ▶: la imagen te enseña el fotograma exacto de cada uno.
2. **Quitar trozo**, o **Mover…** y pulsa dónde lo quieres. Se reproduce solo desde 2 segundos antes.
3. **Guardar vídeo** crea `final (cortado).mp4` junto al original, que nunca se toca.

| Tecla | |
|---|---|
| Espacio | reproducir / pausa |
| `1` `2` | ver a velocidad normal / doble (no cambia el vídeo guardado) |
| `I` `O` | el trozo empieza / acaba aquí |
| Supr | quitar el trozo |
| ← → | un fotograma (con Mayús, un segundo) |
| Ctrl+Z, Ctrl+Mayús+Z | deshacer, rehacer |
| Ctrl+S | guardar |
| Ctrl+rueda | zoom en el sonido |

## Dónde se puede cortar

Sin recodificar, un vídeo solo puede *continuar* en un fotograma clave. Por eso:

- el **principio** del trozo que quitas se elige casi al fotograma (a unos pocos como mucho);
- el **final** salta a la marca ▲ más cercana, y para mover un trozo sus dos bordes van en marcas.

Cada cuánto hay marcas lo decide quien exporta. Si están muy separadas, pide que exporten con un
**fotograma clave cada segundo o menos** y **GOP cerrado**: con eso basta para cortar fino.

## Por qué no se desfasa

- La vista previa **es** el archivo final: cada cambio escribe el resultado de verdad y el
  reproductor abre ese mismo archivo. Guardar solo le pone nombre. (Si el navegador no entiende el
  formato, por ejemplo HEVC o ProRes, ves una copia ligera hecha a partir de ese resultado.)
- El sonido va en paquetes de unos 21 ms que no se pueden partir. Cada trozo se ajusta al reloj de
  la imagen, no al trozo anterior: el error es de medio paquete (~11 ms) como mucho y no se acumula.
- Después de escribir, se relee el archivo y se comprueba que tiene exactamente los paquetes
  previstos en su momento exacto. Si no, se descarta y te avisa.

Solo se conservan la imagen y las pistas de sonido; los subtítulos y capítulos no.

## Desarrollo

`media.blood` lee los paquetes y calcula los cortes posibles, `plan.blood` decide qué se copia y
cuándo suena, `ffmpeg.blood` lo ejecuta y lo comprueba, `main.blood` es el servidor y `web/` la interfaz.

```sh
blood test                # lógica
python3 tests/real.py     # vídeos reales: compara cada fotograma y el sonido del resultado
```
