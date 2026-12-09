---
author: Calaluis
branch: feat/panel-textos-atari
status: done
---
# Panel web: «Atari» en lugar de «65XE»

## Intent

El FN32ROV-1.3-Q24 sirve a toda la línea Atari XL/XE, no sólo al 65XE (responsable, 2026-12-08). La página del
panel no debe nombrar un modelo.

## Scope

Dentro: los 13 textos de `components/rb_diag_log/src/diag_page.cpp` (avisos de la compuerta, respuestas de
acciones, diálogos de montaje): «65XE» → «Atari».

Fuera: registros internos (`ESP_LOGI`, eventos `web_op`) y la consola, que no se ven en el panel como texto de
interfaz; comentarios y documentos. Sin cambio de lógica.

## Checklist

- [x] RED: `test_the_panel_actions_follow_ui_1` exige «… del Atari.» y ningún «65XE» en la página; falla.
- [x] GREEN: 13 reemplazos; 128/128 pruebas de host, 373 de `tools/tests`.
- [x] Tamaños (CI 48198899733, verde): `menu-sio` 1 301 424 B (+16, margen 496 B), `menu-sio-cinta` 1 301 808 B
  (+16, margen 528 B), tope +26 KiB.
- [x] Grabado `5a0c634` (artefacto 16234932961, `verify` OK, SHA256SUMS OK; `write_flash` y `verify_flash` 3/3 por
  COM3, sin `erase_flash`), autorizado («Sí, graba»).
- [x] Textos vistos en la placa por el responsable (2026-12-08): «Revisé todo y quedó perfecto.»

## Evidence

CI del PR #143 en verde (run 48198899733).

## Next step

Fusión por el responsable: primero PR #142, luego PR #143 (GitHub lo pasa a `main`).
