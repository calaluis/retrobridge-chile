---
author: Calaluis
branch: claude/panel-cinta-fsk-avance-bf6087
status: review
---
# Panel web: avance real de una cinta FSK

## Intent

El panel mostraba «bloque 1/1» durante toda la carga de un .cas FSK (por ejemplo `tt_river_raid.cas`). Causa:
el panel cuenta segmentos del reproductor, y `CasIndex` une los trozos `fsk ` con aux 0 en una sola serie (hasta
64 trozos). Una cinta toda FSK es un solo segmento. Ahora el panel añade el porcentaje real de la serie FSK que
suena: «bloque 1/1 43%».

## Scope

Dentro: `CassettePlayer::runPercent()`; `EndSink::position()` con el porcentaje; `TapeProgress` lo lleva en un
segundo atómico casado con su segmento; `PanelState::Tape` (`fsk`, `percent`); `/api/state` añade `"run"` sólo
mientras suena una serie FSK; la página lo muestra tras «bloque n/total».

Fuera: el motor FujiNet (`sdkconfig.cas-fujinet`, no publica posición); grabar la placa; pruebas físicas;
puertas H4/M3a/DATA-IN; GPIO. Sin IRAM_ATTR.

## Medida (honesta)

- Porcentaje = valores de la serie que `WaveOut` tomó enteros / valores de la serie (`length / 2`), 0..100.
  Una porción rechazada por cola llena o un valor partido a medias no cuentan (N2, PR #141).
- Es lo que tomó `WaveOut`, no lo ya sonado: va lo que dura su cola por delante del sonido.
- En el hueco de la serie y antes de su puerta de arranque: 0 %. Si la serie se corta y se repite desde su hueco (MOTOR, salida seca, cambio de
  salida), vuelve a 0 %: es lo que pasa en la línea.
- Registros normales: sin `"run"`; el JSON y el texto quedan como antes (pruebas existentes sin cambio).
- Lectura sin mezclar ticks: el porcentaje viaja con su segmento; si no coincide con el de la posición, no se
  muestra.

## Checklist

- [x] RED: 5 pruebas nuevas no compilan sin los miembros (`test_panel_state.cpp`: falta `Tape::fsk`).
- [x] GREEN: 128/128 pruebas de host (`ctest --test-dir build/host-t0 -j8`).
- [x] Mutante: `* 99u` en lugar de `* 100u` en `runPercent()` hace fallar `test_rb_cassette_player`.
- [x] Tamaños de imagen: dentro del tope de +25 KiB autorizado por el responsable el 2026-12-08 (ver Evidence).
- [x] N2 (PR #141): `runPercent()` usaba `valueAt_` (valores preparados), que avanza antes de que `WaveOut`
  acepte la porción. Corregido (`fd7ba1c`): RED (esperado 40, daba 100), GREEN 128/128, mutante sin la resta
  del valor a medias falla (40 esperado, 60).
- [x] Grabado en la placa (2026-12-08, autorizado por el responsable: «sí, adelante»): `menu-sio-cinta` `fd7ba1c`,
  artefacto CI 16224983853 (run 48180164967), `firmware_package.py verify` todo OK, SHA256SUMS OK; `write_flash`
  3/3 y `verify_flash` 3/3 por COM3 a 115200, sin `erase_flash`, NVS sin tocar. Antes: `f3f2c12`.
- [x] Banco 1 (`fd7ba1c`, `tt_river_raid.cas`): el % se ve, pero llega a 100 % en el bloque 6 de 66 del cargador
  turbo y vuelve a 0 tras «PROGRAMA CARGADO» (MOTOR cae con cola pendiente: corte y vuelta al hueco, conducta ya
  aceptada). Causa: la cola de la RMT (4 096 porciones) guarda ~23 s del final de esta cinta (serie única de
  65 888 valores, 253 s). «bloque 1/1» no informa (responsable).
- [x] Corrección `04cf451`: `WaveOut::queued()`; el % resta las porciones aún en cola; la página dice «lectura N%»
  mientras suena una serie FSK. RED (esperado 0, daba 100/40), GREEN 128/128. Tamaños (CI 48184898841):
  `menu-sio` 1 300 304 B (margen 592 B), `menu-sio-cinta` 1 300 688 B (margen 624 B).
- [x] Grabado `04cf451` (artefacto 16226989172, `verify` OK, SHA256SUMS OK; `write_flash` y `verify_flash` 3/3
  por COM3, sin `erase_flash`), autorizado («probemos»).
- [ ] Banco 2: ver la «lectura N%» con `tt_river_raid.cas`
- [ ] Pedido del responsable (siguiente paso posible): barra y tiempo transcurrido/total, estilo control de casete.
- [ ] Ver en la placa (requiere autorización del responsable para grabar).

## Evidence

Pruebas nuevas:

- `test_run_percent_follows_the_values_handed_out`: 0 en el hueco, 17 (1536/9000), 19 (1792/9000), 100, luego
  `kNoRun` en el registro siguiente.
- `test_run_percent_starts_again_on_a_replay`: 100, MOTOR cae, la serie se repite: 0.
- `test_run_percent_is_none_on_records`: cinta de registros, siempre `kNoRun`.
- `test_run_percent_counts_only_what_the_output_took` (N2): cola de 2 sobre 5 valores: 40, 80, 100; valor de
  400 partido (32 767 de 40 000 ticks): 0, y 50 con él entero y el siguiente en espera.
- `test_run_percent_travels_with_its_segment`: sin serie, con serie (43), registro (0xff), valor por defecto,
  tope 100.
- `test_an_fsk_run_shows_its_percent`: JSON `"segment":0,"total":1,"run":43}`.
- `test_menu_cinta` (CA4) ampliada: `buildPanel` copia `fsk` y `percent`.

Tamaños (`retrobridge.bin`, CI del PR #141, run 48177742652, `806e391`):

| Paquete | Tope nuevo (E1 + 25 600) | `806e391` | Frente a `180c470` | Margen |
|---|---|---|---|---|
| `menu-sio` | 1 300 896 B | 1 300 096 B | +320 B | 800 B |
| `menu-sio-cinta` | 1 301 312 B | 1 300 496 B | +288 B | 816 B |

Con el tope anterior (+24 576 B) se pasaba por 224 B y 208 B.

Tras N2 (`fd7ba1c`, CI del PR run 48180164967, verde): `menu-sio` 1 300 144 B (+48, **margen 752 B**),
`menu-sio-cinta` 1 300 544 B (+48, **margen 768 B**).

## Decisión del responsable (2026-12-08)

- Se amplía sólo el presupuesto acumulado de flash: de 24 a 25 KiB (25 600 B) frente a E1, para el avance FSK
  de este PR.
- RAM, IRAM (+0) y restricciones eléctricas sin cambio.
- No se recortan funciones existentes. El harness no se sincroniza en este PR.
- No grabar la placa ni fusionar todavía.

CI 6/6 verde (la CI no comprueba el tope).

## Next step

Revisión y aprobación del PR por el responsable. Después, cuando lo autorice, grabar `menu-sio-cinta` y ver el
avance con `tt_river_raid.cas`. Después, ver el avance
en el panel con `tt_river_raid.cas` cuando el responsable autorice grabar la placa.
