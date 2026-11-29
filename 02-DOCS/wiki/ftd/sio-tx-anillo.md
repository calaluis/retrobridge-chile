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
- Fuera de alcance: protocolo SIO, casetera, panel web, PR #128, #126.

## Checklist

- [x] RED: 5 pruebas nuevas con anillo fallan con el driver anterior (write vuelve con 256 B pendientes; park y timeout aceptados).
- [x] GREEN: `test_esp_sio_uart` 27/27 (21 antiguas + 6 nuevas); host completo 112/112 (MinGW local, sin sanitizers).
- [x] Herramientas: 351 autotests OK; capas, avisos de terceros y archivos FujiNet OK.
- [ ] CI de GitHub (host con ASan/UBSan, compilaciones ESP-IDF, paquete `menu-sio-cinta`).
- [ ] Revisión independiente.
- [ ] Prueba física autorizada: «respuesta» del menú ≥ 502 ms, `sin_terminar` 0 tras muchas pulsaciones de U; .atr, .xex y .cas siguen cargando.

## Riesgos restantes

- La lectura «anillo vacío» depende de la fórmula de IDF 6.1. Con otra versión el anillo se ve siempre ocupado: write() vence el plazo y lo cuenta, nunca termina antes de tiempo.
- `idleLine()` conserva su plazo de 20 ms. Si quedaran bytes por más tiempo, vuelve sin esperar más (como antes).
- Las pruebas son de modelo. La latencia real del ISR (núcleo 0) y #126 no se reproducen en el host.

## Next

CI verde y revisión independiente. Después, la prueba física solo con autorización.
