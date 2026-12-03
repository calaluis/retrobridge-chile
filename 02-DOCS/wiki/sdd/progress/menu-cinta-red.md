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
| CA3.9 | pendiente: 65XE, requiere autorización de flash |

Además: `test_the_slot_of_a_tnfs_tape_is_freed_when_it_leaves_c` (cambio, rechazo, expulsión y cinta local encima),
`test_no_cassette_refuses_a_tnfs_tape`, `test_a_disk_over_512_kb_is_still_brought`, `test_a_tape_of_source_1_is_refused`.

## Puertas y línea compartida

Sin cambios en `gatesOpen()`, en el préstamo de DATA IN (#126, #131) ni en MOTOR. Una cinta de red es, para la
casetera, otra `TapeSource`: juega solo en las mismas condiciones que una de la microSD.

## Pendiente

- CA3.9 en el 65XE con la placa FN32ROV-1.3-Q24: requiere autorización de flash y prueba física.
- Revisión del responsable.
