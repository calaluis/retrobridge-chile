---
author: Calaluis
branch: diag/uart-conformidad
status: in-review
---
# Conformidad UART de los registros `data` de la cinta (#126)

## Intent

Medir en el simulador si los bytes de cada registro `data` salen por la línea DATA IN como los saca FujiNet cf3382f: seguidos, sin pausas, y con el silencio del gap después de vaciar la línea. Son pruebas RED: describen el comportamiento de referencia y fallan donde el reproductor actual difiere. No corrigen nada. Toda diferencia medida es del simulador (`fake_idf`); todavía no se atribuye al hardware real.

## Referencia

Comportamiento de `lib/bus/sio/cassette.cpp` en cf3382f, descrito con palabras propias (ADR-012, enmienda 2; sin copiar código):

- Una cabecera `baud` cambia la velocidad en el acto.
- Un registro `data` espera su gap (gap × 999 µs). Después escribe el registro entero en trozos de hasta 256 bytes, y tras cada trozo espera a que la línea se vacíe.

## Scope

- Base: `diag/fsk-cortes` en `cfc82f0`. Rama nueva: `diag/uart-conformidad`.
- `test/host/fakes/idf/fake_idf.{hpp,cpp}` (solo pruebas): `txLineLog` / `txLine`. Con el indicador activado, cada byte que entra al registro de desplazamiento anota el instante de su bit de inicio y su duración: la salida efectiva, no la aceptación por `send()`. Viene apagado por defecto, así que las demás pruebas no cambian.
- `test/host/esp_cassette/test_cas_data_conformance.cpp`:
  - `CassettePlayer` real con `EspDataIn` real (UART2 compartida, anillo TX de 2048, `txWaitIdleOnly`), en el orden de `CassetteTick`: `tick()` y después `pump()`.
  - La cinta sintética copia los segmentos 1–14 de `international_karate.cas`: cabeceras, gaps, longitudes y velocidades. Los bytes son generados, salvo `55 55` y el tipo.
  - Oráculo: emisor de referencia según la descripción de arriba. Mutante: el mismo emisor con 1 ms de pausa tras el byte 1.
- `test/host/CMakeLists.txt`: `option(RB_CONFORMANCE ... OFF)`. Con `-DRB_CONFORMANCE=ON` se añade la prueba con la etiqueta `conformance`.
- Sin cambios en `CassettePlayer`, `EspDataIn`, UART2, RMT ni en ningún código de producción.

## Criterios

- AC1: sin pausa entre los bytes 0–1 y 1–2 del registro (la sincronía `55 55`).
- AC2: sin pausa entre dos bytes cualesquiera del registro. Quedan fuera los límites de 256 bytes; AC2b solo los informa.
- AC3: el silencio antes de un registro cae en [gap × 999 µs − 1 ms, gap + FSK + gaps intermedios + turno más largo + 2 ms].
- AC4: la línea UART está vacía siempre que el RMT tiene el pin.
- AC5: todos los bytes salen, en orden, con la duración que marca la velocidad del registro.
- AC6: régimen de turnos (jitter ≤ 3 ms, paradas ≤ 100 ms) bajo el que deben cumplirse AC1–AC5.
- AC7: el oráculo cumple AC1–AC5 y el mutante falla AC1.

## Checklist

- [x] Registro por byte en `fake_idf`, apagado por defecto.
- [x] TC1–TC7 implementados. TC1 opcional sobre la cinta real con `RB_CAS_SAMPLES`.
- [x] AC7: el oráculo cumple todo y el mutante falla AC1 (pausa 1–2 = 1000 µs en los 7 registros).
- [x] Pausas internas separadas de las pausas en límites de 256 bytes (columna aparte en la tabla; no cuentan para AC2).
- [x] Suite normal sin cambios: 114/114 con `RB_CONFORMANCE=OFF`, sin ninguna prueba `conformance`.
- [ ] Revisión independiente de los resultados.

## Resultados (simulador, `fake_idf`)

| Caso | Resultado | Lo medido |
|---|---|---|
| TC7 oráculo / mutante | GREEN | Oráculo: todas las pausas internas y de límite son 0. Mutante: AC1 falla en los 7 registros (1000 µs). |
| TC1 turnos exactos de 2 ms, registros de arranque (600 baud) | RED: AC1, AC2 en seg 2 y 6 | Pausa de 1333 µs entre los bytes 0 y 1. Una por registro. |
| TC2 jitter 0,5 / 1 / 3 ms, semillas 1–5 | RED en las 15 corridas: AC1 y AC2 | Peor pausa de sincronía 2050 µs; peor pausa interna 2431 µs. Hasta 9 pares con pausa por registro. |
| TC3 parada de 5 / 20 / 100 ms en el byte 1 o 66 del seg 2 | RED: AC1, AC2 | La parada sale entera en la línea: 1333 / 3333 / 83 333 µs. |
| TC4 `send()` rechazado 3 ms en el byte 1 del seg 2 | RED: AC1, AC2 | Pausa 0–1 de 5333 µs. |
| TC5 registros de 750 baud (844, 28, 257 B) | GREEN | Sin pausas internas. Límites de 256 bytes: 0 µs. |
| TC6 transiciones (AC3, AC4) | GREEN | Silencios dentro de la ventana. Ninguna violación de AC4. |
| TC1 sobre la cinta real | IGNORE | `RB_CAS_SAMPLES` no estaba definido en esta corrida. |

Lectura (solo del simulador): `CassettePlayer::playBytes` reparte los bytes con su reloj virtual en turnos de 2 ms. El primer byte de un registro sale solo, y el segundo llega a la línea cuando ella ya terminó el primero. Después, la línea va algo más lenta que el reloj virtual (16 667 µs por byte frente a 16 666,7 µs) y los bytes quedan encadenados. Con jitter, paradas o rechazos aparecen pausas también dentro del registro. El emisor de referencia escribe el registro de una vez y nunca deja pausas.

No se ha probado si el 65XE tolera esas pausas ni si el hardware las reproduce. Tampoco se ha probado que sean la causa del BOOT ERROR del ensayo `23fa062`.

## Reproducir

```powershell
cmake -S test/host -B build-conf -G Ninja -DRB_CONFORMANCE=ON
cmake --build build-conf --target test_cas_data_conformance
build-conf/test_cas_data_conformance.exe
```

## Riesgos

- `play_all()` reproduce el RMT al instante: AC3 no mide el tiempo real de las tiradas FSK.
- `fake_idf` modela el anillo, la FIFO y el registro de desplazamiento, pero no es el IDF real.
- La cinta sintética reproduce cabeceras y tiempos de la real, no sus bytes.

## Next

Revisión independiente de estos resultados. No se implementará ninguna corrección funcional sin aprobación. Sin flash, PR, fusión ni cierre de #126.
