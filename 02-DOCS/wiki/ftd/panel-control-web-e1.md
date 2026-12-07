---
author: Calaluis
branch: feat/panel-web-e1
status: review
---
# Panel web E1: ver y explorar (panel-control-web E1)

## Intent

Evidencia de T1–T5 del plan `02-DOCS/wiki/sdd/plans/panel-control-web-e1.md` (revisión 4). Spec:
`02-DOCS/wiki/sdd/specs/panel-control-web.md`. Panel de solo lectura sobre la cáscara del mockup del responsable.

## Scope

Dentro: `/api/state`, `/api/dir` (microSD y TNFS), páginas `/` y `/logs`, vistas Panel, Unidades, Fuentes,
microSD y Wi-Fi, `C:` en ambos paquetes (CA5 cambiado por el responsable en T4).

Fuera: toda escritura (montar, expulsar, rebobinar, subir, borrar: E2–E5), GPIO, puertas H4/M3a/DATA-IN, NVS.

## Checklist

- [x] T1–T3 estado y `/api/state` — prueba: CI de `5cedd47`; plan «Hecho T3».
- [x] T3b cáscara del mockup y `/logs` — prueba: `34b3e9a` + `d6fc88c`, panel de 3 lentes, CI 47883094689.
- [x] T3c `/api/dir` de la microSD — prueba: `7f3de89` + `a70d289`, panel de 3 lentes, CI 47887247632.
- [x] T3d `/api/dir` de TNFS — prueba: `22b85e0` + `91efc05`, panel de 3 lentes, pruebas de host (9).
- [x] T3e vistas del explorador — prueba: `970df35` + `a3a7a61` + `a7a5cc3`, panel de 3 lentes, CI 47924371737.
- [x] Presupuesto de flash en ambos paquetes (tope 48 KiB acumulado frente a E0) — prueba: tabla de abajo.
- [x] T4 banco USB, recorrido del responsable en PC — prueba: «T4» abajo; aceptado por el responsable.
- [x] T5 FTD y PR — prueba: este documento y el PR; queda la revisión independiente antes de fusionar.

## Evidence

### Tamaño (`size.txt` del CI manual, `menu-sio`)

| Commit | Imagen frente a E0 `2e7ba14` | DRAM | IRAM |
|---|---|---|---|
| `f9c4bc3` (T3e) | +34 672 B | +1 544 B | +0 |
| `2ab0818` (C: en ambos paquetes) | +35 360 B | — | +0 |

`menu-sio-cinta` en `f9c4bc3` frente a E0 `133e10c`: imagen +34 720 B, DRAM +1 544 B, IRAM +0.

### T4, banco por USB (`menu-sio`, flash con autorización del responsable en cada carga)

| Momento | `internal` | `min8` | Tope del plan |
|---|---|---|---|
| E0 con token | 76 647 B | 1 933 884 B | — |
| `f9c4bc3` al arrancar | 74 935 B | 1 947 592 B | ≥ 74 000 / ≥ 1 920 000 |
| `f9c4bc3` tras el recorrido | 74 575 B | 1 935 004 B | ≥ 73 000 / ≥ 1 920 000 |
| `91ea143` al arrancar | 74 607 B | 1 946 416 B | ≥ 74 000 |
| `2ab0818` al arrancar | 74 683 B | 1 940 000 B | ≥ 74 000 |

Pedidos del responsable durante T4, hechos y aceptados en la placa: `/logs` con título, botones, filtros y estado
anclados (`91ea143`); `C:` en ambos paquetes con bloque y MOTOR, y en `menu-sio` «No se reproduce en este paquete»
(`2ab0818`). Las acciones de la cinta quedan en E2.

Revisión N2, pedido del responsable: `/logs` acumulaba en pantalla todas las líneas leídas (el arreglo del
navegador tenía tope de 8000, la lista visible no). Ahora pagina: 500 líneas por página, «Anteriores»,
«Siguientes», «En vivo»; el navegador guarda las últimas 5000 y Exportar las incluye. La memoria de la FujiNet
no cambia (búfer fijo, lectura por cursor). Simulador local con líneas sin fin: 4592 guardadas, 500 en pantalla
en una página anterior (aviso «hay líneas nuevas»), al pasar de 5000 recorta a 4000. Placa: pendiente.

### Pendiente fuera de E1

- Recorrido en teléfono y UI-A11 con carga simultánea en el 65XE: no registrados por separado en este FTD.
- `menu-sio-cinta` no se flasheó en E1 (regla: solo `menu-sio` antes de T9b).
- El arranque informa «OtherWatchdog» tras el reinicio por USB, también en cargas anteriores; `panics 0`.

## Next step

Revisión independiente del PR. No se fusiona sin el responsable.
