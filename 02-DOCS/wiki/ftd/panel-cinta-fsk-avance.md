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

- Porcentaje = valores de la serie entregados a la salida de onda / valores de la serie (`length / 2`), 0..100.
- Es lo entregado a `WaveOut`, no lo ya sonado: va unos portions por delante del sonido.
- En el hueco de la serie: 0 %. Si la serie se corta y se repite desde su hueco (MOTOR, salida seca, cambio de
  salida), vuelve a 0 %: es lo que pasa en la línea.
- Registros normales: sin `"run"`; el JSON y el texto quedan como antes (pruebas existentes sin cambio).
- Lectura sin mezclar ticks: el porcentaje viaja con su segmento; si no coincide con el de la posición, no se
  muestra.

## Checklist

- [x] RED: 5 pruebas nuevas no compilan sin los miembros (`test_panel_state.cpp`: falta `Tape::fsk`).
- [x] GREEN: 128/128 pruebas de host (`ctest --test-dir build/host-t0 -j8`).
- [x] Mutante: `* 99u` en lugar de `* 100u` en `runPercent()` hace fallar `test_rb_cassette_player`.
- [ ] Tamaños de imagen: medidos, **fuera del tope** (ver Evidence). Falta compensar o decisión del responsable.
- [ ] Ver en la placa (requiere autorización del responsable para grabar).

## Evidence

Pruebas nuevas:

- `test_run_percent_follows_the_values_handed_out`: 0 en el hueco, 17 (1536/9000), 19 (1792/9000), 100, luego
  `kNoRun` en el registro siguiente.
- `test_run_percent_starts_again_on_a_replay`: 100, MOTOR cae, la serie se repite: 0.
- `test_run_percent_is_none_on_records`: cinta de registros, siempre `kNoRun`.
- `test_run_percent_travels_with_its_segment`: sin serie, con serie (43), registro (0xff), valor por defecto,
  tope 100.
- `test_an_fsk_run_shows_its_percent`: JSON `"segment":0,"total":1,"run":43}`.
- `test_menu_cinta` (CA4) ampliada: `buildPanel` copia `fsk` y `percent`.

Tamaños (`retrobridge.bin`, CI del PR #141, run 48177742652, `806e391`):

| Paquete | Tope (E1 + 24 576) | `806e391` | Frente a `180c470` | Exceso |
|---|---|---|---|---|
| `menu-sio` | 1 299 872 B | 1 300 096 B | +320 B | **224 B** |
| `menu-sio-cinta` | 1 300 288 B | 1 300 496 B | +288 B | **208 B** |

CI 6/6 verde (la CI no comprueba el tope).

## Next step

El cambio pasa el tope por 224/208 B. Opciones: (a) recortar en otra parte ~224 B; (b) que el responsable suba
el tope. No fusionar hasta decidir. Después, ver el avance
en el panel con `tt_river_raid.cas` cuando el responsable autorice grabar la placa.
