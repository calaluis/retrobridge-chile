# Banco E2 T6, `menu-sio` `0c85363` por USB (2026-12-08)

Autorizado por el responsable («Sí, flashea»). Paquete de la CI manual 47991192388 (rama `feat/panel-web-e2`),
artefacto 16135849403, digest `ce23d787…186e` igual al de la CI; `firmware_package.py verify`: todas las
comprobaciones OK. `write_flash` 3/3 y `verify_flash` 3/3 por COM3 a 115200, sin `erase_flash`, NVS sin tocar.

## Presupuesto (plan §3, frente a E1 `3e42a46`)

| `menu-sio` | E1 `3e42a46` | E2 `0c85363` | Diferencia | Tope |
|---|---|---|---|---|
| Imagen (`retrobridge.bin`) | 1 275 296 | 1 299 456 | +24 160 | +24 576 (antes +16 384; aceptado por el responsable el 2026-12-08): OK |
| DRAM estática | 117 059 | 117 107 | +48 | ≤ +1 024: OK |
| IRAM | 119 267 | 119 267 | +0 | +0: OK |

Por componente: `rb_diag_log` +16 317 (`.rodata` +10 422, la página; código +5 895), `main` +3 041,
`rb_menu` +2 699. `menu-sio-cinta` (artefacto 16137625528, sin flashear): 1 299 840 B, +24 128 frente a 1 275 712; DRAM 117 107, IRAM 119 267. El responsable aceptó subir el tope a +24 KiB («Aceptar +24 KiB», 2026-12-08).

## Memoria en la placa

| Lectura | `internal` | `min8` | Tope |
|---|---|---|---|
| Reinicio, `mem` a los 12 s | 70 175 | 1 944 136 | — (aún arrancando) |
| Reinicio, `mem` a los 25 s (igual que E1) | 74 719 | 1 942 468 | ≥ 74 000 / ≥ 1 920 000: OK |
| Con `retrobridge-diag-escritura.txt` (`actions on`), reinicio, 25 s | 74 503 | 1 941 440 | ≥ 74 000 / ≥ 1 920 000: OK |
| Tras el recorrido UI-1 del responsable, sin reiniciar | 74 471 | 1 939 696 | ≥ 73 000 / ≥ 1 920 000: OK |

- Panics 0. Motivo de arranque «OtherWatchdog» tras el reinicio por RTS, igual que en E1.
- `diag web: actions off (no /sd/retrobridge-diag-escritura.txt)`: sin archivo de escritura, acciones apagadas.
- 65XE apagado al arrancar (`65XE off at 368 ms`).

## Pendiente de T6

- UI-1 en la placa: recorrido hecho por el responsable (2026-12-08); su resultado y las líneas `web_op`, pendientes de su informe.
- Pila HTTP libre mínima: 3 236 B (≥ 1 024: OK), del registro exportado por el responsable (261 s encendida, panics 0, descartadas 0, tarea SIO máx 1 125 µs, cerrojo retenido máx 88 µs).
- Ese registro (261 s) no tiene ninguna línea `web_op`: aún no se había enviado ninguna orden.
- Segundo registro del responsable (434 s, 05:29:54Z): `web_op ticket=<boot>.1 op=mount drive=1 result=done` (378,9 s) y
  `web_op ticket=<boot>.2 op=mount drive=2 result=done` (424,7 s, `menu_mount D2=mounted`); memoria de unidades guardada
  tras cada una (versiones 1 y 2). Las líneas no llevan ruta ni token. Pila HTTP libre mínima 3 188 B; panics 0;
  descartadas 0. 65XE apagado durante las órdenes.
- Tercer registro (790 s, 05:35:50Z): `web_op ticket=<boot>.3 op=unmount drive=2 result=done` (784,4 s, `menu_mount D2=empty`,
  memoria versión 3). No hay línea `op=menu`. El montaje web en D1 no escribió `menu_mount D1=…` (D2 sí): por revisar si
  D1 siguió sirviendo el menú con el 65XE apagado. `.cas` en `C:`: «no se reproduce en este paquete», correcto en `menu-sio`.

## `c1ddb53` (textos de D1), 2026-12-08

Defecto visto en la placa: montar en D1 mientras sirve el menú solo asigna la imagen (arranca con A en el menú), pero
la tarjeta D1 decía solo «Menú RetroBridge» y la confirmación decía que D1 deja el menú. Corregido en `c1ddb53`.
Autorizado por el responsable («Sí, flashea»). CI manual 47996010804, artefacto 16139796132, digest `dddb724f…0b902`
igual al de la CI; `verify` OK. `write_flash` 3/3 y `verify_flash` 3/3 por COM3, sin `erase_flash`.

- Imagen 1 299 504 B: +24 208 frente a E1 (tope +24 576). DRAM 117 107, IRAM 119 267.
- Arranque: `App version c1ddb53`, panics 0, `actions on`. `mem` a los 25 s: `internal` 74 503, `min8` 1 939 680.
- Aviso `fase drive-memory lenta, 68 ms` en este arranque (antes 67 ms sin aviso); no es de este cambio.
- Visto por el responsable en la placa (captura del panel): D1 «Menú RetroBridge · arranca Congo Bongo.atr con A»; la
  imagen asignada sobrevivió al reinicio (memoria de unidades).

## Aceptación

T6 aceptado por el responsable el 2026-12-08 («Acepto T6»), con `c1ddb53` en la placa.
