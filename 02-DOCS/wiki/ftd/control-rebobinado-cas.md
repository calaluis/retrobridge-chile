---
author: Calaluis
branch: feat/rebobinado-cas
status: done
---
# Rebobinar la cinta de `C:` desde el menú (control-rebobinado-cas, T6)

## Intent

Evidencia de cierre de T0–T5 de la spec `control-rebobinado-cas` antes de la prueba en el 65XE (T7).
Spec: `02-DOCS/wiki/sdd/specs/control-rebobinado-cas.md`. Plan: `02-DOCS/wiki/sdd/plans/control-rebobinado-cas.md`.
PR #136.

## Scope

Dentro: la tecla `R` en el menú (menu-sio-cinta), la capa común de operaciones (`ControlOps`), el ButtonA y la
consola `menu` a través de esa capa, la versión del firmware igual al commit (revisión del PR #136, H2).

Fuera: flashear, COM3, el 65XE (T7), puertas H4/M3a/DATA-IN, GPIO, NVS, la cola FreeRTOS (aplazada a E2).

## Checklist

- [x] T0–T5 y H1 con prueba roja antes del código — prueba: commits `1fa8eb6`…`50cd821` en `feat/rebobinado-cas`.
- [x] `ctest` 100 % — prueba: local `build/host-t0`, 120/120 en `4decf82`; CI «Host tests (ASan/UBSan)» success.
- [x] Pruebas de `tools` — prueba: local, 358 OK en `4decf82`.
- [x] `firmware_package.py verify` de ambos paquetes — prueba: CI run 47730045611 sobre `4decf82`:
  - menu-sio: `RESULTADO: todas las comprobaciones OK`; `CONFIG_RB_MENU_SIO_TAPE_OUTPUT=no`;
    `esp_app_desc='4decf82'` = commit fijado.
  - menu-sio-cinta: `RESULTADO: todas las comprobaciones OK`; `CONFIG_RB_MENU_SIO_TAPE_OUTPUT=y`;
    `esp_app_desc='4decf82'` = commit fijado.
  - bench-c8a: `RESULTADO: todas las comprobaciones OK` (sin cambios de puertas).
- [x] CA5 (menu-sio sin `R`) — prueba: `test_a_deck_without_the_rewind_capability_shows_no_r` (test_menu_cinta).
- [x] v1.0.0 protegida — prueba: ButtonA/consola nunca esperan a un rebobinado (`ReturnToMenu` nunca Busy, T5);
  `menu_program.inc` solo +5 líneas (fila de pie con `R`); `kMenuBlock` sin cambios.
- [x] T7 P1 (apagar no rebobina) — prueba: `docs/mediciones/rebobinado-cas-t7-2026-12-06.md`, 346/347 tras apagar.
- [x] T7 CA1, rebobinado — prueba: `docs/mediciones/rebobinado-cas-t7-2026-12-06.md`, 11/347 → `R` → ` C: REBOBINADA` y 1/347.
- [x] Segunda carga sin reiniciar — causa: baud de UART2 compartido sin restaurar tras el disco (desde `1f5ee49`); arreglo `02cef36` con prueba RED→GREEN; en el 65XE, carga completa, `R`, segunda carga completa (el responsable, 2026-12-07). No cierra #126.
- [x] T7 CA1 completo con `02cef36` — `.cas` corto: corte a mitad (consola: `65XE off`, `cuts 1` por MOTOR) → `R` → carga entera (`T7i.log`: FSK hasta ~210 s y MOTOR off; carga entera según el responsable, 2026-12-07). El `R` no quedó en la consola.

## Evidence

- CI run 47730045611 (PR #136, `4decf82`): seis trabajos en success.
- Revisión del PR #136: H1 corregido en `50cd821`, H2 en `4decf82`.

## Next step

T7 con autorización expresa del responsable: flashear menu-sio-cinta, cortar una cinta a mitad, pulsar `R`,
ver `C: REBOBINADA` y confirmar P1 (apagar no rebobina).

## Cierre (2026-12-07)

- PR #136 aprobado y fusionado por el responsable: `main` `a07e417`. T0–T7 hechas.
- Aceptación funcional T7 en el 65XE (`docs/mediciones/rebobinado-cas-t7-2026-12-06.md`): P1 (apagar no
  rebobina); CA1 con `02cef36` (corte a mitad → `R` → ` C: REBOBINADA` → carga entera); CA3, CA5 y CA6 por
  pruebas de host. Evidencia de T6: `02-DOCS/wiki/ftd/control-rebobinado-cas.md`.
- Hallado en T7 y arreglado en la misma PR: el baud de UART2 compartido no se reponía tras el disco
  (`02cef36`). No resuelve #126 (fallo en una primera carga), que está
  cerrada desde el 2026-11-30.
- Abierto, fuera de esta spec: BOOT ERROR al final de la cinta con `Aztec Challenge (1983)`, sin `R`; es un
  caso distinto de #126; coincide
  con el traspaso tras la carga, abierto desde la PR #124. La cola FreeRTOS de la capa común pasa a
  `panel-control-web` E2.
