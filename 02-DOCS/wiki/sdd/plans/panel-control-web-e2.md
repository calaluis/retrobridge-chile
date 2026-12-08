---
title: Plan panel-control-web E2 — operaciones de unidades y cinta
description: CÓMO construir E2 del panel web (montar, desmontar, volver al menú, rebobinar, expulsar) sobre la capa común de control-rebobinado-cas, con token de escritura, POST con origen completo, tickets idempotentes y rechazo por carga activa basado en estado.
type: plan
status: approved
---

# Plan panel-control-web E2 — operaciones (revisión 3, aprobada 2026-12-07)

> Spec: `02-DOCS/wiki/sdd/specs/panel-control-web.md` (E2, CA2, CA3, CA6, CA7, CA11). Base: `main` `55ebeaf`
> (E1 integrado en parte, PR #138). Rama `feat/panel-web-e2`. Capa común: `control-rebobinado-cas` (PR #136).
> Revisión 2 responde a la revisión de la 1 (H1–H5, origen completo, tokens independientes). Revisión 3 corrige la 2
> (revalidar antes de aplicar TNFS, estado desconocido, «Volver al menú» no desbloquea, tickets pendientes, `rid`
> con otros datos, decisión eléctrica de CA6b). Heap por orden de 2 KiB aceptado.
> Mockups: `assets/panel-control-web-e2-mockup.html` (CSS e íconos de E1, `3e42a46`).

## 0. Decisiones aceptadas (revisión 1)

1. Token de escritura en `/sd/retrobridge-diag-escritura.txt`, una línea de 16–64 caracteres.
2. Tope de imagen de E2: +24 KiB (24 576 B) frente a E1 (`3e42a46`) en cada paquete. Antes +16 KiB; el responsable aceptó +24 KiB el 2026-12-08 tras medir T6 (`menu-sio` +24 160 B, `menu-sio-cinta` +24 128 B).
3. CA7 en placa queda pendiente hasta T9b (no se flashea `menu-sio-cinta` en E2).

Se conservan los presupuestos de memoria de E1, las restricciones eléctricas (solo `menu-sio`, USB; H4, M3a y DATA IN
sin tocar; ningún GPIO nuevo) y los pendientes de E1 (H5, CA11, validación física SIO).

## 1. Qué entrega E2

| Operación | Dónde se pide | Paquete | Qué reutiliza |
|---|---|---|---|
| Montar una imagen en D1–D8 | Explorador (microSD o TNFS): «Montar en…» en `.atr`/`.xex` | ambos | lo que hace el menú al elegir una entrada (`mountOn`; `startJob` para TNFS) |
| Desmontar D2–D8 | Unidades | ambos | `emptyDrive` del menú |
| Volver al menú (D1) | Unidades | ambos | `ControlOp::ReturnToMenu` (ya existe) |
| Montar un `.cas` en `C:` | Explorador | solo `menu-sio-cinta` | `chooseTape` del menú |
| Rebobinar `C:` | Tarjeta `C:` | solo `menu-sio-cinta` | `ControlOp::RewindTape` (igual que `R`) |
| Expulsar `C:` | Tarjeta `C:` | solo `menu-sio-cinta` | `ejectTape` del menú |

En `menu-sio` las operaciones de cinta responden «no disponible» y no muestran botones. Fuera de E2: E3–E5.

## 2. Diseño

### 2.1 Una sola puerta: la capa común

- `ControlOp` gana `MountDrive`, `UnmountDrive`, `MountTape`, `EjectTape`. Cada orden es un `ControlRequest` fijo:
  operación, unidad (1–8 o `C:`), fuente (1 = microSD, 2… = TNFS), ruta (≤ 255 bytes ya decodificada) e
  identificador del pedido (`rid`, §2.3). Sin memoria dinámica (ADR-011).
- El ESP32 implementa `ControlMailbox` sobre una cola FreeRTOS de 2 huecos. La tarea SIO llama `serve(box, motorOn)`
  entre dos pasos, como hoy `R` y ButtonA. `ControlOps` delega en el menú por una interfaz estrecha (`MenuOps`) que
  llama lo mismo que las teclas: el menú, la web y la NVS (`DriveSlotStore`) ven un solo estado.
- Resultados: los de hoy más `NotFound`, `Refused` (unidad o tipo no válido), `AtariBusy` y `AtariUnknown` (§2.2).
  Montar desde TNFS es asíncrono: `Pending` hasta que el trabajo del menú termina, y se revalida antes de aplicar.

### 2.2 Cuándo se rechaza (H2, CA11)

La revisión 1 usaba «2 s sin tráfico SIO». No sirve: un juego puede estar calculando o esperando una tecla sin leer el
disco, y volver a leerlo después. Revisión 2: se decide por **estado conocido**, nunca por tiempo.

Montar, desmontar y las operaciones de cinta se aceptan solo en uno de estos dos estados:

1. **65XE apagado.** `SioPowerWatch` ya lo detecta (`main/menu_sio.cpp`: «65XE off … D1 back to the menu»). Con el
   65XE apagado nadie lee el SIO.
2. **65XE en el menú de RetroBridge.** D1 sirve el menú **y** desde el último encendido D1 no ha servido otra cosa.
   Mientras el 6502 corre el menú, solo el menú pide sectores, y el menú ya cambia unidades él mismo (mismo camino).

En cualquier otro caso (D1 sirvió una imagen desde el encendido: un programa corre o puede correr) la orden da
`AtariBusy` y nada cambia. Además:

- **Estado desconocido → rechazo.** Hasta que `SioPowerWatch` tiene su primera lectura asentada tras el arranque,
  o si la lectura no se puede tomar, la orden da `AtariUnknown` y nada cambia.
- **Se revalida al aplicar.** La regla se comprueba al recibir la orden y **otra vez en la tarea SIO justo antes de
  cambiar la unidad**. En TNFS la descarga puede tardar segundos: si al terminar el 65XE ya no está apagado ni en el
  menú (o su estado es desconocido), la imagen descargada se descarta, la unidad no cambia y el resultado es
  `AtariBusy` (o `AtariUnknown`).

- Un trabajo del menú en curso (lista, descarga TNFS) → `Busy`.
- Cinta: MOTOR encendido → `TapeInUse` (la doble comprobación de `R`).
- «Volver al menú» se acepta siempre, como ButtonA: no cambia D2–D8 ni `C:` y el programa actual sigue hasta apagar
  y encender. **No desbloquea las operaciones:** desde ese encendido D1 ya sirvió otra cosa, así que la regla 2 sigue
  sin cumplirse hasta apagar y encender el 65XE con D1 en el menú. La página pide confirmación y lo dice.

Justificación: los dos estados admitidos son hechos que el firmware ya conoce y registra; no dependen de cuánto tardó
el último sector. El costo es que no se puede montar con un juego corriendo: hay que volver al menú y además apagar
y encender el 65XE.

### 2.3 Tickets: trazabilidad, sin duplicados, resultado recuperable (H3)

- Cada clic crea en la página un `rid` aleatorio (128 bits, `crypto.getRandomValues`, 32 hex), guardado en
  `sessionStorage` junto con la orden hasta conocer su resultado.
- `POST /api/op` con un `rid` ya visto **y los mismos datos** devuelve el mismo ticket y no encola otra orden
  (idempotente). Con los mismos datos se compara una huella de 64 bits de (`op`, `drive`, `src`, `path`). Un `rid` ya
  visto con **otros datos** da 422 y no hace nada. Una sola orden web a la vez: otro `rid` mientras una corre da 409.
- El ticket es `<arranque>.<n>`: `arranque` es un número aleatorio de 32 bits elegido al encender; `n` crece desde 1.
  Un ticket de un arranque anterior nunca se confunde con uno nuevo (da 404).
- La FujiNet guarda los últimos **8** pedidos (`rid`, huella, ticket, operación, unidad, resultado, hora; ~8 × 56 B,
  DRAM estática). **Un pedido pendiente nunca expira ni se reemplaza**; uno terminado se guarda 2 min. Como solo
  corre una orden web a la vez, siempre hay lugar. `GET /api/op?ticket=…` o `?rid=…` devuelve el resultado aunque la
  página haya dejado de esperar o se haya recargado.
- Expirado o desconocido: 404 «resultado ya no disponible»; la página dice que el estado de las unidades es el que vale.
- Cada orden deja una línea en `/logs`: ticket, operación, unidad, resultado. Nunca la ruta completa de una fuente
  privada ni ningún token (CA3); el nombre del archivo pasa por el redactor de E1.

### 2.4 HTTP (H4) y seguridad

- Cuerpo `application/x-www-form-urlencoded`: `rid`, `op`, `drive`, `src`, `path`. Peor caso: ruta de 255 bytes con
  cada byte codificado (`%XX`) = 765 B, más nombres y valores ≈ 70 B → 835 B. **Límite del cuerpo: 1 024 B** (413 si
  es mayor). La ruta decodificada se valida como en `/api/dir`: > 255 B → 414. El límite de URL de E1 (512 B) no
  aplica: la ruta va en el cuerpo, no en la URL.
- El cuerpo se lee en un búfer de 1 024 B tomado del heap en PSRAM por orden y liberado al responder (no en la pila
  HTTP: su mínimo libre medido es 2 576 B).
- **Tokens independientes:** toda orden exige el token de lectura (`X-RB-Token`) **y** el de escritura
  (`X-RB-Write`); cada uno se compara solo con su archivo, en tiempo constante. Un token nunca sirve por el otro; si
  los dos archivos tienen el mismo texto, las acciones quedan apagadas y `/logs` lo avisa. Sin archivo de escritura:
  403 y sin botones.
- **Origen completo (CSRF):** se exige la cabecera `Origin` y debe ser exactamente `http://` + el valor de `Host`
  (esquema, host y puerto). Sin `Origin`, con `Origin: null` o distinto: 403. No se usa `Referer`. La cabecera propia
  del token es una segunda barrera (un formulario de otro sitio no puede ponerla).
- Respuestas: 202 `{"ticket":"…"}`; 400, 403, 409, 413, 414, 422 (`rid` con otros datos), 503 (no disponible en el
  paquete).

### 2.5 Página (H5)

Mockups en `assets/panel-control-web-e2-mockup.html`, cuadros 1–7: bloqueado, unidades con acciones, programa
corriendo, «Montar en…» con selector, confirmaciones, progreso y resultado, errores.

- Desbloqueo: campo de token de escritura en Unidades; se guarda en `sessionStorage`; «Salir» lo borra.
- «Montar en…» abre un selector con D1–D8 y su contenido actual («se reemplaza», «vacía»); `C:` solo para `.cas` en
  `menu-sio-cinta`.
- Confirmación cuando se reemplaza una imagen, al volver al menú y al expulsar `C:`. Desmontar una unidad vacía no
  existe (sin botón).
- Progreso: «Aplicando…», con el n.º de orden; botones de esa unidad deshabilitados.
- Resultado: aviso verde y la tarjeta de la unidad resaltada tras refrescar `/api/state`.
- Errores: un aviso por causa, con qué hacer y «nada cambió» cuando es cierto.

**Aceptación UI-1** (en el simulador local y luego en la placa por USB):

- UI-1a: sin token de escritura no hay ningún botón de acción; con token incorrecto, aviso y vuelve a bloquear.
- UI-1b: cada acción que reemplaza o corta pide confirmación; «Cancelar» no envía nada.
- UI-1c: durante una orden, sus botones están deshabilitados; un segundo clic no crea otra orden (mismo `rid`).
- UI-1d: cada resultado de §2.1–§2.3 tiene su texto; ninguno muestra ruta privada, IP, MAC, SSID ni token.
- UI-1e: tras recargar la página con una orden pendiente, la página recupera su resultado por `rid`.
- UI-1f: con un programa corriendo o el estado desconocido, los botones de unidades y cinta se ven en pausa con el
  motivo; «Volver al menú» sigue activo y, tras usarlo, siguen en pausa hasta apagar y encender el 65XE.
- UI-1g: mismo estilo, íconos y anclajes que E1 (cabecera, menú lateral, paginación del explorador).

## 3. Presupuesto (frente a E1, `3e42a46`)

- Imagen: +24 KiB (24 576 B) en cada paquete (decisión del responsable, 2026-12-08; antes +16 KiB). DRAM estática: ≤ +1 024 B (cola 2 × ~280 B, registro 8 × ~56 B). IRAM: +0.
- Heap por orden: ≤ 2 KB, en PSRAM. `internal` ≥ 74 000 al arrancar, ≥ 73 000 tras uso; `min8` ≥ 1 920 000; pila HTTP
  libre ≥ 1 024 B.
- Tarea SIO: `serve` no bloquea; su captura máxima no sube más de 10 % frente a E1.

## 4. Riesgos

- Token de escritura filtrado → cambios por red. Mitigación: §2.4.
- Montar mientras un programa lee → carga corrupta. Mitigación: §2.2, por estado.
- CA7 y la cinta en placa necesitan `menu-sio-cinta`: pendiente hasta T9b.
- Camino del menú que asume el 6502 en pantalla (`say`). Mitigación: `MenuOps` llama solo la parte que cambia estado.

## 5. Tareas y criterios

CA6 se separa (H1):

- **CA6a (host y USB):** tras montar desde la web, el menú (`MenuController`), `/api/state` y la NVS muestran la
  imagen en la unidad; tras reiniciar por USB la unidad se restaura. Se acredita sin el 65XE.
- **CA6b (físico, Atari):** con el 65XE en el menú, al montar desde la web y volver a la lista de unidades del menú,
  D2 la muestra. Solo `menu-sio`, sin cambiar puertas. Requiere **antes**: (1) una decisión eléctrica escrita del
  responsable sobre R2, R6 y R7 para esta prueba (hoy R6 aceptado solo por USB; R2 y R7 no aceptados), y (2) su
  autorización de la prueba física. Sin ambas, T7 no se ejecuta y CA6b queda pendiente.

| T | Qué | Criterio | Riesgo | Hecho cuando |
|---|---|---|---|---|
| T1 | `ControlRequest`, nuevas `ControlOp` y resultados; registro de 8 pedidos con `rid` y tickets | CA6a, CA7 | 1 | host: cada op, duplicado, `rid` con otros datos (422), 409, pendiente que no expira, terminado que expira, ticket de otro arranque |
| T2 | `MenuOps` en `MenuController` y la regla de §2.2 | CA6a, CA11 | 2 | host: montar en menú y apagado sí; programa corriendo `AtariBusy`; estado desconocido `AtariUnknown`; tras «Volver al menú» sigue `AtariBusy`; TNFS revalidado al terminar la descarga; NVS guardada |
| T3 | Cola FreeRTOS y `serve` en la tarea SIO | CA11 | 2 | compila en ambos paquetes; host del contrato de la cola |
| T4 | `POST /api/op`, `GET /api/op`, tokens, origen, límites | CA2, CA3 | 2 | host: 403 (cada token, origen ausente, `null`, ajeno), 413, 414, 409, 202, misma respuesta para el mismo `rid` |
| T5 | Página según mockups | UI-1 | 1 | cadenas cerradas + simulador local con UI-1a–g |
| T6 | Presupuesto en ambos paquetes; banco USB `menu-sio` (con autorización) | CA6a, UI-1, §3 | 2 | tabla de tamaño y memoria; UI-1 en la placa |
| T7 | CA6b en el 65XE, solo con la decisión eléctrica escrita (R2, R6, R7) y la autorización de prueba | CA6b | 2 | el responsable ve la imagen en el menú del 65XE |
| T8 | FTD `panel-control-web-e2.md`, PR | — | 0 | PR abierta, sin fusionar |

Revisión por tarea según `rsc risk`; T2–T4 con panel de 3 lentes. CA7 en placa, CA11 en carga real, H5 y la
validación física SIO quedan pendientes y no se declaran hechos en E2.
