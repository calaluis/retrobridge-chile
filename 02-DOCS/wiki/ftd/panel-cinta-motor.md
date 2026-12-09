---
author: Calaluis
branch: claude/panel-cinta-motor-570456
status: done
---
# Panel web: Rebobinar y Expulsar C: sólo con el MOTOR apagado

## Intent

El responsable pide (2026-12-08) que Rebobinar y Expulsar la cinta C: desde la página Unidades no dependan de la
compuerta de E2 (`AtariStateTracker`). El único requisito es el MOTOR del SIO apagado (GPIO36, sólo lectura, M3a).
Con un programa corriendo y el MOTOR apagado, las dos órdenes funcionan; con el MOTOR encendido se rechazan.

## Scope

Dentro:
- `ControlOps::start` (RewindTape desde el buzón): sin consultar la compuerta; sólo el MOTOR. La casetera lo vuelve
  a leer en su tarea al rebobinar (CA3, sin cambio).
- `MenuController::startWeb` (EjectTape): sin compuerta ni comprobación de la vista del menú. Siguen los rechazos por
  trabajo en curso y por C: vacía. `ControlOps` rechaza con el MOTOR encendido (`tape_in_use`, sin cambio).
- Página: los botones de C: dependen de `t.motor`; con el MOTOR encendido muestran «MOTOR encendido: rebobinar y
  expulsar esperan a que se apague.» Los avisos de la compuerta dicen que montar y desmontar siguen en pausa.

Fuera: montar cinta, D1–D8 y «Volver al menú» (siguen con la compuerta de E2); puertas H4/M3a/DATA-IN; GPIO nuevo;
IRAM (+0).

## Riesgos aceptados por el responsable

1. Rebobinar con el MOTOR apagado a mitad de una carga en varias partes: la próxima parte lee desde el inicio.
2. Expulsar mientras un programa espera la cinta: al encender el MOTOR, silencio; DATA IN vuelve al disco por la
   regla 3, que ya existe.
3. Carrera al expulsar: ver «Paso 4».

## Paso 4 (descartado por el responsable el 2026-12-08)

Se aprobó que la casetera vuelva a leer el MOTOR al expulsar. Al implementarlo se vio que no cierra la carrera:
el SIO task borra C: del deck (`CasTapeDeck::eject`, `loaded_`) en el mismo paso, y el árbitro de DATA IN suelta la
línea en ese mismo bucle (`tapeOnC` falso, regla 3). Un «motor on» de la casetera llegaría después y dejaría la
casetera con la cinta y el menú con C: vacía. La lectura del MOTOR y la expulsión ya ocurren en el mismo paso del
SIO task (`serve` lee el MOTOR justo antes); la ventana es la duración de `serve`, microsegundos. El responsable
lo descarta (2026-12-08): la casetera no relee el MOTOR al expulsar.

## Checklist

- [x] RED: `test_the_web_rewinds_and_ejects_c_with_the_motor_off_while_a_program_runs` falla (AtariBusy en vez de
  `tape_in_use` con el MOTOR encendido).
- [x] GREEN: 128/128 pruebas de host.
- [x] Pruebas de la decisión anterior reescritas: `test_the_mailbox_rewind_asks_only_the_motor`;
  `test_an_order_after_an_unsampled_power_on_is_refused` comprueba la compuerta que siguen usando discos y montar cinta.
- [x] Mutantes: volver a comprobar la vista al expulsar, o la compuerta al expulsar: la prueba nueva falla.
- [x] `node --check` del JavaScript de las dos páginas: OK.
- [x] Tamaños en la CI: dentro del tope de +26 KiB sobre E1 (ver Evidence).
- [x] CI verde (runs 48208033346 y 48208007003).
- [x] Grabado `67137c4` (artefacto 16239224306, digest `635a8d32…0a6f0` igual al de la CI; `verify` OK, SHA256SUMS
  OK; `write_flash` y `verify_flash` 3/3 por COM3 a 115200, sin `erase_flash`), autorizado por el responsable con SIO
  desconectado y Atari apagado.
- [x] Banco (`67137c4`, 2026-12-08), visto por el responsable: «Todo bien». Pasos: MOTOR encendido en la carga, botones
  de C: desactivados con aviso; programa corriendo y MOTOR apagado, Rebobinar hecho y Expulsar deja C: vacía; montar en
  D2 sigue en pausa por la compuerta.

## Evidence

Tamaños (`retrobridge.bin`, trabajos Firmware package del PR #145):

| Paquete | Tope (E1 + 26 624) | Medido | Frente a `f92edd5` | Margen |
|---|---|---|---|---|
| `menu-sio` | 1 301 920 B | 1 301 616 B | +192 B | 304 B |
| `menu-sio-cinta` | 1 302 336 B | 1 302 016 B | +208 B | 320 B |

## Next step

Fusión del PR #145 por el responsable. La placa corre `67137c4`.
