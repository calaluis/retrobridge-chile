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
