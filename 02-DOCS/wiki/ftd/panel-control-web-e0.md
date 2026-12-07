---
author: Calaluis
branch: feat/panel-web-e0
status: merged-partial
---
# Panel web E0: diagnóstico web también en `menu-sio` (panel-control-web E0)

## Intent

Evidencia de T0–T1 del plan `02-DOCS/wiki/sdd/plans/panel-control-web-e0.md`. Spec:
`02-DOCS/wiki/sdd/specs/panel-control-web.md`. PR #137.

## Scope

Dentro: los tres ajustes del diag-web en `sdkconfig.menu-sio` (común a los dos paquetes del menú).

Fuera: código, GPIO, puertas H4/M3a/DATA-IN, NVS y el 65XE (T2b).

## Checklist

- [x] T0 prueba roja, luego verde con T1 — prueba: `tools/tests/test_sdkconfig_diag_web.py` (3 pruebas), commit `2e7ba14`.
- [x] T1 CI ESP-IDF y tres paquetes en verde — prueba: CI run 47747906185 sobre `2e7ba14`, 6/6 success (revisión independiente del PR #137).
- [x] T1 diferencia de `size.txt` — prueba: tabla de abajo.
- [x] T2 banco por USB, sin el 65XE (opción (b) del responsable, 2026-12-07) — prueba: «T2, banco por USB» abajo.
  CA1, CA2 y CA3 en la página (el responsable; CA3 de la exportación, pendiente) y `mem` en `a07e417`, E0 sin token y E0 con token; vuelta a `menu-sio-cinta`.
- [ ] T2b CA11 y comparación física SIO contra `a07e417` — pendiente: requiere una decisión escrita del
  responsable sobre R2, R6 y R7 (§0 de `docs/hardware/procedimiento-demo-menu-sio.md`; revisión del PR #137, H1).
- [x] T3 FTD con evidencia y PR — prueba: este FTD y el PR #137; queda la revisión independiente antes de fusionar.

## Evidence

### Tamaño del paquete `menu-sio` (`reports/size.txt`)

Referencia: ejecución manual de la CI sobre `main` `a07e417` (run 47811866709, 6/6 success, artefacto
16055957358), lanzada con autorización del responsable porque la CI del push de `a07e417` (run 47744610402) no
sube artefactos. E0: run 47747906185, artefacto 16029105587.

| `menu-sio` | `a07e417` | E0 `2e7ba14` | Diferencia |
|---|---|---|---|
| DRAM `.bss` | 67 448 | 92 328 | +24 880 |
| DRAM `.data` | 23 163 | 23 179 | +16 |
| DRAM libre (estática) | 90 125 | 65 229 | −24 896 (50,1 % → 63,9 % usado) |
| IRAM | 119 175 | 119 267 | +92 (91,0 % usado) |
| Flash `.text` | 848 241 | 886 293 | +38 052 |
| Flash `.rodata` | 193 268 | 209 592 | +16 324 |
| Binario | 0x121210 | 0x12e6f0 | +54 496 (70 % de la partición libre) |

- El anillo de registros explica ~20 480 B del `.bss` (160 × 128); el resto, ~4,4 KB, son otros datos
  estáticos del servidor.
- Son datos estáticos. Las pilas (servidor 6 KB, eventos 3584 B) se reservan al ejecutar: las mide `mem` en T2.
- IRAM casi sin cambio, pero ya al 91 %: vigilar antes de E1.

### T2, banco por USB (2026-12-07)

Autorizado por el responsable («Yes, I authorize»). FujiNet solo por USB, cable SIO desconectado, 65XE apagado,
misma microSD. Paquetes con digest igual al de la CI y `firmware_package.py verify` «todas las comprobaciones OK»:
`menu-sio` `a07e417` (artefacto 16055957358), `menu-sio` `873ab4a` (16057752105, run 47816123539) y
`menu-sio-cinta` `a07e417` (16056131771). `write_flash` y `verify_flash` 3/3 en cada uno, a 115200, sin
`erase_flash`, NVS sin tocar. Panics 0 en todos los arranques. El motivo de arranque «OtherWatchdog» aparece igual
en los tres firmwares tras el reinicio por RTS del cable USB.

| `mem` (bytes) | `a07e417` | E0 sin token | E0 con token |
|---|---|---|---|
| `free8` (heap total), arranque | 1 998 623 | 1 968 023 | 1 959 019 |
| `min8`, arranque | 1 983 916 | 1 954 000 | 1 945 904 |
| `internal` (RAM interna), arranque | 115 659 | 85 183 | 76 647 |
| tras uso | 1 998 611 / 1 980 536 / 115 627 (5 min en reposo) | — | 1 957 739 / 1 933 884 / 76 279 (tras las pruebas de `/logs`) |

- RAM interna: −30 476 B sin token (el anillo y los datos estáticos, que ocupan aunque el servidor esté apagado;
  `.bss` +24 880 en `size.txt`) y −39 012 B con token (el servidor en marcha, ~8,5 KB más).
- `largest8` 1 867 776 en todas las medidas.
- Sin token: el arranque dice `diag web off: no /sd/retrobridge-diag.txt`; `Test-NetConnection` al puerto 80
  (el responsable): `PingSucceeded True`, `TcpTestSucceeded False` (CA2). La lectura en reposo de 5 min sin token
  se perdió: el USB se desconectó durante esa lectura.
- Con token: `diag web on: /logs on port 80, local network, token required (160 lines in RAM)`. El responsable:
  CA1 acceso correcto con token válido; CA2 acceso rechazado con token incorrecto; CA3 sin datos sensibles
  **en la página `/logs`**. La exportación de registros (`/api/logs`, `/api/status`) no se comprobó: CA3 queda
  pendiente para ella.
- Vuelta: `menu-sio-cinta` `a07e417`, `App version: a07e417`, `cas: deck en el menu`, `diag web on`.
- Registros (fuera del repo, filtrados de datos de red): `D:\GitHub\Respaldos\FujiNet-RB-menu-sio-a07e417\T2.log`
  (SHA-256 `c04d1dbe…`), `…-menu-sio-873ab4a\T2.log` (`221a0164…`), `…-menu-sio-873ab4a\T2-sin-token.log`
  (`3646654f…`), `…-menu-sio-cinta-a07e417oot.log` (`580a1bc3…`).

## Decisiones del responsable (2026-12-07)

- Acepta el consumo de memoria observado en E0, dentro del alcance del banco por USB.
- CA3 de la exportación (`/api/logs`, `/api/status`): pendiente, sin comprobar.
- Se conserva la limitación: sin lectura en reposo de 5 min sin token.
- T2b y CA11 siguen pendientes, sin ampliar las puertas eléctricas.
- Para E1: fijar un presupuesto de memoria (heap total y RAM interna) y evaluar el uso de IRAM (91 %) antes de
  implementar.

## Next step

Revisión independiente del PR #137; no se fusiona antes. Después, el plan de E1 con su presupuesto de memoria y
la evaluación de IRAM. T2b solo tras una decisión escrita del responsable sobre R2, R6 y R7.

## Cierre del incremento (2026-12-07)

- PR #137 aprobado y fusionado por el responsable: `main` `2247901`. Revisión independiente N2 favorable condicionada,
  con sus dos correcciones en `de7f0d5`.
- **E0 no está completamente validado.** Validado en banco por USB: CA1, CA2, CA3 en la página `/logs` y memoria
  (aceptada por el responsable en ese alcance). Sigue pendiente:
  - T2b: CA11 y la comparación física SIO contra `a07e417`, solo tras una decisión escrita sobre R2, R6 y R7;
  - CA3 de la exportación de registros (`/api/logs`, `/api/status`);
  - la lectura de memoria en reposo de 5 min sin token.
