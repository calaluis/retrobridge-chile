---
author: Calaluis
branch: fix/tnfs-stat-mudo
status: in-review
---
# Un STAT sin respuesta ya no vacía ni anula el listado TNFS (#132, CA2)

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
- [ ] `ctest` con `-DRB_SANITIZE=ON` (lo corre la CI): no ejecutado aquí.
- [ ] Compilación del firmware con ESP-IDF: no ejecutada. La línea `menu_open` usa formato fijo más añadido para no disparar `-Werror=format` en GCC.
- [ ] CA2 en el 65XE con la placa FN32ROV-1.3-Q24: requiere autorización de flash.
- [ ] CA4 (International Karate, otros formatos TNFS) en hardware: no ejecutado.

## Siguiente paso

Revisión del responsable. Commit, PR y flash solo con autorización expresa.
