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

- [ ] RED/GREEN `CasIndex`: duración por segmento.
- [ ] RED/GREEN `CassettePlayer`: transcurrido y total.
- [ ] RED/GREEN transporte y JSON.
- [ ] Tamaños en la CI.
- [ ] Ver en la placa (con autorización).

## Evidence

(pendiente)

## Next step

Pruebas RED.
