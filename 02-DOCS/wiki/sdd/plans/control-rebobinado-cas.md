---
type: plan
title: Plan — Rebobinar la cinta de C: y capa común de operaciones
description: CÓMO se reutiliza cas rewind desde el menú (tecla R) y se crea la capa común de operaciones que luego usan la web y los botones, sin tocar puertas, DATA IN ni la NVS.
tags: [sdd, plan, firmware, menu, cassette]
timestamp: 2026-12-06T00:00:00Z
topic: sdd
slug: control-rebobinado-cas
branch: feat/rebobinado-cas
status: approved
---

# Plan — Rebobinar la cinta de C: y capa común de operaciones

> Spec: [control-rebobinado-cas](../specs/control-rebobinado-cas.md) (aprobada y aclarada 2026-12-06).
> Base: v1.0.0 (`13de91c`). Rama `feat/rebobinado-cas` desde `13de91c`. Plan aprobado por el responsable el
> 2026-12-06 («Apruebo, crea rama»).

## 1. Idea

- La casetera ya sabe rebobinar: `cas rewind` → `CassettePlayer::rewind` (vuelve al bloque 0, la cinta sigue montada).
  Responde `rewound <nombre>` o `no tape`. **No se cambia.**
- El menú habla con la casetera por `CasTapeDeck`, que envía órdenes de texto por `CasChannel` sin esperar.
  Se añade la orden `rewind`, igual que `eject`.
- Encima se pone la **capa común**: una lista corta de operaciones que se ejecutan siempre en la tarea SIO.
  El menú la llama directo (ya corre en la tarea SIO). La web y los botones la llaman por un buzón entre tareas.
- **MOTOR se comprueba al ejecutar, no solo al pedir.** `cas rewind` corre en la tarea de la casetera, la misma que
  reproduce la cinta (`CassetteService`, cola `requests_`, luego `tick`). `CassetteCommands::run` ya recibe el
  `MotorIn` existente. Se lee MOTOR ahí, justo antes de `CassettePlayer::rewind`: entre esa lectura y el rebobinado
  la cinta no puede avanzar, porque es la misma tarea. Con MOTOR activo responde `motor on` y no rebobina.
- La capa común también mira `motorOn` al pedir (rechazo rápido, sin enviar nada). Esa comprobación es solo un
  filtro; la que vale es la de la casetera.
- **Solo se confirma con la respuesta de la casetera.** `C: REBOBINADA` aparece solo con `rewound <nombre>` y ese
  nombre igual a la cinta de `C:`. Cualquier otra cosa (sin respuesta, `motor on`, otro nombre, texto raro) no confirma.
- Con MOTOR activo el 65XE no envía órdenes SIO (`data_in_arbiter.hpp`): la tecla `R` casi nunca llega con la cinta
  sonando, pero la web y los botones sí pueden pedir en ese momento.

## 2. Contratos

### 2.1 `TapeDeck` (`components/rb_menu/include/rb/menu/tape_deck.hpp`)

- Nuevo: `rewind()` → envía la orden y vuelve sin esperar. Devuelve `false` si hay otra orden en curso.
- Nuevo: `pollRewind()` → `Pending`, `Rewound`, `NoTape`, `MotorOn`, `Failed` (sin respuesta a tiempo o respuesta
  rara). `Rewound` solo con `rewound <nombre de C:>`.
- Un rebobinado **nunca** cambia la cinta de `C:`: si la respuesta nombra otra cinta, es `Failed` y se registra.

### 2.2 `CasTapeDeck` (`cas_tape_deck.hpp/.cpp`)

- `Op::Rewind` nuevo. Mismo patrón que `Op::Eject`: se envía cuando no hay nada en curso; `busy` → reenvío;
  sin respuesta a tiempo → `Failed`.
- Con una carga (`mount`) en curso → `rewind()` devuelve `false` (la capa común lo dice como `Busy`).

### 2.2b `CassetteCommands::rewind` (`components/rb_cassette`), único cambio en la casetera

- Recibe el `MotorIn` que `run()` ya tiene. MOTOR activo → responde `motor on`, la posición no cambia.
  MOTOR apagado → igual que hoy (`rewound <nombre>` o `no tape`).
- La orden de consola `cas rewind` hereda la regla: con la cinta sonando tampoco rebobina.
- Sin cambio en `MotorIn`, `EspMotorIn`, M3a ni ningún GPIO. Sin M3a firmada, `MotorIn` ya da apagado (como hoy).

### 2.3 Capa común (`components/rb_menu`, nombres tentativos `ControlOps` y `ControlMailbox`)

- `enum class ControlOp { ReturnToMenu, RewindTape }`. Más operaciones las añade `panel-control-web` (E2).
- `enum class ControlResult { Pending, Done, NoTape, TapeInUse, Busy, Unavailable }`.
- `ControlOps::request(op)` en la tarea SIO: valida y arranca. `ControlOps::poll()` entrega el resultado.
  - `Unavailable`: paquete sin casetera (`TapeDeck` nulo, `menu-sio`).
  - `TapeInUse`: `motorOn` verdadero al pedir, **o** la casetera respondió `motor on` al ejecutar.
  - `Done` solo cuando `pollRewind()` da `Rewound`.
  - `ReturnToMenu` reutiliza `MenuStation::returnToMenu()` tal cual.
- `ControlMailbox`: puro, de tamaño fijo (4 pedidos), sin asignación (ADR-011). Cada pedido lleva un número; el
  resultado se guarda con ese número para que quien pidió lo recoja. En el ESP32, una cola de FreeRTOS en `main`
  implementa el mismo contrato. `InlineDriveMailbox` no sirve (sin sincronización, ADR-014).
  **Aplazado a E2 (revisión del PR #136):** esta spec no crea la cola FreeRTOS. Sus únicos llamadores (menú, ButtonA,
  consola `menu`) ya corren en la tarea SIO o llegan por una bandera atómica, y llaman a `ControlOps` directamente.
  La cola llega con `panel-control-web` E2, el primer llamador desde otra tarea.
- En esta spec solo se conectan el menú y el ButtonA/consola actuales. Web y botones nuevos llegan con sus specs.

### 2.4 Menú (`MenuController`, `menu_program.inc`)

- Pantalla principal: `R` → `ControlOps::request(RewindTape)`. Mientras está `Pending`, mismo mecanismo que un
  trabajo del cargador (el Atari consulta con `$FE`). Tope de espera: el de `eject`.
- Mientras espera: `REBOBINANDO...`. Textos finales: `C: REBOBINADA` (solo con `Rewound`), `SIN CINTA EN C:`, `CINTA EN USO`, `NO SE PUDO REBOBINAR`. El aviso dura hasta la siguiente
  tecla (suposición de la spec).
- `menu-sio` (sin casetera): `R` se ignora y no aparece en el pie de teclas (CA5).
- En las listas, `R` sigue eligiendo la imagen `R` (sin cambio).

### 2.5 Cableado ESP32 (`main/menu_sio.cpp`, `main/esp_tape_deck.cpp`)

- `esp_tape_deck`: pasa la orden `rewind` como las demás (sin lógica nueva).
- `menu_sio.cpp`: el bucle SIO llama a `ControlOps::poll()` cada paso y vacía el buzón. ButtonA y la orden `menu` de
  la consola pasan a pedir `ReturnToMenu` por la capa común. **Comportamiento igual a v1.0.0** (CA1 de
  `controles-fisicos-fujinet`).

## 3. Lo que no cambia

- `CassettePlayer`, `CassetteService`, `MotorIn`/`EspMotorIn`: sin cambios. `CassetteCommands`: solo §2.2b.
- Puertas M3a, H4, DATA-IN, GPIO: ninguna tarea las toca. Sin salidas GPIO.
- NVS y `DriveMemory`: sin cambios (rebobinar no cambia qué cinta hay en `C:`).
- `DataInArbiter`: sin cambios; T2 prueba que un rebobinado no altera su dueño de DATA IN.

## 4. Pruebas (host, TDD: rojo → verde)

| Prueba | Archivo | Cubre |
|---|---|---|
| `rewind` envía la orden, `rewound <nombre de C:>` → `Rewound`, `rewound <otro>` → `Failed`, `motor on` → `MotorOn`, `no tape` → `NoTape`, sin respuesta → `Failed`, `busy` → reenvío | `test/host/menu/test_cas_tape_deck.cpp` | CA1, CA2 |
| `rewind` con carga en curso devuelve `false`; la cinta de `C:` no cambia nunca | ídem | CA1, CA4 |
| Capa común: `Unavailable` sin casetera, `TapeInUse` con MOTOR, `Busy`, `Done`; buzón lleno; resultado por número | `test/host/menu/test_control_ops.cpp` (nuevo) | CA2, CA3, CA5, CA6 |
| Tecla `R`: textos, D1–D8 sin cambio, `R` en listas intacta, `R` ignorada en `menu-sio` | `test/host/menu/test_menu_cinta.cpp` | CA1, CA2, CA4, CA5 |
| ButtonA/consola por la capa común = mismo resultado que hoy | `test/host/menu/test_menu_station.cpp` | no regresión |
| El rebobinado no cambia el dueño de DATA IN | prueba del árbitro existente o nueva en `test_control_ops` | riesgo §5 |
| Contra el player real: tras `cas rewind` el bloque es 0 y la cinta sigue cargada | `test/host/cassette/test_cassette_commands.cpp` | CA1 |
| `cas rewind` con MOTOR activo: responde `motor on` y la posición no cambia | ídem | CA3 |
| **MOTOR se activa entre la solicitud y la ejecución:** la capa común acepta con MOTOR apagado; antes de que la casetera ejecute, MOTOR pasa a activo; la casetera responde `motor on`; resultado `TapeInUse`, sin `C: REBOBINADA`, posición sin cambio | `test_control_ops` (con `CasTapeDeck` + `CassetteCommands` reales y un `MotorIn` falso) | CA3 |
| Sin respuesta o respuesta rara: nunca `C: REBOBINADA` | `test_cas_tape_deck`, `test_menu_cinta` | CA1 |

Física (solo con autorización del día, paquete `menu-sio-cinta`): CA1 y confirmación de P1 en el 65XE.

## 5. Riesgos

- **Respuesta tardía de la casetera.** Mitigado: mismo tope y reenvío que `eject`; nunca bloquea la tarea SIO.
- **Cambio en ButtonA.** Mitigado: prueba de no regresión antes de mover ButtonA a la capa común.
- **DATA IN.** Rebobinar con la cinta dueña de DATA IN y MOTOR apagado: el árbitro no cambia; probado en host.
- **Tamaño del paquete `menu-sio`.** La capa común es pequeña y sin asignación; se compila en ambos paquetes.

## 6. Tareas

| # | Tarea | CA | Riesgo | Hecho cuando | Depende | Paralela |
|---|---|---|---|---|---|---|
| T0 | MOTOR al ejecutar en `CassetteCommands::rewind` | CA3 | 1 | pruebas nuevas de `test_cassette_commands` en verde | — | sí |
| T1 | `TapeDeck::rewind/pollRewind` y `Op::Rewind` en `CasTapeDeck` | CA1, CA2, CA4 | 1 | pruebas nuevas de `test_cas_tape_deck` en verde | — | sí |
| T2 | `ControlOps` + `ControlMailbox` puros, prueba de MOTOR entre solicitud y ejecución | CA2, CA3, CA5, CA6 | 1 | `test_control_ops` en verde | T0, T1 | no |
| T3 | Tecla `R` y textos en el menú | CA1, CA2, CA4, CA5 | 2 | pruebas nuevas de `test_menu_cinta` en verde | T1, T2 | no |
| T4 | ButtonA y consola por la capa común | no regresión | 2 | `test_menu_station` en verde sin cambiar sus expectativas | T2 | no |
| T5 | Cableado ESP32 (`esp_tape_deck`, `menu_sio.cpp`; cola FreeRTOS aplazada a E2) | CA1, CA6 | 2 | revisión de código; CI ESP-IDF de ambos paquetes en verde | T1–T4 | no |
| T6 | `ctest` completo, `firmware_package.py verify` y FTD/evidencia | todos | 0 | `ctest` 100 %; ambos paquetes verificados | T5 | no |
| T7 | Prueba en el 65XE (CA1 + P1) | CA1 | — | solo con autorización del día; registro en `docs/mediciones/` | T6 | no |

## 7. Analyze (cruce spec ↔ plan ↔ tareas)

- CA1–CA5: prueba de host cada uno. CA3 se prueba en los dos momentos: al pedir (T2) y al ejecutar (T0, T2). CA1 además en el 65XE (T7). CA6: contrato común probado en T2; el uso real por
  web y botones se prueba en sus specs.
- Aclaraciones: `R` (P2) en T3; capa común aquí (P3) en T2; P1 se confirma en T7 (P4); sin rebobinado automático
  (P5): ninguna tarea toca el encendido.
- Puertas, GPIO, NVS: sin tareas que los toquen. T0 solo lee el `MotorIn` que la casetera ya recibe. v1.0.0: protegida por T4 y T6.
- Sin código de FujiNet (ADR-012): todo es extensión de componentes propios.

## 8. Decisiones para el responsable

- **Rama** para T1–T6 (por ejemplo `feat/rebobinado-cas`, desde `main` `13de91c`). No se crea sin tu decisión.
- Aprobar este plan.

## Cierre (2026-12-07)

- PR #136 aprobado y fusionado por el responsable: `main` `a07e417`. T0–T7 hechas.
- Aceptación funcional T7 en el 65XE (`docs/mediciones/rebobinado-cas-t7-2026-12-06.md`): P1 (apagar no
  rebobina); CA1 con `02cef36` (corte a mitad → `R` → ` C: REBOBINADA` → carga entera); CA3, CA5 y CA6 por
  pruebas de host. Evidencia de T6: `02-DOCS/wiki/ftd/control-rebobinado-cas.md`.
- Hallado en T7 y arreglado en la misma PR: el baud de UART2 compartido no se reponía tras el disco
  (`02cef36`). No resuelve #126 (fallo en una primera carga), que está
  cerrada desde el 2026-11-30.
- Abierto, fuera de esta spec: BOOT ERROR al final de la cinta con `Aztec Challenge (1983)`, sin `R`; es un
  caso distinto de #126; coincide
  con el traspaso tras la carga, abierto desde la PR #124. La cola FreeRTOS de la capa común pasa a
  `panel-control-web` E2.
