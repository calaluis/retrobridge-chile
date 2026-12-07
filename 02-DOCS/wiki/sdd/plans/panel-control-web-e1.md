---
type: plan
title: Plan — Panel web E1, estado de solo lectura
description: CÓMO muestra el panel web el estado de D1–D8, C:, fuentes, Wi-Fi, microSD, paquete y capacidades, sin escribir nada, con presupuesto de heap, RAM interna e IRAM medido contra E0.
tags: [sdd, plan, firmware, web]
timestamp: 2026-12-07T00:00:00Z
topic: sdd
slug: panel-control-web-e1
branch: feat/panel-web-e1
status: approved
---

# Plan — Panel web E1: estado de solo lectura

> Spec: [panel-control-web](../specs/panel-control-web.md), etapa E1 (CA4, CA5; CA2, CA3 y CA11 en todas).
> Base: `main` `2247901` (PR #137, E0 cerrado sin validar del todo). Rama `feat/panel-web-e1`.
> Plan aprobado por el responsable el 2026-12-07 («I approve E1»).
> Condición del responsable para E1: presupuesto de memoria y evaluación de IRAM antes de implementar.
> **Revisión 3, aprobada por el responsable el 2026-12-07 («Approve revision 3»; la revisión 2 no se aprobó):** el responsable detuvo la aceptación de T4. Pidió
> un panel de control **independiente** en `/`, no una sección dentro del visor `/logs`. Se conservan `/api/state`,
> `PanelState`, `PanelSlot` y la publicación SIO (T0–T3). Las páginas siguen el mockup del responsable (§2.1) con
> aceptación UI-1 (§2.2); T3b las construye y T4 se repite.
> **Revisión 4, aprobada por el responsable el 2026-12-07 («Aprobar revisión 4»):** el responsable aclaró que el mockup «no es cáscara, es un
> planteamiento funcional que debe desarrollarse» y eligió «ver y explorar». Unidades, Fuentes, microSD y Wi-Fi
> pasan de avisos a vistas que funcionan en **solo lectura**: explorar carpetas de la microSD y de los servidores
> TNFS, detalle de unidades y señal Wi-Fi (§2.3). La escritura sigue en E2–E5. Cambia la spec (§9).

## 1. Idea

El panel solo **lee**. La tarea SIO ya conoce el estado; lo publica en una foto pequeña y el servidor la copia
y la sirve. El servidor nunca llama al menú ni al reproductor. No hay POST, ni GPIO, ni puertas, ni
escritura en NVS o microSD.
Revisión 4: para explorar, el servidor **lee** carpetas de la microSD (por FATFS, que serializa con su propio
cerrojo) y de los servidores TNFS (con su propio cliente). Nunca abre un archivo para leer su contenido ni escribe.

## 2. Contratos

- **`PanelState`** (componente puro, sin ESP-IDF, en `rb_diag_log` o uno nuevo `rb_panel`):
  - D1–D8: el nombre que muestra el menú (máx. 39 bytes, como la línea del 65XE) y si está protegida;
  - `C:`: nombre, segmento y total (solo si el paquete tiene casetera);
  - fuentes: cuántas y sus nombres (máx. `MenuSources::kMaxName`);
  - Wi-Fi conectada o no (**sin** nombre de red, IP ni MAC); microSD presente o no;
  - paquete (`menu-sio` o `menu-sio-cinta`), versión (commit) y capacidades (casetera sí o no).
- **Publicación sin bloqueo (seqlock sin carreras de datos):** `PanelSlot`, en el componente puro.
  - **Carga útil atómica, no solo el contador.** `PanelState` se serializa a un búfer fijo de palabras
    `std::atomic<uint32_t>` (~180 palabras). Toda lectura y escritura de la carga es atómica (`relaxed`), así que no
    hay *data race* ni comportamiento indefinido en C++, aunque el lector vea una mezcla: la mezcla se descarta.
  - **Escritor (solo la tarea SIO, uno solo):** `seq.store(s+1, relaxed)`; `atomic_thread_fence(release)`;
    palabras con `store(relaxed)`; `seq.store(s+2, release)`. Serializa en una variable local (pila de la tarea SIO
    o `.bss`), sin `new`, `malloc`, colas, cerrojos, secciones críticas ni espera. Coste acotado: ~180 almacenes.
    Solo publica cuando cambia la versión del menú o de la cinta.
  - **Lector (solo la tarea del servidor):** `s1 = seq.load(acquire)`; si es impar, reintenta; palabras con
    `load(relaxed)` a una copia local; `atomic_thread_fence(acquire)`; `s2 = seq.load(relaxed)`; válida si
    `s1 == s2`. **Máximo 4 intentos**, sin espera activa larga entre ellos (`taskYIELD` en placa); si fallan los
    4, `/api/state` responde 503 sin cuerpo, nunca una foto mezclada.
  - Un solo escritor por diseño: la función de publicar se llama solo desde la tarea SIO (comentario y prueba).
  - **Lock-free en ESP32:** solo `std::atomic<uint32_t>` (nada de 64 bits). El GCC de Xtensa no lo declara
    *always lock-free*, así que lo comprueba `tools/ci/check_atomic_calls.py check` sobre el objeto (sin
    `__atomic_*`, `__sync_*` ni secciones críticas), con su control negativo `probe`, como ya se hace con
    `cutlog` y `capture`.
- **`formatState(PanelState, out, cap)`:** JSON acotado, con prueba de que cabe en `g_out` (4096 B).
- **Ruta nueva `GET /api/state`**, por `DiagApi::handle` (el mismo camino que `/api/status`): token
  `X-RB-Token` obligatorio (sin token o incorrecto: 401 y cuerpo vacío), solo red privada, bloqueo tras fallos,
  solo GET (otros métodos: 405), las mismas cabeceras (`no-store`, `nosniff`, CSP). Ni el token ni los datos de
  red entran en la respuesta ni en el registro. `max_uri_handlers` 3 → 4.
- **Páginas:** ver §2.1. `/logs` vuelve a ser solo el visor de registros; el estado vive en el panel `/`.
- **CA5, cambiado en T4 por el responsable:** `C:` sale en ambos paquetes cuando la casetera llega al menú
  (`menu-sio-cinta` la muestra vacía desde antes). `tape` trae además `plays` (la casetera maneja DATA IN: solo
  `menu-sio-cinta` con sus puertas abiertas) y `motor` (la línea MOTOR leída en GPIO36, la misma lectura de las
  líneas de diagnóstico del SIO). `tape_capable` sigue diciendo si el paquete reproduce cintas. Sin `tape`
  (sin casetera en el menú) no hay sección Cinta. Nada de esto escribe GPIO ni amplía H4 o M3a.

### 2.1 Páginas, navegación y diseño (revisión 3: el mockup del responsable)

**Referencia visual y funcional:** [mockup de E1](assets/panel-control-web-e1-mockup.png), entregado por el
responsable el 2026-12-07. Manda sobre cualquier otra descripción de este plan. Se respetan su estructura,
distribución, jerarquía visual, navegación lateral e iconografía.

**Cáscara común**, la misma en `/` y en `/logs`:

- **Cabecera** oscura (azul pizarra, texto blanco), de lado a lado:
  - a la izquierda, ícono de mando y la marca «RetroBridge Chile»;
  - a la derecha, ícono Wi-Fi y el estado de la conexión del navegador con la FujiNet:
    - «Conectado» en verde: la última consulta respondió hace menos de 6 s;
    - «Sin conexión» en gris o rojo: la FujiNet no responde.
- **Menú lateral** a la izquierda, sobre fondo gris claro. Seis entradas, cada una con su ícono y en este orden:
  Panel, Unidades, Fuentes, microSD, Wi-Fi, Registros. La entrada activa se marca. «Registros» abre `/logs`; las
  demás son vistas de `/`.
- **Pie** discreto, bajo el contenido: «RetroBridge · <paquete> · <versión>», con datos de `/api/state`. El
  paquete y la versión no tienen tarjeta propia.

**Pantalla de acceso, independiente:**

- Aparece sin token guardado, o cuando el token guardado recibe 401.
- Muestra la cabecera, una tarjeta centrada con un candado, el campo de token (tipo contraseña) y el botón
  «Entrar».
- Mensajes:
  - «Token incorrecto»;
  - «Bloqueado 60 s por intentos fallidos» (429);
  - «La FujiNet no responde».
- El token se guarda en `sessionStorage` (una clave para las dos páginas) y se borra al cerrar la pestaña.
- **Agregado al mockup, aprobado con la revisión 3:** «Salir» al pie del menú lateral. Borra el token y vuelve al
  acceso.

**Vista Panel (`/`)**, en el orden del mockup:

1. Título «Panel de control».
2. Dos tarjetas de estado en una fila:
   - **Wi-Fi:** «Conectado» en verde. Si no, la palabra del estado en español en ámbar: «Sin configurar»,
     «Clave incorrecta», «Sin red», «Conectando»…
   - **microSD:** «Disponible» en verde o «No disponible» en rojo.
3. «Unidades virtuales»: rejilla de 2 columnas con D1–D8. Cada tarjeta lleva:
   - ícono de disco y «Dn:»;
   - a la derecha, en gris, el nombre como en el menú del 65XE, o «Vacía»;
   - la marca «solo lectura» cuando el menú muestra « SL».
4. **Cinta C:** solo si `/api/state` trae `tape` (CA5). Va en el mismo estilo, con ícono de casete, el nombre o
   «Vacía», y «bloque n/total». Se ubica entre las unidades y las fuentes. El mockup no la muestra; esta
   ubicación sigue su jerarquía.
5. «Fuentes disponibles»: una tarjeta con filas separadas por una línea:
   - primero «SD»;
   - después, cada servidor TNFS con ícono de servidor y su nombre como en el menú (CA4), con «Servidor TNFS»
     como rótulo.

**Vistas de las secciones futuras.** Todas son visibles desde E1 y de solo lectura:

| Vista | Qué muestra en E1 | Acciones |
|---|---|---|
| Unidades | D1–D8 y C: en lista, con el nombre completo sin cortar y la marca de solo lectura (mismos datos que el Panel) | E2 |
| Fuentes | La lista de fuentes | E3 |
| microSD | Presente o no | Archivos en E4 |
| Wi-Fi | La palabra de estado | Cambio de red en E5 |

- Cada vista dice: «Solo lectura. Las acciones llegan en una etapa posterior».
- Una entrada se **deshabilita** (gris, `aria-disabled`, no navegable, con el motivo al pasar o tocar) cuando sus
  datos no están en `/api/state`. Ejemplos: sin respuesta, o un paquete sin esa capacidad.
- Según UI-1, una entrada visible o deshabilitada **no** cuenta como capacidad de E2–E5.

**Registros (`/logs`).** Sección independiente con la misma cabecera, menú y acceso. Su contenido es el visor de
E0: categorías, pausa, seguir y exportar. Se quita la sección «Estado» de T3.

**Iconografía:**

- Íconos de línea propios en SVG, de unos 16 px, dibujados para este proyecto (sin copiar bibliotecas de
  terceros).
- Van en un solo `<svg>` de símbolos dentro de la página, coloreados con `currentColor`.
- Lista: mando, cuadrícula (Panel), disco (Unidades y Dn), servidor (Fuentes), carpeta (microSD), Wi-Fi,
  terminal (Registros), casete (C:), candado (acceso) y hamburguesa (menú móvil).

**Responsive:**

- **≥ 768 px:** menú lateral fijo, como el mockup.
- **< 768 px:** el menú se pliega tras un botón hamburguesa en la cabecera.
  - Se abre como cajón sobre el contenido, con `aria-expanded`.
  - Se cierra al elegir una entrada, con Escape o al tocar fuera.
- **Rejillas:** dos columnas desde 480 px y una por debajo.
- **Sin desplazamiento horizontal** a 360 px.
- **Tema:** claro, como el mockup; el modo oscuro queda fuera de E1.

**Comportamiento:**

- `/api/state` se consulta cada 2 s solo con la pestaña visible.
- Al volver a la pestaña se consulta en el acto y el plazo de 6 s de «Conectado» vuelve a contar desde ahí: una
  pestaña oculta nunca muestra «Sin conexión» por la pausa.
- Ante 503, las tarjetas dicen «Estado no disponible, reintentando» y vacían los datos viejos.
- Todo el texto va con `textContent`. No hay recursos externos y la CSP no cambia.

**Servidor:**

- `max_uri_handlers` pasa de 4 a 5: se suma `/`.
- Cabecera, menú, íconos y CSS son constantes de texto en flash, compartidas por las dos páginas al compilar.
- E1 no agrega métodos distintos de GET.

### 2.2 Aceptación visual y funcional (UI-1 de HUMENGIA, DEC-004)

**Recorrido comprometido en E1:** el usuario autorizado entra con su token, ve el estado de la FujiNet, recorre
las secciones y los registros, y sale. Todo desde el navegador, sin herramientas de desarrollo.

Se distinguen tres niveles:

| Nivel | Estado | Qué cubre |
|---|---|---|
| Implementación interna | Hecha | T0–T3 |
| Verificación técnica | Pendiente | Host, CI y vista previa local (T3b) |
| Capacidad efectiva de uso | Pendiente | Solo «ver estado»; la observa el responsable en la placa (T4) |

Criterios de aceptación:

- **UI-A1, acceso:**
  - `http://<FujiNet>/` sin token abre la pantalla de acceso.
  - Con el token válido, entra al panel.
  - Con un token incorrecto, dice «Token incorrecto» y no muestra datos.
  - Tras 5 intentos fallidos, dice «Bloqueado 60 s».
- **UI-A2, navegación:**
  - Las seis entradas se alcanzan con clic o toque y con teclado (Tab y Enter).
  - La entrada activa se marca.
  - Registros ↔ Panel funciona sin volver a escribir el token.
  - «Salir» vuelve al acceso.
- **UI-A3, fidelidad al mockup:**
  - Mismo orden: cabecera, menú, título, Wi-Fi y microSD, unidades en 2 columnas, fuentes, pie.
  - Mismos íconos y la misma jerarquía de textos: título > rótulo de sección > nombre > estado.
  - Verdes de estado y «Vacía» en gris.
  - Se compara con capturas a 1280 px junto al mockup.
- **UI-A4, datos fieles (CA4, CA5):**
  - D1–D8, C: y las fuentes son iguales a lo que dice la consola del menú (`sio status`, `cas status`).
  - Sin la sección Cinta en `menu-sio`.
- **UI-A5, retroalimentación:**
  - Si la FujiNet se apaga o desconecta, en ≤ 6 s la cabecera dice «Sin conexión» y las tarjetas «sin datos».
  - Al volver, se recupera sola.
  - Ante 503, se ve el aviso de reintento.
- **UI-A6, responsive:**
  - A 375 px: hamburguesa, el cajón abre y cierra, una columna, sin desplazamiento horizontal.
  - A 1280 px: el menú es fijo y hay 2 columnas.
  - Se verifica en el teléfono y en el PC del responsable.
- **UI-A7, secciones futuras:**
  - Unidades, Fuentes, microSD y Wi-Fi muestran sus datos de solo lectura (revisión 4: vistas y explorador de §2.3; el aviso de etapa solo nombra lo que falta: cambiar).
  - Sin datos, aparecen deshabilitadas con su motivo.
  - Ninguna ofrece botones de acción.
- **UI-A8, privacidad (CA3):** ni las vistas, ni `/api/state`, ni la exportación de `/logs` muestran clave, SSID,
  MAC ni IP.
- **UI-A9, validación:**
  - El responsable recorre UI-A1 a UI-A8 en la FujiNet real (banco USB, sin el 65XE).
  - Evidencia: capturas sin IP y una nota en el FTD.
  - E1 se declara como capacidad «ver estado», no como operación de unidades, fuentes, archivos ni Wi-Fi.

### 2.3 Revisión 4: vistas que funcionan (ver y explorar)

Cada entrada del menú lateral es una vista útil, no un aviso. Todo de solo lectura; ningún botón cambia nada.

| Vista | Qué hace en E1 | Datos |
|---|---|---|
| Panel | Igual que en la revisión 3 | `/api/state` |
| Unidades | D1–D8 (y C:) a lo ancho: nombre completo, tipo (ATR, XEX, CAS por la extensión), solo lectura, vacía | `/api/state` |
| Fuentes | Lista de fuentes; cada una se abre en el explorador | `/api/state` + `/api/dir` |
| microSD | Presente o no, capacidad de la tarjeta; explorador de la fuente 1 | `/api/state` + `/api/dir` |
| Wi-Fi | Estado y calidad de señal (barras y dBm). **Nunca** SSID, IP, MAC ni clave | `/api/state` |
| Registros | El visor `/logs` | sin cambio |

**Explorador** (dentro de Fuentes y microSD): ruta como migas (`SD › JUEGOS`), carpetas primero y luego imágenes,
en orden alfabético sin mayúsculas, como el menú del 65XE. Clic en una carpeta entra; «Subir» vuelve. De a 20
entradas (una pantalla del menú), con «Más». Una imagen se ve con su tipo; no se abre ni se monta (eso es E2).

**Ruta nueva `GET /api/dir?src=<n>&path=<ruta>&after=<d|f>:<nombre>`**, por `DiagApi::handle`, con las mismas reglas de
`/api/state` (token, red privada, bloqueo, solo GET, cabeceras):
- `src` es el número de la fuente (1 = microSD; 2… = servidores en el orden del menú). Nunca un nombre de host:
  el servidor toma el destino de sus propias fuentes, no de la petición.
- `path` relativo a la raíz de la fuente: solo ASCII imprimible, ≤ 128 B, sin `..`, sin `\`, sin componentes que
  empiecen con `.`. Si no, 400 sin cuerpo.
- Mismo filtro que el menú: solo carpetas e imágenes (`.atr`, `.xex`, `.cas`); nada que empiece con `.`. Así no
  aparecen `retrobridge-wifi.txt`, `retrobridge-diag.txt` ni otros archivos de configuración.
- Respuesta: `{"src":n,"path":"…","entries":[{"name":"…","dir":bool}],"total":t,"more":bool}`. Nombres
  por el mismo `Redactor` y escape que `formatState`; un nombre o una ruta que el redactor cambiaría no sale (la
  ruta da 400). Página por cursor: `after` es la última entrada vista; una sola pasada guarda las 20 siguientes en
  memoria fija (sin offset: una carpeta que cambia no repite ni salta nombres).
- Códigos sin cuerpo: 400, 401, 403, 404 (fuente o carpeta), 414 (consulta > 512 B), 429, 503 (sin estado,
  sin memoria, error de lectura), 504 (TNFS no responde), 507 (TNFS: posibles subcarpetas > 1 KB de nombres).
- Fuente que no responde (TNFS) en 10 s (calibrado en T4; antes 3 s): 504 sin cuerpo; la página dice «El servidor no
  responde». TNFS da un nombre por READDIR: una página cuesta un viaje por entrada de la carpeta.
- Una exploración a la vez (el servidor HTTP tiene una sola tarea). TNFS: cliente propio, creado por petición en el
  heap y liberado al terminar (MOUNT, OPENDIR/READDIR, UMOUNT), sin tocar el cliente del menú.
- microSD: `opendir`/`readdir` desde la tarea del servidor. No se llama a `f_getfree` (puede recorrer la FAT y
  retener el cerrojo segundos); la capacidad sale del CSD de la tarjeta, leído al montar.

**Wi-Fi en `/api/state`:** campo nuevo `rssi` (dBm, entero) leído en la tarea del servidor al responder
(`esp_wifi_sta_get_ap_info`, solo el campo `rssi`; el resto de la estructura se descarta sin copiar). Campo nuevo
`sd_mb` (capacidad en MB). Ninguno es dato de red identificable.

**UI-A10, explorar (UI-1):** con el token, el usuario abre microSD y una fuente TNFS, entra a una carpeta, vuelve y
pide «Más»; los nombres son los mismos que lista el menú del 65XE en esa carpeta. Sin token, `/api/dir` da 401.
Un `path` con `..` da 400. Ningún archivo de configuración aparece.

**UI-A11, el SIO no se resiente:** con el 65XE cargando un juego (cuando se autorice el banco con SIO), explorar la
microSD no produce error de carga. Hasta entonces, en banco USB: `SIO diag resumen` sin pasos más lentos que en E0.

## 3. Presupuesto de memoria (contra E0 `873ab4a`, banco USB)

Base medida en E0 con token: `internal` 76 647 B al arrancar y 76 279 B tras uso; `free8` 1 959 019 B;
`min8` 1 933 884 B; IRAM 119 267 B de 131 072 B (91,0 %), según `size.txt`.

| Medida | Presupuesto E1 | Cómo se comprueba |
|---|---|---|
| DRAM estática (`.bss` + `.data`) | ≤ +2 048 B frente a E0 | `size.txt` del paquete `menu-sio`, CI |
| RAM interna al arrancar (`internal`) | ≥ 74 000 B (≤ −2,6 KB) | `mem` en banco USB |
| RAM interna tras 5 min con `/api/state` cada 1 s | ≥ 73 000 B y sin bajar de forma sostenida | `mem` |
| Heap total (`min8`) tras uso | ≥ 1 920 000 B | `mem` |
| IRAM | **+0 B** (ningún `IRAM_ATTR`; tolerancia ≤ +128 B por el enlazador) | `size.txt` |
| Pila del servidor | sin cambio (6144 B); marca de agua ≥ 1024 B libres | `uxTaskGetStackHighWaterMark` en `/api/status` |
| Revisión 4: heap temporal por `/api/dir` | ≤ 6 KB (cliente TNFS y búfer de lista), devuelto al terminar | `mem` antes y después de 50 exploraciones |
| Revisión 4: DRAM estática | sigue ≤ +2 048 B en total (hoy +1 440) | `size.txt` |
| Imagen (flash), acumulado E1 | **≤ +48 KiB (49 152 B) frente a E0**, en `menu-sio` y en `menu-sio-cinta` (decisión del responsable, 2026-12-07) | `size.txt` de ambos paquetes |

Origen del espacio: dos copias de `PanelState` (~700 B cada una: la de la tarea SIO y la del servidor) en `.bss`;
el JSON usa el `g_out` que ya existe. Nada en el heap por petición.
Revisión 3: las páginas, el CSS y los íconos van en flash (`.rodata`): DRAM estática +0 B, IRAM +0 B, imagen
+≤ 16 KB. Un manejador URI más (decenas de bytes de heap). El presupuesto no cambia. Medido en T3: DRAM estática +1 440 B, IRAM +0 B.

**Se para** la implementación si `size.txt` supera DRAM o IRAM, y la placa si `internal` o `min8` quedan bajo
presupuesto o bajan sin parar. Pasarse exige una decisión del responsable, no un ajuste del plan.

### Evaluación de IRAM (antes de implementar)

- 91 % usado; quedan 11 805 B. E1 no pone código en IRAM: el formato JSON y la copia corren desde flash.
- T0 añade a la CI una comprobación de que IRAM no sube más de 128 B frente a la base fijada en el plan; si
  sube, la CI falla.
- Riesgo fuera de E1: si una etapa futura necesitara IRAM, antes se revisa qué ocupa IRAM hoy (`idf.py size-components`).

## 4. Lo que no cambia

El SIO, el menú del 65XE, las puertas H4/M3a/DATA-IN, la NVS, la microSD, los GPIO y la línea base v1.0.0 + PR #136.
Sin token, el servidor sigue sin escuchar.

## 5. Pruebas

- **Host (TDD):** `PanelState` y `formatState`: JSON válido; cabe en 4096 B con 8 nombres y 8 fuentes al máximo;
  nombres con comillas o controles escapados; sin `C:` cuando no hay casetera (CA5); ninguna cadena de red (CA3).
- **Host, concurrencia con TSan:** prueba `test_panel_slot_concurrency` en el trabajo TSan que ya existe en la CI
  (Clang, `RB_TSAN=ON`, `halt_on_error=1`, comprobación de `__tsan_init`): un hilo escritor publica fotos con
  firma (todas sus palabras derivadas de un número) y un hilo lector lee miles de veces; TSan sin avisos, y toda
  foto aceptada es coherente. Más pruebas deterministas: con `seq` impar o cambiado, el lector rechaza; tras 4
  fallos, la ruta da 503.
- **Objeto ESP32:** `check_atomic_calls.py check --expect panel` sobre el objeto de `PanelSlot` en la CI.
- **Host, autenticación y privacidad de `/api/state`:** sin token, con token incorrecto, fuera de red privada,
  durante el bloqueo y con otro método: misma respuesta que `/api/status` (CA2). El JSON con nombres de prueba que
  imitan una IP, una MAC o el nombre de la red los redacta igual que el registro (CA3).
- **Host, CA5:** sin casetera, el JSON no tiene `tape`; con casetera, sí.
- **Host, páginas (T3b):**
  - `/` y `/logs` responden HTML sin token, solo en red privada (403 fuera de ella).
  - Las dos llevan la misma cabecera y las seis entradas del menú en el orden de §2.1, con su `href` y su ícono
    (`<use href="#i-...">`), más el botón hamburguesa con `aria-expanded` y la regla `@media (max-width:767px)`.
  - `/` tiene la pantalla de acceso, y las secciones en el orden del mockup (estado, unidades, fuentes, pie).
  - La tarjeta Cinta solo se crea si existe `tape`, y `/logs` ya no consulta `/api/state`.
  - Ninguna página usa `innerHTML`, `outerHTML`, `insertAdjacentHTML` ni `document.write`.
  - Ninguna contiene una URL externa ni el token.
  - El 404 se mantiene para cualquier otra ruta.
- **Vista previa local (T3b, verificación técnica, no aceptación):**
  - Las dos páginas se sirven desde el PC (`localhost`) con un `/api/state` simulado: ocho nombres largos, con y
    sin cinta, 401, 429, 503 y sin respuesta, y la recuperación (el servidor simulado se detiene y vuelve).
  - Capturas a 375 px y 1280 px en el navegador del entorno, comparadas con el mockup.
  - Comprobaciones automáticas en la vista previa (JavaScript en el navegador del entorno, con resultado sí o no):
    - a 375 px, `scrollWidth <= clientWidth` en cada vista, sin desplazamiento horizontal;
    - en las vistas, ningún botón salvo hamburguesa, «Entrar» y «Salir»;
    - toda entrada deshabilitada tiene `aria-disabled="true"` y su motivo en `title`;
    - Tab recorre las seis entradas en orden;
    - 429 muestra «Bloqueado 60 s», no «Token incorrecto»;
    - tras detener el servidor, «Sin conexión» en ≤ 6 s; al volver, «Conectado» sin recargar.
  - Se corrige toda diferencia antes de flashear.
- **CI:** compilación, tres paquetes en verde, `size.txt` con la diferencia anotada y la comprobación de IRAM.
- **Placa (T4, banco USB, solo con autorización):** CA4 en el panel `/` frente a la consola del menú
  (`sio status`, `cas status`); navegación `/` ↔ `/logs`; vista en móvil y en escritorio; CA2; CA3 en el panel,
  `/api/state` y la exportación de `/logs`; `mem` según §3.
- **Revisión 4, host:** validación de `path` (`..`, `\\`, punto inicial, largo, no ASCII → 400), filtro (sin archivos
  de configuración), orden, paginación (`from`, `more`), escape y redacción de nombres, 401 y bloqueo, 504 de TNFS,
  todo con un directorio falso y un `DatagramPort` falso. Vista previa local del explorador con carpetas largas.
- **CA11 y SIO en el 65XE:** pendientes como en E0 (T2b). Se prueban solo tras una decisión escrita sobre R2, R6 y R7.

## 6. Riesgos

- **Foto incoherente o UB** (el servidor lee mientras la tarea SIO escribe): carga útil atómica, vallas
  `release`/`acquire`, prueba TSan y comprobación del objeto ESP32.
- **Lector que no termina:** máximo 4 intentos y 503.
- **Coste en la tarea SIO:** copiar ~700 B solo cuando cambia la versión. Se mide el paso SIO más lento
  (`SIO diag resumen`) en T4 frente a E0.
- **Filtración de datos de red:** `PanelState` no tiene campos de red; prueba de host y CA3 en placa.
- **Revisión 4, el servidor toca la microSD:** el cerrojo de FATFS puede demorar una lectura del SIO unos ms
  mientras se lee una carpeta. Se mide en T4 (`SIO diag resumen`) y en UI-A11. Si empeora, se para.
- **Revisión 4, salir de la raíz o listar secretos:** validación de `path`, filtro del menú y pruebas de host.
- **Revisión 4, TNFS:** un segundo cliente abre otra sesión en el servidor; se cierra siempre (también en error).
  Plazo de 10 s para no dejar colgada la tarea HTTP (calibrado en T4: 457 `.cas` pasaban de 3 s por Wi-Fi).

## 7. Tareas

| T | Qué | CA | Riesgo | Comprobación | Dep. |
|---|---|---|---|---|---|
| T0 | Comprobación de IRAM en la CI (falla si sube > 128 B) | — | 1 | CI verde en la base; roja con un `IRAM_ATTR` de prueba local | — |
| T1 | `PanelState` + `formatState` (componente puro) | CA3, CA5 | 1 | pruebas de host rojas → verdes | — |
| T2 | `PanelSlot`: seqlock con carga atómica, 4 intentos | CA11 (diseño) | 2 | TSan sin avisos en la CI; pruebas deterministas; `check_atomic_calls` del objeto ESP32 con `probe` | T1 |
| T3 | Tarea SIO publica; `/api/state` por `DiagApi`; sección en la página; Cinta solo con `tape` | CA2, CA3, CA4, CA5 | 2 | pruebas de host de autenticación y privacidad + CI + `size.txt` dentro de §3 | T1, T2 |
| T3b | Cáscara del mockup (cabecera, menú lateral, íconos, acceso, cajón móvil); vista Panel; vistas futuras de solo lectura; `/logs` en la cáscara | CA2–CA5, UI-A1–A8 (técnico) | 1 | pruebas de host de §5 + vista previa local a 375 y 1280 px frente al mockup + CI + `size.txt` dentro de §3 | T3 |
| T3c | `/api/dir` de la microSD (validación, filtro, orden, página) + capacidad `sd_mb` | CA2, CA3, UI-A10 | 2 | pruebas de host de §5 + CI + `size.txt` | T3 |
| T3d | `/api/dir` de fuentes TNFS (cliente propio, plazo, 504) | CA2, CA3, UI-A10 | 2 | pruebas de host con puerto falso + CI | T3c |
| T3e | Vistas Unidades, Fuentes, microSD (explorador) y Wi-Fi (`rssi`) en la página | UI-A3–A8, UI-A10 | 1 | pruebas de host de la página + vista previa local + CI + `size.txt` | T3b, T3c, T3d |
| T4 | Banco USB: recorrido UI-A1–A11 por el responsable (PC y teléfono), CA2–CA5 y `mem` (flash con autorización) | CA2–CA5, UI-A1–A11 | — | capturas sin IP y tabla en el FTD frente a E0 | T3e |
| T5 | FTD y PR | — | 0 | revisión independiente | T4 |

**Hecho T3 (2026-12-07, `5cedd47`):** `/api/state` por `DiagApi` (mismas reglas que `/api/status`; 503 sin cuerpo),
sección Estado con `textContent`, mapeo menú → panel en `main/panel_build.cpp` (probado en host; fuente 1 «SD» como el
menú), posición de la cinta en una palabra atómica de `TapeProgress`, `MenuController::driveLocked`. Panel de 3 lentes
en 2 rondas, limpio. CI manual 47871696600 en verde. `size.txt` de `menu-sio` frente a `133e10c` (E0 + solo CI):
DRAM estática +1 440 B (≤ +2 048), IRAM +0 B (119 267), imagen +3 800 B. Sin flashear: la medida de `mem` es T4.

**Hecho T3c (2026-12-07, `7f3de89` + `a70d289`):** `/api/dir` de la microSD; carpeta leída solo tras el token;
filtro y orden del menú; página de 20 por cursor; `sd_mb` y `rssi` en `/api/state`. Panel de 3 lentes, ronda 1: 414,
503 sin estado o con error a mitad de carpeta, 400 para una ruta que el redactor cambiaría. CI 47887247632 en verde.

**Hecho T4 (2026-12-07, `f9c4bc3`, `91ea143`, `2ab0818`):** banco USB con flash autorizado en cada carga; recorrido del
responsable aceptado; `internal` ≥ 74 575 B y `min8` ≥ 1 935 004 B en todas las medidas; `/logs` anclado y `C:` en
ambos paquetes por pedido del responsable. Evidencia en `02-DOCS/wiki/ftd/panel-control-web-e1.md`.

**Hecho T3e (2026-12-07, `970df35` + `a3a7a61` + `a7a5cc3`):** vistas de solo lectura: rutas `#microsd/…` y
`#fuentes/<n>/…`, explorador con migas, «Subir» y «Más» por cursor, etiquetas ATR/XEX/CAS, textos por código,
reintento (2 s; 10 s tras 504; nunca 400/404/414/507), carpeta olvidada al dejarla; capacidad de la microSD; señal
Wi-Fi en palabras y barras sin SSID, IP ni MAC; cada vista nombra lo que falta y su etapa. Vista previa local con
`/api/dir` simulado (páginas, 404, 504 y su reintento a ~10 s, volver a una carpeta la relee). Panel de 3 lentes,
ronda 1 (errores pegados, caché sin invalidar, «Más» tras 503; 14 cadenas cerradas nuevas); seguridad sin hallazgos.
CI 47924371737 y manual 47924421420 en verde (`f9c4bc3`). **Presupuesto frente a E0** (`size.txt`):

| Paquete | Imagen | DRAM | IRAM | `.rodata` |
|---|---|---|---|---|
| `menu-sio` (E0 `2e7ba14`) | +34 672 B (tope 49 152) | +1 544 B (tope 2 048) | +0 | +25 740 B |
| `menu-sio-cinta` (E0 `133e10c`) | +34 720 B (tope 49 152) | +1 544 B (tope 2 048) | +0 | +25 740 B |

Heap y RAM interna se miden en T4 (`mem`, banco con autorización).

**Hecho T3d (2026-12-07, `22b85e0` + `91efc05`):** `/api/dir` de fuentes TNFS: cliente propio por petición, plazo de
3 s también en MOUNT (`DeadlinePort`), imágenes sin STAT, resto con STAT, 507 si los candidatos no caben en 1 KB,
UMOUNT aunque venza el plazo, heap ≤ 6 KB por petición (`static_assert`). Límites conocidos: la primera búsqueda DNS
de una fuente queda fuera del plazo (se recuerda 60 s; un fallo 30 s); un EAGAIN puede sumar un sueño (≤ 2 s); una
carpeta TNFS llamada `*.atr` se ve como archivo, como en el menú; una subcarpeta con ruta > 255 B queda fuera.
Panel de 3 lentes, ronda 1 (UMOUNT perdido, DNS, 5 lagunas de pruebas).

**Hecho T3b (2026-12-07, `34b3e9a` + `d6fc88c`):** panel en `/` y `/logs` en la cáscara del mockup; páginas solo ASCII
(prueba de host); «Sin conexión» con 5 s + tic de 1 s (≤ 6 s, UI-A5). Vista previa local con `/api/state` simulado: 1280 y
375 px sin desplazamiento horizontal, cajón (Escape), 503, caída en ≤ 5,2 s y recuperación, 5 tokens malos y luego
«Bloqueado 60 s», entradas deshabilitadas con motivo, orden de Tab, `/logs` ↔ `/` sin reescribir el token. Panel de 3
lentes en 2 rondas; la ronda 1 corrigió el reintento de `/logs` tras 429, el sondeo en vuelo al salir (`gen`),
`frame-ancestors 'none'` y pruebas con cadenas cerradas (8 mutantes detectados). Nota para T3e: un `poll()` que se
superpone en el mismo `gen` (volver a la pestaña con uno en vuelo) puede duplicar líneas de `/logs`; bandera «en vuelo».
CI manual 47883094689 en verde. `size.txt` de `menu-sio` frente a T3 `5cedd47`: DRAM +0 B (116 947), IRAM +0 B (119 267),
`.rodata` +19 136 B, imagen +19 200 B. **La imagen supera el tope de +16 KB de §3 en ~2,8 KB** (solo flash; la partición
queda con 70 % libre). Decisión del responsable en §9.

## 8. Analyze

- Spec E1 ↔ T1, T3; CA4 ↔ T3, T4; CA5 ↔ T1, T4; CA2 ↔ T3, T4; CA3 ↔ T1, T4 (incluida la exportación, pendiente de E0).
- Condición del responsable (presupuesto e IRAM) ↔ §3, T0, T3, T4.
- Concurrencia (sin UB, lock-free, sin bloqueo ni asignación en la tarea SIO, lector acotado) ↔ §2, T2, pruebas TSan y objeto ESP32.
- Restricciones: solo lectura, sin GPIO, sin puertas, rama propia, flash solo con autorización ↔ §1, §4, T4.
- Pendientes de E0 (T2b: CA11 y SIO en el 65XE; CA3 de la exportación; reposo sin token) se conservan; CA3 de la
  exportación se cubre en T4 con `/api/logs`.

## 9. Decisiones para el responsable

- **T3b, imagen — decidido (2026-12-07):** el responsable autorizó 48 KiB acumulados de flash frente a E0, sin tocar
  DRAM, heap, RAM interna ni IRAM, y sin sacrificar la fidelidad al mockup ni funciones para ahorrar espacio.

- **Revisión 4:** aprobar §2.3, T3c–T3e y el heap temporal de §3. Cambia la spec: «listar» los archivos de la
  microSD pasa de E4 a E1 (solo ver); en E4 quedan subir, borrar y crear ATR. Se suma explorar las carpetas TNFS.
- Revisión 4: T3b (cáscara, Panel, `/logs`) ya está hecho en el árbol de trabajo, sin commit; se conserva.

- Aprobar este plan y los números del presupuesto de §3.
- Autorizar más adelante, en T4, los flasheos por USB (E1 y la vuelta a `menu-sio-cinta`).
- **Revisión 3:** aprobar §2.1 (mockup), §2.2 (UI-1) y T3b. Estado: T4 detenido; la placa sigue con `menu-sio`
  E1 `5cedd47` (banco USB, sin 65XE); lectura al arrancar `internal` 75 131 B, `min8` 1 939 244 B (dentro de §3).
  Decidir si se restaura `menu-sio-cinta` `a07e417` ahora o al cerrar T4.
- «Salir» y la ubicación de la tarjeta Cinta quedaron aprobados con la revisión 3.
- Confirmar si la spec debe nombrar las rutas (`/` panel, `/logs` registros); hoy no las fija.
- Confirmar (surgió en T3): las fuentes TNFS salen en `/api/state` con su nombre de servidor, como en el menú del
  65XE. El redactor oculta IPv4, MAC y secretos, pero no un nombre de host (p. ej. `nas.local`). Solo lo ve un cliente
  de la red privada con token.
- **Revisión N2 (2026-12-07):** el plazo de TNFS pasa de 3 s a 10 s a pedido del responsable («¿se podrá calibrar?»):
  `Juegos_Calaluis/Roms_CAS` (457 `.cas`) daba 504; desde el PC lista en 1,4 s, por Wi-Fi más de 3 s. Mientras una
  carpeta se lee, la página no marca «Sin conexión» (hasta 12 s) y avisa que puede tardar hasta 10 s.
- **T4, 2026-12-07 (decidido):** `/logs` deja anclados título, botones, filtros y estado. `C:` en ambos paquetes
  con bloque y MOTOR, y en `menu-sio` «No se reproduce en este paquete» («Mostrar C: con aviso»). E1 sigue
  siendo de solo lectura: rebobinar, montar y expulsar quedan en E2 («Solo monitoreo ahora»).
