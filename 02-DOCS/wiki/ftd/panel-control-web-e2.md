---
author: Calaluis
branch: feat/panel-web-e2
status: review
---
# Panel web E2: acciones (panel-control-web E2)

## Intent

Evidencia de T1–T8 del plan `02-DOCS/wiki/sdd/plans/panel-control-web-e2.md` (revisión 3, aprobada el 2026-12-07).
Spec: `02-DOCS/wiki/sdd/specs/panel-control-web.md`. El panel monta, desmonta y vuelve al menú por la misma capa que
usa el menú del 65XE, con token de escritura y una compuerta por el estado del 65XE.

## Scope

Dentro: `ControlRequest` con datos; `MenuOps` en `MenuController`; cola entre la tarea web y la tarea SIO;
`AtariStateTracker`; `POST` y `GET /api/op`; página de acciones (UI-1a–g); `atari` y `d1_menu` en `/api/state`.

Fuera: subir y borrar archivos (E3–E5), la cinta en la placa (CA7, hasta T9b), puertas H4/M3a/DATA-IN, GPIO.

## Checklist

- [x] T1 `ControlRequest` con datos — prueba: `a35572a` + `9e8338f`, revisión.
- [x] T2 `MenuOps` en `MenuController` — prueba: `464ed59` + `a978c16`, panel de 3 lentes.
- [x] T3 cola y compuerta — prueba: `dcedca1` + `a72cf11` + `21e8dcd`, panel de 3 lentes, CI.
- [x] T4 `/api/op` — prueba: `6fe845c` + `00e3d3b`, panel de 3 lentes, 19 pruebas de `op_api`.
- [x] T5 página de acciones — prueba: `0b21f78` + `0c85363` (revisión de seguridad) + `c1ddb53` (textos de D1 vistos
  en T6); simulador local para UI-1a–f.
- [x] T6 presupuesto y banco USB — prueba: `02-DOCS/raw/2026-12-08-banco-panel-web-e2-t6.md`; aceptado por el
  responsable («Acepto T6», 2026-12-08).
- [ ] T7 CA6b en el 65XE — **pendiente**: falta la decisión eléctrica escrita sobre R2, R6 y R7 y la autorización de
  la prueba física. El responsable decidió seguir a T8 (2026-12-08).
- [x] T8 FTD y PR — prueba: este documento y el PR, sin fusionar.

## Evidence

### Tamaño (CI manual, frente a E1 `3e42a46`; tope +24 KiB = 24 576 B)

| Paquete | Commit | Imagen | Frente a E1 | DRAM | IRAM |
|---|---|---|---|---|---|
| `menu-sio` | `c1ddb53` | 1 299 504 B | +24 208 B | 117 107 B (+48) | 119 267 B (+0) |
| `menu-sio-cinta` | `0c85363` | 1 299 840 B | +24 128 B | 117 107 B (+48) | 119 267 B (+0) |

El tope del plan era +16 KiB. El responsable lo subió a +24 KiB el 2026-12-08 tras medir T6.

### Memoria en la placa (`menu-sio`, USB, 65XE apagado, SIO desconectado)

| Momento | `internal` (≥ 74 000 / ≥ 73 000) | `min8` (≥ 1 920 000) |
|---|---|---|
| `0c85363` con acciones, al arrancar (25 s) | 74 503 B | 1 941 440 B |
| `0c85363` tras el recorrido del responsable | 74 471 B | 1 939 696 B |
| `c1ddb53` al arrancar (25 s) | 74 503 B | 1 939 680 B |

Pila HTTP libre mínima: 3 188 B (≥ 1 024). Panics 0. Tarea SIO máx 1 125 µs; cerrojo retenido máx 88 µs.

### Órdenes en la placa

- `op=mount drive=1`, `op=mount drive=2`, `op=unmount drive=2`: `result=done`. Las líneas `web_op` no llevan ruta ni
  token. La memoria de unidades se guardó tras cada una.
- Montar en D1 con D1 en el menú solo asigna la imagen; arranca con A. Visto: «Menú RetroBridge · arranca Congo
  Bongo.atr con A», y la asignación sobrevive al reinicio.
- `.cas` en `C:`: «no se reproduce en este paquete», correcto en `menu-sio`.

### Límites aceptados (de las revisiones)

- Una orden que el menú nunca termina deja 409 hasta reiniciar (los tickets pendientes no caducan).
- Registrar una orden con la tabla llena puede descartar el resultado terminado más antiguo.
- El bloqueo por tokens incorrectos es uno solo, no por IP.
- «Volver al menú» espera a que termine una descarga TNFS en curso.
- Si la FujiNet arranca con el 65XE ya encendido, el estado queda desconocido hasta apagarlo y encenderlo.

### Pendiente fuera de E2

- CA6b (T7) y «Volver al menú» en la placa: requieren el 65XE encendido.
- CA7 (cinta en la placa): hasta T9b. `menu-sio-cinta` no se flasheó.
- H5 (teléfono), CA11 y validación SIO: siguen pendientes desde E1.

## Next step

Revisión independiente del PR. No se fusiona sin el responsable y con la CI en verde.
