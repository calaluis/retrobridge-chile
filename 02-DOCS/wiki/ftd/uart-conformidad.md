---
author: Calaluis
branch: diag/uart-conformidad
status: in-review
---
# Conformidad UART de los registros `data` de la cinta (#126)

## Intent

Medir en el simulador si los bytes de cada registro `data` salen por la línea DATA IN como los saca FujiNet cf3382f: seguidos, sin pausas, y con el silencio del gap después de vaciar la línea. Son pruebas RED: describen el comportamiento de referencia y fallan donde el reproductor actual difiere. No corrigen nada. Toda diferencia medida es del simulador (`fake_idf`); todavía no se atribuye al hardware real.

## Referencia

Comportamiento de `lib/device/sio/cassette.cpp` en cf3382f, descrito con palabras propias (ADR-012, enmienda 2; sin copiar código):

- Una cabecera `baud` cambia la velocidad en el acto.
- Un registro `data` espera su gap (gap × 999 µs). Después escribe el registro entero en trozos de hasta 256 bytes, y tras cada trozo espera a que la línea se vacíe.

## Scope

- Base: `diag/fsk-cortes` en `cfc82f0`. Rama nueva: `diag/uart-conformidad`.
- `test/host/fakes/idf/fake_idf.{hpp,cpp}` (solo pruebas): `txLineLog` / `txLine`. Con el indicador activado, cada byte que entra al registro de desplazamiento anota el instante de su bit de inicio y su duración: la salida efectiva, no la aceptación por `send()`. Viene apagado por defecto, así que las demás pruebas no cambian.
- `test/host/esp_cassette/test_cas_data_conformance.cpp`:
  - `CassettePlayer` real con `EspDataIn` real (UART2 compartida, anillo TX de 2048, `txWaitIdleOnly`), en el orden de `CassetteTick`: `tick()` y después `pump()`.
  - Pruebas `REAL`: el archivo original `international_karate.cas`, los 213 segmentos. Son la única base de las conclusiones. Se piden con `RB_CAS_KARATE=<ruta>`; el SHA-256 está fijado en la prueba (revisión H1).
  - Pruebas `SIM`: copia sintética de los segmentos 1–14, solo para comprobar el simulador y el oráculo.
  - Oráculo: emisor de referencia según la descripción de arriba. Mutante: el mismo emisor con 1 ms de pausa tras el byte 1.
- `test/host/CMakeLists.txt`: `option(RB_CONFORMANCE ... OFF)`. Con `-DRB_CONFORMANCE=ON` se añade la prueba con la etiqueta `conformance`.
- Sin cambios en `CassettePlayer`, `EspDataIn`, UART2, RMT ni en ningún código de producción.

## Criterios

- AC1: sin pausa entre los bytes 0–1 y 1–2 del registro (la sincronía `55 55`).
- AC2: sin pausa entre dos bytes cualesquiera del registro. Quedan fuera los límites de 256 bytes; AC2b solo los informa.
- AC3: la inactividad UART antes de un registro (del último bit de parada del registro anterior al primer bit de inicio de este) cae en [gap × 999 µs − 1 ms, gap + FSK + gaps intermedios + turno más largo + 2 ms]. Criterio sin cambios; la revisión H2 solo aclara qué mide (ver «AC3 desglosado»).
- AC4: la línea UART está vacía siempre que el RMT tiene el pin.
- AC5: todos los bytes salen, en orden, con la duración que marca la velocidad del registro.
- AC6: régimen de turnos (jitter ≤ 3 ms, paradas ≤ 100 ms) bajo el que deben cumplirse AC1–AC5.
- AC7: el oráculo cumple AC1–AC5 y el mutante falla AC1.

## Muestra original

- Archivo: `international_karate.cas` suministrado por el responsable (`D:\Consolas\atari800\Dogdark`), 29 256 bytes.
- SHA-256: `58ee0da3c158a9ed70e3614e80b7a913c93d5554fb59c72eb95744339c86bf80`.
- Estructura leída con `CasIndex` (`test_real_structure`) y, aparte, con un recorrido propio de cabeceras: 216 chunks (1 `FUJI`, 2 `baud`, 107 `fsk `, 106 `data`), 213 segmentos, 27 100 bytes de registro.
  - 4 registros de 132 B a 600 baud (segmentos 2, 4, 6, 8).
  - 102 registros a 750 baud: uno de 844 B (seg 10), uno de 28 B (seg 12) y 100 de 257 B, con gaps de 261 a 503 ms.
  - Todos los registros empiezan por `55 55`. Las tiradas FSK son de 2 valores (`0,3` en 55, `0,6` en 48, y `0,1`, `0,9`, `0,10`).
- Los 213 segmentos coinciden con el `segment 14/213` del ensayo `23fa062`. No hay registro del SHA-256 de la cinta usada en ese ensayo, así que la identidad del archivo cargado en el banco es probable, no verificada.

## Checklist

- [x] Registro por byte en `fake_idf`, apagado por defecto.
- [x] TC1–TC7 sobre los registros reales del archivo original (pruebas `REAL`, con `RB_CAS_KARATE`).
- [x] H1: SHA-256 fijado en la prueba. Comprobado en las dos direcciones: sin `RB_CAS_KARATE`, las 8 `REAL` en IGNORE; ruta inexistente, las 8 en FAIL («the file cannot be read»); copia con un byte cambiado, las 8 en FAIL («SHA-256 32eb504b…, expected 58ee0da3…»); archivo original, se ejecutan. La copia se borró. El archivo comercial queda fuera de Git y de los artefactos: la prueba lo lee por ruta y CI no lo tiene.
- [x] H2: AC3 desglosado en inactividad UART, intervalo entre registros del reproductor y duración FSK.
- [x] TC7 reforzado: la prueba exige 106 registros juzgados, el oráculo sin fallos, el mutante con AC1 fallido en los 106 y AC3/AC5 intactos.
- [x] Pruebas sintéticas conservadas solo como comprobación del simulador y del oráculo (pruebas `SIM`).
- [x] AC7 con la cinta real, comprobado por la prueba: el oráculo cumple AC1–AC5 en los 106 registros; el mutante falla AC1 (y AC2) en los 106, con AC3 0 y AC5 0.
- [x] Pausas internas separadas de las de los límites de 256 bytes.
- [x] Suite normal sin cambios: 114/114 con `RB_CONFORMANCE=OFF` (la prueba no se compila sin la opción).
- [ ] Revisión independiente de los resultados.
- [ ] SHA-256 de la cinta usada en el banco (no se registró en el ensayo).

## Resultados con la cinta original (simulador, `fake_idf`)

Criterios sin cambios. Cada caso compara el reproductor real con el oráculo sobre los mismos registros reales.

| Caso | Resultado | Lo medido |
|---|---|---|
| TC7 oráculo / mutante (106 registros) | GREEN | Oráculo: pausas internas y de límite 0; silencio − gap × 999 µs entre 300 y 1000 µs. Mutante: AC1 falla en los 106. |
| TC1 turnos exactos, cinta entera | RED: AC1/AC2 en 50 de 106, AC3 en 105 de 105 | Pausa de sincronía hasta 1333 µs. Silencio entre registros 19,4–23,2 ms más largo que gap × 999 µs. |
| TC2 jitter 0,5 / 1 / 3 ms, semillas 1–5, registros de arranque | RED en las 15 corridas: AC1, AC2, AC3 | Pausa de sincronía hasta 2050 µs; interna hasta 2431 µs; silencio de más 20,9–26,8 ms. |
| TC3 parada de 5 / 20 / 100 ms en el seg 2 | RED: AC1, AC2, AC3 | La parada sale entera en la línea: 1333 / 3333 / 83 333 µs. |
| TC4 `send()` rechazado 3 ms en el byte 1 del seg 2 | RED: AC1, AC2, AC3 | Pausa 0–1 de 5333 µs. |
| TC5 registros de 750 baud (102) | RED: AC1/AC2 en 48, AC3 en 102 | Pausa de sincronía de 666 µs. Límites de 256 bytes: 0 µs. |
| TC6 transiciones | RED: AC3 en 105 de 105; AC4 sin violaciones | Silencio de más 19,4–23,2 ms antes de cada registro. La línea siempre está vacía cuando el RMT tiene el pin. |

Medido con la cinta sintética (`SIM`), solo como comprobación del simulador: TC5 y TC6 salían GREEN. Las tiradas FSK inventadas (10 ms por valor) daban a AC3 un margen de 30 ms que ocultaba el silencio de más, y los registros de 750 baud no reproducían la pausa de 666 µs. Por eso las conclusiones salen solo de la cinta original.

Lectura (solo del simulador; no atribuida al hardware): `CassettePlayer::playBytes` reparte los bytes con su reloj virtual en turnos de 2 ms. El primer byte de un registro sale solo tras un byte de presupuesto, y el segundo llega a la línea cuando ya terminó el primero. El silencio entre registros es unos 20 ms más largo que el gap; esa cifra es del orden de un byte a 600 baud (16,7 ms) más los turnos, pero esa explicación no está probada. El emisor de referencia escribe el registro de una vez y espera exactamente el gap.

### AC3 desglosado (revisión H2)

AC3 mide la **inactividad UART**: el tiempo entre el último bit de parada de un registro y el primer bit de inicio del siguiente, en el registro por byte de `fake_idf`. TC6 imprime cómo se reparte ese tiempo, según la línea de tiempo del reproductor. Esa línea de tiempo tiene la resolución del turno (2 ms):

`inactividad = cola + fsk + gap + presupuesto + cola UART`

- **cola**: de que la línea se vacía a que el reproductor deja el registro. Negativa: lo deja antes de que salga el último byte.
- **fsk**: el tiempo del reproductor en los segmentos FSK intermedios, incluida la espera a que la línea se vacíe antes de dar el pin al RMT (AC4).
- **gap**: el reproductor en el registro antes de su fase `Bytes`.
- **presupuesto**: de la fase `Bytes` al primer byte aceptado.
- **cola UART**: del byte aceptado a su bit de inicio en la línea.

Como referencia, al lado: gap × 999 µs (la espera de FujiNet), la duración FSK de los valores de la cinta, y el tiempo que el RMT tuvo el pin en el simulador.

| Seg | Inactividad | Cola | FSK | Gap | Presupuesto | Cola UART | Ref. gap × 999 | FSK (cinta) | Pin RMT (sim) | Exceso |
|---|---|---|---|---|---|---|---|---|---|---|
| 4 | 260 623 | −17 377 | 22 000 | 238 000 | 18 000 | 0 | 237 762 | 300 | 2000 | 22 561 |
| 6 | 275 956 | −18 044 | 24 000 | 254 000 | 16 000 | 0 | 252 747 | 300 | 2000 | 22 909 |
| 10 | 523 956 | −18 044 | 24 000 | 504 000 | 14 000 | 0 | 502 497 | 900 | 2000 | 20 559 |
| 12 | 348 104 | −13 896 | 18 000 | 330 000 | 14 000 | 0 | 328 671 | 300 | 2000 | 19 133 |
| 16 | 281 162 | −14 838 | 20 000 | 262 000 | 14 000 | 0 | 261 738 | 600 | 2000 | 18 824 |

(µs; exceso = inactividad − gap × 999 − FSK de la cinta. Tabla completa: salida de TC6.)

Lo que muestra el simulador: la cola negativa y el tiempo en los segmentos FSK casi se compensan, porque el reproductor espera en el segmento FSK a que salga el último byte. El exceso viene sobre todo del **presupuesto**: el primer byte de cada registro sale de 14 a 18 ms después del gap, el tiempo de un byte más el redondeo al turno. A eso se suman 1 ms por gap (el reproductor cuenta 1000 µs por ms y FujiNet 999) y los turnos.

Lo que no permite concluir:

- En el hardware, el RMT toca las tiradas FSK en DATA IN dentro de esa inactividad UART. Aquí `play_all()` es instantáneo, así que la inactividad no contiene FSK. Los 2000 µs de «pin RMT» son resolución del turno, no FSK en la línea.
- Las duraciones salen del modelo `fake_idf` y del turno de 2 ms ideal. No son medidas de la placa FujiNet ni del 65XE.
- No dice si el 65XE tolera unos 20 ms más de silencio antes de un registro.

### Verificado

- El archivo original, su SHA-256 y su estructura (213 segmentos, 106 registros) con `CasIndex`.
- En `fake_idf`, con los registros reales: el oráculo según FujiNet cf3382f no deja pausas, y el reproductor actual sí (AC1, AC2) y alarga el silencio entre registros (AC3).
- AC4 se cumple en toda la cinta. AC5 (contenido y duración de cada byte) se cumple en todos los casos.

### Pendiente

- Que el hardware (ESP32 + 65XE) reproduzca estas diferencias, y que el 65XE las tolere o no.
- Que estas diferencias sean la causa del BOOT ERROR del ensayo `23fa062`.
- La identidad exacta de la cinta del banco (SHA-256 no registrado).
- El tiempo real de las tiradas FSK (`play_all()` es instantáneo).
- No se declara compatibilidad con FujiNet: con la cinta original, el reproductor no cumple AC1, AC2 ni AC3 en el simulador.

## Reproducir

```powershell
cmake -S test/host -B build-conf -G Ninja -DRB_CONFORMANCE=ON
cmake --build build-conf --target test_cas_data_conformance
$env:RB_CAS_KARATE = 'D:/Consolas/atari800/Dogdark/international_karate.cas'; build-conf/test_cas_data_conformance.exe
```

## Riesgos

- `play_all()` reproduce el RMT al instante: AC3 no mide el tiempo real de las tiradas FSK.
- `fake_idf` modela el anillo, la FIFO y el registro de desplazamiento, pero no es el IDF real.
- La cinta sintética no sirve para conclusiones de compatibilidad: sus tiradas FSK no son las reales.

## Next

Revisión independiente de estos resultados. No se implementará ninguna corrección funcional sin aprobación. Sin flash, PR, fusión ni cierre de #126.
