---
author: Calaluis
branch: feat/panel-cinta-tiempo
status: in-progress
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
- [ ] Tamaños en la CI: **fuera del tope de +25 KiB** (ver Evidence). Falta decisión del responsable.
- [ ] Ver en la placa (con autorización).

## Evidence

Tamaños (`retrobridge.bin`, CI del PR #142, run 48190808708, verde):

| Paquete | Tope (E1 + 25 600) | Medido | Frente a `01297fd` | Exceso |
|---|---|---|---|---|
| `menu-sio` | 1 300 896 B | 1 301 392 B | +1 088 B | **496 B** |
| `menu-sio-cinta` | 1 301 312 B | 1 301 776 B | +1 088 B | **464 B** |

## Next step

Decisión del responsable: subir el tope (+26 KiB deja ~528/560 B de margen) o recortar. No grabar ni fusionar
antes.
