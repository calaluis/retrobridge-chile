---
author: Calaluis
branch: fix/sio-tx-anillo
status: in-review
---
# Fin de transmisión SIO con el anillo TX de UART2 (#125, #127)

## Intent

Que `EspSioUart` no dé por enviado un bloque mientras sus bytes siguen en el anillo TX de 2048 B (paquete `menu-sio-cinta`). Hipótesis prioritaria de «EL HOST NO RESPONDE»; no está demostrada hasta tener evidencia física.

## Evidencia de partida

- ESP-IDF 6.1, `uart.c` (release/v6.1): `uart_wait_tx_done()` solo mira la FIFO y el estado de TX (`uart_hal_is_tx_idle`) o espera TX_DONE. Nunca mira el anillo. `uart_tx_all()` suelta `tx_mux` en cuanto encola los datos en el anillo. Un ítem de datos vuelve al anillo solo cuando está entero en la FIFO.
- #126: «respuesta ultima 402 ms». La respuesta del menú (964 B) necesita al menos 502 ms a 19200 baudios: write() terminó antes de tiempo.
- El modelo de pruebas esperaba también al anillo en `uart_wait_tx_done()`, por eso la prueba de igualdad de tiempos con anillo pasaba.

## Scope

- `components/rb_esp_sio`: `txRingEmpty()` (anillo vacío = libre + 28 == tamaño, como `EspDataIn`) y `txDone()`. Con anillo: espera acotada a que el anillo se vacíe (un tick por consulta, plazo = tiempo de línea + 20 ms) y luego `uart_wait_tx_done()` con el plazo restante. Sin anillo: la misma llamada única de antes.
- `write()`, `park()` e `idleLine()` usan esa comprobación.
- Modelo IDF de las pruebas: modo `txWaitIdleOnly` (fiel a IDF 6.1) y `txDelayPlaysLine` (la línea avanza mientras la tarea duerme). Ambos opcionales.
- `tools/ci/firmware_package.py`: se permite una `uart_get_tx_buffer_free_size` en `esp_sio_uart.cpp` (lectura; `uart_wait_tx_done` sigue en 3).
- `components/rb_esp_cassette` (revisión independiente de c0f6a69): `EspDataIn::ringEmpty()` con la misma fórmula; `txEmpty()` = anillo vacío y `uart_wait_tx_done(0)`. `setBaud()` y `pump()` pasan a `txEmpty()`. Corrige `hardwareFree()`, `giveBack()`, `drained()`, `setBaud()` y `pump()`. Tamaño del anillo: el del disco en modo compartido, el propio (2048) en modo exclusivo. Solo consultas inmediatas; los que llaman ya reintentan con límite.
- `tools/ci/firmware_package.py`: `uart_wait_tx_done` en `esp_data_in.cpp` baja de 3 a 1.
- Fuera de alcance: protocolo SIO, panel web, PR #128, #126.

## Checklist

- [x] RED: 5 pruebas nuevas con anillo fallan con el driver anterior (write vuelve con 256 B pendientes; park y timeout aceptados).
- [x] GREEN: `test_esp_sio_uart` 27/27 (21 antiguas + 6 nuevas); host completo 112/112 (MinGW local, sin sanitizers).
- [x] Herramientas: 351 autotests OK; capas, avisos de terceros y archivos FujiNet OK.
- [x] CI de c0f6a69: ESP-IDF, host con ASan/UBSan y capas en verde (run 46317743768). Paquetes de firmware omitidos fuera de `main`.
- [x] Revisión independiente de c0f6a69: favorable para `EspSioUart`; señaló los caminos de `EspDataIn`.
- [x] EspDataIn RED: 3 de 4 pruebas nuevas fallan con el código anterior (drained/hardwareFree/giveBack/setBaud, pump, modo exclusivo). GREEN: `test_esp_data_in_shared` 32/32; host 112/112; herramientas 351 OK.
- [x] La lista de llamadas falla con un mutante (`uart_wait_tx_done` x2, permitidas 1) y pasa con el código.
- [x] CI de c1d0e61: ESP-IDF, host con ASan/UBSan y capas en verde (run 46320009904).
- [ ] Revisión independiente de c1d0e61.
- [ ] Prueba física, solo con autorización expresa (criterios aprobados por el responsable):
  - Contadores `sio status` anotados al inicio y al final: `sin_terminar` y `envio_fallido` no aumentan.
  - Toda respuesta completa del menú (964 B) dura ≥ 502 ms.
  - Al menos 10 navegaciones por microSD, 10 por TNFS y 10 ciclos de montaje/desmontaje, con `U` sobre `C:`.
  - Cargan .atr, .xex y .cas; no aparece «EL HOST NO RESPONDE» (el error se veía con microSD y con TNFS).

## Riesgos restantes

- La lectura «anillo vacío» depende de la fórmula de IDF 6.1. Con otra versión el anillo se ve siempre ocupado: write() vence el plazo y lo cuenta, nunca termina antes de tiempo.
- `idleLine()` conserva su plazo de 20 ms. Si quedaran bytes por más tiempo, vuelve sin esperar más (como antes).
- En `EspDataIn` era un defecto lógico confirmado, pero solo alcanzable durante la latencia del ISR; no hubo fallo observado (.cas carga desde #124).
- `txDone()` con plazo vencido justo al vaciarse el anillo: `uart_wait_tx_done(0)` puede declarar fallido un bloque que terminaría pocos ms después. Es la misma semántica de plazo de antes; sin cambio.
- Las pruebas son de modelo. La latencia real del ISR (núcleo 0) y #126 no se reproducen en el host.

## Next

CI verde y revisión independiente. Después, la prueba física solo con autorización.
