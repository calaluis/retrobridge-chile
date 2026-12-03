---
author: Calaluis
branch: fix/tnfs-stat-mudo
status: in-review
---
# Listado TNFS: un STAT sin respuesta no lo anula y los .cas se muestran (#132, CA2 y CA1)

## Intent

Al abrir una carpeta TNFS, un STAT sin respuesta abortaba todo el listado con «ERROR: SERVIDOR NO RESPONDE». Ahora esa entrada se omite y el resto se muestra. Alcance aprobado por el responsable: solo CA2.

## Evidencia de partida (origin/main 0a3a565)

- `tnfs_loader.cpp`, `list()`: cualquier STAT distinto de Ok, NotOpened o Cancelled ponía `NoResponde` y salía. Contrato probado a propósito en `test_tnfs_loader.cpp`.
- Cliente: 3 intentos de 2 s por STAT (`kAttempts`, `kDefaultWaitUs`). Un STAT mudo cuesta 6 s.
- `tnfs_folder.cpp`, `kept()`: las carpetas TNFS solo muestran carpetas, `.atr` y `.xex`. Una carpeta con solo `.cas` sale «CARPETA VACIA» aunque todo responda. Es diseño de menu-cinta (`menu_catalog.hpp`: «TNFS folders list no tapes»). Fuera de este alcance.
- Nombres del log (espacios, paréntesis, corchetes, unos 60 B): el cliente no escapa nada y el límite es 255 B. Los fallos caen en entradas distintas en cada intento. No hay indicio de causa por nombre.
- Causa de la pérdida del STAT: no demostrada. El log no trae el SHA del firmware. Los avisos «fase step lenta» de unos 700 ms sugieren contención, sin prueba.

## Scope

- `tnfs_loader.cpp`: un STAT sin respuesta (o mal formado) omite la entrada y suma `LoaderStatus::unanswered`. Dos seguidos dan el error de siempre. Si al final no queda ninguna entrada y hubo alguno sin respuesta, también es error: nunca «CARPETA VACIA» por un STAT mudo.
- `menu_loader.hpp`: campo `unanswered` en `LoaderStatus`.
- `menu_controller.cpp`: la línea `menu_open` añade `unanswered=N` cuando N > 0 (búfer +32 B). Sin texto nuevo en pantalla.

## Fuera de alcance

- CA1 y CA3: listar y montar `.cas` desde TNFS. Feature nueva (ruta TNFS → reproductor en C:).
- Causa raíz de la pérdida del STAT en el 65XE.
- Flash, pruebas físicas, PR.

## Checklist

- [x] RED `test_one_mute_stat_keeps_the_other_entries`: falla por aserción (sale Error en lugar de Folder).
- [x] RED `test_a_mute_stat_leaves_one_entry_out_and_the_log_says_so`: falla solo la línea de registro.
- [x] GREEN de ambas, más `test_two_mute_stats_in_a_row_fail_the_listing` y `test_a_mute_stat_never_gives_an_empty_folder`.
- [x] Mutación: quitar la guarda de carpeta vacía hace fallar `test_a_mute_stat_never_gives_an_empty_folder`.
- [x] Regresión host: `ctest` 117 de 117 (MinGW ucrt64, Ninja, sin sanitizadores).
- [x] `ctest` con ASan/UBSan: CI 47015060073 en verde.
- [x] Compilación del firmware con ESP-IDF: CI 47015060073 en verde. La línea `menu_open` usa formato fijo más añadido para no disparar `-Werror=format` en GCC.
- [ ] CA2 en el 65XE con la placa FN32ROV-1.3-Q24: requiere autorización de flash.
- [ ] CA4 (International Karate, otros formatos TNFS) en hardware: no ejecutado.

## Instalación en la placa (2026-12-02, autorizada por el responsable)

- CI: push 47015060073 (host ASan/UBSan y ESP-IDF en verde); manual 47015795698 sin PR, paquete `menu-sio-cinta` de `f8861b5`.
- Zip `7a2fe9cc…1896f2`, igual al digest del artefacto; `sha256sum -c SHA256SUMS` y `firmware_package.py verify`: OK.
- `esptool.py` 4.5.1 (PlatformIO, lanzado desde MSYS2), COM3, 65XE apagado y SIO desconectado. `write_flash` 3/3 «Hash of data verified»; `verify_flash` 3/3 «digest matched». NVS sin tocar.
- Copia y registros: `D:\GitHub\Respaldos\FujiNet-RB-menu-sio-cinta-f8861b5\`.

## Prueba en el 65XE con f8861b5 (2026-12-02, responsable)

- Fuente 2 → `/Juegos_Calaluis/Roms_CAS` (457 `.cas`, 0 carpetas, según la web del servidor): el listado termina y muestra «CARPETA VACIA», sin «ERROR: SERVIDOR NO RESPONDE». Sin registro exportado: no se sabe si hubo STAT omitidos.
- El responsable aclara que lo pedido era ver el contenido de la carpeta (CA1).

## Ampliación: listar los .cas por TNFS (CA1, sin montaje)

Decisión del responsable (2026-12-02): listar ya; montar en C: desde la red queda para ASDD (la casetera solo monta nombres de la microSD, `tape_deck.hpp`).

- `tnfs_folder.cpp`, `kept()`: acepta `.cas` además de carpetas, `.atr` y `.xex`.
- `menu_controller.cpp`, `onFolderPick()`: con un `.cas` de red, C o un número de unidad dicen « CINTA POR RED: AUN NO SE PUEDE MONTAR», no traen ni montan nada y registran `menu_select ... refused: a network tape cannot be mounted yet`.
- `menu_catalog.hpp`: comentario actualizado.
- [x] RED `test_cas_files_are_listed_with_the_atr_files` (esperado 3, fue 1) y `test_a_tnfs_tape_is_listed_but_not_mounted` (por aserción).
- [x] GREEN y regresión host: `ctest` 117 de 117.
- [x] CI manual 47018279057 sobre `71a2c5d` en verde (ASan/UBSan, ESP-IDF, paquetes).
- [x] Instalación (2026-12-02, autorizada): zip `488f081b…c8dafb` igual al digest; `SHA256SUMS` 18/18 y `firmware_package.py verify` OK; COM3, 65XE apagado y SIO desconectado; `write_flash` 3/3 y `verify_flash` 3/3; NVS sin tocar. Copia en `Respaldos\FujiNet-RB-menu-sio-cinta-71a2c5d\`.
- [x] Prueba en el 65XE con `71a2c5d` (2026-12-02, responsable): ROMS_CAS muestra la lista de `.cas` (CA1). Montar uno en C: no es posible, como se decidió; el aviso exacto y el total «MOSTRANDO 20 DE n» no se registraron.
- [x] CA3 (montar en C: un `.cas` traído por TNFS): carril ASDD `menu-cinta-red` (spec, plan y progreso en `02-DOCS/wiki/sdd/`), rama `feat/cinta-por-red`; host en verde; 65XE con `1dc7978`: carga y corre (2026-12-03).

## Siguiente paso

Revisión del responsable. Commit, PR y flash solo con autorización expresa.
