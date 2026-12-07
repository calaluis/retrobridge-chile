---
author: Calaluis
branch: feat/panel-web-e0
status: in-progress
---
# Panel web E0: diagnóstico web también en `menu-sio` (panel-control-web E0)

## Intent

Evidencia de T0–T1 del plan `02-DOCS/wiki/sdd/plans/panel-control-web-e0.md`. Spec:
`02-DOCS/wiki/sdd/specs/panel-control-web.md`. PR #137.

## Scope

Dentro: los tres ajustes del diag-web en `sdkconfig.menu-sio` (común a los dos paquetes del menú).

Fuera: código, GPIO, puertas H4/M3a/DATA-IN, NVS, flashear, el 65XE.

## Checklist

- [x] T0 prueba roja, luego verde con T1 — prueba: `tools/tests/test_sdkconfig_diag_web.py` (3 pruebas), commit `2e7ba14`.
- [x] T1 CI ESP-IDF y tres paquetes en verde — prueba: CI run 47747906185 sobre `2e7ba14`, 6/6 success (revisión independiente del PR #137).
- [x] T1 diferencia de `size.txt` — prueba: tabla de abajo.
- [ ] T2 en la placa — bloqueada: el §0 de `docs/hardware/procedimiento-demo-menu-sio.md` no autoriza conectar
  `menu-sio` al 65XE sin una decisión escrita del responsable sobre R2, R6 y R7 (revisión del PR #137, H1).
- [ ] T3 FTD con evidencia de T2.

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

## Next step

Decisión del responsable sobre H1: (a) decisión escrita sobre R2, R6 y R7 para `menu-sio` en el 65XE, o
(b) T2 solo en banco por USB, sin el 65XE (CA11 y la comparación SIO quedan pendientes).
