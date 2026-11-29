---
author: Calaluis
branch: feat/diag-web-logs
status: in-review
---
# Diagnóstico web por Wi-Fi (`/logs`)

## Intent

Que el responsable vea los registros de la FujiNet FN32ROV-1.3-Q24 desde el navegador del notebook, por Wi-Fi, sin COM3.

## Scope

- Componente puro `rb_diag_log`: anillo de 160 × 128 B en RAM, redacción, captura del gancho `esp_log_set_vprintf` y API de solo lectura.
- `main/diag_web.cpp`: gancho de log (primera línea de `app_main`) y servidor HTTP en el núcleo 0 con prioridad baja.
- Solo en el paquete `menu-sio-cinta` (`CONFIG_RB_DIAG_WEB=y`). En ejecución queda apagado sin un token en `/sd/retrobridge-diag.txt`.
- Fuera de alcance: persistencia en la microSD, órdenes y escritura.

## Uso

1. En la microSD, crear `retrobridge-diag.txt` con una línea de 16 a 64 caracteres (`A-Z a-z 0-9 . _ ~ -`).
2. Con autorización expresa, flashear el paquete `menu-sio-cinta` y encender la FujiNet.
3. En el notebook, en la misma red, abrir `http://retrobridge/logs` (nombre DHCP) o la dirección que lista el router, y escribir el token.

## Checklist

- [x] Búfer, descarte, truncado, concurrencia, redacción, captura y endpoints: `test_diag_log`, RED 20/20 → GREEN 20/20.
- [x] La API retiene el cerrojo una ranura cada vez (`test_api_holds_the_lock_one_slot_at_a_time`).
- [x] CI verde y paquete `menu-sio-cinta` verificado (run 46298175953, 7b091b9; eran 6 trabajos, no 7).
- [x] Etapa 1, solo USB (7b091b9): arranque, token, registros, filtros, exportación y redacción correctos.
- [x] Medición separada: tarea SIO y sección crítica; líneas largas enteras (dos ranuras); resumen periódico en el log.
- [x] Etapa 2, en el 65XE, con autorización: registros en vivo, exportación y ningún «EL HOST NO RESPONDE»; `max_capture_us` de `/api/status` del orden de decenas de µs.

## Evidence

- 2026-11-29: `test_diag_log` 20/20 (8 corridas); suite del host 112/112; `tools/tests` check_atomic_calls 23/23 y firmware_package 168/168.
- 2026-11-29: etapa 1 por USB con 7b091b9: menú D1 a 243 ms, `diag web on`, exportación sin IP ni SSID. «captura máx» 10 186 µs es tiempo de reloj de cualquier tarea (una línea de `app_main` salió desordenada: la desalojaron); falta medir la tarea SIO aparte.
- 2026-11-29: CI run 46298175953 sobre 7b091b9 en verde (7 trabajos); `check_atomic_calls` OK en redactor y line_capture; `firmware_package.py verify` de menu-sio-cinta: todas las comprobaciones OK; `diag_web.cpp` compilado en ese paquete.
- 2026-11-29: d3ac754 (CI 46303443300 en verde, 6/6) flasheado por USB y verificado. Resumen a los 30 s, sin el 65XE: captura máx 3742 µs (33 líneas); tarea SIO máx 946 µs (8 líneas, todas del arranque); cerrojo retenido máx 65 µs, espera máx 65 µs; 0 descartadas, 1 cortada.
- 2026-11-29: etapa 2 con el 65XE, solo SIO (+5 V 4780 mV), d3ac754: primera orden del Atari a 640 ms; exportación a 88 s: tarea SIO máx 1106 µs (10 líneas), captura máx 3644 µs, cerrojo retenido máx 55 µs, espera máx 9 µs, 0 descartadas. Un `SIO diag` a 2,65 s: envio_fallido 1, sin_terminar 1 (196 B, 123 ms), cortada 413 ms; f93ad2e sin panel ya registraba lo mismo (status-f93-F0/F1: envio_fallido 2, sin_terminar 2, 256 B, 154 ms): es el síntoma previo de #126, no aparece por el panel. El responsable confirma que el 65XE no mostró «EL HOST NO RESPONDE».

## Next

Revisión del responsable. No fusionar sin su decisión. Pendiente aparte: #126 (envío SIO cortado en el arranque, también sin el panel).
