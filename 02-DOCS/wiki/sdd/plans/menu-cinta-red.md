---
type: plan
title: Plan — Montar en C: un .cas de una carpeta TNFS
description: CÓMO se trae a PSRAM un .cas de TNFS y se pone en C: sin tocar puertas, DATA IN ni el formato de la NVS (Issue #132, CA3).
tags: [sdd, plan, firmware, menu, cassette, tnfs]
timestamp: 2026-12-02T00:00:00Z
topic: sdd
slug: menu-cinta-red
branch: feat/cinta-por-red
status: approved
---

# Plan — Montar en C: un .cas de una carpeta TNFS

> Spec: [menu-cinta-red](../specs/menu-cinta-red.md) (aprobada 2026-12-02). Plan aprobado por el responsable el 2026-12-02. Rama `feat/cinta-por-red` desde `e48a799`.

## 1. Idea

La cinta de red sigue el camino de un disco de red hasta la memoria y el de una cinta local desde ahí:

1. El menú pide al cargador TNFS la cinta con un tope de 512 KB (`startTape`).
2. El cargador la deja entera en un hueco del `MemoryImageStore` (PSRAM en el ESP32), como un `.atr`.
3. El menú pide a la casetera `mount *tnfs*<n>`, el nombre reservado de ese hueco. `CasTapeDeck` no cambia.
4. En la casetera, un `RoutedTapeFiles` manda los nombres `*tnfs*` a un `StoreTapeFiles` (lee el hueco) y el
   resto a la microSD (`StdioTapeFiles`, sin cambios). `CasIndex` valida la cinta igual que una local.
5. Con `Ready`, `C:` muestra el nombre de la carpeta TNFS. La NVS guarda `C:` vacía.

Nada de esto toca las puertas (`gatesOpen()`), el préstamo de DATA IN ni el motor: una cinta de red es,
para la casetera, una `TapeSource` más.

## 2. Contratos

- **`MenuLoader::startTape(source, path, length)`** (nuevo). Como `startFetch`, solo fuentes 2..8, con tope
  `kMaxTapeBytes = 524288`. Si el tamaño que anuncia el servidor supera el tope, el cargador no reserva y da
  `LoaderError::DemasiadoGrande` (valor añadido al final del enum). Fuente 1: `NoSePudoAbrir`.
- **`MemoryImageStore::kSlots`: 9 → 10.** 8 unidades + la cinta en `C:` + la que llega (disco o cinta). Los nombres
  `*tnfs*0`..`*tnfs*9` siguen siendo de un dígito.
- **`rb::cassette::RoutedTapeFiles(local, net, prefix)`** (nuevo, `rb_cassette`). `open` elige por prefijo; `close`
  devuelve cada fuente a quien la abrió.
- **`rb::host::StoreTapeFiles(MemoryImageStore&)`** (nuevo, `main/store_tape_files.hpp`: une `rb_menu` y `rb_cassette`, que ADR-002 no deja incluirse entre sí). `open("*tnfs*<n>")` abre el hueco (lo marca
  abierto: el cargador no lo libera) y lo envuelve en una de 3 `TapeSource` fijas, sin reservar. `close` cierra el hueco.
- **`CassetteService::netTapes(TapeFiles&)`** (nuevo, antes de `start()`): la casetera abre con el enrutador.
- **`MenuController`**: `Job::NetTape`; huecos `tapeSlot_` (cinta en `C:`) y `tapeIncomingSlot_` (la que llega).

## 3. Flujo en el menú

- Carpeta TNFS, `.cas`, C: sin casetera « CASETERA NO DISPONIBLE»; si no, `startJob(Job::NetTape)` con el
  nombre visible y porcentaje como un disco.
- Imagen recibida: `tape_->mount("*tnfs*<n>")`. Ocupada: libera el hueco y dice « CASETERA OCUPADA, REPITE EN UN RATO».
  Si no, `job_ = Job::Tape` como una cinta local.
- `tapeDone(Ready)`: libera el hueco de la cinta anterior (si era de red), adopta el nuevo, `changed()`.
  Otro resultado: libera el hueco nuevo; `C:` sigue igual.
- Esc o Break durante la carga: cancela; el hueco nuevo se libera. Durante `Job::Tape`, además `tape_->cancel()`
  (la casetera vuelve a poner la anterior, cuyo hueco sigue vivo).
- Expulsar o poner una cinta local encima: libera el hueco de red.
- `saveMemory`: si la cinta es de red, `setTape("")`.
- Un número de unidad con un `.cas` de red: « UNA CINTA VA EN C: (ELIGELA Y PULSA C)», nada se trae.
- Error del cargador: `DemasiadoGrande` → « CINTA DEMASIADO GRANDE»; el resto, los textos TNFS de siempre.

Liberar = `loader_->recycle(slot)`: si la casetera aún tiene el hueco abierto, el cargador reintenta después.

## 4. Pruebas (host, TDD)

- `test_tnfs_loader`: `startTape` trae una cinta bajo el tope; una sobre el tope da `DemasiadoGrande` sin reservar.
- `test_routed_tape_files` (nuevo): el prefijo va a `net`, el resto a `local`; `close` vuelve al que abrió.
- `test_store_tape_files` (nuevo): lee los bytes del hueco; un hueco libre da `nullptr`; un hueco abierto no se libera.
- `test_memory_image_store`: `kSlots` es 10.
- `test_menu_cinta`: CA3.1–CA3.7 con el `FakeTapeDeck` y el servidor TNFS falso del `Rig`; sustituye
  `test_a_tnfs_tape_is_listed_but_not_mounted`.
- `ctest` completo en verde.

## 5. Riesgos

- **PSRAM**: hasta 512 KB más mientras se cambia de cinta (dos cintas vivas). Mitigación: tope; un fallo de reserva
  da « ERROR: NO SE PUDO ABRIR» como hoy con un disco.
- **Cableado ESP32** (`main/menu_sio.cpp`, `CassetteService`): no se prueba en el host. Lo compila el CI de ESP-IDF,
  que necesita push (autorización aparte).
- **Paquete sin casetera o sin microSD**: no hay deck, el menú dice « CASETERA NO DISPONIBLE». Sin cambios.

## 6. Tareas

| # | Tarea | CA | Riesgo | Hecho cuando | Depende | Paralela |
|---|-------|----|--------|--------------|---------|----------|
| T1 | `startTape` y tope en `TnfsLoader` | CA3.5 | 1 | pruebas de `test_tnfs_loader` en verde | — | sí |
| T2 | `RoutedTapeFiles` | CA3.1 | 1 | `test_routed_tape_files` en verde | — | sí |
| T3 | `StoreTapeFiles` y `kSlots` 10 | CA3.1 | 1 | `test_store_tape_files` y `test_memory_image_store` en verde | — | sí |
| T4 | Menú: `Job::NetTape`, huecos, textos, NVS | CA3.1–3.8 | 2 | pruebas nuevas de `test_menu_cinta` en verde | T1 | no |
| T5 | Cableado ESP32 (`CassetteService::netTapes`, `menu_sio`) | CA3.1, CA3.9 | 2 | revisión de código; CI ESP-IDF tras autorización | T2, T3 | no |
| T6 | `ctest` completo y evidencia en la FTD | todos | 0 | `ctest` 100 % y FTD actualizada | T1–T5 | no |

## 7. Analyze (cruce spec ↔ plan ↔ tareas)

- Cobertura: CA3.1–CA3.8 tienen prueba de host; CA3.9 es del 65XE y queda pendiente de autorización de flash.
- Puertas M3a/H4 y DATA IN: ninguna tarea las toca. `gatesOpen()` decide el mensaje igual que con una cinta local.
- NVS: sin cambio de formato; CA3.7 lo prueba con `setTape("")`.
- Sin contradicciones encontradas. Deriva: `kSlots` 9 → 10 no está en el spec; es un detalle de CÓMO, necesario para
  no quitar un hueco a los discos.
