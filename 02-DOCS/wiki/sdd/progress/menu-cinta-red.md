---
type: progress
title: Progreso — Montar en C: un .cas de una carpeta TNFS
description: Evidencia de la implementación de menu-cinta-red (Issue #132, CA3) en el host.
tags: [sdd, progress, firmware, menu, cassette, tnfs]
timestamp: 2026-12-03T00:00:00Z
topic: sdd
slug: menu-cinta-red
branch: feat/cinta-por-red
status: in-progress
---

# Progreso — menu-cinta-red (Issue #132, CA3)

> Spec y plan aprobados por el responsable el 2026-12-02. Rama `feat/cinta-por-red` desde `e48a799`.

## Tareas

- [x] T1 `TnfsLoader::startTape`, tope de 512 KB (`kMaxTapeBytes`), `LoaderError::DemasiadoGrande`, fuente 1 rechazada.
- [x] T2 `RoutedTapeFiles` (`rb_cassette`, solo cabecera).
- [x] T3 `StoreTapeFiles` (`main/store_tape_files.hpp`, solo cabecera) y `MemoryImageStore::kSlots` 9 → 10.
- [x] T4 Menú: `Job::NetTape`, huecos `tapeSlot_` y `tapeIncomingSlot_`, textos, NVS con `C:` vacía para una cinta de red.
- [x] T5 Cableado ESP32: `CassetteService::netTapes()`, `g_netTapes` en `main/menu_sio.cpp`. **Sin compilar con ESP-IDF**: lo hace el CI tras un push autorizado.
- [x] T6 `ctest` completo y esta evidencia.

## Evidencia (host, MSYS2 ucrt64, Ninja, sin sanitizadores, `build/cinta-red`)

- **ROJO** (stubs que compilan, fallo por aserción): `test_tnfs_loader` 2, `test_routed_tape_files` 3,
  `test_store_tape_files` 5, `test_memory_image_store` 1 (esperado 10, fue 9), `test_menu_cinta` 11
  (el menú aún decía « CINTA POR RED: AUN NO SE PUEDE MONTAR»).
- **VERDE**: las cinco pruebas en verde; `ctest -j4` **119 de 119** (antes 117: dos ejecutables nuevos).
- Un fallo encontrado en VERDE: tras traer la cinta, el menú respondía «mostrar» y el 6502 dejaba de sondear
  a la casetera. Corregido: responde «esperar» mientras la casetera la lee.
- **Mutaciones**: sin tope (`sink.limit = 0`) fallan `test_a_tape_over_512_kb_is_refused_without_memory` y
  `test_a_tnfs_tape_over_512_kb_is_refused`; guardar el nombre de red en la NVS hace fallar
  `test_a_tnfs_tape_is_saved_as_an_empty_c`. Código restaurado después.

## Controles por tarea (verify, modo por tarea, 2026-12-03, sobre `e48a799` + cambios sin commit)

- **Pruebas**: `ctest -j4` fresco tras restaurar las mutaciones: 119 de 119.
- **Compilación**: host GCC con `-Wall -Wextra -Werror`: OK. **ESP-IDF: no ejecutado** (HERRAMIENTA-AUSENTE en local; lo hace el CI tras push autorizado). Cubre `main/menu_sio.cpp` y `rb_esp_cassette`, que el host no compila.
- **Sanitizadores ASan/UBSan: no ejecutados** (los corre el CI).
- **Seguridad**: entrada no confiable = tamaño que anuncia el servidor TNFS; acotado por `kMaxTapeBytes` antes de reservar (`test_a_tape_over_512_kb_is_refused_without_memory`). Nombres `*tnfs*<n>`: un dígito, validado por `parseTnfsLocation`.
- **Trazabilidad**: cada comportamiento nuevo tiene un CA (tabla siguiente).

## CI

- Push autorizado de `3153ab5`: CI 47155176353. **ESP-IDF build (esp32): verde.** Fallaron dos trabajos:
  - Capas (ADR-002): `StoreTapeFiles` en `rb_menu` incluía `rb/cassette/...`, de una capa superior. Movido a
    `main/store_tape_files.hpp` (precedente: `test_tape_gates` incluye `main/`). `tools/check_layering.py`: OK en local.
  - Host ASan/UBSan (GCC de Linux, `-Werror=format-truncation`): `test_menu_cinta.cpp` copiaba `deck.last` (160 B)
    a un búfer de 16 B. Búfer igualado. No lo detectó el GCC local.
  - Tras la corrección: `ctest -j4` local 119 de 119.
- Push autorizado de `9ff779f`: CI 47156988952 **en verde**: host ASan/UBSan, capas y avisos de terceros, ESP-IDF (esp32).
  Los paquetes de firmware se omiten en un push; se generan con una ejecución manual.

## Paquete, flash y prueba en el 65XE (2026-12-03, autorizados por el responsable)

- CI manual 47159093303 sobre `72e3df1`: todo en verde. Zip `4504f7c6…a289eea` igual al digest; `SHA256SUMS` 18/18;
  `firmware_package.py verify` OK. La restricción a la Q24 es documental (nombre, LEEME, aceptación de riesgo):
  el binario usa el perfil genérico `FUJINET_ATARI_V1X`.
- Flash por COM3 (esptool 4.5.1), 65XE apagado y SIO desconectado: `write_flash` 3/3 y `verify_flash` 3/3; NVS sin tocar.
  Copia y registros: `Respaldos\FujiNet-RB-menu-sio-cinta-72e3df1\`. Respaldo previo `…-71a2c5d\` intacto.
- **CA3.9: FALLA.** Tras elegir un `.cas` de `Roms_CAS` y pulsar C, el menú queda en « GUARDANDO» y no vuelve;
  solo sale con BREAK. No se llegó a cargar el juego. Sin registro del ESP32: causa no demostrada.
- Registro COM3 (repetición, `Respaldos\…-72e3df1\serial-ca39.log`, solo lectura, sin reinicio): `menu_fetch … Bruce Lee
  (1984)(Datasoft)(US).cas bytes=35996 slot=1 tape=1` y, 1,3 s después, `drive memory version 2 saved in 73 ms`.
  La cinta llegó, la casetera dijo Ready y la NVS se guardó. Después, ninguna orden SIO: el 6502 dejó de sondear.
- **Causa** (`menu_controller.cpp:1087`): mientras guarda, `render` cambia Show por Wait **solo con `view_ == View::Main`**.
  Un disco de red vuelve a Main en `place()`; la cinta de red se queda en `View::Folder`. El 6502 recibe Show con
  « GUARDANDO» y espera una tecla; la pantalla no se actualiza aunque el guardado terminó. Además, « CINTA EN C:,
  ENCIENDE CON START» (32) + « GUARDANDO» (10) pasa de 40 columnas y el estado reemplaza el mensaje.
- Hueco de prueba: las pruebas de red de `test_menu_cinta` no activan el modo persistente (sin `restoreWith`), salvo
  la de NVS, que no mira la acción ni el mensaje.
- Corrección (autorizada 2026-12-03): en `tapeDone(Ready)`, una cinta de red vuelve a `View::Main`, como un disco de red.
  - ROJO: `test_a_tnfs_tape_on_c_waits_for_the_save_on_the_main_screen` (modo persistente) falló por aserción:
    layout 1 (lista) en lugar de 0 (principal).
  - VERDE: esa prueba y `ctest -j4` 119 de 119. Cuatro pruebas de red ajustadas: el mensaje va ahora en la pantalla
    principal, y para elegir otra cinta hay que volver a entrar en la carpeta.
  - Mutación: quitar el cambio de vista hace fallar 3 pruebas. Código restaurado.
  - CI 47169504733 en verde sobre `1dc7978`.
- **CA3.9 con `1dc7978`: PASA** (2026-12-03). Paquete `menu-sio-cinta` (CI manual 47170875875), zip
  sha256 `7383572a15d1b60b9cdbbe02fa0ce26f0f081bed5928f704a8eb6202280b6e84` igual al digest, SHA256SUMS 18 de 18,
  `firmware_package.py verify` OK. Flash por COM3 en FN32ROV-1.3-Q24: escritura 3/3, verificación 3/3, NVS intacta.
  Respaldo `71a2c5d` conservado. El responsable: «Cargó y corre».
  - Registro COM3 (`Respaldos/FujiNet-RB-menu-sio-cinta-1dc7978/serial-ca39.log`, sin datos de red):
    `menu_fetch source=2 path=/Juegos_Calaluis/Roms_CAS/Bruce Lee (1984)(Datasoft)(US).cas bytes=35996 slot=0 tape=1`;
    `drive memory version 1 saved in 73 ms`; `menu_mount D1=empty (tape boot)`;
    `DATA IN diag: toma confirmada tras 23 ms`, `MOTOR on`.

## Correspondencia criterio → prueba

| CA | Prueba |
|----|--------|
| CA3.1 | `test_c_puts_a_tnfs_tape_on_c`, `test_a_tnfs_tape_without_the_gates_mounts_with_a_warning`, `test_a_tape_comes_whole_into_a_slot`, `test_routed_tape_files`, `test_store_tape_files` |
| CA3.2 | `test_esc_while_the_cassette_reads_a_tnfs_tape_frees_its_slot` (cancelar la traída usa el camino de siempre del cargador) |
| CA3.3 | `test_a_tnfs_tape_that_cannot_be_brought_leaves_c_as_it_was` |
| CA3.4 | `test_a_tnfs_tape_the_cassette_refuses_frees_its_slot`, `test_a_busy_cassette_frees_the_tnfs_tape` |
| CA3.5 | `test_a_tape_over_512_kb_is_refused_without_memory`, `test_a_tnfs_tape_over_512_kb_is_refused` |
| CA3.6 | `test_a_drive_number_refuses_a_tnfs_tape` |
| CA3.7 | `test_a_tnfs_tape_is_saved_as_an_empty_c` |
| CA3.8 | resto de `test_menu_cinta` y `test_cas_tape_deck` sin cambios, en verde |
| CA3.9 | 65XE con `1dc7978`: pasa (Bruce Lee por TNFS, carga y corre) |

Además: `test_the_slot_of_a_tnfs_tape_is_freed_when_it_leaves_c` (cambio, rechazo, expulsión y cinta local encima),
`test_no_cassette_refuses_a_tnfs_tape`, `test_a_disk_over_512_kb_is_still_brought`, `test_a_tape_of_source_1_is_refused`.

## Puertas y línea compartida

Sin cambios en `gatesOpen()`, en el préstamo de DATA IN (#126, #131) ni en MOTOR. Una cinta de red es, para la
casetera, otra `TapeSource`: juega solo en las mismas condiciones que una de la microSD.

## Pendiente

- Revisión del responsable.
