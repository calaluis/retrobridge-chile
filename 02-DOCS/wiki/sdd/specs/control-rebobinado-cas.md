---
type: spec
title: Spec — Rebobinar la cinta de C: y reintentar la carga
description: QUÉ y POR QUÉ de volver la cinta montada en C: al principio tras un error de carga, reutilizando cas rewind, desde el menú, la web y un botón, por una capa común de operaciones.
tags: [sdd, spec, firmware, menu, cassette]
timestamp: 2026-12-06T00:00:00Z
topic: sdd
slug: control-rebobinado-cas
branch: (sin rama; propuesta)
status: approved
---

# Spec — Rebobinar la cinta de C: y reintentar la carga

> Slug: `control-rebobinado-cas` · Estado: **aprobada** por el responsable el 2026-12-06 («Apruebo, a clarify»)
> Base: v1.0.0 (`13de91c`). Specs previas: `menu-cinta`, `menu-cinta-red`, `cassette-cas`.
> Esta spec define también la **capa común de operaciones de control** (§Capa común), que reutilizan
> `panel-control-web` y `controles-fisicos-fujinet`.

## Problema y por qué

Si una carga de cinta falla (BOOT ERROR, corte, 65XE apagado a mitad), la cinta queda a mitad de camino.
Para reintentar hay que volver al principio. Hoy solo se puede con la orden de consola `cas rewind` (COM3) o
desmontando y montando otra vez (más teclas; en red, otra descarga).

## P1 investigada (lectura de código, sin prueba en el 65XE)

- **Apagar y encender el 65XE no rebobina.** `CassettePlayer::tick` solo cuenta tiempo con MOTOR activo: con MOTOR
  en bajo la cinta queda en pausa en el mismo bloque (`cassette_player.cpp`, `tick`, líneas 86–132).
- `rewind` solo se llama desde `CassetteCommands::rewind` (`cas rewind`). Ni el menú ni el encendido la usan.
- `load` (montar) sí empieza desde el principio. Por eso remontar funciona hoy.
- Conclusión [I]: la suposición de `menu-cinta` («cada encendido con START empieza desde el principio») **no se
  cumple tras una carga cortada**. Falta confirmarlo en el 65XE, con autorización.

## ¿Qué pasa si no lo construimos?

- Tras un fallo, el siguiente encendido con START sigue desde la mitad y vuelve a fallar.
- El usuario tiene que saber que debe remontar la cinta.

## Objetivos

- Una acción deja la cinta de `C:` en el principio. **La misma cinta sigue montada**: no se desmonta ni se descarga
  otra vez.
- La misma operación sirve desde el menú del Atari, la web y un botón físico.

## Usuarios

- El dueño del 65XE con la FujiNet sola, sin PC.

## Fuera de alcance

- Avanzar, retroceder por bloques o elegir una posición.
- Rebobinar automáticamente al encender (posible spec futura; ver P5).
- Cambiar el arranque de cinta (START, OPTION, MOTOR) o los tiempos.
- Abrir puertas nuevas. DATA IN y MOTOR se usan solo como hoy (aceptaciones M3a y DATA-IN vigentes).

## Las cuatro preguntas ASDD

1. **¿Qué puede hacer el usuario?** Con una cinta en `C:`, pedir «rebobinar»: tecla en la pantalla principal
   (propuesta `R`), botón en la web o botón físico (según `controles-fisicos-fujinet`).
2. **¿Qué resultado obtiene?** `C:` muestra la misma cinta y el aviso `C: REBOBINADA`. El siguiente encendido con
   START (+OPTION) carga desde el principio.
3. **¿Qué debe respetar?** Reutiliza `cas rewind` sin cambiar su comportamiento. No rebobina con MOTOR activo. No
   desmonta la cinta. Sin salidas GPIO nuevas. Solo en `menu-sio-cinta` (el único paquete con casetera). v1.0.0
   intacta. Sin copiar código de FujiNet (ADR-012).
4. **¿Cómo lo prueba?** Pruebas del host (Unity/CTest) de la operación y del menú. Luego, con autorización, en el
   65XE: cortar una carga a mitad, rebobinar, encender con START+OPTION y ver que carga entera.

## Criterios de aceptación (pantalla del Atari y teclas)

- **CA1** — Dada una cinta en `C:` cortada a mitad, cuando el usuario pulsa `R`, entonces aparece `C: REBOBINADA`,
  el nombre de la cinta no cambia y, al encender con START+OPTION y pulsar una tecla, el juego carga entero.
- **CA2** — Dada `C: SIN CINTA`, cuando pulsa `R`, entonces aparece `SIN CINTA EN C:` y nada cambia.
- **CA3** — Dada una cinta sonando (MOTOR activo), cuando se pide rebobinar, entonces se rechaza con `CINTA EN USO`
  y la carga sigue.
- **CA4** — Tras rebobinar, D1–D8 no cambian y la cinta de red no se descarga otra vez.
- **CA5** — Dado el paquete `menu-sio` (sin casetera), la tecla `R` no aparece y no hace nada.
- **CA6** — La web (`panel-control-web`) y el botón físico (`controles-fisicos-fujinet`) dan el mismo resultado
  que CA1–CA3, porque llaman a la misma operación.

## Capa común de operaciones de control

Una sola lista de operaciones, con un solo punto de entrada. El menú del Atari, la web y los botones físicos piden
operaciones; ninguno toca la casetera, las unidades o la NVS por su cuenta.

- **Quién ejecuta:** la tarea SIO, entre dos pasos (como hoy `g_returnRequested` y ButtonA en `main/menu_sio.cpp`).
  Así nada pisa la arbitración de DATA IN (`DataInArbiter`) ni una respuesta SIO.
- **Cómo llegan:** un buzón seguro entre tareas. La web corre en otra tarea: `InlineDriveMailbox` no sirve (sin
  sincronización, `rb_application`, ADR-014).
- **Respuesta:** cada operación devuelve un resultado corto (hecho, rechazado y por qué) que el menú, la web o un
  LED muestran.
- **Primeras operaciones:** `volver-al-menú` (ya existe para ButtonA y consola), `rebobinar-cinta` (esta spec). Las
  demás (montar, desmontar, fuentes, expulsar cinta) las añade `panel-control-web` por etapas.
- **Disponibilidad por paquete:** una operación que el paquete no tiene (cinta en `menu-sio`) responde «no
  disponible».

## Archivos y componentes que toca

- Reutiliza: `CassetteCommands::rewind` (`components/rb_cassette`), orden `cas rewind`.
- Añade: operación `Rewind` en `CasTapeDeck` (`components/rb_menu/src/cas_tape_deck.cpp`), método en `TapeDeck`
  (`tape_deck.hpp`) y en `main/esp_tape_deck.cpp`; tecla en `MenuController` y `menu_program.inc`.
- Capa común: componente nuevo o módulo en `rb_menu` (nombre a decidir en `plan`); su uso en `main/menu_sio.cpp`.

## Dependencias

- Es la base: `panel-control-web` y `controles-fisicos-fujinet` usan la capa común definida aquí.

## Restricciones

- `main` cerrado; rama propia. Sin flash ni prueba física sin autorización cada vez. Sin ampliar M3a ni DATA-IN.

## Riesgos

- Una orden de la web mientras el SIO responde: se evita ejecutando solo en la tarea SIO.

## Aclaraciones (clarify, 2026-12-06)

- 2026-12-06 — P2: ¿qué tecla? → `R` en la pantalla principal. Verificado libre: la pantalla principal usa `1`–`8`,
  `A`, `E`, `U` y `N` (`menu_controller.hpp`).
- 2026-12-06 — P3: ¿dónde va la capa común? → En esta spec. `panel-control-web` y `controles-fisicos-fujinet` la
  reutilizan.
- 2026-12-06 — P4: ¿cuándo se confirma P1 en el 65XE? → En la misma prueba física de CA1, con autorización.
- 2026-12-06 — P5: ¿rebobinado automático? → No. Solo a pedido (tecla, web o botón). El encendido se comporta como
  en v1.0.0.

## Suposiciones tomadas

- El aviso `C: REBOBINADA` dura hasta la siguiente tecla. *Base:* así se comportan los avisos actuales del menú.
- `R` en la lista de una fuente sigue eligiendo la imagen `R` (las letras `A`–`T` de las listas no cambian).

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
