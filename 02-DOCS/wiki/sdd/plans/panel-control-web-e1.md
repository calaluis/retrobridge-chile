---
type: plan
title: Plan — Panel web E1, estado de solo lectura
description: CÓMO muestra el panel web el estado de D1–D8, C:, fuentes, Wi-Fi, microSD, paquete y capacidades, sin escribir nada, con presupuesto de heap, RAM interna e IRAM medido contra E0.
tags: [sdd, plan, firmware, web]
timestamp: 2026-12-07T00:00:00Z
topic: sdd
slug: panel-control-web-e1
branch: feat/panel-web-e1
status: draft
---

# Plan — Panel web E1: estado de solo lectura

> Spec: [panel-control-web](../specs/panel-control-web.md), etapa E1 (CA4, CA5; CA2, CA3 y CA11 en todas).
> Base: `main` `2247901` (PR #137, E0 cerrado sin validar del todo). Rama `feat/panel-web-e1`.
> Plan aprobado por el responsable el 2026-12-07 («I approve E1»).
> Condición del responsable para E1: presupuesto de memoria y evaluación de IRAM antes de implementar.
> **Replanteo (2026-12-07, revisión 2, pendiente de aprobación):** el responsable detuvo la aceptación de T4. Pidió
> un panel de control **independiente** en `/`, no una sección dentro del visor `/logs`. Se conservan `/api/state`,
> `PanelState`, `PanelSlot` y la publicación SIO (T0–T3); cambian las páginas (§2.1, T3b) y T4 se repite.

## 1. Idea

El panel solo **lee**. La tarea SIO ya conoce el estado; lo publica en una foto pequeña y el servidor la copia
y la sirve. El servidor nunca llama al menú, al reproductor ni a la microSD. No hay POST, ni GPIO, ni puertas, ni
escritura en NVS o microSD.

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
- **CA5, sección Cinta oculta en `menu-sio`:** en ese paquete `PanelState` no lleva `C:` y el JSON no tiene la
  clave `tape` (no `null`, ausente); la página solo crea la sección Cinta si la clave existe. Capacidad decidida
  por `CONFIG_RB_MENU_SIO_TAPE_OUTPUT` al compilar, no por la página.

### 2.1 Páginas y navegación (revisión 2)

- **Dos páginas estáticas e independientes**, en flash (`.rodata`), servidas por `DiagApi` sin token y solo a la
  red privada, como `/logs` en E0:
  - **`/` — panel de control.** Tarjetas: **Unidades** (D1–D8: nombre o «vacía», marca de solo lectura),
    **Cinta** (`C:`: nombre, bloque n/total; solo si `/api/state` trae la clave `tape`, CA5), **Fuentes** (SD y
    servidores TNFS en el orden del menú), **Conectividad** (Wi-Fi: palabra de estado; microSD sí/no),
    **Sistema** (paquete, versión, capacidades: casetera sí/no; «solo lectura» en E1).
  - **`/logs` — visor de registros:** el de E0 sin la sección «Estado» de T3.
- **Navegación común:** una barra superior igual en las dos páginas, con «Panel» y «Registros», campo de token y
  estado de conexión. El token se guarda en `sessionStorage` con la misma clave en ambas: se escribe una vez.
- **Responsive:** CSS en línea, sin bibliotecas ni recursos externos (la CSP sigue igual). Una columna hasta
  600 px; rejilla de 2–3 columnas por encima. Modo claro u oscuro según el sistema. Todo texto con `textContent`.
- **Consulta:** `/api/state` cada 2 s solo con la pestaña visible (`visibilitychange`); sin token no se consulta.
  Ante 401, 429 o 503 la tarjeta dice por qué y vacía los datos viejos.
- **Preparado para E2–E5:** el panel es una «cáscara» con una tabla de vistas (`id`, título, etapa, capacidad que
  la habilita). En E1 solo existe la vista Estado. E2 (unidades y cinta), E3 (fuentes), E4 (archivos) y E5 (Wi-Fi)
  añaden su vista y sus rutas con su propio plan; la barra solo muestra una vista si `/api/state` declara su
  capacidad. E1 no agrega ningún botón ni método distinto de GET.
- **Servidor:** `max_uri_handlers` 4 → 5 (se suma `/`). Las dos páginas comparten el bloque de CSS y la barra como
  constantes de texto unidas al compilar, sin copias en RAM.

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

Origen del espacio: dos copias de `PanelState` (~700 B cada una: la de la tarea SIO y la del servidor) en `.bss`;
el JSON usa el `g_out` que ya existe. Nada en el heap por petición.
Revisión 2: la página `/` va en flash (`.rodata`), DRAM estática +0 B; un manejador URI más (decenas de bytes de
heap). El presupuesto no cambia. Medido en T3: DRAM estática +1 440 B, IRAM +0 B.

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
- **Host, páginas (T3b):** `/` y `/logs` responden HTML sin token solo en red privada (403 fuera); `/` consulta
  `/api/state` y crea la tarjeta Cinta solo si existe `tape`; `/logs` ya no consulta `/api/state`; ninguna usa
  `innerHTML`, `outerHTML`, `insertAdjacentHTML` ni `document.write`; ambas tienen la barra con los dos enlaces y la
  misma clave de `sessionStorage`; ninguna contiene el token; la ruta `/` no se confunde con otra (404 intacto).
- **CI:** compilación, tres paquetes en verde, `size.txt` con la diferencia anotada y la comprobación de IRAM.
- **Placa (T4, banco USB, solo con autorización):** CA4 en el panel `/` frente a la consola del menú
  (`sio status`, `cas status`); navegación `/` ↔ `/logs`; vista en móvil y en escritorio; CA2; CA3 en el panel,
  `/api/state` y la exportación de `/logs`; `mem` según §3.
- **CA11 y SIO en el 65XE:** pendientes como en E0 (T2b). Se prueban solo tras una decisión escrita sobre R2, R6 y R7.

## 6. Riesgos

- **Foto incoherente o UB** (el servidor lee mientras la tarea SIO escribe): carga útil atómica, vallas
  `release`/`acquire`, prueba TSan y comprobación del objeto ESP32.
- **Lector que no termina:** máximo 4 intentos y 503.
- **Coste en la tarea SIO:** copiar ~700 B solo cuando cambia la versión. Se mide el paso SIO más lento
  (`SIO diag resumen`) en T4 frente a E0.
- **Filtración de datos de red:** `PanelState` no tiene campos de red; prueba de host y CA3 en placa.

## 7. Tareas

| T | Qué | CA | Riesgo | Comprobación | Dep. |
|---|---|---|---|---|---|
| T0 | Comprobación de IRAM en la CI (falla si sube > 128 B) | — | 1 | CI verde en la base; roja con un `IRAM_ATTR` de prueba local | — |
| T1 | `PanelState` + `formatState` (componente puro) | CA3, CA5 | 1 | pruebas de host rojas → verdes | — |
| T2 | `PanelSlot`: seqlock con carga atómica, 4 intentos | CA11 (diseño) | 2 | TSan sin avisos en la CI; pruebas deterministas; `check_atomic_calls` del objeto ESP32 con `probe` | T1 |
| T3 | Tarea SIO publica; `/api/state` por `DiagApi`; sección en la página; Cinta solo con `tape` | CA2, CA3, CA4, CA5 | 2 | pruebas de host de autenticación y privacidad + CI + `size.txt` dentro de §3 | T1, T2 |
| T3b | Panel `/` independiente; `/logs` solo registros; barra común; responsive; tabla de vistas para E2–E5 | CA2, CA3, CA4, CA5 | 1 | pruebas de host de §5 (páginas) + CI + `size.txt` dentro de §3 | T3 |
| T4 | Banco USB: panel `/`, navegación, CA2–CA5 y `mem` (flash con autorización) | CA2–CA5 | — | tabla en el FTD frente a E0 | T3b |
| T5 | FTD y PR | — | 0 | revisión independiente | T4 |

**Hecho T3 (2026-12-07, `5cedd47`):** `/api/state` por `DiagApi` (mismas reglas que `/api/status`; 503 sin cuerpo),
sección Estado con `textContent`, mapeo menú → panel en `main/panel_build.cpp` (probado en host; fuente 1 «SD» como el
menú), posición de la cinta en una palabra atómica de `TapeProgress`, `MenuController::driveLocked`. Panel de 3 lentes
en 2 rondas, limpio. CI manual 47871696600 en verde. `size.txt` de `menu-sio` frente a `133e10c` (E0 + solo CI):
DRAM estática +1 440 B (≤ +2 048), IRAM +0 B (119 267), imagen +3 800 B. Sin flashear: la medida de `mem` es T4.

## 8. Analyze

- Spec E1 ↔ T1, T3; CA4 ↔ T3, T4; CA5 ↔ T1, T4; CA2 ↔ T3, T4; CA3 ↔ T1, T4 (incluida la exportación, pendiente de E0).
- Condición del responsable (presupuesto e IRAM) ↔ §3, T0, T3, T4.
- Concurrencia (sin UB, lock-free, sin bloqueo ni asignación en la tarea SIO, lector acotado) ↔ §2, T2, pruebas TSan y objeto ESP32.
- Restricciones: solo lectura, sin GPIO, sin puertas, rama propia, flash solo con autorización ↔ §1, §4, T4.
- Pendientes de E0 (T2b: CA11 y SIO en el 65XE; CA3 de la exportación; reposo sin token) se conservan; CA3 de la
  exportación se cubre en T4 con `/api/logs`.

## 9. Decisiones para el responsable

- Aprobar este plan y los números del presupuesto de §3.
- Autorizar más adelante, en T4, los flasheos por USB (E1 y la vuelta a `menu-sio-cinta`).
- **Revisión 2:** aprobar §2.1 y T3b. Estado actual: T4 detenido; la placa quedó con `menu-sio` E1 `5cedd47`
  (banco USB, sin 65XE). Lectura al arrancar: `internal` 75 131 B, `min8` 1 939 244 B (dentro de §3). Decidir si
  se restaura `menu-sio-cinta` `a07e417` ahora o al cerrar T4.
- Confirmar si la spec debe nombrar las rutas (`/` panel, `/logs` registros); hoy no las fija.
- Confirmar (surgió en T3): las fuentes TNFS salen en `/api/state` con su nombre de servidor, como en el menú del
  65XE. El redactor oculta IPv4, MAC y secretos, pero no un nombre de host (p. ej. `nas.local`). Solo lo ve un cliente
  de la red privada con token.
