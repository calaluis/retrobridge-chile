# Rebobinado de `C:` en el 65XE (control-rebobinado-cas T7, 2026-12-06)

Autorizada por el responsable el 2026-12-06 (flasheo, COM3 y prueba en el 65XE). Spec
`02-DOCS/wiki/sdd/specs/control-rebobinado-cas.md` (CA1, P1). PR #136.

## Instalación

- Paquete `menu-sio-cinta` `4decf82`, CI run 47730045611, artefacto 16021436756. SHA-256 del zip
  `69628c5f…1258`, igual al digest de la CI. `firmware_package.py verify`: «todas las comprobaciones OK».
- esptool 4.5.1 en un entorno nuevo (el anterior del procedimiento estaba vacío tras una limpieza de temporales).
- `flash_id`: ESP32-D0WD v1.0, `c8`/`4018`, 16 MB.
- **Sin respaldo previo**, por decisión del responsable: la placa tenía v1.0, que se recupera del paquete de la
  versión. Un `read_flash` a 460800 falló («Corrupt data») a los 40 KB; no escribió nada.
- `write_flash` a 115200 en 0x1000, 0x8000 y 0x10000, DIO 40 MHz, sin `erase_flash`, NVS sin tocar:
  «Hash of data verified» ×3; `verify_flash`: «verify OK (digest matched)» ×3.
- Arranque: `App version: 4decf82`, panics 0, `cas: deck en el menu`.

## Prueba (USB y SIO a la vez)

Consola en `T7b.log`, con `cas status` cada 10 s (solo lectura). Tiempos en segundos desde el inicio del registro.

| t (s) | Consola | Lectura |
|---|---|---|
| 81,7 | `menu_fetch … 180 (1986)(Mastertronic)(GB).cas … tape=1` | `.cas` por TNFS a `C:` |
| 90,4 | `segment 1/347, gap, motor off, cuts 0` | cinta montada al inicio |
| 100 → 1010 | `segment 1/347` … `343/347`, `motor on`, `cuts 0` | carga completa, sin cortes |
| 1020,4 | `segment 346/347, gap, motor off` | fin de la cinta |
| 1043,5 | `65XE off … D1 back to the menu, D1-D8 kept` | 65XE apagado |
| 1046,2 | `65XE on` | 65XE encendido, menú |
| 1050,4 | `segment 346/347, gap, motor off` | **P1: apagar no rebobina** |
| 1070,3 | `segment 1/347, gap, motor off, cuts 0` | **`R`: la cinta vuelve al inicio** |

- Pantalla: tras pulsar `R`, el responsable vio ` C: REBOBINADA` (lo escribió en la sesión el mismo día).
- Contadores al apagar el 65XE: `ordenes 23`, `ack_fallido 0`, `envio_fallido 0`, `checksum_malo 0`.

## Resultado

- **P1 confirmada:** tras apagar y encender el 65XE, la cinta sigue en 346/347.
- Primera prueba: `R` devolvió la cinta a 1/347 desde el final (346/347), con ` C: REBOBINADA` en pantalla.

## Repetición: carga tras el primer `R` (`T7c.log`)

La carga empezó desde la cinta rebobinada por el primer `R` (1/347).

| t (s) | Consola | Lectura |
|---|---|---|
| 0,2 | `segment 1/347, gap, motor off, cuts 0` | cinta al inicio |
| 23,5 | `menu_mount D1=empty (tape boot)` | arranque desde la cinta |
| 30 → 70 | `segment 1/347` … `6/347`, `motor on`, `cuts 0` | carga en curso |
| 74,6 | `SIO diag: paso ignored` n=2…26 en ~1 s | ráfaga SIO del Atari |
| ~80 | `segment 8/347` | **en pantalla: BOOT ERROR → SELF TEST** (el responsable) |
| 81,4 | `65XE off … D1 back to the menu, D1-D8 kept` | 65XE apagado por el responsable |
| 83,7 | `65XE on` | menú |
| 90,3 | `segment 11/347, gap, motor off, cuts 0` | P1 otra vez: la cinta sigue a mitad |
| (después) | `cas status` → `segment 1/347, gap, motor off, cuts 0` | **`R`: la cinta vuelve al inicio** |

- Pantalla: ` C: REBOBINADA` (el responsable, en la sesión). La grabación se detuvo a los 94 s, antes de la
  siguiente consulta; la posición tras `R` se leyó con una consulta `cas status` aparte, sin reiniciar la placa.

## Segunda carga tras `R` (`T7d.log`, SHA-256 `ecce0eb6…`)

Cinta en 1/347 por el `R` anterior, sin volver a montar.

| t (s) | Consola | Lectura |
|---|---|---|
| 18,9 | `menu_mount D1=empty (tape boot)` | arranque desde la cinta |
| 23,1 | `DATA IN: cambio 2, ahora cinta` | toma de DATA IN |
| 30 → 70 | `segment 1/347` … `6/347`, `motor on`, `cuts 0` | carga en curso |
| 70,2 | `SIO diag: paso ignored` n=2…10 | ráfaga SIO del Atari |
| — | — | **en pantalla: BOOT ERROR** (el responsable) |

## Resultado final

- **CA1, en parte.** Cumple: cinta a mitad (11/347) → `R` → ` C: REBOBINADA` y 1/347, con el mismo `.cas`.
  **No cumple todavía:** «al encender con START+OPTION y pulsar una tecla, el juego carga entero». La única
  carga tras un `R` dio BOOT ERROR → SELF TEST en el segmento 8, y la segunda, BOOT ERROR en el segmento 6;
  las dos con `cuts 0` y una ráfaga SIO del Atari. La única carga desde un montaje nuevo (sin `R`) pasó
  esos segmentos y recorrió la cinta entera (346/347).
- En el código, `CassettePlayer::rewind` deja el reproductor como `load` (segmento, fase, velocidad), salvo los
  contadores FSK. Esa diferencia no explica el fallo por sí sola.
- **Control (observación del responsable, sin registro de consola hoy):** desmontando y volviendo a montar el
  `.cas`, sin `R`, la carga también da BOOT ERROR. El fallo no depende de `R`. (Corregido después: la causa es
  el baud de UART2, ver «Causa probable»; no es el fallo de #126.)
- Un intento no es una tasa y no atribuye causa. El cuadro (BOOT ERROR temprano, `cuts 0`, ráfaga SIO) se parece
  al registrado con `23fa062` (#126, rama sin fusionar), que ocurrió sin rebobinar.
- **P1 confirmada dos veces:** apagar el 65XE no rebobina (346/347 y 11/347).
- Aparte: a los 62,9 s el servidor web de diagnóstico respondió 404 a una petición `/`.
- Sin pánicos ni cortes FSK (`cuts 0`) en toda la carga.

## Reinicio de control (`T7e.log`)

- El responsable aclara: la primera carga del día (`T7b`) funcionó perfecto; desde entonces todas fallan, con `R`
  o desmontando y montando.
- Reinicio de la FujiNet por RTS (sin flasheo): `App version: 4decf82`, panics 0. Mismo `.cas` montado de nuevo,
  carga sin `R`: pasa los segmentos 6–8 (16/347 a los 150 s, `cuts 0`) y el responsable informa que carga.
- Conclusión: el fallo es un estado que queda tras la primera carga y dura hasta el reinicio. No lo causa `R`.

## Causa probable (lectura de código, sin prueba todavía)

- UART2 es compartido: el disco a 19200 y la cinta a 600 por el mismo GPIO21.
- `EspDataIn::attachShared` pone `baud_ = 0` una sola vez, al arrancar. `setBaud()` no toca el UART si
  `baud == baud_`.
- Al terminar la cinta, el disco recupera la línea y `EspSioUart::resume()` vuelve UART2 a 19200, pero
  `EspDataIn::baud_` sigue en 600.
- En la carga siguiente, `load`/`rewind` piden `setBaud(600)`; como `baud_` ya es 600, no se llama a
  `uart_set_baudrate`. Los bytes de la cinta salen a 19200: BOOT ERROR, sin cortes FSK.
- Existe desde `1f5ee49` (T9a.2, UART compartido); también en `main`. Fuera de esta spec.
- **No cierra #126.** Este fallo solo aparece cuando la cinta ya devolvió la línea al disco (segunda carga en
  adelante). El BOOT ERROR de #126 ocurrió en una primera carga tras flashear, que esta causa no explica. El
  arreglo es un avance en las cargas de cinta, no la resolución de #126 (revisión independiente, 2026-12-07).

## Arreglo y prueba con `02cef36` (2026-12-07)

- Arreglo en `02cef36`: `EspDataIn::giveBack()` en modo compartido marca el baud como no puesto; `setBaud()` y
  `send()` lo vuelven a poner en UART2 antes del primer byte. Prueba RED→GREEN en `test_esp_data_in_shared`
  (dos pruebas: 600 → disco a 19200 → la cinta vuelve a 600). CI run 47737631913: seis trabajos en success.
- Paquete `menu-sio-cinta` `02cef36`, artefacto 16024172662, SHA-256 `63582f41…4d5a` igual al digest de la CI;
  `verify` OK. `write_flash` y `verify_flash` 3/3 con USB solo, 65XE apagado y SIO desconectado; NVS sin tocar.
  Arranque: `App version: 02cef36`, panics 0.
- Prueba (el responsable): primera carga completa, `R`, segunda carga sin reiniciar la FujiNet. Resultado:
  **las dos cargan** («Both loaded»). Cinta: `Aztec Challenge (1982)(Cosmi)(US)`, 71 segmentos.
- Consola `T7f.log` (SHA-256 `c32aaaca…`): cubre solo los primeros 162 s (la toma de DATA IN y la primera carga
  hasta 5/71); la grabación se cortó, probablemente por la suspensión del PC. Al cerrar, `cas status` dio
  `segment 12/71, data, motor on, cuts 0`.

## CA1 completo con `02cef36` (2026-12-07, tras la revisión independiente)

- Intento 1 (`T7g.log`, SHA-256 en `MANIFEST.sha256`): no fue CA1. Un solo montaje de
  `Aztec Challenge (1983)(Cosmi)(US).cas` (103 segmentos), sin corte ni `R`; la cinta llegó a 101/103 con
  `cuts 0`, el Atari apagó MOTOR y pasó al SIO, y el responsable vio BOOT ERROR. Coincide con el traspaso tras
  la carga, abierto desde la PR #124; no se atribuye a `R` ni se descarta un problema del archivo.
- Intento 2 (`T7h.log`, SHA-256 `bda08990…`): un `.cas` corto que el responsable sabe que carga, sin reiniciar
  la FujiNet. Consola: cinta de un segmento FSK en curso; a los 138,8 s `65XE off` a mitad
  (`cuts 1 (… motor 1 …)`, el corte por MOTOR); a los 141,5 s `65XE on`; después, `R`.
  (Corrección: un primer «Loaded completely» del responsable se anotó en `3e06567` antes de la carga tras `R`,
  que aún no se había hecho.)
- Paso 4, carga tras `R` (`T7i.log`, SHA-256 `31b32d3d…`): la cinta en `segment 1/1, fsk, motor on` hasta
  ~210 s; luego `gap, motor off, cuts 2 (… motor 2 …)`: el Atari apagó MOTOR al terminar. Resultado en
  pantalla: **el juego cargó entero** (el responsable).
- Límites: la grabación de `T7h` solo cubre 160 s (el `R` no queda en la consola) y, con un solo segmento,
  `cas status` no puede mostrar el rebobinado por posición. El nombre del archivo no quedó en la consola.

## Evidencia (fuera del repo)

`D:\GitHub\Respaldos\FujiNet-RB-menu-sio-cinta-4decf82\`: `artifact.zip`, `pkg\`, `write.log`, `verify.log`,
`T7.log` (primer intento, USB desconectado a los 90 s), `T7b.log`, `T7c.log` (SHA-256 `d8063ca2…`), `T7d.log`, `T7e.log`, `MANIFEST.sha256`. Con `02cef36`:
`D:\GitHub\Respaldos\FujiNet-RB-menu-sio-cinta-02cef36\` (`T7f.log`, `T7g.log`, `T7h.log`, `MANIFEST.sha256`). Los registros filtran
cualquier línea con datos de red.
