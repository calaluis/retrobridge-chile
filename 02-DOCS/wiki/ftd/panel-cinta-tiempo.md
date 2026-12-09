---
author: Calaluis
branch: feat/panel-cinta-tiempo
status: done
---
# Panel web: barra y tiempo de la cinta (control de casete)

## Intent

El responsable quiere ver la carga de un .cas como en un control de casete: una barra de avance y el tiempo
«transcurrido / total» (referencia: «0:00.0 / 4:40.5»). Sigue a PR #141 («lectura N%», fusionado en `01297fd`).

## Scope

Dentro:
- `CasIndex` calcula la duración de cada segmento al montar: pausa + registro (bytes x 10 / baudios) o pausa +
  señal FSK (suma de valores x 100 us). Lee el cuerpo de los trozos FSK una vez, fuera de la reproducción.
- `CassettePlayer` da el tiempo transcurrido y el total: segmentos ya sonados + lo sonado del actual (pausa,
  bytes enviados, o tiempo real desde que arrancó la señal FSK). Una serie que se repite vuelve a su inicio.
- `TapeProgress`, `PanelState` y `/api/state` llevan los dos tiempos; la página dibuja una barra y «m:ss.s / m:ss.s».

Fuera: forma de onda, Play/Pausa/Stop, saltar bloque, grabar (decisiones aparte); compuerta de Rebobinar/Expulsar;
puertas H4/M3a/DATA-IN; GPIO; IRAM (+0).

Presupuesto: +25 KiB frente a E1 (margen 592 B `menu-sio`, 624 B `menu-sio-cinta`). Si no cabe: medir y
preguntar al responsable (decidido el 2026-12-08). Tablas de segmentos en PSRAM: +4 B por segmento (8 KB PSRAM).

## Checklist

- [x] RED/GREEN `CasIndex`: duración por segmento (`test_segments_know_their_play_time`).
- [x] RED/GREEN `CassettePlayer`: transcurrido y total (`test_play_time_follows_the_tape`,
  `test_play_time_of_a_run_and_its_replay`).
- [x] RED/GREEN transporte y JSON (`test_play_time_travels`, `test_the_tape_shows_its_time`, CA4 de `test_menu_cinta`).
  RED: no compila sin los miembros; GREEN 128/128. Mutantes: sin `doneMs_ +=` falla el reproductor; sin sumar
  valores FSK falla el índice (1500 en vez de 1510).
- [x] Tamaños en la CI: dentro del tope de +26 KiB autorizado por el responsable el 2026-12-08 (ver Evidence).
- [x] RAM: IRAM +0, DRAM estática +48 B, PSRAM +8 192 B (ver Evidence).
- [x] N2 (PR #142): el tiempo redondea a décimas antes de partir en minutos (`3ab5eb6`). RED: `0:60.0` y `9:60.0`;
  GREEN con `tools/tests/test_panel_tape_time.py` (node ejecuta `T()` de la página), 373 pruebas de `tools/tests`.
  Tamaños (CI 48192808377): `menu-sio` 1 301 408 B (margen 512 B), `menu-sio-cinta` 1 301 792 B (margen 544 B);
  IRAM 119 267 B, DRAM 117 203 B.
- [x] Grabado `3ab5eb6` (artefacto 16231358912, `verify` OK, SHA256SUMS OK; `write_flash` y `verify_flash` 3/3 por
  COM3, sin `erase_flash`), autorizado por el responsable con SIO desconectado y Atari apagado.
- [x] Banco (`3ab5eb6`, 2026-12-08): barra, tiempo y carga de `tt_river_raid.cas` y de otra cinta vistos por el
  responsable: «quedó perfecto», «Perfecto. Aprobado.»
- [ ] RAM real en la placa: sin `/logs` exportado tras el banco (sólo medida estática de la CI).
- [ ] Aparte (pedido del responsable): los textos dicen «65XE»; deben decir «Atari» (sirve a toda la línea XL/XE).

## Evidence

Tamaños (`retrobridge.bin`, CI del PR #142, run 48190808708, verde):

| Paquete | Tope (E1 + 26 624) | Medido | Frente a `01297fd` | Margen |
|---|---|---|---|---|
| `menu-sio` | 1 301 920 B | 1 301 392 B | +1 088 B | 528 B |
| `menu-sio-cinta` | 1 302 336 B | 1 301 776 B | +1 088 B | 560 B |

Con el tope anterior (+25 600 B) se pasaba por 496 B y 464 B.

RAM (`reports/size.txt` de `menu-sio-cinta`, `04cf451` frente a este PR):

- IRAM 119 267 B, +0 (sin IRAM_ATTR).
- DRAM estática 117 155 → 117 203 B, +48 B (atómicos `at_`/`len_` y campos de `PanelState`); +144 B frente a
  E1 (117 059), dentro de +1 024 B.
- PSRAM: `CasSegment` pasa de 16 a 20 B; las dos tablas (`kSegments` = 1 024, `heap_caps_malloc` con
  `MALLOC_CAP_SPIRAM`, sin respaldo en RAM interna) pasan de 32 768 a 40 960 B: +8 192 B, ~0,4 % de los
  ~1,95 MB libres que marca `/logs` en la placa. RAM interna sin cambio.

## Decisión del responsable (2026-12-08)

- Se amplía sólo el presupuesto acumulado de flash: de +25 a +26 KiB (26 624 B) frente a E1.
- Se mantienen la barra, las décimas de segundo y las funciones existentes.
- RAM interna, DRAM, IRAM y restricciones eléctricas sin cambio; PSRAM +8 KiB comprobado.
- No grabar ni fusionar todavía.

## Next step

Fusión del PR #142 por el responsable. Pendiente aparte: textos «65XE» → «Atari»; RAM real con `/logs`.
