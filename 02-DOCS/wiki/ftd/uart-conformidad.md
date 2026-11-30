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

## Punto de revisión: alternativa A (no aceptada como corrección)

Decisión del responsable (2026-11-30): opción (b), solo como punto de revisión técnica. Los resultados GREEN parciales no son aceptación. No se autoriza estimar el vaciado de UART2 por baudios y bytes: se mantienen las garantías de vaciado real de la PR #130.

### Cambios

- Producción: `ByteOut::paced()` (por defecto `false`); `EspDataIn::paced()` = `true`; `CassettePlayer::playBytesPaced()`: en cada turno ofrece los bytes que quedan del registro (hasta `kMaxSend`), parte la oferta por la mitad en cada rechazo hasta 1 byte, y da el registro por terminado solo con `drained()`. `DiscardByteOut` y las demás salidas sin ritmo siguen con el reloj. Sin cambios en `sharedRoom()`, `txEmpty()`, `ringEmpty()`, UART2 ni RMT.
- Pruebas nuevas: `test_rb_cassette_player_paced` (11): seguidos en 1–8192 B y 574–853 baud, jitter y parada de 100 ms, ofertas acotadas (≤ 22 llamadas por turno, ≤ 32 B tomados), turnos de 25 ms más lentos que un byte, rechazo de 3 ms, fin solo con `drained()`, MOTOR apagado, cambio de salida, rebobinado y descarga con bytes pendientes, petición de disco con bytes pendientes, salida sin ritmo con reloj (60 ± 1 B/s).
- Banco de conformidad, correcciones de medida (ningún criterio cambia): `GateOut` transmite `paced()`; AC1 solo mide los pares que el registro tiene (un registro de 2 B no tiene par 1–2); tabla de segmentos de 1024, como `CassetteService::kSegments` (Barahir tiene más de 256). Regresión con las 11 originales (SHA-256 fijados, tabla de [Muestra original](#muestra-original)) y TC2–TC4 sobre el primer registro de 67 B o más.

### Resultados (simulador)

| Prueba | Resultado |
| --- | --- |
| `test_rb_cassette_player_paced` | 11/11 |
| Mutantes de `playBytesPaced` | 4/4 muertos: fin antes de `drained()`, sin partir la oferta, un byte por turno, `paced()` ignorado |
| PR #130: `test_esp_data_in_shared`, `test_esp_sio_uart` | pasan |
| Suite normal (`ctest -LE conformance`) | 113/115: fallan `test_cassette_tick` (3 casos) y `test_esp_data_in_player` (3 casos). Ver [pruebas heredadas](#seis-pruebas-heredadas) |
| Conformidad + regresión (26) | 15 pasan, 11 fallan: 10 por AC3, 1 (`reg_05`) por el recuento de TC7 |
| AC1, AC2, AC4, AC5 | se cumplen en REAL, SIM y las 11 originales, en todas las corridas |
| Sanitizers, compilación ESP-IDF | no ejecutados en este punto; los corre la CI del commit |

`reg_05` (Drop It!): TC7 exige que el mutante (1 ms tras el byte 1) falle AC1 en los 25 registros; falla en 15. Los otros 10 tienen 2 bytes o menos: no tienen par 1–2 y el mutante no puede notarse. Es consecuencia de la corrección de medida de AC1; el recuento esperado debe contar solo los registros de 3 bytes o más. Pendiente, sin cambiar.

### Los 11 fallos de AC3

Exceso = inactividad UART − gap × 1000 µs. Límite superior de AC3 = gap + FSK intermedia + turno más largo + 2 ms.

| Prueba | Transiciones fuera | Exceso | Por encima del límite |
| --- | --- | --- | --- |
| REAL TC1 / TC6 / REG karate TC1, turnos exactos | 105/105 | 9,1–11,0 ms | 4,6–6,7 ms |
| REAL TC5, registros > 600 baud | 102/102 | 9,1–11,0 ms | 4,6–6,1 ms |
| REAL TC2 (+ REG karate), jitter 0,5/1/3 ms, 15 corridas | 3/3 en cada una | 6,0–14,8 ms | 0,2–9,0 ms |
| REAL TC3 (+ REG karate), paradas 5/20/100 ms | 3/3 | 9,0–11,0 ms | 4,7–6,7 ms |
| REAL TC4 (+ REG karate), rechazo 3 ms | 3/3 | 10,0–11,0 ms | 5,7–6,7 ms |
| REG Boulder Dash, TC2 jitter 1 ms semilla 4 | 1/7 | 4,6 ms | 0,07 ms |
| REG Bounce Ball, TC2 jitter 3 ms | 1/7 | 6,5 ms | 0,95 ms |
| REG Bank Bang!, TC2 jitter 3 ms | 1/7 | 5,7 ms | 0,20 ms |

Antes de la corrección, el exceso era de 19,4–26,8 ms en todas las transiciones (ver arriba). Ninguna transición cae por debajo del límite inferior.

Línea de tiempo medida (karate, segmentos 1 → 2 FSK → 3, turnos exactos de 2 ms; tiempos en ms del modelo):

| t | Paso | Quién lo marca |
| --- | --- | --- |
| 21 686,0 | último bit de parada del registro | línea |
| 21 688 | el turno ve `drained()`; entra en la tirada FSK (gap 0) y arranca su cargador | reproductor (sondeo) |
| 21 690 | puerta del cargador abierta; empuja la tirada | reproductor (sondeo) |
| 21 692 | `pump()` toma GPIO21: tirada corta (< `kStartPortions`) espera dos lecturas iguales del tamaño de la cola | `EspDataIn` (sondeo) |
| 21 694 | el RMT termina; `pump()` devuelve el pin | `EspDataIn` (sondeo) |
| 21 696 | el reproductor ve `idle()` y entra en el registro siguiente; el gap de 238 ms empieza aquí | reproductor (orden `tick` → `pump`) |
| 21 934 | primer bit de inicio del registro | línea |

Retrasos reales del reproductor frente a limitaciones del simulador:

- Los cinco turnos son pasos de sondeo del firmware (reproductor y `pump()`). Existirían en la placa con el mismo periodo de `cas_loop`.
- El simulador es optimista en dos puntos: `play_all()` reproduce la tirada FSK en tiempo cero, y el cargador lee la tirada al instante. En la placa, el RMT dura lo que dura la tirada y el cargador lee de SD o TNFS.
- Sin FSK entre registros (Boulder Dash, Bounce Ball, Bank Bang!) quedan dos latencias de hasta un turno cada una: ver el vaciado y el sobrante del turno en que termina el gap. Con turnos de 2 ms caben en AC3; con jitter de 1–3 ms, la suma de dos turnos largos puede pasar el margen de un turno + 2 ms. También son del firmware.
- Pendiente de comprobar en la placa: el periodo y el jitter reales de `cas_loop` (R5), el paso del anillo a la FIFO por umbral (R3) y la duración real de las tiradas FSK cortas.

### ¿Se puede precargar la FSK mientras termina el registro?

Sí, sin tocar GPIO21 antes del vaciado real:

- `FskLoader::start()` solo llena un banco de memoria (`bank_`) desde la fuente. No crea el canal RMT ni toca el pin.
- `EspDataIn::pump()` toma GPIO21 solo si hay porciones en la cola **y** `txEmpty()` es cierto (anillo, FIFO y registro de desplazamiento vacíos; PR #125/#130). Esa puerta no cambia.
- El reproductor no empuja porciones hasta la fase `FskPlay`, que solo llega después de que el registro termina con `drained()`.

Condiciones: arrancar la carga solo con todos los bytes del registro tomados; parar la carga (`cutFsk`) en rebobinado, descarga, cambio de salida o fallo; el registro no usa el cargador, así que no compiten.

### Propuesta A2 (no implementada)

Reducir turnos con transiciones de estado comprobables, sin estimar ni adelantar tiempos de vaciado:

| Paso | Qué cambia | Comprobable por | Turnos que ahorra (sim.) | Alcance |
| --- | --- | --- | --- | --- |
| A2.1 | Precarga de la tirada FSK siguiente cuando el registro tiene todo tomado y espera `drained()` | estado del cargador; `channel_ == nullptr` y cola vacía hasta `drained()` | 1 (y la lectura de SD/TNFS en la placa) | `CassettePlayer` |
| A2.2 | En el turno que ve `drained()`: siguiente segmento → `FskWait` (puerta ya abierta) → `FskPlay` en el mismo turno (la cadena `continue` ya existe) | fase `FskPlay` en el turno de `drained()`; `pump()` sigue exigiendo `txEmpty()` | incluido en A2.1 | `CassettePlayer` |
| A2.3 | Marcar el final de una tirada corta para que `pump()` no espere dos lecturas iguales | contador de tiradas arrancadas sin espera | 1 | `EspDataIn`: fuera de la condición 3; necesita aprobación aparte |
| A2.4 | Que el reproductor vea `idle()` en el mismo turno en que `pump()` devuelve el pin (orden o segunda llamada en `CassetteTick`) | fase y segmento tras `pump()` | 1 | `CassetteTick`; revisar contra las pruebas H1 del orden `tick` → `pump` |

Previsión en el simulador, sin medirla todavía: A2.1 + A2.2 deja unos 4 turnos (≈ 8 ms, sigue RED); con A2.3 y A2.4, unos 2 turnos (≈ 4 ms frente a 4,3 ms de margen con turnos exactos). Con jitter, dos turnos largos siguen pudiendo pasar el margen de un turno + 2 ms. Lo mismo ocurre en los registros sin FSK. Ninguna transición comprobable quita las dos latencias del sondeo (ver el vaciado y el final del gap). Las salidas que quedan son un evento de fin de transmisión de UART2 (alternativa D, riesgo alto) o una decisión del responsable sobre AC3; aquí no se decide nada sobre los criterios.

### Seis pruebas heredadas

Ninguna se ha modificado. Propuesta de equivalencia para revisar antes de tocarlas:

| Prueba | Garantía que comprobaba | Por qué falla la preparación | Cómo preservar la intención |
| --- | --- | --- | --- |
| `test_cassette_tick`: `test_the_published_end_waits_for_uart2_and_then_gives_the_line_back` | Con bytes de la cinta en UART2, MOTOR apagado no lleva la línea al disco: el árbitro sigue en Tape hasta vaciar, luego ReleaseRequested y ToDisk; todos los bytes salen | Supone «fin de cinta con el último byte en UART2» (`TEST_ASSERT_FALSE(drained())` tras `atEnd()`). Con la condición 5 el fin solo llega tras `drained()`: el estado ya no existe | Preparar el mismo estado a mitad de registro: todos los bytes tomados (`s.written == all`) y `!drained()`, entonces MOTOR apagado. Mismas aserciones de espera, ReleaseRequested, ToDisk y bytes. Añadir: en el primer turno con `atEnd()`, `drained()` es cierto |
| `test_cassette_tick`: `test_a_release_with_bytes_left_in_uart2_does_not_publish_the_end` | Con un byte de la cinta en UART2, liberar (MOTOR apagado + COMMAND bajo) no publica el fin hasta que la línea vuelve | Igual (en `playToEndAndRelease`) | Liberar a mitad de registro con bytes en UART2. Se conservan: sin fin publicado mientras quedan bytes, ToDisk solo tras vaciar, `written == all`. Cambia la última aserción: el fin no se publica tras ToDisk, porque la cinta no llegó al final (el registro se repite entero en la siguiente toma). Esto debe revisarlo el responsable |
| `test_cassette_tick`: `test_a_lost_line_with_bytes_left_in_uart2_never_publishes_the_end` | Lost con un byte en UART2 nunca publica el fin, ni cuando UART2 se vacía | Igual | Misma preparación a mitad de registro; aserciones sin cambios |
| `test_esp_data_in_player`: `test_cut_after_the_last_push_replays_the_run` | H1: una tirada cortada tras el último empuje se repite desde su gap y cuenta un solo corte | Tras la tirada, el registro de 1 byte (gap 0) termina en el mismo turno: `fake_idf` sin modelo TX vacía al instante, así que `segment()` es 2, no 1 | Dar al registro de prueba un gap distinto de 0 (p. ej. 1000 ms en `aux`), para que el reproductor se quede en el segmento 1. Aserciones sin cambios. Volver a pasar las 7 pruebas del archivo |
| `test_esp_data_in_player`: `test_normal_end_is_not_replayed` | Una tirada que terminó pasa al segmento siguiente una sola vez, sin cortes ni reinicios | Igual | Igual |
| `test_esp_data_in_player`: `test_rewind_after_a_cut_then_a_normal_run` | Tras rebobinar después de un corte, la tirada siguiente no arrastra el corte anterior | Igual | Igual |

Observación para la revisión: con la preparación a mitad de registro, los bytes ya enviados llegan al Atari y, tras la siguiente toma, `changeOutputs` repite el registro entero. Es el comportamiento actual para registros interrumpidos; queda ligado a la decisión sobre R2.

### Pendiente

- Decidir A2 (y, aparte, A2.3/A2.4 por su alcance).
- Aprobar la equivalencia de las seis pruebas heredadas antes de modificarlas.
- Recuento de TC7 en registros de 3 bytes o más (`reg_05`).
- Sin firmware, flash, PR, fusión ni cierre de #126.

### Revisión independiente de `66ef4ac` (2026-11-30)

CI 46358378324: host en rojo (los 6 casos heredados, con ASan/UBSan); ESP-IDF y capas en verde. Se autorizaron solo correcciones de pruebas y documentación. Producción sin cambios.

#### TC7 con registros cortos

El mutante mete 1 ms entre los bytes 1 y 2. TC7 exige ahora AC1 en **todo registro de 3 bytes o más**. Los registros de 1 y 2 bytes no tienen ese par: deben pasar todas las comprobaciones que sí tienen (par 0–1 si hay 2 bytes, AC2, AC3, AC5 con contenido y duración por byte), con el oráculo y con el mutante. Si no hay ningún registro de 3 bytes o más, la prueba falla. AC1 no cambia para los registros largos.

Resultado con las 11 originales, la cinta real y la sintética (13 corridas de TC7): el oráculo cumple AC1–AC5 y el mutante falla AC1 en todos los registros de 3 bytes o más (106 en la cinta real, como antes). Drop It! tiene 15 registros largos, todos con AC1 fallido en el mutante, y 10 de 2 bytes, que pasan todas sus comprobaciones con el oráculo y con el mutante. `reg_05` pasa. Ninguna original tiene registros de 1 byte: esa longitud solo la cubre la prueba unitaria del reproductor (seguidos, contenido completo), no TC7.

#### Seis pruebas heredadas

| Prueba | Cambio | Aserciones |
| --- | --- | --- |
| `test_esp_data_in_player`: `test_cut_after_the_last_push_replays_the_run`, `test_normal_end_is_not_replayed`, `test_rewind_after_a_cut_then_a_normal_run` | El registro posterior a la tirada tiene un gap de 1000 ms (`aux`). Con gap 0 terminaba en el mismo turno, porque `fake_idf` sin modelo TX se vacía al instante | Sin cambios: cortes, repetición entera, rebobinado y sin repeticiones indebidas. El archivo pasa 7/7 |
| `test_cassette_tick`: `test_a_release_with_bytes_left_in_uart2_does_not_publish_the_end` | Preparación a mitad del último registro: los 3 bytes tomados por UART2 y parte aún saliendo; MOTOR apagado + COMMAND bajo | Sin DATA IN al disco con bytes pendientes; sin fin publicado; `written` completo. Se quita la antigua expectativa de fin tras la liberación: la cinta no terminó. Nueva toma: el registro sale otra vez entero y el fin se publica solo con UART2 vacía |
| `test_cassette_tick`: `test_a_lost_line_with_bytes_left_in_uart2_never_publishes_the_end` | Misma preparación | Sin cambios: nunca ToDisk ni fin tras `Lost`, aunque UART2 se vacíe después |
| `test_cassette_tick`: `test_the_published_end_waits_for_uart2_and_then_gives_the_line_back` | Sustituida por `test_motor_off_with_bytes_in_uart2_keeps_the_line_and_publishes_no_end`: bytes pendientes y MOTOR apagado solo (pausa, regla 2) | La línea sigue con la cinta, sin fin publicado, los bytes ya tomados salen; COMMAND bajo devuelve la línea; `written` completo |
| Nueva: `test_the_end_is_published_only_after_uart2_drains_then_the_line_goes_back` | Último registro entero con MOTOR encendido | El fin se publica solo si UART2 estaba vacía en ese turno, y hubo una ventana con bytes saliendo; después MOTOR apagado devuelve la línea (regla 3); cada byte sale una vez |

Control negativo, con la fuente restaurada después: con el registro terminando antes de `drained()` (M1) o con `paced()` ignorado (M4), fallan las tres pruebas con bytes pendientes. La prueba nueva del fin sobrevive a M1 y M4, porque `CassettePlayer::ended()` también exige `drained()`. Con M1 y además `ended()` sin `drained()`, fallan las cuatro.

Hallazgo H6, sin cambiar producción: si MOTOR cae en el turno en que el último byte sale, el reproductor no confirma `drained()` con MOTOR apagado. El registro queda sin terminar y el fin no se publica hasta la siguiente toma o hasta COMMAND bajo (regla 3). La prueba `test_motor_off_with_bytes_in_uart2_keeps_the_line_and_publishes_no_end` lo fija como comportamiento actual. Con el reloj anterior el registro terminaba antes de vaciar la línea. Queda para la decisión sobre R2 y la condición 6.

#### H5: `paced()` en el modo exclusivo

- Modos: el paquete menu-sio usa el modo compartido (`CassetteService` → `attachShared`). El paquete solo de cinta y el banco C8 usan el modo exclusivo (`app_main` → `configure`, con el controlador UART2 instalado con un anillo TX de 2048 bytes).
- `EspDataIn::paced()` devuelve `true` en los dos modos, pero `send()` solo comprueba `sharedRoom()` con `shared_`. En el modo exclusivo, `send()` llama a `uart_write_bytes()` sin límite.
- Máximo aceptado por delante de la línea: anillo de 2048 B + FIFO de 128 B + registro de desplazamiento ≈ 2177 B (≈ 36 s a 600 baud). Por encima, `uart_write_bytes()` bloquea el bucle de la cinta hasta que haya sitio (ESP-IDF copia al anillo y espera): `send()` no rechaza nunca. El reproductor ofrece hasta 512 B por turno.
- Efecto con MOTOR apagado: siguen saliendo hasta unos 2177 B (frente a ≤ 32 en el modo compartido). El bucle de la cinta puede quedar bloqueado varios segundos dentro de `send()`: sin turnos para FSK, MOTOR ni traspaso.
- No lo cubre ninguna prueba: las del reproductor usan una salida con un hueco de 32 B, y la conformidad usa el modo compartido.
- Solución acotada propuesta, sin tocar el modo compartido:
  - S1 (mínima): `paced()` devuelve `shared_`. El modo exclusivo sigue con el reloj, como antes de la corrección (con sus pausas AC1/AC2). Una línea.
  - S2 (si se quiere continuidad en el modo exclusivo): el mismo límite de `kSharedInFlight` en `send()` también en el modo exclusivo, con el anillo de `kUartTxBuffer` en la cuenta de `inFlight()`. Los valores del modo compartido no cambian. Necesita pruebas del modo exclusivo en `fake_idf`, y comprobar que `uart_write_bytes()` nunca bloquea.

#### AC3 frente a FujiNet cf3382f

Comportamiento de `lib/device/sio/cassette.cpp` y `cassetteFSK.cpp` en cf3382f, descrito con palabras propias (ADR-012; `sio.cpp` no se ha leído):

- Registro `data`: espera del gap (gap × 999 µs, en espera activa), escritura en trozos de hasta 256 B y vaciado tras cada trozo. Al volver, la tarea vuelve al bucle de servicio, que llama de nuevo al envío del bloque siguiente.
- Tirada FSK intermedia, en el mismo envío de bloque: espera de su gap; luego, para una tirada corta (sin carga progresiva), lee la tirada del archivo (búsqueda, reserva en PSRAM, lectura de todos sus trozos) y calcula su duración; vacía UART2; desconecta UART2 del pin; crea el canal RMT y el codificador; los habilita; transmite; espera el final con `rmt_tx_wait_all_done` (por evento, con plazo de 100 ms y comprobación de MOTOR); deshabilita y borra el canal y el codificador; devuelve el pin a UART2. Las tiradas largas esperan la puerta del cargador, comprobada en cada tick de RTOS.
- Entre el vaciado del registro y el primer bit del siguiente hay, por tanto: preparación de la tirada (E/S de archivo, reserva, canal RMT), su duración, el desmontaje, la latencia del bucle de servicio entre llamadas (definida en `sio.cpp`, no leído) y el gap × 999 µs del registro siguiente.

Dictamen:

- El límite inferior de AC3 (gap × 999 µs − 1 ms) sí sale del comportamiento de FujiNet: el gap se espera completo después del vaciado. Es válido.
- El límite superior en transiciones con FSK intermedia (gap + FSK + turno + 2 ms) **no** sale del comportamiento documentado de cf3382f. El oráculo da a la tirada coste cero de preparación y de desmontaje, y no tiene bucle de servicio. FujiNet hace E/S de archivo, reserva y creación de canal RMT en ese intervalo. Su duración no se ha medido, y nada indica que quepa en 2 ms más un turno.
- En transiciones solo de datos, el modelo es razonable, salvo la latencia del bucle de servicio de FujiNet, que no se puede comprobar sin leer `sio.cpp`.
- Conclusión: AC3 queda como está y en RED, sin relajarlo. Pero sus 10 fallos con FSK intermedia no bastan para justificar ampliar la corrección (A2). Antes hay que decidir si el intervalo de referencia con FSK debe incluir los pasos documentados de FujiNet, medidos en la placa (por ejemplo con analizador lógico en DATA IN con FujiNet cf3382f), o fijar una cota aparte para ellos. Es decisión del responsable.

#### Resultados del checkpoint

| Prueba | Resultado |
| --- | --- |
| Suite host (`ctest -LE conformance`, local) | 115/115 |
| `test_esp_data_in_player` | 7/7 |
| `test_cassette_tick` | todas pasan, incluidas las 4 con UART2 ocupada y la nueva del fin |
| `test_rb_cassette_player_paced` | 11/11 |
| Conformidad + regresión (26) | 16 pasan, 10 fallan, solo por AC3 (51 menciones de AC3; ninguna de AC1, AC2 o AC5; 0 violaciones de AC4 en 329 corridas) |
| AC3 | en RED, sin cambios: mismas transiciones y márgenes que en `66ef4ac` (karate con FSK intermedia: 9,1–11,0 ms de exceso; sin FSK: 3 corridas con jitter, 0,07–0,95 ms sobre el límite) |
| Producción | sin cambios desde `66ef4ac` |
| CI | la del commit de este punto de revisión |

#### Pendiente tras esta revisión

- Decidir H5 (S1 o S2) y H6, y el intervalo de referencia de AC3 con FSK intermedia.
- A2.1–A2.4 sin implementar.
- Sin firmware, flash, PR, fusión ni cierre de #126.


### Revisión independiente de `0814b39` (2026-11-30)

Aprobadas las correcciones de TC7 y de las seis pruebas heredadas. Autorizado solo S1 de H5. H6 y AC3: diseño, caracterización y análisis, sin implementar.

#### H5 / S1: `paced()` según el modo

- Producción (una línea): `EspDataIn::paced()` devuelve `shared_`. Sin cambios en `sharedRoom()`, UART2, RMT ni sus límites.
- Prueba nueva `test_esp_data_in_pacing` (6), con el reproductor sobre el `EspDataIn` real y el modelo TX de `fake_idf`, registro de 3000 B a 600 baud (más que el anillo de 2048 B y la FIFO juntos), turnos de 2 ms:

| Prueba | Comprueba | Antes de S1 | Con S1 |
| --- | --- | --- | --- |
| `test_paced_follows_the_mode` | compartido: `paced()` cierto; exclusivo: falso | FAIL | PASS |
| `test_shared_mode_sends_the_record_back_to_back` | 3000 B seguidos (pausa interna 0), ≤ 32 B en vuelo, ninguna escritura bloqueada, contenido exacto | PASS | PASS |
| `test_exclusive_mode_keeps_the_clock` | UART2 nunca toma más de lo que permite el reloj + 1 B; ≤ 3 B en vuelo; el registro dura su longitud a 600 baud | FAIL | PASS |
| `test_exclusive_mode_never_blocks_the_loop` | ninguna llamada a `uart_write_bytes()` espera sitio; nunca más allá de la FIFO | FAIL: una llamada bloqueó 8 533 504 µs | PASS |
| `test_shared_mode_motor_off_mid_record` | MOTOR apagado a mitad: nada nuevo en 4 s; salen ≤ 32 B; al volver, el registro termina sin pérdidas ni duplicados | PASS | PASS |
| `test_exclusive_mode_motor_off_mid_record` | igual, con ≤ 3 B saliendo tras apagar | FAIL | PASS |

- Garantías de traspaso de DATA IN: solo existen en el modo compartido (`CassetteService` presta UART2 al disco). Siguen cubiertas por `test_cassette_tick` (14/14). El modo exclusivo no tiene traspaso.

#### H6: registro con bytes aceptados que termina de vaciarse con MOTOR apagado

Caracterización (pruebas nuevas en `test_cassette_tick`, que fijan el comportamiento actual sin aprobarlo):

| Prueba | Hoy |
| --- | --- |
| `test_h6_characterizes_motor_back_after_the_line_emptied` | UART2 se vacía con MOTOR apagado; el registro no termina y no hay fin publicado. Al volver MOTOR, el registro termina en el primer turno y se publica el fin. Ningún byte sale dos veces |
| `test_h6_characterizes_release_after_the_line_emptied_then_a_new_take` | Tras vaciarse, COMMAND bajo: ToDisk sin fin publicado. En la nueva toma **el registro sale otra vez entero** (`written` = 2 × registro), aunque todos sus bytes ya salieron por DATA IN |
| `test_h6_characterizes_lost_after_the_line_emptied` | Tras vaciarse, COMMAND bajo y `Lost`: nunca ToDisk ni fin |

Causa: con MOTOR apagado, `CassettePlayer::tick()` vuelve antes de mirar la línea. El registro solo termina en `playBytesPaced()`, que necesita MOTOR. En `CassetteTick::answer()`, la liberación selecciona la salida de descarte (paso 6) antes de `giveBack()`. Como el registro sigue en `Bytes`, la siguiente toma (`changeOutputs` sin salida previa) lo repite entero.

Propuesta de diseño (no implementada):

- H6.1, finalización por vaciado pendiente: con MOTOR apagado, si el registro actual tiene todos sus bytes aceptados (`sentInRecord_ == length`), la salida marca el ritmo (`bytes.paced()`, así que nunca la de descarte) y `bytes.drained()` es cierto, el reproductor da el registro por terminado. Pasa al segmento siguiente con el tiempo a cero: ni reloj, ni lectura de la cinta, ni `setBaud()`, ni `send()`. El gap siguiente solo cuenta con MOTOR encendido. Si era el último segmento, `ended()` se cumple con la línea vacía de verdad, y el fin publicado es real.
- H6.2, entrega confirmada por la liberación: si la liberación llega con bytes pendientes, `giveBack()` devuelve `Uart` solo con `txEmpty()` (vaciado real, PR #125/#130). En ese momento `CassetteTick` podría avisar al reproductor de que el registro pendiente salió entero, para no repetirlo en la siguiente toma. Con `Busy` no cambia nada. Con `Lost` no se avisa nunca: no se sabe qué llegó, así que se repite el registro, como hoy.
- Comportamiento esperado con H6.1 + H6.2:
  - Liberación por COMMAND: sin repetición; el fin se publica solo si la cinta terminó de verdad (último registro entregado y línea vacía).
  - `Lost`: sin cambios (sin fin; repetición en la siguiente toma).
  - Nueva toma: continúa en el segmento siguiente.
  - MOTOR que parpadea antes del vaciado: sin cambios.
- Coherente con FujiNet cf3382f: escribe el registro y vacía la línea sin mirar MOTOR. Solo durante el gap siguiente comprueba MOTOR y, si cae, vuelve a empezar ese bloque.
- Pruebas que cambiarían al implementarlo: las tres de caracterización (a: fin publicado con MOTOR apagado en cuanto UART2 se vacía; b: `written` = 1 × registro; c: sin cambios), más una prueba nueva: la salida de descarte nunca termina un registro pendiente.
- Riesgo a revisar: el aviso de H6.2 y el orden `tick` → `pump` → `publish` → `answer` dentro del mismo turno.

#### AC3: `data → data` frente a `data → FSK → data`

Resultados por tipo de transición (corrida con S1; sin TC7; «exceso» = inactividad − gap × 1000):

| Transición | Régimen | Transiciones | Fuera de AC3 | Exceso |
| --- | --- | --- | --- | --- |
| `data → data` | turnos exactos | 1197 | 0 | 0,01–2,76 ms |
| `data → data` | jitter 0,5/1/3 ms | 975 | 3 | 0,04–6,45 ms (máx. 0,95 ms sobre el límite) |
| `data → data` | paradas / rechazo | 455 | 0 | 0,02–2,76 ms |
| `data → FSK → data` | karate (FSK de 0,3–1 ms) | 548 | 548 | 5,7–14,5 ms por encima de gaps + FSK |
| `data → FSK → data` | Bank Bang!, Barahir, Cywilizacja (gaps intermedios + FSK de 0,19–3,8 s) | 51 | 0 | **153–3049 ms por debajo** de gaps + FSK |
| `data → FSK → data` | cinta sintética | 77 | 0 | 15–90 ms por debajo |

Lo que muestra:

- `data → data`: el reproductor cumple AC3 en todas las originales con turnos exactos, paradas y rechazos. Solo falla con jitter (3 de 975), por dos latencias de un turno.
- `data → FSK → data`: el simulador no gasta el tiempo de la tirada (`play_all()` es instantáneo), pero el límite superior sí lo incluye. Con tiradas largas, AC3 pasa con segundos de margen sin medir nada. Con tiradas cortas, falla por el coste de turnos del reproductor. Además, el oráculo (TC7) avanza la duración de la tirada y el reproductor no: en estas transiciones no se comparan cosas equivalentes.

Dictamen: AC3 es válido como criterio del simulador para `data → data`. Para `data → FSK → data`, ni el modelo de referencia (sin preparación de FujiNet) ni el simulador (sin duración de la tirada) son válidos: sus resultados, en verde o en rojo, no prueban nada sobre la placa. AC3 y sus resultados RED se conservan sin cambios.

Propuesta de referencia justificable por cf3382f (ADR-012; `sio.cpp` sin leer):

- `data → data`: FujiNet vacía la línea, vuelve al bucle de servicio, espera gap × 999 µs y escribe. Referencia: [gap × 999, gap × 999 + L], con L la latencia entre llamadas del bucle de servicio (en `sio.cpp`, sin leer: solo se puede medir). Mientras L no se mida, se mantiene AC3 tal cual como objetivo de diseño del simulador.
- `data → FSK → data`: referencia = Σ (gaps intermedios × 999 µs) + W + S + gap × 999 µs del registro, donde:
  - W = duración de las tiradas, calculable exactamente desde la cinta;
  - S = pasos fijos documentados de FujiNet por tirada: lectura de la tirada (o espera de la puerta del cargador en las progresivas), paso del pin, creación y habilitación del canal RMT y del codificador, espera del fin por evento, desmontaje y vuelta del pin, más dos latencias del bucle de servicio.
  - S no sale del código: hay que medirlo en la placa con FujiNet cf3382f (por ejemplo, analizador lógico en DATA IN con karate, tiradas cortas, y Bank Bang!, tiradas largas). Sin esa medida, no se fija ninguna tolerancia.
- Antes de evaluar esa referencia en el simulador, `fake_idf` tendría que reproducir la tirada en tiempo de modelo (que el RMT ocupe W). Es un cambio del banco de pruebas que necesita aprobación aparte.
- Hasta entonces, la decisión sobre A2 no debería basarse en los fallos de AC3 con FSK intermedia.

#### Resultados del checkpoint

| Prueba | Resultado |
| --- | --- |
| Suite host (`ctest -LE conformance`, local, MinGW) | 116/116 |
| PR #130: `test_esp_data_in_shared`, `test_esp_sio_uart` | pasan |
| `test_esp_data_in_pacing` (S1) | 6/6 (4 en RED antes de S1) |
| `test_cassette_tick` | 14/14, incluidas las 3 de caracterización H6 |
| Conformidad + regresión con las 11 originales (SHA-256 verificados en cada corrida) | 16 pasan, 10 fallan solo por AC3 (51 menciones de AC3, ninguna de AC1, AC2, AC4 o AC5): las mismas que en `0814b39`. S1 no cambia el modo compartido |
| Sanitizers (ASan/UBSan) y compilación ESP-IDF | los corre la CI del commit; no hay sanitizers en la cadena MinGW local |

#### Pendiente tras esta revisión

- H6: decidir H6.1 y H6.2 (sin implementar).
- AC3: decidir la referencia para `data → FSK → data` y la medida de S en la placa; el cambio de `fake_idf` para que el RMT ocupe W necesita aprobación aparte.
- A2 y S2 sin implementar. La reparación no está terminada mientras AC3 y H6 sigan pendientes.
- Sin firmware, flash, PR, fusión ni cierre de #126.


### Revisión independiente de `d0af335` (2026-11-30)

S1 aprobada a nivel de código. CI 46496919251 de `d0af335`: en verde (pruebas host con ASan/UBSan, compilación ESP-IDF y capas). Este punto de revisión solo añade diseño, especificación RED y caracterización. Producción sin cambios.

#### Especificación RED de H6

Estados del registro en la línea viva (salida con ritmo, modo compartido):

| Estado | Definición | Cómo se observa |
| --- | --- | --- |
| S0 parcial | no todos los bytes aceptados por UART2 | `sentInRecord_ < length` |
| S1 pendiente | todos aceptados, UART2 no vacía | `sentInRecord_ == length` y `!drained()` |
| S2 vaciado | todos aceptados y UART2 vacía | `drained()` = `txEmpty()` (anillo, FIFO y registro de desplazamiento; PR #125/#130), visto en la línea viva |

Regla de entrega: un registro se da por entregado **solo desde S2**, y solo si S2 se ve:

- en la salida viva con ritmo (`paced()` cierto, nunca la de descarte), por el reproductor (H6.1); o
- por una liberación confirmada, `giveBack() == Uart`, de la línea que llevó el registro (H6.2).

Nunca desde S0, nunca desde la salida de descarte y nunca tras `Lost`. Un registro no entregado se repite entero en la siguiente toma (como hoy). Un registro entregado no se repite.

Eventos y transición esperada:

| Estado | MOTOR apagado | MOTOR encendido de nuevo | COMMAND bajo (liberación) | `Lost` | Nueva toma |
| --- | --- | --- | --- | --- | --- |
| S0 | no se aceptan bytes nuevos; UART2 vacía lo que tenía; sin entrega | sigue el registro | ToDisk solo con UART2 vacía; sin entrega ni fin | sin entrega ni fin | el registro se repite entero |
| S1 | UART2 vacía lo que tenía → S2 | sigue: entrega al ver `drained()` | ToDisk solo con UART2 vacía; `Uart` confirma S2 → entrega (H6.2) | sin entrega ni fin | sin entrega: el registro se repite; con H6.2: continúa en el segmento siguiente |
| S2 | entrega (H6.1); tiempo a cero; si era el último, fin real | el gap siguiente empieza a contar | ToDisk; ya entregado | ya entregado; sin fin si no era el último | continúa en el segmento siguiente |

Criterios de aceptación (pruebas en `test_cassette_tick.cpp` bajo `RB_H6_RED`, ejecutable `test_cassette_tick_h6`, solo con `-DRB_CONFORMANCE=ON`, etiqueta `conformance`; la suite normal y la CI no cambian):

| Id | Criterio | Hoy |
| --- | --- | --- |
| CA-H6-1 | Último registro en S2 con MOTOR apagado: en un turno se entrega y se publica el fin (UART2 vacía); MOTOR apagado con fin devuelve la línea (regla 3) sin COMMAND; cada byte una vez | RED: no se entrega |
| CA-H6-2 | Registro no final en S2 con MOTOR apagado: se entrega y pasa al siguiente; nada del siguiente con MOTOR apagado; su primer bit de inicio llega como pronto gap × 999 µs después de encender MOTOR; cada byte una vez | RED: sigue en el segmento 0 |
| CA-H6-3 | S2 con MOTOR apagado, COMMAND bajo, nueva toma: sin repetición del registro entregado; sin fin publicado (no era el último) | RED: el registro sale dos veces |
| CA-H6-4 | Liberación en S1: sin DATA IN al disco ni entrega mientras UART2 tenga bytes (tampoco desde la salida de descarte); `Uart` entrega; nueva toma sin repetición | RED: el registro sale dos veces |
| CA-H6-5 | Liberación en S1 del último registro: tras `Uart`, el fin se publica, nunca antes de vaciar UART2. **Necesita decisión del responsable**: cambia la expectativa de `test_a_release_with_bytes_left_in_uart2_does_not_publish_the_end`, aquí con la cinta realmente terminada | RED |
| G-H6-1 | Registro parcial (S0): MOTOR apagado, UART2 vacía, COMMAND bajo: sin entrega ni fin; la nueva toma lo repite entero desde su primer byte | se cumple |
| G-H6-2 | `Lost` en S1: nunca entrega, nunca fin, nunca ToDisk | se cumple |

Las garantías que se conservan siguen cubiertas por la suite normal: PR #130 (`test_esp_data_in_shared`, `test_esp_sio_uart`), `CassetteTick` (publicación solo con `!returning_ && ended()`; 14 pruebas, incluidas las 3 de caracterización H6, que habría que actualizar al implementar) y `DataInHandover` (secuencia de petición y confirmación sin cambios). Límite de las guardas: hoy se cumplen de forma trivial, porque nada entrega con MOTOR apagado. Su valor es como regresión cuando se implemente H6.

Diseño de la transición (no implementado):

- H6.1, en `CassettePlayer::tick()`, antes de la salida por MOTOR apagado. Si la fase es `Bytes`, el registro tiene bytes (`length > 0`, nunca un registro solo de gap), `sentInRecord_ == length`, `bytes.paced()` y `bytes.drained()`, entonces se entrega: `budgetUs_ = 0`, `scaled_ = 0` y segmento siguiente (`phaseUs_ = 0`). Sin `send()`, `setBaud()`, lectura de la cinta ni avance de reloj. El gap siguiente solo cuenta con MOTOR encendido. Con la salida de descarte (`paced()` falso) nunca entrega.
- H6.2, aviso de `CassetteTick` al reproductor. En `answer()`, solo en `GiveBack::Uart` de una liberación que salía de la línea viva (`returning_`), se llama a un nuevo `CassettePlayer::lineEmptied()`. Entrega solo si el registro está en S1 y su último byte lo tomó una salida con ritmo (un indicador que se pone al aceptar el último byte y se borra en la nueva toma, `changeOutputs` sin salida previa, rebobinado y descarga). Con `Busy` no se hace nada. Con `Lost` no se avisa nunca.
- Orden dentro del turno sin cambios: `player.tick` → `pump` → `publish` → `answer`. El fin que habilita H6.2 se publica en el turno siguiente, con UART2 ya vacía.
- FujiNet cf3382f: escribe el registro y vacía la línea sin mirar MOTOR. Solo en el gap siguiente comprueba MOTOR y, si cae, vuelve a empezar ese bloque. H6.1 da el mismo resultado: el registro completo cuenta como entregado y el gap siguiente espera a MOTOR.

#### AC3: modelo de pruebas con la duración FSK real (propuesta, sin implementar)

Problema: `play_all()` reproduce la tirada en tiempo cero, así que el reproductor no gasta W (la duración de la tirada) y el oráculo sí. Modelo propuesto, solo del banco de pruebas, sin cambiar umbrales:

- `fake_idf`, opción `rmtRealTime` (apagada por defecto, para no tocar las pruebas existentes): `rmt_transmit()` anota la duración de los símbolos (1 tick = 1 µs). `tx_advance()` hace avanzar también el RMT. La recarga ping-pong y `on_trans_done` llegan en su tiempo de modelo, no al instante.
- Registro de propietario de DATA IN con tiempos (UART o RMT): permite medir en cada transición la preparación del reproductor antes de la tirada, W en la línea y el desmontaje después.
- El oráculo mantiene gap × 999 + W. AC3 conserva su ventana tal cual. Con el modelo, las tiradas largas (Bank Bang!, Barahir, Cywilizacja) dejan de pasar con segundos de margen, y su exceso medirá lo mismo que en karate.
- Validación del modelo: pruebas de `fake_idf` con una tirada de duración conocida (fin exacto en inicio + W, recargas en su momento) y AC4 sin cambios.
- Es un cambio del banco de pruebas, no de producción, y necesita aprobación aparte.

#### Comparación con FujiNet: demostrado y no demostrado

| Transición | Demostrado (simulador, 11 originales) | No demostrado |
| --- | --- | --- |
| `data → data` | Inactividad dentro de AC3 en 1197 de 1197 transiciones con turnos exactos y en 455 de 455 con paradas o rechazos; con jitter, 972 de 975 (3 fuera, como mucho 0,95 ms sobre el límite). Se compara con el oráculo derivado de cf3382f (escribir, vaciar, gap × 999 µs) | La latencia del bucle de servicio de FujiNet (`sio.cpp`, sin leer), los tiempos reales de UART2 y `cas_loop` en la placa, y el paso del anillo a la FIFO por umbral (R3, R5) |
| `data → FSK → data` | AC4 (línea vacía mientras el RMT tiene el pin) y AC5 en todas las corridas; el coste de cinco turnos del reproductor (karate) | Cualquier comparación de tiempos con FujiNet: el simulador no gasta W y la referencia no incluye la preparación S de FujiNet. Los fallos en karate y los aciertos en tiradas largas no prueban nada sobre la placa |

#### Resultados del checkpoint

| Prueba | Resultado |
| --- | --- |
| CI 46496919251 (`d0af335`) | en verde: host con ASan/UBSan, ESP-IDF, capas |
| Suite host (`ctest -LE conformance`, local) | 116/116 |
| PR #130 y S1: `test_esp_data_in_shared`, `test_esp_sio_uart`, `test_esp_data_in_pacing` | pasan |
| `test_cassette_tick` (suite normal) | 14/14 |
| `test_cassette_tick_h6` (especificación, solo con `RB_CONFORMANCE`) | 7 pruebas: 5 RED por el motivo esperado (CA-H6-1 a CA-H6-5), 2 guardas en verde |
| Conformidad + regresión con las 11 originales (11 SHA-256 verificados) | 16 pasan, 10 fallan solo por AC3: lo mismo que en `d0af335` |

#### Pendiente tras esta revisión

- Aprobar la especificación H6 (y decidir CA-H6-5) antes de implementarla.
- Aprobar el modelo `rmtRealTime` de `fake_idf` antes de evaluar AC3 en `data → FSK → data`, y la medida de S en la placa.
- H6, A2, S2 y cambios RMT sin implementar. La reparación no está terminada.
- Sin firmware, flash, PR, fusión ni cierre de #126.


### Revisión independiente de `e39c90b` (2026-11-30)

Decisiones del responsable: aprobada la especificación RED de H6 y CA-H6-5. El fin de H6.2 se publica en el turno siguiente, sin cambiar el orden de `CassetteTick`. Autorizado `rmtRealTime` solo en `fake_idf`, apagado por defecto. Producción sin cambios en este punto.

#### `rmtRealTime` en `fake_idf`

Con la opción apagada (por defecto), todo sigue como antes: `play_all()` y `play_symbols()` reproducen la tirada al instante. Con la opción encendida:

- `rmt_transmit()` empieza la tirada en `nowUs` y llena la memoria del RMT (`mem_block_symbols`) desde el codificador.
- `tx_advance()` reproduce los símbolos en el mismo reloj que el registro de desplazamiento de UART2. `esp_rom_delay_us()` y `vTaskDelay()` pasan por `tx_advance()`.
- La memoria se recarga cada vez que ha sonado la mitad (ping-pong). Hay una última recarga antes de vaciarse.
- Fin normal: el codificador dijo `done` y la memoria sonó entera. `on_trans_done` llega en ese instante.
- Falta de datos (underrun): la memoria se vacía antes de `done`. La tirada termina ahí, como en `play_all()`.
- `rmt_disable()` y `rmt_del_channel()` cortan la tirada sin `on_trans_done`.
- Un tick dura 1e6 / `resolution_hz` µs.
- Se registran las tiradas (inicio, fin, símbolos, done, underrun, cortada), los instantes de `on_trans_done` y de cada llamada al codificador, y dos conflictos: `rmt_transmit()` con bytes de UART2 aún sin salir, y un byte de UART2 que entra al registro de desplazamiento durante una tirada.

Pruebas (`test_fake_rmt_realtime`, 11, en la suite normal y la CI):

| Exigencia | Prueba |
| --- | --- |
| Duración exacta de una tirada conocida | 1000 símbolos de 250 µs: ocupada en inicio + 249 999 µs, fin en inicio + 250 000 µs. A 2 MHz dura la mitad |
| Recargas en una tirada larga | 1300 símbolos, memoria de 512: llamadas al codificador en 0, 256, 512, 768 y 1024 símbolos × 250 µs |
| `on_trans_done` en su instante | Pasos de 7919 µs que no caen en el fin: el aviso llega en inicio + W exacto |
| Reloj común UART/RMT | Un byte en curso y una tirada terminan cada uno en su instante dentro del mismo `tx_advance()`. Los retardos reproducen la tirada |
| Sin transmisión simultánea por DATA IN | `CassettePlayer` + `EspDataIn` reales, `data → FSK → data`, exclusivo y compartido, con gap 100 ms y con gap 0: una tirada completa sin underrun, 0 conflictos y cada byte entero antes o después de la tirada. El detector cuenta un byte escrito durante una tirada |
| Cancelación y underrun | `rmt_disable()` corta sin aviso, ni entonces ni después. Un codificador que se seca termina la tirada en 600 símbolos, con aviso |
| Compatibilidad con la opción apagada | El tiempo no reproduce la tirada; `play_all()` sí. Con la opción encendida `play_all()` no hace nada. Suite normal: 117/117 |

Mutantes, todos detectados: M1 recarga solo con la memoria vacía, M2 portadas sin duración, M3 `rmt_disable()` sin corte, M4 sin contar el conflicto, M5 underrun sin fin, M6 `EspDataIn` sin la espera de UART2 vacía (`txEmpty()`). M6 solo cae con gap 0. Con gap 100 ms, el reproductor ya esperó el vaciado.

Límites: no modela el umbral ping-pong real del ESP32, la latencia de interrupción, la marca de fin de transmisión ni qué hace el RMT real si el codificador devuelve 0 símbolos sin `done`. La tirada termina como en `play_all()`.

#### CA-H6-5 ampliado

En `RB_H6_RED` (`test_cassette_tick_h6`, solo con `-DRB_CONFORMANCE=ON`):

- `test_ca_h6_5_confirmed_release_of_the_last_record_publishes_the_end`: el fin no se publica en el turno cuyo `answer()` confirmó la liberación, y sí en el turno siguiente.
- `test_ca_h6_5_a_finished_tape_is_not_played_again_by_a_new_take_request`: tras el fin, MOTOR encendido y COMMAND alto durante 2 s. La cinta no toma la línea, no sale ningún byte de nuevo y el fin sigue publicado.
- `test_ca_h6_5_rewind_after_the_end_allows_a_new_playback`: tras el fin, rebobinar quita el fin. La toma siguiente reproduce la cinta entera desde su primer byte y el fin se publica de nuevo solo con UART2 vacía.

Hoy las tres fallan por el motivo esperado: falta H6.2, así que el fin no se publica tras la liberación. Las otras cuatro CA siguen RED y las guardas G-H6-1 y G-H6-2 en verde (9 pruebas: 7 RED, 2 verdes).

Límite: hoy las nuevas comprobaciones posteriores al fin no se ejecutan, porque cortan en la precondición. Se comprobó aparte, sin commit, que esas mismas comprobaciones pasan tras un fin normal: la cinta reproducida en vivo hasta el final y después liberada. Suite normal de `test_cassette_tick`: 14/14.

#### AC3 con `rmtRealTime` (11 originales, 11 SHA-256 verificados, umbrales AC1–AC5 sin cambios)

`RB_RMT_REALTIME=1` enciende el modelo en `test_cas_data_conformance`. Sin la variable, la ejecución es la de antes. Cada corrida imprime ahora sus segmentos FSK y, con el modelo encendido, sus tiradas. El script de reparto separa `data → FSK → data` de `data → gap → data`, aunque en las 11 originales no hay transiciones solo de gap.

Transiciones dentro de AC3 (sin modelo → con `rmtRealTime`):

| Transición | Régimen | Sin modelo | Con `rmtRealTime` | Sobre el límite (con modelo) |
| --- | --- | --- | --- | --- |
| `data → data` | turnos exactos | 1197/1197 | 1197/1197 | −3,99 a −1,24 ms |
| `data → data` | jitter | 972/975 | 972/975 | −5,40 a 0,95 ms |
| `data → data` | paradas / rechazos | 390/390, 65/65 | 390/390, 65/65 | por debajo |
| `data → FSK → data` | turnos exactos | 18/434 | 0/434 | 1,01 a 6,66 ms |
| `data → FSK → data` | jitter | 75/165 | 2/165 | −0,94 a 8,99 ms |
| `data → FSK → data` | paradas / rechazos | 30/66, 5/11 | 0/66, 0/11 | 2,96 a 6,66 ms |

Modelo en las 329 corridas: 0 underruns, 0 tiradas cortadas y 0 conflictos UART/RMT.

En 14 de las 15 reproducciones completas, el tiempo de RMT coincide con la FSK de la cinta. La que no coincide (SIM TC1, registros de arranque) es un plan que se corta en `lastSegment`: la cuenta de FSK de la cinta llega solo hasta el corte. No se investigó más.

Conformidad:

- Sin el modelo: 26 pruebas y 10 fallos, todos AC3, como en `d0af335`.
- Con el modelo: 26 pruebas y 18 fallos, todos AC3. Los 8 nuevos son SIM TC1–TC6, Cywilizacja y Barahir.

Dictamen:

- `data → data` no cambia, como era de esperar.
- `data → FSK → data`: con W gastado por el reproductor, todas las transiciones con turnos exactos superan el límite de AC3 en 1,0–6,7 ms. Los aciertos anteriores de las tiradas largas eran un artefacto de `play_all()`.
- El exceso es el coste del reproductor alrededor de la tirada, ya medido en karate: unos 4 turnos en la fase FSK y 1 turno con el pin.
- No se corrige: A2 no está autorizado. Este resultado es del simulador. El tiempo de FujiNet alrededor de una tirada sigue sin medir (protocolo abajo).

#### Protocolo de medida en FujiNet original (preparado, no ejecutado)

Objetivo: medir en la placa, con el firmware de referencia, los tiempos que el simulador no puede dar.

- Inactividad `data → data`.
- Preparación antes de la tirada FSK (S_pre), duración W y desmontaje después (S_post).
- Huecos dentro de un registro.

Así la referencia de AC3 para `data → FSK → data` puede revisarse con datos. Cambiar el umbral sigue siendo decisión del responsable.

Requisitos previos: necesita autorización expresa, como prueba física y por el flasheo del firmware de referencia. No usa COM3 sin esa autorización.

**Firmware de referencia**:

- FujiNet en `cf3382f`, compilado desde su fuente por el responsable con el entorno que usa para la placa (por confirmar), sin cambios ni trazas añadidas, para no alterar los tiempos.
- Se anotan el hash del binario y el entorno de compilación.
- RetroBridge no participa en la medida.

**Equipo**:

- Placa FujiNet ESP32 con el firmware de referencia.
- Atari 65XE con su fuente.
- Cable SIO con derivación en paralelo (no se corta ninguna línea).
- Analizador lógico de 4 canales o más a 1 MS/s o más (resolución 1 µs; un bit a 600 baudios dura 1667 µs).
- Osciloscopio opcional, para ver flancos en el paso UART/RMT.
- Polímetro.

**Cintas**:

- `international_karate.cas` (tiradas FSK cortas).
- Una con tiradas FSK largas: Bank Bang! o Barahir.
- Una solo de datos: Boulder Dash.

Las cintas se usan con su SHA-256 comprobado y nunca entran en Git ni en artefactos.

**Señales**, en el conector SIO del lado del Atari:

| Patilla | Señal | Para qué |
| --- | --- | --- |
| 3 | DATA IN (hacia el Atari) | bytes de datos, tiradas FSK y huecos |
| 7 | COMMAND | liberaciones y tomas |
| 8 | MOTOR CONTROL | pausas y reanudación |
| 10 | +5 V / Ready | estado de alimentación durante la medida |
| 4 o 6 | GND | referencia común del analizador |

**Condiciones eléctricas**:

- Atari y FujiNet alimentados como en uso normal, no solo por USB. En la placa del proyecto, con USB solo, se midieron unos 0,87 V en SIO +5 V (C-1, PR #118).
- Antes de conectar, medir con el polímetro el nivel alto de MOTOR y de +5 V. Si alguno supera 5,5 V, usar divisor o sonda 10×.
- Umbral del analizador para TTL de 5 V: 1,4–1,6 V. Entradas de alta impedancia, sin resistencias de pull añadidas y con masa común.
- Analizador conectado y armado antes de encender el Atari.

**Procedimiento**, por cinta:

1. Tres cargas completas, desde MOTOR encendido hasta el fin de cinta o hasta que el Atari arranca el programa.
2. Una carga con una pausa de MOTOR a mitad de un gap y otra a mitad de un registro.
3. Exportar los flancos a CSV, con la carga, la cinta y el SHA-256.

**Resultados por transición** (tablas en el documento FTD):

- `data → data`: del bit de parada del último byte de un registro al bit de inicio del siguiente. Se compara con gap × 1000 µs.
- `data → FSK → data`: flancos en bruto (último bit de parada, primer y último flanco FSK, primer bit de inicio). W, S_pre y S_post se calculan como intervalos: el primer y el último flanco no delimitan W, porque una mitad de periodo extrema en marca no produce flanco (corrección de la revisión de `99a1784`).
- Huecos dentro de un registro: pares 0–1 y 1–2, y cada 256 bytes.
- DATA IN en el paso UART ↔ RMT: nivel y pulsos espurios.
- MOTOR: qué pasa con el registro en curso y el gap al apagarlo y encenderlo.

**Resultados esperados**. Son hipótesis tomadas de la lectura de `cf3382f`, sin medir:

- `data → data` ≈ gap × 999 µs + la latencia del bucle de servicio, que es desconocida (`sio.cpp` no se leyó).
- Sin huecos dentro de un registro salvo, quizá, en los límites de 256 bytes (vaciado por bloque).
- S_pre de milisegundos (lectura de la tirada, creación del canal RMT) y S_post de pocos milisegundos (borrado del canal, pin a UART).
- W igual a la suma de la cinta, dentro del intervalo que dejan las mitades extremas sin flanco.
- Con MOTOR apagado en un gap, el bloque siguiente vuelve a empezar.

El fin de la medida es confirmar o refutar estas hipótesis.

#### Resultados del checkpoint

| Prueba | Resultado |
| --- | --- |
| CI 46498753938 (`e39c90b`) | en verde |
| Suite host (`ctest -LE conformance`, local) | 117/117 (incluye `test_fake_rmt_realtime` 11/11) |
| PR #130 y S1: `test_esp_data_in_shared`, `test_esp_sio_uart`, `test_esp_data_in_pacing` | pasan |
| `test_cassette_tick_h6` | 9 pruebas: 7 RED por el motivo esperado, 2 guardas en verde |
| Conformidad sin modelo / con `rmtRealTime` | 10 / 18 fallos, todos AC3; 11 SHA-256 verificados |

#### Pendiente tras esta revisión

- Implementar H6.1/H6.2, A2 y cambios en UART2 o RMT reales: sin autorizar.
- La medida en FujiNet original necesita autorización expresa, como prueba física.
- Sin firmware, flash, PR, fusión ni cierre de #126.

### Revisión independiente de `99a1784` (2026-11-30)

Decisión del responsable: `rmtRealTime` queda aprobado como herramienta de diagnóstico del banco host, no como validación del comportamiento físico de FujiNet. Se autoriza H6.1 acotado, solo en `diag/uart-conformidad`. H6.2 y A2 siguen sin autorizar. UART2 y RMT de producción y los criterios AC1–AC5 no cambian.

#### H6.1 implementado

Dónde está: `CassettePlayer::tick()`, después de la salida por fin de cinta y antes de la precarga y de la salida por MOTOR apagado.

Con MOTOR apagado se entrega el registro solo si se cumple todo esto (`emptiedWithMotorOff()`):

- fase `Bytes` de un registro `Data` con `length > 0`;
- `sentInRecord_ == length`, y `pacedInRecord_ == length`, un contador nuevo de los bytes que tomó una salida con `paced()`;
- la salida actual cumple `paced()`;
- la salida actual cumple `drained()` (UART2 vacía).

Entregar significa `budgetUs_ = 0`, `scaled_ = 0` y `nextSegment()`. Después, `return`: en ese turno no hay `send()`, `setBaud()`, lectura de la cinta ni avance del reloj. El gap siguiente cuenta solo con MOTOR encendido.

Cómo se respetan las condiciones de la autorización:

- **S0 y S1 sin entrega:** un registro parcial no cumple `sentInRecord_ == length`, y uno pendiente no cumple `drained()`.
- **Descarte y Lost:** la salida de descarte no cumple `paced()`. Con Lost, la salida ya es la de descarte.

**Punto para el revisor:** si el segmento siguiente es FSK, los turnos posteriores con MOTOR apagado ejecutan la precarga existente del cargador durante el gap. Es un comportamiento anterior a H6, y el propietario precarga con MOTOR apagado. Lee la tirada al banco, pero no transmite ni cuenta tiempo de gap. Caracterizado en `test_h6_1_then_fsk_characterizes_the_preload_with_motor_off` (revisión de `78cf510`): el turno N entrega y retorna; el turno N + 1, con MOTOR apagado, arranca el cargador (`FskLoader::start()`, sin lectura); la primera lectura de la cinta la hace el productor (`FskLoader::step()`) después de N + 1. Comportamiento sin cambios. **Decisión del mantenedor (2026-11-30): se acepta la precarga.** La lectura de la tirada FSK con MOTOR apagado tras una entrega H6.1 está permitida: no transmite, no cuenta el gap y sigue la precarga existente.

#### Resultados

**GREEN**, suite normal (`ctest -LE conformance`): 117/117.

- `test_rb_cassette_player_paced`: 15/15. Cuatro pruebas nuevas de H6.1:
  - S2 con MOTOR apagado entrega solo en el turno que ve la línea vacía, nunca en S1. Ni ese turno ni los 5 s siguientes envían o leen la cinta. El primer bit de inicio del registro siguiente llega gap × 999 µs o más después de encender MOTOR.
  - El último registro en S2 termina la cinta.
  - Nunca entrega desde la salida de descarte, ni con UART2 vacía.
  - Una salida sin ritmo nunca entrega con MOTOR apagado.
- `test_cassette_tick`: 15/15. Cuatro pruebas cambian su expectativa, que era la de antes de H6 y la sustituye CA-H6-1:

  | Antes | Ahora |
  | --- | --- |
  | `test_motor_off_with_bytes_in_uart2_keeps_the_line_and_publishes_no_end` | `..._ends_the_tape_only_once_uart2_is_empty`: sin fin mientras UART2 tiene bytes; fin en el turno en que se ve vacía; en ese mismo turno el árbitro pide la línea (regla 3); vuelve al disco; cada byte una vez |
  | `test_h6_characterizes_motor_back_after_the_line_emptied` | `test_h6_1_motor_off_line_emptied_publishes_the_end_and_motor_back_sends_nothing` |
  | `test_h6_characterizes_release_after_the_line_emptied_then_a_new_take` | `test_h6_1_line_emptied_gives_the_line_back_and_a_new_take_does_not_replay` (antes: el registro salía dos veces) |
  | `test_h6_characterizes_lost_after_the_line_emptied` | `test_h6_1_line_emptied_then_lost_never_goes_back_to_the_disk` |

  La prueba nueva `test_ca_h6_5_post_end_rewind_plays_again_after_an_h6_1_end` añade la prueba positiva automática de CA-H6-5.
- PR #130 y S1: `test_esp_data_in_shared` 32/32, `test_esp_sio_uart` 27/27, `test_esp_data_in_pacing` 6/6.
- `test_fake_rmt_realtime`: 12/12 (incluye la prueba de redondeo).

**RED/GREEN** en `test_cassette_tick_h6` (solo con `-DRB_CONFORMANCE=ON`):

| Criterio | Resultado |
| --- | --- |
| CA-H6-1, CA-H6-2, CA-H6-3 | GREEN |
| G-H6-1, G-H6-2 | GREEN |
| CA-H6-4 (H6.2) | RED: «the record confirmed by the release was sent again» |
| CA-H6-5 (H6.2), 3 pruebas | RED: «the end is not published in the next turn» |

#### Mutantes de H6.1

Cada mutante se probó contra el reproductor, `CassetteTick` y la especificación H6.

| Mutante | Resultado |
| --- | --- |
| Sin `drained()` | detectado |
| Sin `paced()` | detectado (prueba de descarte) |
| Sin la comprobación de que se tomaron todos los bytes y sin `pacedInRecord_` a la vez | detectado (G-H6-1) |
| Sin el `return` tras entregar | detectado: acceso fuera de rango al entregar el último registro |
| Sin H6.1 | detectado |
| Solo sin la comprobación de que se tomaron todos los bytes | sobrevive: `pacedInRecord_ == length` la implica |
| Solo sin `pacedInRecord_` | sobrevive: hoy no se puede llegar a S1 con bytes de otra salida. Una salida sin ritmo termina el registro por reloj, y volver a la viva repite el registro |
| Sin `length > 0` | sobrevive: un registro de longitud 0 termina en el mismo turno en que entra en `Bytes` |

Las tres últimas son guardas defensivas, que se mantienen por la condición 1 de la autorización.

#### CA-H6-5: prueba positiva automática

Las comprobaciones posteriores al fin son ahora funciones compartidas:

- `expectAFinishedTapeIsNotPlayedAgain`;
- `expectRewindPlaysTheTapeAgain`.

Las usan las pruebas RED de CA-H6-5, con el fin por H6.2, y dos pruebas de la suite normal, con el fin por H6.1: no repetición con una toma nueva, y rebobinado con una reproducción nueva. Así se ejecutan y pasan hoy en la CI, y conservan su sentido para H6.2.

#### Contabilidad de SIM TC1

Causa: SIM TC1 reproduce hasta `kHead`, con 7 tiradas FSK, pero se juzga solo hasta `kBoot`. El informe sumaba la FSK de la cinta solo hasta el segmento juzgado, mientras el RMT tocaba las 7 tiradas. No era un error del modelo.

Corrección: se suma la FSK de las tiradas que el reproductor dejó atrás, es decir, con el segmento siguiente ya iniciado o con el último segmento de la cinta iniciado. El bucle se detiene en cuanto entra en el segmento siguiente a su plan. El oráculo no tiene línea de tiempo y no suma.

Resultado: el tiempo de RMT coincide con la FSK de la cinta en 329 de 329 corridas. Las demás cifras no cambian:

- 26 pruebas: 10 fallos sin el modelo y 18 con `rmtRealTime`, todos AC3.
- 11 SHA-256 verificados.
- Mismas pruebas fallidas y mismo reparto de AC3 que en `99a1784`. H6.1 no cambia la conformidad: esas cintas no apagan MOTOR.

#### Redondeo de `rmtRealTime`

Cada porción dura ticks × 1e6 / `resolution_hz` µs, truncado a µs entero. Es exacto a 1 MHz (`EspDataIn`) y siempre que ese producto sea entero.

En otro caso, cada porción se acorta menos de 1 µs y el error se acumula en la tirada: como mucho, el número de porciones en µs, siempre por defecto. Ejemplo, con prueba: a 3 MHz, 100 + 150 ticks dan 83 µs en vez de 83,33, y 300 símbolos duran 24 900 µs en vez de 25 000.

Todas las cifras de AC3 de este documento usan 1 MHz, sin error de redondeo.

#### Corrección del protocolo de medida

Problema: el primer y el último flanco de una tirada no delimitan W.

- La primera mitad de periodo no produce flanco si empieza al nivel de reposo (marca).
- El final de la última mitad tampoco produce flanco si termina en marca.
- Por eso, la diferencia entre el primer y el último flanco puede ser menor que W en hasta una mitad de periodo por cada extremo. S_pre y S_post se confunden con esas mitades.

Corrección:

- Se informan los flancos en bruto: primer y último flanco y la distancia entre ellos.
- W se estima sumando a esa distancia cada mitad extrema que esté en marca, con su duración tomada de los valores de la cinta. Mientras la captura no confirme el nivel de cada extremo, W se da como intervalo: de la distancia entre flancos a esa distancia más la primera y la última mitad.
- S_pre y S_post se dan también como intervalos, con la misma incertidumbre explícita.

La sección del protocolo de la revisión anterior queda corregida así.

#### Pendiente

- Sin autorizar: H6.2 (CA-H6-4 y CA-H6-5 en RED), A2, cambios de UART2 o RMT reales y cambios de AC1–AC5.
- Precarga FSK con MOTOR apagado tras una entrega H6.1: aceptada por el mantenedor (2026-11-30).
- La medida en FujiNet original sigue necesitando autorización expresa.
- Sin firmware, flash, PR, fusión ni cierre de #126.

### H6.2 (2026-11-30)

Autorización del mantenedor: solo H6.2, con los RED existentes CA-H6-4 y CA-H6-5. Sin A2, sin cambios de UART2 o RMT, sin cambios de AC1–AC5, sin medidas físicas, firmware, flash, PR ni fusión.

#### Implementación

- `CassetteTick::answer()`: una liberación que responde `GiveBack::Uart` desde la línea viva (`returning_`) llama a `CassettePlayer::lineEmptied()`.
- `lineEmptied()` entrega el registro solo en S2: los mismos requisitos que H6.1, es decir, todos los bytes tomados por la salida con ritmo (`takenByThePacedLine()`). Desde S0 no entrega nunca.
- Nunca entrega con Lost. Tampoco tras un Lost hasta una toma nueva: guarda `lost_`, que pone a `true` el Lost y a `false` la toma confirmada.
- El orden de `CassetteTick` no cambia. H6.1 y la precarga FSK aceptada tampoco.

#### Bloqueante encontrado y corregido

El mutante M2 mostró que una liberación respondida `Uart` después de un Lost, sin toma nueva, entregaba el registro. Eso incumple G-H6-2: no se sabe qué llegó al Atari.

- RED: `test_h6_2_never_delivers_after_a_lost_line`.
- GREEN: la guarda `lost_`.

La misma prueba comprueba después que una toma nueva levanta la guarda. El registro se reproduce entero otra vez, una liberación con UART2 vacía lo entrega, y cada registro sale como se espera (60 bytes).

#### Resultados

- `test_cassette_tick_h6`: 9/9 GREEN. CA-H6-4 y las 3 pruebas de CA-H6-5 pasan de RED a GREEN.
- Suite normal (`ctest -LE conformance`): 117/117.
  - `test_rb_cassette_player_paced`: 17/17.
  - `test_cassette_tick`: 15/15.
  - PR #130 y S1: `test_esp_data_in_shared` 32/32, `test_esp_sio_uart` 27/27, `test_esp_data_in_pacing` 6/6.
- Prueba sustituida: su expectativa era la de antes de H6.2.

  | Antes | Ahora |
  | --- | --- |
  | `test_a_release_with_bytes_left_in_uart2_does_not_publish_the_end` | `..._publishes_the_end_only_once_uart2_is_empty`: sin fin ni disco mientras UART2 tiene bytes; el fin se publica en el turno siguiente al Disk; 1000 turnos con MOTOR encendido sin volver a la cinta; cada byte una vez |

- Conformidad: sin cambios, 10 fallos sin el modelo y 18 con `rmtRealTime`, todos AC3.

#### Mutantes de H6.2

Una sola pasada, secuencial, contra `test_cassette_tick`, `test_cassette_tick_h6` y `test_rb_cassette_player_paced`.

| Mutante | Resultado |
| --- | --- |
| M1 sin la llamada a `lineEmptied()` | detectado |
| M3 llamada también con Lost | detectado |
| M4 llamada también con Busy | detectado |
| M5 entrega desde S0 | detectado |
| M7 sin la guarda `lost_` | detectado |
| M8 el Lost no activa `lost_` | detectado |
| M9 la toma no desactiva `lost_` | detectado |
| M2 sin la guarda `returning_` | sobrevive: con `returning_` falso el reproductor ya está en la salida de descarte, y el registro se reinició. `takenByThePacedLine()` no se cumple. Guarda defensiva |
| M6 sin `pacedInRecord_` | sobrevive: igual que en H6.1, hoy no se llega a S1 con bytes de otra salida. Guarda defensiva |

#### Pendiente

- Sin autorizar: A2, UART2 o RMT reales, AC1–AC5, medida física, firmware, flash, PR y fusión.

**Decisión del mantenedor (2026-11-30): H6.2 aceptado técnicamente en `274e23d`, con la CI de la rama en verde.**


### A2 (2026-11-30)

Autorización del mantenedor: solo A2, según la propuesta A2 de este documento, preservando H6.1 y H6.2. Sin cambios de UART2 o RMT reales, sin cambios de AC1–AC5, sin medidas físicas, firmware, flash, PR ni fusión.

#### Alcance aplicado

- Implementados A2.1 y A2.2, en `CassettePlayer`.
- **A2.3 sin implementar (bloqueado):** cambia `EspDataIn`, el controlador de UART2/RMT reales, que esta autorización excluye. La propuesta ya pedía para A2.3 una aprobación aparte.
- **A2.4 sin implementar (pendiente de decisión):** cambia el orden de `CassetteTick`. La propuesta lo deja para una decisión aparte, y ese orden es parte de lo que garantizan H6.1 y H6.2.

#### Implementación

- **A2.1:** en S1 (`takenByThePacedLine()`: todos los bytes del registro tomados por la salida con ritmo, y la línea aún no vacía), si el segmento siguiente es una tirada FSK, `preloadNextRun()` arranca su cargador.
  - `FskLoader::start()` no lee la cinta ni toca el pin; quien lee es el productor.
  - Nada se empuja antes de `drained()`: las fases de la tirada solo llegan cuando el registro termina.
  - No precarga en S0, con una salida con reloj, ni antes de un registro.
  - Si el arranque falla, se queda en el gap como antes; no bloquea el registro.
- **A2.2:** `nextSegment()` pasa la precarga al segmento siguiente (`loaderStarted_`). En el turno que ve `drained()`, una tirada con gap 0 pasa a `FskWait` con la puerta abierta y a `FskPlay` en ese mismo turno. Una tirada con gap cuenta el gap entero desde `drained()`.
- **Cancelación:** `dropPreload()` (`FskLoader::requestStop()`) se ejecuta en un cambio de salida (`changeOutputs`, también por Lost), al rebobinar, al descargar y al reiniciar una tirada (`cutFsk`).
- **H6.1 y H6.2:** una entrega con MOTOR apagado (`deliver()`) pasa la precarga a la tirada. El orden de `CassetteTick` no cambia.

#### Pruebas

Pruebas nuevas en `test_rb_cassette_player_paced`:

| Prueba | Antes (RED) | Ahora |
| --- | --- | --- |
| `test_a2_1_preloads_the_next_run_and_a2_2_starts_it_in_the_drained_tick` | «no preload in S1» | GREEN |
| `test_a2_1_a_preloaded_run_still_waits_its_whole_gap` | RED | GREEN |
| `test_a2_1_the_preload_stops_on_output_change_rewind_and_unload` | RED | GREEN |
| `test_a2_1_no_preload_in_s0_on_a_clock_or_before_a_record` | prueba negativa añadida por los mutantes A5 y A6 | GREEN |

Expectativa cambiada en `test_h6_1_then_fsk_characterizes_the_preload_with_motor_off`: en el turno N el cargador ya está en `Loading`. Lo arrancó A2.1 en S1, con MOTOR encendido; antes arrancaba en N + 1, con MOTOR apagado. Lo demás no cambia:

- el turno N no envía ni lee;
- el turno N + 1 no lee;
- la primera lectura la hace el productor;
- el gap cuenta solo con MOTOR encendido.

Así, la precarga aceptada sigue cumpliéndose.

#### Resultados

- `test_rb_cassette_player_paced`: 21/21.
- `test_cassette_tick`: 15/15.
- `test_cassette_tick_h6`: 9/9 (H6.1 y H6.2 sin cambios).
- PR #130 y S1: 32/32, 27/27 y 6/6.
- Suite normal: 117/117.
- **Conformidad:** 26 pruebas; 10 fallos sin el modelo y 18 con `rmtRealTime`, todos AC3. Las pruebas que fallan son las mismas que sin A2, y se verificaron 11 SHA-256.
- **Efecto medido** en las transiciones registro → FSK → registro, con «sobre el límite» como el máximo de cada régimen. La base es la misma rama sin la llamada a `preloadNextRun()`:

  | Régimen | Base | A2 |
  | --- | --- | --- |
  | Turnos exactos, sin modelo | 6,66 ms | 4,66 ms |
  | Turnos exactos, `rmtRealTime` | 6,66 ms | 5,06 ms |
  | Jitter, `rmtRealTime` | 8,99 ms | 6,45 ms |

  Con jitter y `rmtRealTime`, las transiciones fuera de límite bajan de 163 a 159 de 165.

  Ahorra un turno (≈ 2 ms), como preveía la propuesta. AC3 sigue en RED. Las transiciones registro → registro no cambian.

#### Mutantes de A2

Una sola pasada, secuencial, contra el reproductor, `CassetteTick` y la especificación H6.

| Mutante | Resultado |
| --- | --- |
| A1 sin precarga | detectado |
| A2 la precarga no pasa al segmento siguiente | detectado |
| A3 `cutFsk` no la cancela | detectado |
| A4 el cambio de salida no la cancela | detectado |
| A5 precarga también fuera de S1 | detectado (tras añadir la prueba negativa) |
| A8 cancelar sin `requestStop()` | detectado |
| A6 sin comprobar que el siguiente es FSK | sobrevive, equivalente: `FskLoader::start()` ya rechaza un registro |
| A7 sin esperar a que el productor anterior pare | sobrevive: guarda defensiva, la misma regla que `startLoader()`. Con un solo hilo en el banco no se alcanza |

#### Pendiente

- A2.3 (`EspDataIn`) y A2.4 (orden de `CassetteTick`) requieren decisión aparte.
- AC3 sigue en RED; no se decide nada sobre los criterios.
- Sin UART2 o RMT reales, AC1–AC5, medida física, firmware, flash, PR ni fusión.

### GPIO21: UART2 sale del pin antes del RMT (2026-11-30)

Autorización del mantenedor: solo alinear con FujiNet `cf3382f` la secuencia de desvinculación de UART2 y creación del canal RMT en GPIO21. Sin cambios de AC1–AC5, sin A2.3/A2.4, sin firmware, flash, PR ni fusión.

#### Diferencia

| | Antes de crear el canal RMT |
| --- | --- |
| FujiNet (`cassette_fsk_take_pin()` del motor del responsable) | Vacía UART2, enruta el pin como GPIO simple (`SIG_GPIO_OUT_IDX`) y lo pone a nivel alto (marca). Después crea el canal RMT |
| RetroBridge (`EspDataIn::takePin()`) | Creaba el canal con UART2 aún conectada al pin. De ahí el aviso de ESP-IDF `rmt: GPIO 21 is not usable` en cada tirada FSK |

Ninguna medida física relaciona todavía esta diferencia con el BOOT ERROR. Es la única diferencia de código del traspaso que quedaba sin revisar.

#### Cambio

En `takePin()`, antes de `rmt_new_tx_channel`:

- `gpio_set_level(pin_, 1)`;
- después, `esp_rom_gpio_connect_out_signal(pin_, SIG_GPIO_OUT_IDX)`.

**Diferencia deliberada con FujiNet:** el nivel se fija antes de cambiar el enrutado, no después. Así el pin no puede mostrar un nivel bajo transitorio. El estado final es el mismo que en FujiNet.

Lo que no cambia:

- `takePin()` sigue llamándose solo con `txEmpty()`, que equivale a vaciar UART2.
- La devolución del pin a UART2 (`pinToUart()`) es la misma.
- Si `rmt_new_tx_channel` falla, `pinToUart()` devuelve el pin a UART2, como antes.

Cambios que acompañan al de código:

- **Banco:** `esp_rom_gpio_connect_out_signal` y `gpio_set_level` pasan de `fake_idf_fsk.cpp` a `fake_idf.cpp`. El banco guarda el dueño, la señal y el nivel del pin en el instante en que se crea el canal.
- **Puerta del paquete** (`tools/ci/firmware_package.py`): admite exactamente esas dos llamadas, una vez cada una, solo sobre `pin_` (con nivel 1 y con `SIG_GPIO_OUT_IDX`). Quedan fuera del conjunto anterior a C8. Hay una prueba nueva que rechaza su uso con otro pin.

#### Pruebas

- **RED a GREEN:** `test_the_pin_leaves_uart2_at_mark_before_the_rmt_takes_it`, en `test_esp_data_in`. Antes fallaba con «UART2 still had the pin». Ahora, al crear el canal, el pin es un GPIO simple a nivel 1.
- **Expectativa cambiada:** `test_trace_reports_each_hand_over_call_with_its_result`. La traza incluye `gpio_set_level=0` antes de cada `rmt_new_tx_channel`.
- **Resultados:**
  - suite normal: 117/117;
  - `test_esp_data_in`: 32/32;
  - `test_esp_data_in_shared`: 32/32;
  - `test_esp_data_in_player`: 7/7;
  - `test_esp_data_in_recovery`: 5/5;
  - `test_esp_data_in_pacing`: 6/6;
  - `test_esp_sio_uart`: 27/27;
  - `test_rb_cassette_player_paced`: 21/21;
  - `test_cassette_tick`: 15/15;
  - `test_cassette_tick_h6`: 9/9 (H6.1 y H6.2);
  - `test_fuji_shared` y `test_esp_fsk_engine`: en verde;
  - pruebas de `tools/tests`: 355/355.
- **Conformidad:** sin cambios. Fallan 10 pruebas sin el modelo y 18 con `rmtRealTime`, todas AC3 y las mismas que antes; 11 SHA-256 verificados.

#### Mutantes

Todos detectados: sin desvincular, sin nivel, con nivel 0, sin enrutado GPIO, y en la puerta, sin la comprobación de cada una de las dos llamadas.

#### Pendiente

- El efecto en el 65XE solo se ve en la placa: desaparición del aviso `GPIO 21 is not usable` y carga repetida de `international_karate.cas`. Necesita autorización expresa de firmware y flash.
- A2.3 y A2.4 siguen aplazados.

### Ensayo físico de `a37bc8e` (2026-11-30, FN32ROV-1.3-Q24 + 65XE)

**Decisión del mantenedor (2026-11-30): aceptación funcional.** `international_karate.cas` cargó y el juego corrió en el 65XE con `a37bc8e`, sin fallos observados.

Firmware usado:

- Paquete `menu-sio-cinta` de `a37bc8e`, de la run 46528944628 (`workflow_dispatch`). Verificador del paquete: OK.
- Flasheo por USB: `write_flash` y `verify_flash`, 3/3 con el digest coincidente.
- Arranque: `App version: a37bc8e`, 0 panics. Hubo un `flash read err` recuperado con un reinicio por watchdog, como en la PR #130.

Registro:

- Archivo: `retrobridge-registros-2026-11-30T23-24-47-334Z.txt`, exportado por el mantenedor desde el panel de diagnóstico. 353 líneas.
- Se guarda fuera del repositorio, en `retrobridge-chile-respaldos-126/prueba-a37bc8e-2026-11-30/`, con `SHA256SUMS` (`f32147c4a46ad5d2…`). Puede contener datos de red, así que no entra en Git.
- La captura propia por COM3 se cortó a los 31 s («Acceso denegado» al perder el USB): esa carga no tiene registro serie.

Hallazgos, registrados sin corregir:

- **El aviso `rmt: GPIO 21 is not usable` sigue apareciendo:** 103 veces, sin impedir la carga. El cambio de `a37bc8e` desvincula UART2 del pin en la matriz GPIO, pero no quita el aviso.
  - Hipótesis sin verificar: el aviso sale de la reserva de pines de ESP-IDF, que hace `uart_set_pin`, y no del enrutado.
- **0 BOOT ERROR, 0 panics, 0 `FSK run dropped`** y ningún fallo de devolución del pin en el registro.
- **MOTOR off** observado después de 445,834 s.
- **El búfer del registro se llenó:** «76 líneas perdidas (búfer lleno)». Falta el principio de la carga.
- **Posibles anomalías del contador de tiempo**, señaladas por el mantenedor y sin analizar.
- **Atribución:** una carga correcta no es una tasa, y una carga anterior ya había sido correcta con otro firmware. Por eso el éxito **no** se atribuye solo al cambio de GPIO21. `a37bc8e` incluye todo el alcance de la rama: registro de cortes, ritmo de línea (alternativa A, H5/S1), H6.1, H6.2, A2.1, A2.2 y GPIO21.

#### Siguiente paso

PR de `diag/uart-conformidad` hacia `main`, vinculada a #126, sin fusionar hasta la revisión y aprobación del mantenedor. A2.3 y A2.4 siguen aplazados, y AC1–AC5 no cambian.

## Reproducir

```powershell
cmake -S test/host -B build-conf -G Ninja -DRB_CONFORMANCE=ON
cmake --build build-conf --target test_cas_data_conformance
$env:RB_CAS_KARATE = 'D:/Consolas/atari800/Dogdark/international_karate.cas'; build-conf/test_cas_data_conformance.exe
```

## Riesgos

- Sin `RB_RMT_REALTIME=1`, `play_all()` reproduce el RMT al instante y AC3 no mide el tiempo de las tiradas FSK. Con él, `rmtRealTime` es un modelo, no el RMT real.
- `fake_idf` modela el anillo, la FIFO y el registro de desplazamiento, pero no es el IDF real.
- La cinta sintética no sirve para conclusiones de compatibilidad: sus tiradas FSK no son las reales.

## Next

Revisión independiente de estos resultados. No se implementará ninguna corrección funcional sin aprobación. Sin flash, PR, fusión ni cierre de #126.
