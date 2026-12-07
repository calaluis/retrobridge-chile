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

Revisión N2, pedidos del responsable: el explorador de fuentes y de la microSD pagina («Anteriores», «Siguientes»,
«Página k · a–b de N»; una página = una tanda de `/api/dir`, se guarda solo la página visible) en vez de acumular
con «Más» (446 `.cas` en una carpeta); el menú lateral queda anclado bajo la cabecera. `/logs` no pagina (el
responsable: no tiene sentido ahí); las líneas que el navegador descarta (tope 8000) salen también de la pantalla.
Simulador local: 34 entradas, página 1 (1–20) y 2 (21–34), ida y vuelta; menú visible al desplazar. Placa (`3e42a46`, 2026-12-07): aceptado por el responsable («la paginación funciona»);
al arrancar `internal` 74 571 B, `min8` 1 944 528 B, dentro de los topes. H1 en la placa (`48313fc`, `/logs`):
pila HTTP libre mínima 2 672 B, tope ≥ 1 024 B.

### Revisión N2: medidas finales (H3) y estado de H1–H5

Implementación final `3e42a46` (CI 47942036552), frente a E0 (`2e7ba14` y `133e10c`):

| Paquete | Imagen | Frente a E0 (tope 48 KiB = 49 152 B) | DRAM | IRAM |
|---|---|---|---|---|
| `menu-sio` | 1 275 296 B | +36 528 B | 117 059 B (+1 552) | 119 267 B (+0) |
| `menu-sio-cinta` | 1 275 712 B | +36 576 B | 117 059 B (+1 552) | 119 267 B (+0) |

| Memoria en la placa (`menu-sio`) | `internal` (≥ 74 000 al arrancar, ≥ 73 000 tras uso) | `min8` (≥ 1 920 000) |
|---|---|---|
| `fd28fe1` tras 50 exploraciones y el uso del responsable | 74 539 B | 1 937 496 B (`free8` vuelve a 1 956 239) |
| `3e42a46` al arrancar | 74 571 B | 1 944 528 B |

- H1: hecho (`da9ba10`), 2 672 B en la placa.
- H2: hecho en `3e42a46` (2026-12-07). El responsable corrió 50 `/api/dir` desde la consola del navegador con su
  sesión: `{200: 50}`. Medida por USB sin reiniciar, después: `free8` 1 956 223 B (al arrancar 1 956 263: se
  recupera), `min8` 1 928 780 B (≥ 1 920 000), `internal` 74 527 B (≥ 73 000). Los avisos `runtime.lastError` de
  la consola vienen de una extensión del navegador, no del panel.
- H3: esta sección.
- H4: hecho (CA3). Exportación de `3e42a46`: `retrobridge-registros-2026-12-07T23-37-54-487Z.txt`, 37 líneas.
  Conteo por patrón: 0 IPv4, 0 MAC; la red sale `<oculto>`, la clave solo como longitud, las IP como `x.x.x.x`
  (4). Su línea de estado: pila HTTP libre mín 2 576 B (≥ 1 024).
- H5: **pendiente expreso** por decisión del responsable (2026-12-07): sin recorrido en teléfono en E1.

### Pendiente fuera de E1

- Recorrido en teléfono (H5 de N2): pendiente expreso del responsable.
- UI-A11 con carga simultánea en el 65XE, CA11 y validación SIO: pendientes, se mantienen.
- `menu-sio-cinta` no se flasheó en E1 (regla: solo `menu-sio` antes de T9b).
- El arranque informa «OtherWatchdog» tras el reinicio por USB, también en cargas anteriores; `panics 0`.

## Next step

Revisión independiente del PR. No se fusiona sin el responsable.
