# Mods en Lua

DKC1Recomp carga mods escritos en Lua 5.4/5.5, con un estilo parecido a
sm64coopdx: cada mod es un `main.lua` con una cabecera de comentarios.
Engancha funciones a eventos del juego (`hook_event`), lee y escribe la
memoria del juego, dibuja su propio HUD, guarda datos y añade opciones al
menú de mods.

Estado: **Linux**. CMake activa los mods cuando `pkg-config` encuentra Lua
(`lua`, `lua5.5` o `lua5.4`); si no lo encuentra, el juego se compila sin
mods. Windows y macOS aún no los cargan.

## Instalar y activar mods

- **Carpeta de mods del usuario:** `~/.local/share/Flat2VR/DKC1Recomp/mods/`
  en Linux, `%APPDATA%\Flat2VR\DKC1Recomp\mods\` en Windows y
  `~/Library/Application Support/Flat2VR/DKC1Recomp/mods/` en macOS (o
  `$DKC1_USER_DIR/mods`). Se crea sola la primera vez.
- **Plataformas:** Lua 5.5.1 va incluido en `third_party/lua` y se compila
  en las tres plataformas, así que no hay que instalar nada. Solo Linux está
  probado; Windows y macOS compilan el mismo código pero no se han probado.
  `-DDKC1_USE_SYSTEM_LUA=ON` usa el Lua del sistema y `-DDKC1_LUA_MODS=OFF`
  quita los mods.
- **Mods de ejemplo:** se copian junto al ejecutable (`build/linux/mods/`;
  en macOS, dentro de `Contents/Resources` de la app)
  y aparecen desactivados en el menú. Si un mod del usuario tiene el mismo
  id que un ejemplo, gana el del usuario.
- **Formato:** una carpeta con `main.lua` (más otros `.lua`, imágenes…) o
  un único archivo `.lua`. El id del mod es el nombre de la carpeta o del
  archivo. Las carpetas que empiezan por `_` se ignoran (por ejemplo
  `_template`).
- **Menú:** en Linux, `Esc`, el botón Guide del mando o Start+Select abren
  el menú (el juego se pausa). En Windows y macOS esas teclas siguen
  abriendo el menú de pausa nativo; el menú de mods se abre con
  `Mayús+Esc`, que también funciona en Linux.
  - **Mods**: `A`/`Intro` activa o desactiva el mod al momento, y `→` abre
    sus opciones.
  - **Recargar mods** (o `F5` en cualquier momento) vuelve a leer los
    archivos del disco, así puedes editar el mod con el juego abierto.
  - **Abrir carpeta de mods** abre la carpeta en el gestor de archivos.
- **Consola:** la tecla a la izquierda del 1 (`º` en teclado español, `` ` ``
  en inglés) abre la consola de comandos, como el chat de sm64coopdx. Escribe
  `/help` para ver los comandos; `↑`/`↓` recorren el historial y `Esc` la
  cierra. Mientras está abierta, el teclado no mueve al Kong. Comandos
  propios: `/help`, `/mods`, `/reload`, `/clear` y `/lua`.
  - `/lua 1 + 2` o `/lua dkc.level_name()` ejecuta Lua con toda la API de
    mods y muestra el resultado.
  - `/lua @level-timer frames` ejecuta el código dentro de ese mod, para
    mirar sus variables. Un error aquí solo se muestra: no detiene el mod.
- **Recarga automática:** en el ejecutable de escritorio, al guardar un
  archivo de un mod activo, ese mod se recarga solo en un segundo (también
  si se había detenido por un error). Los errores muestran archivo y línea
  en pantalla y en la consola.
- La lista de mods activos se guarda en `mods_enabled.txt`, en la carpeta
  del usuario. La variable `DKC1_MODS=id1,id2` la sustituye solo para esa
  ejecución.

Cabecera (opcional, en las primeras líneas de `main.lua`):

```lua
-- name: Mi mod
-- description: Lo que hace, se muestra en el menú.
-- author: Tu nombre
-- version: 1.0
-- incompatible: fisica
```

`incompatible` es una lista de etiquetas separadas por comas o espacios. Dos
mods con una etiqueta en común no pueden estar activos a la vez: el menú
avisa y no activa el segundo.

## Seguridad y errores

- Cada mod tiene su propio estado de Lua, así que un mod no rompe a otro.
- Bibliotecas disponibles: `base`, `table`, `string`, `math`, `utf8`,
  `coroutine` y una parte de `os` (`time`, `clock`, `date`, `difftime`).
- No hay acceso a archivos ni a procesos: no existen `io`, `os.execute`,
  `os.getenv`, `os.remove`, `dofile`, `loadfile` ni `string.dump`.
- `load` solo acepta texto (no bytecode). `require` solo carga `.lua` de
  la propia carpeta del mod.
- **Límites:** 64 MiB de memoria por mod y un presupuesto de instrucciones
  por llamada (~20 millones, unos 200 millones al cargar). Si se supera,
  el mod se detiene en vez de colgar el juego.
- **Si un mod da error:** se detiene, aparece un aviso en pantalla y el
  menú lo marca en rojo con el mensaje. La traza completa sale por la
  terminal (stderr). Corrige el archivo y pulsa F5.

## Eventos

`hook_event(EVENTO, función)`. Puedes registrar varias funciones por evento.
Los mods se ejecutan en orden alfabético de id.

| Evento | Argumentos | Cuándo |
|---|---|---|
| `HOOK_BEFORE_UPDATE` | `p1, p2` (botones) | Antes de cada frame del juego. Devuelve `p1, p2` para cambiar el mando |
| `HOOK_UPDATE` | — | Después de cada frame del juego (60 por segundo) |
| `HOOK_ON_HUD_RENDER` | — | Al dibujar la imagen: el único sitio donde funciona `hud.*` |
| `HOOK_ON_LEVEL_INIT` | `nivel, inicio` | Al empezar a jugar un nivel (también al reaparecer tras morir). `inicio` es `"main"` desde el principio o `"checkpoint"` desde el barril de punto de control |
| `HOOK_ON_LEVEL_COMPLETE` | `nivel` | Al terminar el nivel (cuando la pantalla empieza a fundirse tras la salida) |
| `HOOK_ON_DEATH` | `nivel` | Al perder al último Kong en el nivel (antes de restar la vida) |
| `HOOK_ON_LEVEL_EXIT` | `nivel, motivo` | Al salir del nivel; `motivo` es `LEVEL_EXIT_COMPLETE`, `LEVEL_EXIT_DEATH` o `LEVEL_EXIT_QUIT` (salir sin terminar, cargar un estado…) |
| `HOOK_ON_AREA_CHANGE` | `nueva, anterior` | Se entra en otra zona del mismo nivel (por ejemplo, una sala de bonus) |
| `HOOK_ON_LIVES_CHANGED` | `nuevas, anteriores` | Cambia el contador de vidas |
| `HOOK_ON_ENEMY_DEFEATED` | `sprite, x, y` | Un enemigo pasa a su animación de derrota (pisado, rodado, atropellado…) |
| `HOOK_ON_BOSS_HIT` | `sprite` | Un jefe recibe un golpe |
| `HOOK_ON_CHECKPOINT` | `x` | Se rompe el barril de punto de control |
| `HOOK_ON_ANIMAL_MOUNT` | `animal` | El Kong se monta en un animal (`ANIMAL_RAMBI`…) |
| `HOOK_ON_ANIMAL_DISMOUNT` | `animal` | El Kong deja el animal (al recibir un golpe o salir del nivel) |
| `HOOK_ON_ANIMAL_TOKEN` | `animal, cantidad` | Se recoge una ficha de animal |
| `HOOK_ON_ACTOR_SPAWN` | `slot, sprite` | Aparece un actor en un hueco de la tabla |
| `HOOK_ON_ACTOR_DESPAWN` | `slot, sprite` | Desaparece un actor |
| `HOOK_ON_BANANA` | `total, diferencia` | Cambia el contador de plátanos |
| `HOOK_ON_KONG_LETTER` | `máscara, nuevas` | Cambian las letras K-O-N-G (bits 0..3) |
| `HOOK_ON_KONG_SWAP` | `nuevo, anterior` | Cambia el Kong que lleva el jugador |
| `HOOK_ON_STATE_SAVE` | — | Al hacer un guardado rápido. Devuelve una cadena (hasta 256 KB) para guardarla con él |
| `HOOK_ON_STATE_LOAD` | `datos` | Tras cargar un guardado rápido; `datos` es la cadena que devolviste al guardarlo, o `nil` |
| `HOOK_ON_MODS_LOADED` | — | Tras cargar o recargar los mods |

Los eventos de juego se detectan comparando la memoria entre frames, sin
tocar el código recompilado, y antes de que corra ningún mod (un mod de
vidas infinitas no oculta las muertes a los demás).

**Guardados rápidos.** Junto a cada guardado rápido se escribe un archivo
`.mods` con el nivel en curso y los datos de `HOOK_ON_STATE_SAVE`. Al
cargarlo, la sesión de nivel continúa donde estaba (sin un nuevo
`HOOK_ON_LEVEL_INIT`) y cada mod recibe sus datos: el cronómetro de nivel
sigue contando desde el tiempo guardado.

**Cómo se detectan los eventos de actores.** Cada frame se compara la
tabla de actores (ids en `$0D45`, animaciones en `$10D1`) con la anterior.
Un enemigo derrotado es un actor que cambia a la animación `*_Dead` de su
especie; el punto de control, el barril `CheckpointBarrel` que se convierte
en `CheckpointStarSpawner`; montar, un animal con la animación de llevar a
un Kong; las fichas, los contadores `$0571`–`$0574`. Los nombres de sprites
y animaciones vienen del desensamblado (`tools/data/dkc1_sprites.txt`).

Comprobado en Jungle Hijinxs: Gnawty y Kritter derrotados, montar y caer
de Rambi, ficha de Expresso, punto de control, meta y muerte. El resto de
enemigos y los jefes usan las mismas reglas con sus animaciones, pero no
se han probado uno a uno.

**Cómo se reconoce un nivel.** El mapa del mundo también tiene `$0032 = 0`,
así que eso solo no basta: un nivel es `$0032 = 0` con un mapa de tiles de
nivel cargado (`$00D5 ≠ 0`). Desde que empieza hasta que sale, el nivel es
una *sesión*. Las salas de bonus quedan dentro de la misma sesión, que
conserva el id de entrada del principio. La meta y la muerte se leen de
`$1929` (01 = meta, 03 = Kong perdido) solo con la pantalla a brillo
completo, porque al cargar un nivel ese valor también cambia con la
pantalla en negro. `$1929` también vale 01 un momento al montar un animal,
así que la meta solo cuenta cuando la pantalla empieza a fundirse con ese
valor puesto. La muerte también se reconoce por la animación de Kong
derrotado.

## API

### `dkc` — estado del juego

| Función | Devuelve / hace |
|---|---|
| `dkc.frame()` | Contador de frames del juego |
| `dkc.in_level()` | `true` mientras se juega un nivel (no en el mapa ni en tiendas) |
| `dkc.level()` | Id del nivel en curso, o `nil` fuera de un nivel. Es la entrada principal del nivel aunque se empiece desde el barril (Jungle Hijinxs = `0x16`) |
| `dkc.level_start()` | Cómo empezó el nivel en curso: `"main"`, `"checkpoint"`… |
| `dkc.level_name(id)` | Nombre del nivel (`"Jungle Hijinxs"`); sin `id`, el del nivel en curso |
| `dkc.levels()` | Los 40 niveles en el orden del juego: tablas como las de `entrance_info` |
| `dkc.entrance_info(id)` | Datos de una entrada (`$003E`); sin `id`, la actual: `{id, level, kind, world, world_name, name, raw}`. `kind` es `main`, `checkpoint`, `bonus`, `bonus_exit`, `warp`, `map`, `shop` u `other` |
| `dkc.area()` | Entrada actual (`$003E`); cambia en las salas de bonus |
| `dkc.level_frames()` | Frames jugados en el nivel actual |
| `dkc.game_mode()` | Valor crudo de `$0032` (0 = jugando) |
| `dkc.sprite_name(id)` | Nombre de un tipo de actor (`"Gnawty"`, `"Rambi"`…); las tablas de `dkc.actor` traen también `name` |
| `dkc.riding()` | El animal que se está montando (`ANIMAL_RAMBI`…), o `nil` |
| `dkc.animal_tokens()` | `{rambi, expresso, winky, enguarde}` con las fichas de cada uno |
| `dkc.bananas()` / `dkc.set_bananas(n)` | Plátanos (0..999) |
| `dkc.lives()` / `dkc.set_lives(n)` | Vidas (0..99) |
| `dkc.kong()` | `KONG_DONKEY` (1) o `KONG_DIDDY` (2) |
| `dkc.kong_letters()` / `dkc.set_kong_letters(m)` | Letras KONG como máscara de 4 bits |
| `dkc.camera()` | `x, y` de la cámara |
| `dkc.player()` | Actor del Kong que controlas, o `nil` |
| `dkc.actors()` | Lista de actores activos |
| `dkc.actor(slot)` | Un actor por slot (offset par `$02..$32`) |
| `dkc.set_actor(slot, campo, valor)` | Escribe un campo: los de la tabla de actor o cualquiera de `dkc.actor_fields` |
| `dkc.world_to_screen(x, y)` | Posición de un actor en la pantalla (**experimental**: medido en Jungle Hijinxs) |
| `dkc.wram.<Nombre>` | Direcciones con nombre del mapa de RAM (`dkc1_wram_gen.h`) |
| `dkc.actor_fields.<Nombre>` | Base de cada campo de actor (dirección = base + slot) |

Un actor es una tabla `{slot, id, x, y, vx, vy, anim, pose, flags, state}`.
Ids conocidos: 1 = Donkey, 2 = Diddy. Las coordenadas se anclan en los pies
y **la Y crece hacia arriba**, así que `vy` positiva sube al actor.

### Crear enemigos (**experimental**)

| Función | Qué hace |
|---|---|
| `dkc.spawn(sprite, x, y [, inicializador])` | Crea un actor y devuelve su slot, o `nil, motivo` |
| `dkc.spawnable()` | Lista `{id, name, initializer}` de todo lo que se puede crear |

`sprite` es un nombre (`"Gnawty"`, `"klaptrap"`, sin distinguir mayúsculas)
o un id. `x, y` van en las mismas coordenadas que `dkc.actor`; para que
aparezca sobre el suelo, usa la `y` del jugador cuando está de pie.

```lua
local p = dkc.player()
local slot, err = dkc.spawn("Kritter", p.x + 60, p.y)
if not slot then print("no se pudo: " .. err) end
```

Cómo funciona: se ejecuta la misma secuencia que usa el juego para colocar
los objetos del nivel (`BD:FA79`–`FABB`). Primero reserva un actor y una
ranura de gráficos con `BD:F3F3`. Después ejecuta la plantilla del
objeto (`B5:8052`). El actor se comporta como uno normal: camina, hace
daño, se puede derrotar (y dispara `HOOK_ON_ENEMY_DEFEATED`) y el juego lo
quita al quedar lejos de la cámara. Como los gráficos de los actores se
suben a la VRAM en cada frame, puede aparecer cualquier enemigo en
cualquier nivel con su paleta.

Límites:

- Solo dentro de un nivel, y solo con plantillas que usan las listas de
  objetos de los niveles (`$BD:8000`). Para cada sprite se usa la más
  común; el cuarto argumento elige otra de esas mismas.
- El juego tiene 11 ranuras de gráficos de sprites; si están llenas,
  `dkc.spawn` devuelve `nil, "no free actor slot"`.
- No se recuerda en las listas del nivel: si se va de la cámara,
  desaparece para siempre.
- Comprobado en Jungle Hijinxs, en 4:3 y panorámico, con Gnawty,
  Kritter, Klaptrap y Zinger: se ven, se mueven y hacen daño. En Gnawty y
  Kritter también se comprobó que se derrotan al pisarlos y que desaparecen
  fuera de cámara. Jefes, animales, barriles y objetos especiales no se han
  probado y pueden no funcionar fuera de su sitio.

### `memory` — WRAM

Direcciones: `0..0x1FFFF`, `$7E0000..$7FFFFF`, o la copia baja de
`$0000..$1FFF` en los bancos `$00-$3F`/`$80-$BF`.

`read_u8`, `read_s8`, `read_u16`, `read_s16`, `read_u24`, `write_u8`,
`write_u16`, `read_bytes(dir, n)` y `write_bytes(dir, cadena)`.

Escribir en la memoria de juego cambia el juego de verdad: lo que hagas se
guarda en los guardados rápidos y en las partidas.

### `rom`

`rom.read_u8(dir)`, `rom.read_u16(dir)` y `rom.size()`. Usan direcciones
SNES con mapa HiROM, por ejemplo `$C00000`.

### `ppu`

| Función | Hace |
|---|---|
| `ppu.get_color(i)` / `ppu.set_color(i, r, g, b)` | Paleta CGRAM, índice 0..255, canales 0..31 |
| `ppu.read_vram(palabra)` / `ppu.write_vram(palabra, valor)` | VRAM, palabras 0..0x7FFF |
| `ppu.scroll(capa)` | `h, v` de la capa BG 1..4 |

El juego sube paletas de vez en cuando. Para tintar sin acumular, recuerda
lo que escribiste (mira `mods/night-mode`).

### `input`

- `input.held(jugador)` y `input.pressed(jugador)`: máscaras de botones del
  frame actual. `jugador` es 1 o 2 y, si se omite, 1.
- Constantes: `BUTTON_B`, `BUTTON_Y`, `BUTTON_SELECT`, `BUTTON_START`,
  `BUTTON_UP`, `BUTTON_DOWN`, `BUTTON_LEFT`, `BUTTON_RIGHT`, `BUTTON_A`,
  `BUTTON_X`, `BUTTON_L` y `BUTTON_R`.
- Para cambiar el mando, devuelve las máscaras nuevas desde
  `HOOK_BEFORE_UPDATE`.
- `input.key_down("F")` y `input.key_pressed("F")`: teclado. Los nombres
  son los de SDL (`"A"`, `"Space"`, `"Left Shift"`, `"F3"`, `"Keypad 1"`…).
  Devuelven `false` con la consola o el menú abiertos, y siempre en el
  headless.
- `input.rumble(fuerza, frames)`: vibración del mando, `fuerza` de 0 a 1.

### `hud` — dibujo (solo dentro de `HOOK_ON_HUD_RENDER`)

Se dibuja en píxeles del juego: 256×224 en 4:3, o más ancho en 16:9
(usa `hud.width()`). El dibujo va encima de la imagen y debajo de los
filtros CRT.

Colores: `0xRRGGBB` es opaco. Para usar transparencia, construye el color
con `hud.rgba(r, g, b, a)`.

| Función | Hace |
|---|---|
| `hud.width()`, `hud.height()` | Tamaño del lienzo |
| `hud.rect(x, y, w, h, color)` / `hud.rect_outline(...)` | Rectángulo relleno o solo el borde |
| `hud.pixel(x, y, color)` | Un píxel |
| `hud.text(texto, x, y, color, escala, sombra)` | Texto con fuente 6×10 (Latin-1, acentos incluidos); `\n` salta de línea; devuelve el ancho |
| `hud.measure(texto, escala)` | `ancho, alto` del texto |
| `hud.load_image("archivo.png")` | Carga un PNG de la carpeta del mod (hasta 1024×1024); devuelve un id |
| `hud.image(id, x, y, escala, voltear)` | Dibuja la imagen |
| `hud.image_size(id)` | `ancho, alto` de la imagen |
| `hud.image_part(id, sx, sy, sw, sh, x, y, escala, voltear, alfa)` | Dibuja un trozo (para hojas de sprites); `alfa` de 0 a 255 |
| `hud.line(x0, y0, x1, y1, color)` | Línea |
| `hud.circle(x, y, radio, color, relleno)` | Círculo; `relleno` es `true` si se omite |

### `audio` — sonidos y música

Los archivos se buscan en la carpeta del mod. Se mezclan con el sonido del
juego (después del SPC y del MSU-1) y se callan con el menú abierto.

| Función | Hace |
|---|---|
| `audio.load_sound("x.wav")` | Carga un efecto (`.wav` PCM de 8/16 bits o `.ogg`, hasta 60 s); devuelve un id |
| `audio.play(id, volumen, panorama, tono)` | Lo reproduce; `panorama` de -1 a 1, `tono` 1 = normal; devuelve el id de la voz |
| `audio.stop(voz)` | Corta esa voz |
| `audio.load_music("x.ogg")` | Abre una pista larga (`.ogg` por streaming, o `.wav`) |
| `audio.play_music(id, volumen, bucle)` | La empieza desde el principio; `bucle` es `true` si se omite |
| `audio.stop_music(id)`, `audio.resume_music(id, true)` | Pausa o reanuda |
| `audio.music_volume(id, v)`, `audio.music_playing(id)` | Volumen y estado |
| `audio.game_volume(v)` | Baja la música y efectos del juego (0 a 1), por ejemplo para poner tu propia música; si varios mods lo piden, gana el más bajo |

### Guardado y opciones de menú

| Función | Hace |
|---|---|
| `mod_storage_save(clave, valor)` | Guarda `valor` en `mod_storage/<id>.txt` |
| `mod_storage_load(clave)` | Devuelve la cadena guardada, o `nil` |
| `mod_storage_load_number(clave)` | Devuelve el valor como número, o `nil` |
| `mod_storage_load_bool(clave)` | Devuelve el valor como booleano, o `nil` |
| `mod_storage_remove(clave)` | Borra la clave |
| `hook_mod_menu_checkbox(nombre, defecto, fn(v))` | Casilla en las opciones del mod |
| `hook_mod_menu_slider(nombre, defecto, min, max, fn(v))` | Deslizador |
| `hook_mod_menu_button(nombre, fn())` | Botón |

Las opciones de casilla y deslizador recuerdan su valor entre sesiones: al
cargar el mod, la función recibe una vez el valor guardado.

### Otros

| Función o variable | Hace |
|---|---|
| `print(...)`, `log(...)` | Escriben en la terminal y en la consola, con el id del mod |
| `notify(texto)` | Muestra un aviso en pantalla unos segundos |
| `require("modulo")` | Carga `modulo.lua` de la carpeta del mod; `a.b` busca `a/b.lua` |
| `run(fn, ...)` / `wait(frames)` | Tareas: `run` lanza una corrutina y `wait` la duerme esos frames de juego |
| `hook_chat_command(nombre, ayuda, fn(args))` | Comando `/nombre` en la consola; `fn` recibe el resto de la línea. Si devuelve `false`, se muestra la ayuda |
| `shared_set(clave, valor)`, `shared_get(clave)` | Valores (número, cadena, booleano) compartidos entre todos los mods; `nil` borra |
| `mod_enabled(id)` | `true` si ese mod está activo |
| `LEVEL_EXIT_COMPLETE`, `LEVEL_EXIT_DEATH`, `LEVEL_EXIT_QUIT` | Motivos de `HOOK_ON_LEVEL_EXIT` |
| `ANIMAL_RAMBI`, `ANIMAL_EXPRESSO`, `ANIMAL_WINKY`, `ANIMAL_ENGUARDE`, `ANIMAL_SQUAWKS` | Ids de sprite de los animales |
| `MOD_ID`, `MOD_NAME`, `DKC_MOD_API_VERSION` | Datos del mod y versión de la API |

## Ejemplos incluidos (`mods/`)

| Mod | Qué muestra |
|---|---|
| `hud-info` | HUD con opciones (casilla y deslizadores) |
| `level-timer` | Meta y muerte, guardado de récords, imagen PNG y botón de menú |
| `stats` | Eventos de enemigos, animales y fichas; contador en pantalla y `/stats` |
| `commands` | Comandos de consola (`/vidas`, `/bananas`, `/letras`, `/info`, `/enemigo`) |
| `infinite-lives.lua` | Mod de un solo archivo que escribe en la memoria |
| `moon-jump.lua` | Leer el mando y mover al jugador (`set_actor`) |
| `night-mode` | Tintar la paleta con `ppu` |
| `_template` | Plantilla para empezar |

La tabla de entradas sale de los nombres `EntranceID` del desensamblado de
DKC1 de Yoshifanatic1 (`tools/data/dkc1_entrances.txt`);
`tools/gen_mod_levels.py` genera `runner/dkc1_mod_levels.inc`.

## Diferencias con sm64coopdx

Lo que coopdx hace y aquí no está, y por qué:

- **Juego en red.** coopdx sincroniza objetos y jugadores con código del
  propio port; aquí el juego es la ROM recompilada tal cual, sin modelo de
  red.
- **Crear objetos nuevos o cambiar su comportamiento** (`spawn_object`,
  `hook_behavior`). En DKC eso exige llamar rutinas internas del juego; por
  ahora solo se pueden leer y modificar los actores que ya existen
  (`dkc.actors`, `dkc.set_actor`).
- **Modelos y texturas personalizados.** Se puede cambiar la paleta y la
  VRAM con `ppu`, y dibujar PNG encima con `hud`; no hay reemplazo de
  sprites por archivos.

## Pruebas sin ventana

El ejecutable headless carga mods solo si se lo pides:

```bash
DKC1_MODS=hud-info,level-timer DKC1_MODS_DIR=mods ./build/linux/dkc1_snesrecomp_headless "Donkey Kong Country (USA).sfc" 600
```

- `DKC1_USER_DIR` guarda el almacenamiento de los mods en disco; sin ella
  todo queda en memoria.
- `DKC1_MODS_MENU=dar` abre el menú y pulsa teclas: `u`/`d`/`l`/`r` son
  las flechas, `a` acepta y `b` vuelve. Sirve para hacer capturas con
  `DKC1_FRAME_PPM_*`.
- `DKC1_MODS_WATCH=1` activa la recarga automática (por defecto, solo en
  escritorio).
- `state_save` y `state_load` de los scripts `.dks` también escriben y leen
  el archivo `.mods`.
- `DKC1_MODS_CONSOLE="help;vidas 9"` ejecuta comandos de consola al
  empezar y deja la consola abierta. Con `DKC1_MODS_CONSOLE_FRAME=N` los
  ejecuta después del frame N (por ejemplo, ya dentro de un nivel).
- Sin `DKC1_MODS`, el headless funciona exactamente igual que antes: los
  hashes de regresión no cambian.

## Mantenimiento

- `tools/gen_mod_symbols.py` regenera `runner/dkc1_mod_symbols.inc` (los
  nombres de `dkc.wram` y `dkc.actor_fields`) a partir de
  `dkc1_wram_gen.h`. `--check` avisa si el archivo está desfasado.
- `tools/gen_mod_font.py` regenera la fuente a partir de X11 misc-fixed
  6×10, que es de dominio público.
- `tools/gen_mod_levels.py` regenera `runner/dkc1_mod_levels.inc` (nombres
  de niveles y entradas) y `runner/dkc1_mod_sprites.inc` (nombres de
  sprites). `--check` avisa si el archivo está desfasado.
- La carga de PNG usa `third_party/stb/stb_image.h` y la de OGG
  `third_party/stb/stb_vorbis.c` (compilado aparte en
  `runner/dkc1_mods_vorbis.c`), ambos con licencia MIT o de dominio público.
