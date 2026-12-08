---
author: Calaluis
branch: feat/panel-web-e2
status: review
---
# Panel web E2: acciones (panel-control-web E2)

## Intent

Evidencia de T1–T8 del plan `02-DOCS/wiki/sdd/plans/panel-control-web-e2.md` (revisión 3, aprobada el 2026-12-07).
Spec: `02-DOCS/wiki/sdd/specs/panel-control-web.md`. El panel monta, desmonta y vuelve al menú por la misma capa que
usa el menú del 65XE, con token de escritura y una compuerta por el estado del 65XE.

## Scope

Dentro: `ControlRequest` con datos; `MenuOps` en `MenuController`; cola entre la tarea web y la tarea SIO;
`AtariStateTracker`; `POST` y `GET /api/op`; página de acciones (UI-1a–g); `atari` y `d1_menu` en `/api/state`.

Fuera: subir y borrar archivos (E3–E5), la cinta en la placa (CA7, hasta T9b), puertas H4/M3a/DATA-IN, GPIO.

## Checklist

- [x] T1 `ControlRequest` con datos — prueba: `a35572a` + `9e8338f`, revisión.
- [x] T2 `MenuOps` en `MenuController` — prueba: `464ed59` + `a978c16`, panel de 3 lentes.
- [x] T3 cola y compuerta — prueba: `dcedca1` + `a72cf11` + `21e8dcd`, panel de 3 lentes, CI.
- [x] T4 `/api/op` — prueba: `6fe845c` + `00e3d3b`, panel de 3 lentes, 19 pruebas de `op_api`.
- [x] T5 página de acciones — prueba: `0b21f78` + `0c85363` (revisión de seguridad) + `c1ddb53` (textos de D1 vistos
  en T6); simulador local para UI-1a–f.
- [x] T6 presupuesto y banco USB — prueba: `02-DOCS/raw/2026-12-08-banco-panel-web-e2-t6.md`; aceptado por el
  responsable («Acepto T6», 2026-12-08).
- [ ] T7 CA6b en el 65XE — **pendiente**: falta la decisión eléctrica escrita sobre R2, R6 y R7 y la autorización de
  la prueba física. El responsable decidió seguir a T8 (2026-12-08).
- [x] T8 FTD y PR — prueba: este documento y el PR, sin fusionar.

## Evidence

### Tamaño (CI manual, frente a E1 `3e42a46`; tope +24 KiB = 24 576 B)

Medidas definitivas de la implementación de T6 (`c1ddb53`, CI manual 47996010804). Las correcciones de N2 se
miden aparte (abajo).

| Paquete | E1 `3e42a46` | E2 `c1ddb53` | Frente a E1 | DRAM | IRAM |
|---|---|---|---|---|---|
| `menu-sio` | 1 275 296 B | 1 299 504 B | +24 208 B | 117 107 B (+48) | 119 267 B (+0) |
| `menu-sio-cinta` | 1 275 712 B | 1 299 904 B | +24 192 B | 117 107 B (+48) | 119 267 B (+0) |

Con las correcciones N2 (`d93a0f3`, CI del PR 48103368307): `menu-sio` 1 299 712 B (+24 416, margen 160 B),
`menu-sio-cinta` 1 300 112 B (+24 400, margen 176 B), DRAM 117 131 B (+72), IRAM sin cambio en la comprobación
de la CI. Margen casi agotado: cualquier cambio posterior lo pasa.

Final sin diagnósticos (`f3f2c12`, CI del PR 48147650510, 6/6 verde, `verify` OK): `menu-sio` 1 299 792 B (+24 496,
margen 80 B), `menu-sio-cinta` 1 300 208 B (+24 496, margen 80 B), DRAM 117 131 B (+72), IRAM dentro de la comprobación.

Final tras la revisión N2 incremental (`eadf7d6`, CI del PR 48165837313, 6/6 verde, `verify` OK): `menu-sio`
1 299 712 B (+24 416, **margen 160 B**), `menu-sio-cinta` 1 300 144 B (+24 432, **margen 144 B**), DRAM 117 147 B (+88),
IRAM 119 267 B (+0). `be9bb08` (H1) dejó +24 672 B; se recuperó quitando saltos de línea del CSS, del sprite SVG y
del JavaScript tras `;` o `{` (`b682bd1`, `eadf7d6`; `node --check` OK, 128 pruebas). `be9bb08`–`eadf7d6` sin grabar.

El tope del plan era +16 KiB. El responsable lo subió a +24 KiB el 2026-12-08 tras medir T6.

### Memoria en la placa (`menu-sio`, USB, 65XE apagado, SIO desconectado)

| Momento | `internal` (≥ 74 000 / ≥ 73 000) | `min8` (≥ 1 920 000) |
|---|---|---|
| `0c85363` con acciones, al arrancar (25 s) | 74 503 B | 1 941 440 B |
| `0c85363` tras el recorrido del responsable | 74 471 B | 1 939 696 B |
| `c1ddb53` al arrancar (25 s) | 74 503 B | 1 939 680 B |

Pila HTTP libre mínima: 3 188 B (≥ 1 024). Panics 0. Tarea SIO máx 1 125 µs; cerrojo retenido máx 88 µs.

### Tarea SIO frente a E1 (plan §3: la captura máxima de la tarea SIO no sube más de 10 %)

Línea de estado de `/logs`, exportada por el responsable con su token:

| Medida | E1 `3e42a46` (1 106 s) | E2 `0c85363` (790 s, tras 3 órdenes web) | Cambio |
|---|---|---|---|
| Tarea SIO, captura máx | 937 µs (10 capturas) | 1 125 µs (12) | **+20 %: excede el tope** |
| Cerrojo retenido máx | 78 µs | 88 µs | +13 % (sin tope) |
| Pila HTTP libre mín | 2 576 B | 3 188 B | dentro (≥ 1 024) |

Referencia de aceptación (se conserva, responsable 2026-12-08): E1 937 µs; tope +10 % = **1 030,7 µs**.

**Final `f3f2c12`** (optimización `f1c4b49`, sin diagnósticos; mismo instrumento que la referencia E1; USB, SIO
desconectado, 65XE apagado, D1 y D2 con imagen; autorizado): 7 arranques, resumen de los 30 s: 594, 597, 639, 651, 657,
660 y 663 µs, 12 líneas. **Dentro del tope en 7 de 7** (máx 663 µs, −29 % frente a 937). Operación (navegación por
SIO) no medida. Detalle de la investigación: «Medición N2», abajo.

- **Aceptado por el responsable (2026-12-08):** el criterio de rendimiento SIO durante el arranque del paquete final
  `f3f2c12`. Margen de tamaño: **80 B** en los dos paquetes (+24 496 de 24 576).
- **La medición no excluye tiempos:** el instrumento (`line_capture`, `redactor`, `log_ring`) no tiene ninguna
  diferencia frente a E1 `3e42a46`. `f1c4b49` solo retrasa el momento de las dos líneas del deck: siguen saliendo en
  cada arranque (7 de 7) y se miden igual; la tarea SIO deja 12 líneas en `b677e01`, `da41cb6`, `f1c4b49` y `f3f2c12`.
  El deck se aplica en el mismo punto que antes. La métrica mide la captura de cada línea, no el resto del bucle SIO
  (igual que en E1).
- Evidencia cruda: [`2026-12-08-banco-tarea-sio-e1-e2.md`](../../raw/2026-12-08-banco-tarea-sio-e1-e2.md).

**Operación en el 65XE con `f3f2c12`** (SIO conectado y 65XE encendido por el responsable, 2026-12-08; registro
exportado de `/logs` a 2 332 s):

| Momento | Tarea SIO, captura máx | Líneas de la tarea SIO |
|---|---|---|
| Arranque (30 s) | 663 µs | 12 |
| 65XE encendido, menú (1 620 s) | 853 µs | 16 |
| Montar y desmontar D2 desde el menú, arrancar `Congo Bongo.atr` con A, apagar y encender (2 070 s) | 898 µs | 47 |
| Navegar la fuente TNFS 2 y traer un `.ATR` de 133 136 B (2 100 s) | **1 511 µs** | 54 |

- **En operación la tarea SIO supera el tope de 1 030,7 µs**, durante la navegación y la descarga por TNFS desde el menú
  del 65XE. Sin diagnóstico no se sabe qué línea lo fijó. La aceptación del responsable cubre solo el arranque.
- **No hay medida de E1 en operación** con el 65XE: la comparación en operación sigue pendiente.
- Funciona: montar y desmontar D2 desde el menú, arrancar la imagen de D1 con A, apagar el 65XE con D1 de vuelta al
  menú y D1–D8 conservadas. 0 descartadas, 0 cortadas.
- La razón de reinicio `OtherWatchdog` sale en cada reinicio por RTS desde el USB (también en E1 `b677e01`): no es un fallo.
- UI-1f (pausa con un programa corriendo): no hay captura del panel. **Pendiente.**
- **Decisión del responsable (2026-12-08): criterio SIO cumplido.** Se da por cumplido con la evidencia de cargas reales
  (arranque con A, descarga TNFS de 133 KB; 0 reintentos, 0 ACK fallidos, 0 checksum malos, 0 errores de línea). El
  objetivo de fondo es CA11 (sin «EL HOST NO RESPONDE» usando la página durante una carga), que se prueba aparte.
- **CA11 con disco (`f3f2c12`, `menu-sio`, 2026-12-08): cumplido según el responsable.** Arrancó `BRUCELEE.ATR` desde la
  fuente TNFS 2 con A mientras usaba el panel: «el juego cargó sin errores». Consola: 51 órdenes, 0 reintentos, 0 ACK
  fallidos, 0 checksum malos, 0 errores de línea. Las peticiones HTTP no dejan línea propia: el uso del panel durante la
  carga lo afirma el responsable.
- **CA11 con cinta (`f3f2c12`, `menu-sio-cinta`, grabado por USB con autorización del responsable el 2026-12-08):
  cumplido según el responsable.** `tt_river_raid.cas` desde C: cargó «sin errores» con el panel abierto. Consola: DATA IN
  pasa a «cinta», MOTOR encendido, cinta con puertas abiertas.
- El panel muestra «bloque 1/1» con ese archivo: es correcto. `tt_river_raid.cas` tiene `FUJI` + 3 trozos `fsk` y ningún
  `data`; el reproductor une los `fsk` seguidos en un segmento, y el panel cuenta segmentos. Mostrar el avance de una
  cinta FSK (p. ej. % de bytes) sería un cambio nuevo, fuera de E2.

- **Comprobado:** el exceso. **No comprobado:** la causa. Las dos sesiones no hicieron lo mismo (E2 con órdenes web
  y líneas `web_op`), y una captura mide cuánto tarda la tarea SIO en dejar una línea de registro.
- `serve` no espera: `take` y ahora `answer` (N2 H2) usan `lock(0)`.
- Medidas en reposo de `d93a0f3` y del diagnóstico `7693975`: abajo, en «Medición N2». Decisión del exceso:
  **pendiente del responsable**.

### UI-1 por punto

| Punto | Pruebas de host | Simulador local | Placa (`0c85363`/`c1ddb53`) |
|---|---|---|---|
| UI-1a sin token no hay acciones; token incorrecto vuelve a bloquear | sí | sí | desbloqueo visto; token incorrecto **no probado en la placa por decisión del responsable** (2026-12-08; lo considera excesivo en una red local) |
| UI-1b confirmar; «Cancelar» no envía | sí | sí | **pendiente** (solo vista la tarjeta D1) |
| UI-1c una orden a la vez, mismo `rid` | sí | sí | **pendiente** |
| UI-1d un texto por resultado; sin ruta ni token | sí | sí | `result=done` y 3 líneas `web_op` sin ruta ni token; los rechazos, **pendientes** |
| UI-1e recarga recupera por `rid` | sí | sí con `d93a0f3` (3 casos, abajo) | **pendiente** |
| UI-1f pausa con programa o estado desconocido | sí | sí | **pendiente** (65XE apagado en todo T6) |
| UI-1g estilo, íconos y anclajes de E1 | — | sí | capturas del responsable: cabecera, menú lateral, paginación |

### Medición N2 (`d93a0f3` por USB, SIO desconectado, 65XE apagado; autorizada por el responsable)

- Flash: artefacto 16185803644, digest `cfe26aa6…8f52` igual al de la CI; `verify` OK; `write_flash` y `verify_flash` 3/3.
- Tarea SIO en reposo, 5 arranques (resumen de los 30 s por la consola USB): 1 064, 1 084, 1 064, 1 106 y 1 064 µs,
  11 líneas cada uno. E1: una sola muestra, 937 µs con 10 líneas.
- El máximo ya está a los 30 s del arranque, en E1 y en E2. Las órdenes web no lo subieron: 1 125 µs antes y después
  de tres órdenes (`0c85363`). El máximo se fija en el arranque; la causa del exceso **no está atribuida** sin una
  medida equivalente de E1.
- Estado distinto: hoy D1 tiene una imagen asignada (`restored=1`) y aparece la línea extra «fase drive-memory lenta».
  Pero `0c85363` con `restored=0` (como E1) también dio 1 125 µs. Con una sola muestra de E1 no se puede separar
  variación de causa: falta E1 en la misma placa, varios arranques.
- El código de captura (`line_capture.cpp`, `redactor.cpp`) no cambió desde E1.

E1 en la misma placa y el mismo estado (`3e42a46` por USB, autorizado, 5 arranques): 943, 952, 947, 947 y 947 µs,
10 líneas. E2 `d93a0f3`, segunda serie de 5: 1 066–1 106 µs, 11 líneas. Diferencia estable de +12–16 %.

Diagnóstico `7693975` (por USB, autorizado; el resumen nombra la línea de la tarea SIO que fijó el máximo), 6 arranques:
1 119, 1 054, 1 112, 1 145, 1 144 y 1 112 µs. **En los 6, la línea más lenta es la primera de la tarea SIO**:
`cas: deck en el menu (puertas cerradas)`, a ~1,77 s del arranque.

- La línea siguiente de la tarea SIO (`cas: sin M3a…`, más larga, mismo camino) sale 4 ms después y no fija el
  máximo. El coste está en la **primera** captura de la tarea SIO, no en el texto.
- Espera del cerrojo del anillo: 2 µs en E2 (8–9 µs en E1). No hay contención en el anillo.
- En E2 esa primera línea coincide con el final de `app_main` en el otro núcleo: sale antes que `app_main stack`
  (1 768 frente a 1 767 ms, orden cruzado). En E1 salía después (1 744 y 1 749 ms). E2 hace más trabajo en
  `app_main` tras crear la tarea SIO.
- **Causa probable (no demostrada):** primera ejecución en frío del formateo y la redacción en el núcleo 1 (caché de
  flash vacía), mientras el núcleo 0 todavía arranca y usa el mismo bus de flash. Es un coste de arranque, una vez.
- **No medido:** la captura máxima de la tarea SIO **después** del arranque (reposo, navegación, órdenes). La medida
  actual solo guarda un máximo desde el encendido, y ese máximo lo fija el arranque.
- Tamaño de `7693975` (`menu-sio`): 1 299 856 B (+24 560, margen 16 B). Es solo diagnóstico.
- Decisión del tope +10 %: **pendiente del responsable**. No se amplía nada.

Diagnóstico `da41cb6` (por USB, autorizado; mismo tamaño que `7693975`). El primer resumen (30 s) da el máximo del
arranque y lo pone a cero. Desde ahí, el máximo es el de la operación:

| Fase | Tarea SIO, captura máx | Líneas de la tarea SIO |
|---|---|---|
| Arranque (primer resumen) | 1 034 µs (`cas: deck en el menu`) | 11 |
| Reposo, más de 3 min | 0 (ninguna línea) | 0 |
| 5 órdenes web del responsable en D2 (montar, desmontar, montar, desmontar, montar) | **874 µs** (`menu_fetch source=2 path=Bi…`) | 2 |
| Navegación | no medible por USB (requiere el 65XE por SIO) | — |

- Con órdenes web, el máximo de la tarea SIO (874 µs) queda por debajo del de E1 (943–952 µs). Pero la cifra de E1
  incluye su arranque: no hay medida de E1 sin arranque. **Comparación no equivalente**; decisión del responsable.
- Cada orden dio un `web_op` con su propio ticket (`.1` a `.5`), `result=done`, y los registros llevan solo el nombre
  (`path=Bilbo.atr`, H3).
- Montar en D2 vacía no pide confirmación: es lo previsto (plan, «Confirmación cuando se reemplaza una imagen…»).
- UI-1a (token incorrecto), UI-1b («Cancelar» al reemplazar) y UI-1c (doble clic): sin línea propia en la consola. No
  se comprueban con este registro.
- Los dos diagnósticos (`7693975`, `da41cb6`) cambian lo que muestra `/logs`. Antes de fusionar hay que decidir si se
  quitan.

**Medición equivalente E1/E2** (autorizada, USB, SIO desconectado, 65XE apagado, misma placa y mismo estado: D1 y D2
con imagen). Misma instrumentación en los dos: E1 `3e42a46` con los dos diagnósticos (`b677e01`, rama
`diag/e1-sio-medida`, nunca se fusiona, 1 275 440 B) y E2 `da41cb6`. 6 arranques + 1 arranque con 200 s de reposo cada uno:

| Fase | E1 `b677e01` | E2 `da41cb6` | E2 frente a E1 |
|---|---|---|---|
| Arranque, 7 muestras (µs) | 990, 999, 1 004, 1 007, 1 009, 1 011, 1 035 | 1 023, 1 044, 1 072, 1 076, 1 079, 1 096, 1 125 | mediana 1 007 → 1 076 (+6,9 %); máx 1 035 → 1 125 (+8,7 %) |
| Línea que fija el máximo | `cas: deck en el menu` (7/7) | `cas: deck en el menu` (7/7) | la misma |
| Líneas de la tarea SIO | 12 | 12 | igual |
| Reposo, 200 s tras el arranque | 0 líneas | 0 líneas | sin medida |
| Operación | no comparable por USB (E1 no tiene órdenes web) | 874 µs con 5 órdenes web (arriba) | sin comparación |

- **Contra el criterio vigente** (E1 937 µs, tope 1 030,7 µs): E2 lo **excede** en 6 de 7 arranques. No se acepta.
- Con este estado, E1 con el mismo diagnóstico también da 990–1 035 µs (1 de 7 sobre el tope). La referencia de 937 µs
  se midió en otro estado (D2 vacía, 10 líneas). Que el criterio se mantenga o se cambie lo decide el responsable.
- En los dos, el máximo lo fija la misma primera línea de la tarea SIO, en el arranque. El reposo no escribe líneas.
- Intento de optimización `8c1ebeb` (ruta de captura en IRAM): **rechazado por la CI** («IRAM within the plan»). El plan
  E2 fija IRAM +0 y E1 §3 prohíbe `IRAM_ATTR`. Revertido en `98201a0`; sin flashear.

**Optimización `f1c4b49`** (sin IRAM; autorizada, USB, mismas condiciones y diagnósticos que `b677e01` y `da41cb6`): la
tarea SIO aplica el deck al instante, pero sus dos líneas de arranque esperan a que termine `app_main` (núcleo 0).

| Fase | E1 `b677e01` | E2 `da41cb6` | E2 `f1c4b49` | `f1c4b49` frente al tope 1 030,7 µs |
|---|---|---|---|---|
| Arranque, 7 muestras (µs) | 990–1 035, mediana 1 007 | 1 023–1 125, mediana 1 076 | 642, 643, 648, 649, 707, 720, 739; mediana 648 | **dentro en 7 de 7** |
| Línea que fija el máximo | `cas: deck en el menu` | `cas: deck en el menu` | `SIO diag: fase drive-memory` | — |
| Reposo, 200 s | 0 líneas | 0 líneas | 0 líneas | — |

- `cas: deck en el menu` sale ahora tras `app_main stack` (1 866 frente a 1 765 ms). Ya no fija el máximo.
- **Comprobado:** con la primera captura de la tarea SIO fuera del arranque del núcleo 0, el máximo baja ~40 % y queda
  bajo E1 (937 µs) y bajo el tope. Esto confirma que el exceso medido venía de esa coincidencia en el arranque.
- **No comprobado:** la operación (navegación por SIO, órdenes web con este paquete).
- Tamaño con los dos diagnósticos: 1 299 936 B (+24 640, **64 B sobre el tope**; la CI no lo comprueba). Sin los
  diagnósticos (−144 B) quedaría ~+24 496: hay que medirlo en la CI al quitarlos.

UI-1e en el simulador con la página de `d93a0f3`: (A) recarga a mitad de una orden: retoma por `rid` y dice «Hecho»;
(B) la FujiNet se reinicia (registro borrado) con ticket: «Resultado ya no disponible…», un solo POST; (C) sin ticket
y registro borrado: «No se sabe si la orden llegó a la FujiNet…», ningún POST nuevo.

### Órdenes en la placa

- `op=mount drive=1`, `op=mount drive=2`, `op=unmount drive=2`: `result=done`. Las líneas `web_op` no llevan ruta ni
  token. La memoria de unidades se guardó tras cada una.
- Montar en D1 con D1 en el menú solo asigna la imagen; arranca con A. Visto: «Menú RetroBridge · arranca Congo
  Bongo.atr con A», y la asignación sobrevive al reinicio.
- `.cas` en `C:`: «no se reproduce en este paquete», correcto en `menu-sio`.

### Límites aceptados (de las revisiones)

- Una orden que el menú nunca termina deja 409 hasta reiniciar (los tickets pendientes no caducan).
- Registrar una orden con la tabla llena puede descartar el resultado terminado más antiguo.
- El bloqueo por tokens incorrectos es uno solo, no por IP.
- «Volver al menú» espera a que termine una descarga TNFS en curso.
- Si la FujiNet arranca con el 65XE ya encendido, el estado queda desconocido hasta apagarlo y encenderlo.

### Revisión N2 (correcciones, sin flashear)

| Hallazgo | Corrección | Prueba (RED → GREEN) |
|---|---|---|
| H1 estado obsoleto si falla la lectura de +5 V | `onRead`: desconocido mientras falla; ≥ 100 ms a ciegas, desconocido hasta el próximo encendido o apagado. Las descargas TNFS revalidan con ese estado | `test_the_atari_state_is_unknown_while_the_power_cannot_be_read` |
| H2 `answer` esperaba sin límite | `lock(0)`; con el cerrojo ocupado la respuesta se guarda y entra en el próximo `take` | `test_a_busy_lock_keeps_the_answer_until_the_next_take` |
| H3 rutas y registros | `/api/op` usa `validPath` de `/api/dir`; los registros de un trabajo web llevan solo el nombre | `test_op_paths_follow_the_dir_rules`, `test_web_job_logs_never_carry_the_whole_path` |
| H4 una lectura reiniciaba los fallos de escritura | Cuenta aparte para el token de escritura | `test_the_lockout_is_shared_and_a_good_read_keeps_write_failures` |
| H5 reenvío automático | La página nunca reenvía; sin ticket dice «No se sabe si la orden llegó» | `test_the_panel_actions_follow_ui_1` |

128 pruebas de host en verde. Sin flash: la placa sigue con `c1ddb53`. Revisión del diff correctivo (una lente,
contexto nuevo): sin bloqueos; corregidos la medida a ciegas desde la última lectura buena, dos respuestas guardadas
a la vez y una sola forma de enviar `POST` en la página. Quedan como límites:

- Un cerrojo del ADC ocupado cuenta como lectura fallida: la página pausa ese instante (lado seguro); si dura
  ≥ 100 ms, queda desconocido hasta el próximo encendido o apagado.
- Al restaurar tras un reinicio, una unidad TNFS registra su ruta completa (`net start`), sea del menú o de la web:
  comportamiento anterior a E2. Sin prueba propia: `netTapeFetched` y «not started» (usan la misma función).

### Revisión N2 incremental (HEAD `5b99c57`): H1

- `AtariStateTracker::onTick(now)`: sin una lectura buena de +5 V en 100 ms (`kMaxBlindUs`), intentada o no, el estado
  es desconocido hasta la próxima lectura buena. Las lecturas solo se saltan mientras el 65XE responde tramas; un
  apagado produce `TransportFailed` y vuelve a muestrear, así que ese hueco no oculta un ciclo de alimentación.
- En el bucle SIO, `serve()` va ahora después de la muestra de +5 V, con `onTick` justo antes. Otro `onTick` al inicio
  del bucle: los trabajos web asíncronos se revalidan con `gate()` al aplicarse (`menu_controller.cpp`) y ven el
  estado vigente.
- RED/GREEN: `test_the_atari_state_is_unknown_without_recent_samples` y
  `test_an_order_after_an_unsampled_power_on_is_refused` (no compilaban; con `stale_` quitado de `atariState()`
  fallan las dos). 128 pruebas de host.
- Efecto: durante una carga larga sin muestras, las órdenes web se rechazan como estado desconocido (el plan ya excluye
  acciones con una carga activa). Sin medir en la placa: `be9bb08` no se grabó.

### Revisión N2 incremental (HEAD `02a9cdd`): H1 integral

- Hallazgo: `MenuStation::step()` ejecuta `session_.step()` y luego `controller_.service()`, que aplica los trabajos
  web asíncronos. La compuerta solo se actualizaba después, en el bucle. Una trama del 65XE recién encendido (aún en
  Off, dentro de los 100 ms de vigencia) y una imagen TNFS que llega en el mismo paso: se aplicaba como con el 65XE
  apagado.
- Corrección (`5adcd01`): `step()` avisa a la compuerta (`AtariStateTracker::onFrame`) entre `session_.step()` y
  `controller_.service()`. Cuenta toda trama: atendida (`Completed`), rechazada (`Nacked`), de otro dispositivo
  (`Ignored`) y teclas del menú (`menuCommands`). Con el estado en Off pasa a desconocido hasta el próximo evento de
  alimentación; el trabajo web se descarta y la imagen se recicla. Reemplaza la guarda de `02a9cdd` en `onLoop`.
  El MOTOR sigue excluido. El SIO no se bloquea: el aviso es un booleano.
- Prueba de integración del orden real: `test_an_atari_frame_reaches_the_gate_before_a_web_job_applies`
  (`MenuStation` real, montaje TNFS pendiente, trama y llegada de la imagen en un solo `step()`). RED: no compilaba
  sin `setActivity`; mutante sin el aviso: falla (`AtariUnknown` esperado). 128 pruebas de host.
- Sin grabar: `be9bb08`–`5adcd01`. Tamaños (CI del PR 48170017148, 6/6 verde, `verify` OK): `menu-sio`
  1 299 776 B (+24 480, **margen 96 B**), `menu-sio-cinta` 1 300 208 B (+24 496, **margen 80 B**), DRAM 117 147 B
  (+88), IRAM 119 267 B (+0).

### Autorización eléctrica de las pruebas físicas

- Todas las grabaciones, por USB y autorizadas una a una por el responsable: `d93a0f3`, `3e42a46`, `7693975`, `da41cb6`,
  `b677e01`, `f1c4b49`, `f3f2c12` (`menu-sio`), y `f3f2c12` `menu-sio-cinta` (2026-12-08, para CA11 con cinta).
- Mediciones de tiempo y memoria: SIO desconectado y 65XE apagado, como se autorizó.
- Pruebas con el 65XE (CA11, menú, cinta): SIO conectado y 65XE encendido por el responsable, que pidió continuarlas
  con el firmware instalado; placa alimentada por USB.
- Ninguna puerta se amplió: H4 sigue sin aprobar (R2 y R7 no aceptados; R6 solo con alimentación USB); M3a por la
  aceptación de riesgo de R1 (MOTOR en GPIO36, entrada). DATA IN solo lo usa `menu-sio-cinta`, por la aceptación de
  riesgo vigente para la FN32ROV-1.3-Q24 del responsable. Ninguna salida GPIO nueva. CA6b/T7 sigue sin decisión.

### Pendiente fuera de E2

- CA6b (T7) y «Volver al menú» en la placa: sin decisión eléctrica escrita sobre R2, R6 y R7.
- CA7 (cinta por la red en la placa): hasta T9b. La cinta desde la microSD ya cargó con `menu-sio-cinta` (CA11).
- H5 (teléfono), desde E1.
- UI-1b («Cancelar» al reemplazar), UI-1c (doble clic) y UI-1f (pausa con programa) en la placa: cubiertos por host y
  simulador; sin prueba en la placa.
- **Etapa aparte (responsable, 2026-12-08):** avance real de una cinta FSK en el panel (p. ej. % de la señal enviada).
  Hoy el panel cuenta segmentos y una cinta FSK continua sale «bloque 1/1».

## Next step

Cierre del PR #140: CI en verde y aprobación de fusión del responsable. No se fusiona sin él.
