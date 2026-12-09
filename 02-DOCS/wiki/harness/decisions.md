# Decisiones del responsable

Una línea por decisión, con fecha y de dónde sale.

## 2026-11-20 — menu-xex

- El cargador de `.xex` solo apaga el BASIC por `PORTB`; no ajusta `RAMTOP` ni reabre `E:` («Solo PORTB»).
- Un segmento en la página 1 (`$0100`-`$01FF`) da ` XEX NO COMPATIBLE`.
- Se acepta el relleno XMODEM al final de un `.xex` (regla A: múltiplo de 128, último byte `$1A`, resto que no es
  segmento). Tolerancia sin fuente, anotada en ADR-017 enmienda 11.
- En una demo sin capturas, vale la observación del responsable si él la acepta (menu-presentacion y menu-xex).

Detalle: `02-DOCS/raw/worklog/2026-11-20-menu-xex.md`.

## 2026-12-07 — panel-control-web E1 (PR #138)

- Tope de flash de E1: 48 KiB acumulados frente a E0, en ambos paquetes, sin bajar la fidelidad del mockup.
- CA5 cambiado por el responsable: `C:` se ve en ambos paquetes; en `menu-sio` dice «No se reproduce en este paquete».
- E1 es solo monitoreo: montar, expulsar y rebobinar quedan en E2.
- Plazo de lectura de una carpeta TNFS: 10 s (antes 3 s; 457 `.cas` daban 504 por Wi-Fi).
- El explorador pagina («Anteriores», «Siguientes») y guarda solo la página visible; `/logs` no pagina.
- Menú lateral y cabecera de `/logs` anclados al desplazar.
- Fusión como integración parcial: H5 (teléfono), CA11 y validación física SIO siguen pendientes.

Detalle: `02-DOCS/raw/worklog/2026-12-07-panel-web-e1.md`.

## 2026-12-08 — panel-control-web E2 (acciones)

- Token de escritura en `/sd/retrobridge-diag-escritura.txt`, aparte del de lectura; si son iguales, sin acciones.
- Compuerta por el estado del 65XE (`AtariStateTracker`): solo apagado o en el menú; desconocido y con programa se
  rechazan; «Volver al menú» nunca desbloquea.
- Un solo bloqueo por tokens incorrectos para lectura y escritura; `Host` solo como dirección IPv4.
- Orden rechazada antes de leer el cuerpo: `Connection: close`, nunca se drena.
- `/api/state` informa `atari` y `d1_menu`.
- Montar en D1 con el menú solo asigna la imagen (arranca con A); el panel lo dice así.
- Tope de imagen de E2 subido por el responsable a +24 KiB por paquete (antes +16 KiB).
- T7 (CA6b) queda pendiente: sin decisión eléctrica escrita sobre R2, R6 y R7.

- Criterio SIO de E2 cumplido por decisión del responsable con cargas reales (disco y cinta, CA11); referencia E1
  937 µs conservada; final 594–663 µs en el arranque.
- Código en IRAM sigue prohibido (+0): optimizar sin IRAM.
- El responsable autorizó grabar `menu-sio-cinta` por USB el 2026-12-08 para CA11 con cinta.
- El responsable considera excesivo el token de escritura en LAN; UI-1a no se prueba en la placa (el token se mantiene).
- Avance de cinta FSK en el panel: etapa aparte, fuera de E2.
- H1 (N2): toda trama del 65XE con el estado en Off lo vuelve desconocido antes de aplicar una orden o un trabajo
  web; ante la duda se rechaza, nunca se bloquea el SIO. El MOTOR no cuenta como actividad.

Detalle: `02-DOCS/raw/worklog/2026-12-08-panel-web-e2.md`.

## 2026-12-08 — avance de cinta FSK en el panel (PR #141)

- El responsable amplía sólo el presupuesto acumulado de flash: de +24 KiB a +25 KiB (25 600 B) frente a E1,
  para el avance FSK. Medido: `menu-sio` 1 300 096 B (margen 800 B), `menu-sio-cinta` 1 300 496 B (margen 816 B).
- RAM, IRAM (+0) y restricciones eléctricas sin cambio. Sin recortar funciones existentes.
- Sin grabar la placa ni fusionar todavía. El harness no se sincroniza en este PR.

Detalle: `02-DOCS/wiki/ftd/panel-cinta-fsk-avance.md`.

## 2026-12-08 — barra y tiempo de la cinta en el panel (PR #142)

- El responsable amplía sólo el presupuesto acumulado de flash: de +25 a +26 KiB (26 624 B) frente a E1. Medido:
  `menu-sio` 1 301 392 B (margen 528 B), `menu-sio-cinta` 1 301 776 B (margen 560 B).
- Se mantienen la barra, las décimas de segundo y las funciones existentes.
- PSRAM +8 192 B (tablas de segmentos); IRAM +0; DRAM estática +48 B; RAM interna y restricciones eléctricas sin
  cambio.
- Sin grabar la placa ni fusionar todavía.

Detalle: `02-DOCS/wiki/ftd/panel-cinta-tiempo.md`.

## 2026-12-08 — Rebobinar y Expulsar C: sólo con el MOTOR apagado

- El responsable cambia la decisión H1 de E2 para la cinta: Rebobinar y Expulsar C: desde la web ya no consultan
  la compuerta del estado del Atari; el único requisito es el MOTOR apagado. Con el MOTOR encendido se rechazan.
- Montar cinta, D1–D8 y «Volver al menú» siguen con la compuerta de E2 sin cambios.
- Riesgos aceptados: rebobinar o expulsar entre partes de una carga. Puertas H4/M3a/DATA-IN, GPIO e IRAM sin cambio.
- Paso 4 descartado: la casetera no relee el MOTOR al expulsar (no cierra la carrera; la ventana es de
  microsegundos en la tarea SIO).

Detalle: `02-DOCS/wiki/ftd/panel-cinta-motor.md`.
