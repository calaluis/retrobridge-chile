---
type: spec
title: Spec — Botones y LED de la FN32ROV-1.3-Q24
description: QUÉ y POR QUÉ de dar función a los botones y LED de la FujiNet, con GPIO, polaridad y arranque verificados en los registros del repo, usando la capa común de operaciones.
tags: [sdd, spec, firmware, hardware, gpio]
timestamp: 2026-12-06T00:00:00Z
topic: sdd
slug: controles-fisicos-fujinet
branch: (sin rama; propuesta)
status: approved
---

# Spec — Botones y LED de la FN32ROV-1.3-Q24

> Slug: `controles-fisicos-fujinet` · Estado: **aprobada** por el responsable el 2026-12-06 («Apruebo, a clarify»)
> Base: v1.0.0 (`13de91c`). Registros: `docs/hardware/fujinet-atari-v1x.md` §4–§5, `docs/hardware/h4-puerta-sio.md`
> (tabla de pines), `docs/mediciones/arranque-rom-conocido-2026-10-25.md` §5.

## Verificación previa

Etiquetas de los registros: [E] esquema público 1.3, [C] registro del equipo, [D] hoja de datos, [I] inferido,
[P] pendiente de medir.

| Elemento | GPIO | Circuito [E] | Polaridad | Arranque | Uso hoy |
|---|---|---|---|---|---|
| ButtonA | 0 | Pull-up no indicado en el registro | Pulsado = 0 (código lo lee así) | **Pin de arranque.** Pulsado al reiniciar → modo descarga (`boot:0x3`, visto una vez [H][D]) | **En uso**: D1 vuelve al menú (`main/menu_sio.cpp`) |
| ButtonB | 34 | R1 10 k a 3V3 | Pulsado = 0 [I] | No es pin de arranque. Solo entrada, sin pull interno [D] | Libre |
| Safe Reset | 14 | R3 10 k a 3V3; también TMS (JTAG) | Pulsado = 0 [I] | No es pin de arranque. Es un botón leído por firmware, no un reset duro (`fujinet-atari-v1x.md` §1) | Libre |
| LED | 2 | R10 1 k, ánodo a 3V3 | Encendido = salida 0 | **Pin de arranque** (modo de arranque) | Libre |
| LED | 4 | R12 1,2 k, ánodo a 3V3 | Encendido = salida 0 | Aparece en `GPIO_STRAP_REG`; no decide el modo [D, a confirmar] | Libre |
| LED | 13 | R13 1 k, ánodo a 3V3; también TCK (JTAG) | Encendido = salida 0 | No es pin de arranque | Libre |

- **Confirmado [E]:** pines, resistencias y que **ningún botón ni LED choca** con SIO (39, 33, 21, 32, 27, 22, 26),
  MOTOR (36), GPIO35, AUDIO (25) ni microSD (5, 18, 19, 23). `test_fujinet_profile` lo comprueba.
- **No confirmado en esta unidad [P]:** que la placa física siga el esquema en botones y LED; el pull-up de GPIO0;
  color y posición de cada LED; que ButtonA se probó en el 65XE. El perfil `sdkconfig.board.fujinet-atari-v1x` no
  declara botones ni LED.
- **Arranque:** el firmware solo configura estos pines **después** del arranque. Al reiniciar quedan sin configurar,
  como hoy. Un LED en GPIO2 no debe quedar como salida al entrar en un reinicio por software.

## Problema y por qué

Tres botones y tres LED. Solo ButtonA hace algo. Sin el 65XE o el PC no se ve si hay Wi-Fi, microSD o cinta.

## Objetivos

- Cada botón tiene una función estable. ButtonA conserva la suya.
- Cada LED tiene un significado simple.
- Los botones piden operaciones a la **capa común** (`control-rebobinado-cas` §Capa común). Los LED muestran su estado.

## Usuarios

- El dueño, delante de la FujiNet y el 65XE.

## Fuera de alcance

- Cualquier pin del SIO, MOTOR, DATA IN o COMMAND. Ampliar M3a, DATA-IN o H4.
- Cambios de hardware en la placa.
- Pulsaciones durante el reinicio (modo descarga queda como hoy).

## Las cuatro preguntas ASDD

1. **¿Qué puede hacer el usuario?** Pulsar ButtonA, ButtonB o Safe Reset (corto o largo). Mirar los LED.
2. **¿Qué resultado obtiene?** Propuesta (se asigna **solo después** de la medición de P1):
   - ButtonA corto: D1 vuelve al menú (sin cambio respecto a v1.0.0).
   - ButtonB corto: rebobinar la cinta de `C:` (en `menu-sio`: nada).
   - ButtonB largo: reservado.
   - Safe Reset largo (≥ 3 s): reiniciar la FujiNet por software. Corto: nada.
   - LED GPIO13: Wi-Fi conectado. LED GPIO4: microSD lista. LED GPIO2: cinta sonando o actividad SIO (P4).
3. **¿Qué debe respetar?** Solo GPIO 0, 14, 34 como entradas y 2, 4, 13 como salidas, **con aprobación expresa
   del dueño para las salidas**. Nada después de un reinicio cambia los pines de arranque. Sin JTAG en 13 y 14.
   v1.0.0 intacta.
4. **¿Cómo lo prueba?** Pruebas del host: antirrebote, corto/largo, estado → LED. Medición pasiva antes de asignar.
   Luego, con autorización y por etapas: solo USB; después en el 65XE.

## Criterios de aceptación (botón físico, LED, pantalla del Atari)

- **CA1** — Dado un juego desde D1, cuando se pulsa ButtonA, entonces al apagar y encender el 65XE aparece el menú
  (igual que v1.0.0).
- **CA2** — Dada una cinta cortada a mitad en `C:`, cuando se pulsa ButtonB, entonces el menú muestra
  `C: REBOBINADA` y la carga siguiente empieza desde el principio.
- **CA3** — Cuando se mantiene Safe Reset 3 s, entonces la FujiNet reinicia y el menú vuelve con D1–D8 restaurados.
- **CA4** — Dado Wi-Fi conectado, su LED queda encendido; sin Wi-Fi, apagado. Igual para microSD y cinta.
- **CA5** — Dado un reinicio sin pulsar nada, la placa arranca normal (`boot:0x13`).
- **CA6** — Ninguna prueba del SIO de v1.0.0 cambia (menú D1, ATR, XEX, CAS).

## Archivos y componentes que toca

- `main/menu_sio.cpp` (ButtonA ya leído ahí; se pasa a la capa común).
- `components/rb_board` / perfil de placa: declarar botones y LED.
- Capa común de operaciones (`control-rebobinado-cas`).
- `docs/hardware/fujinet-atari-v1x.md` y una ficha nueva en `docs/hardware/` + registro en `docs/mediciones/`.

## Dependencias

- CA2 depende de `control-rebobinado-cas`. Los LED leen el mismo estado que muestra `panel-control-web`.

## Restricciones

- Salidas GPIO solo con aprobación del dueño. Sin flash ni prueba física sin autorización cada vez.
- `main` cerrado; rama propia.

## Riesgos

- GPIO0 pulsado al reiniciar → modo descarga. Ya pasa hoy; la spec no lo cambia.
- LED en GPIO2 mal configurado antes de un reinicio por software.
- Que la unidad no siga el esquema (la reparación de la 1.3 está sin confirmar).

## Aclaraciones (clarify, 2026-12-06)

- 2026-12-06 — P1: ¿medir antes de asignar? → Sí. Medición pasiva, solo USB y sin Atari, de los tres botones
  (reposo y pulsado) y de qué LED es cuál. Ficha nueva como `ficha-medicion-gpio35.md`. La prueba física necesita
  la autorización del día. Las funciones de §2 se confirman con lo medido.
- 2026-12-06 — P2: ¿salidas GPIO para los LED? → Aprobadas en GPIO 13, 4 y 2, **después de la medición** y solo
  después del arranque. GPIO2 (pin de arranque) en la última etapa. Aprobación limitada a estos tres pines de la
  placa del responsable; no amplía ninguna otra puerta.
- 2026-12-06 — P3: ¿Safe Reset? → Mantenido 3 s reinicia la FujiNet por software. Corto: nada.
- 2026-12-06 — P4: ¿LED GPIO2? → Cinta sonando en `menu-sio-cinta`; actividad SIO en `menu-sio`.

## Suposiciones tomadas

- Qué LED es cuál se identifica sin alimentar la placa (prueba de diodo del multímetro) o mirando la serigrafía.
  *Base:* P1 es pasiva; encender un LED desde el firmware ya es la etapa de salidas. *Riesgo:* si no se puede
  identificar así, se decide en la ficha de medición.
- Pulsación larga = 1 s para ButtonB; 3 s para Safe Reset. *Base:* evitar reinicios por error.
