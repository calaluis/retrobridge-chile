# Rebobinado de `C:` en el 65XE (control-rebobinado-cas T7, 2026-12-06)

Autorizada por el responsable el 2026-12-06 (flasheo, COM3 y prueba en el 65XE). Spec
`02-DOCS/wiki/sdd/specs/control-rebobinado-cas.md` (CA1, P1). PR #136.

## Instalación

- Paquete `menu-sio-cinta` `4decf82`, CI run 47730045611, artefacto 16021436756. SHA-256 del zip
  `69628c5f…1258`, igual al digest de la CI. `firmware_package.py verify`: «todas las comprobaciones OK».
- esptool 4.5.1 en un entorno nuevo (el anterior del procedimiento estaba vacío tras una limpieza de temporales).
- `flash_id`: ESP32-D0WD v1.0, `c8`/`4018`, 16 MB.
- **Sin respaldo previo**, por decisión del responsable: la placa tenía v1.0, que se recupera del paquete de la
  versión. Un `read_flash` a 460800 falló («Corrupt data») a los 40 KB; no escribió nada.
- `write_flash` a 115200 en 0x1000, 0x8000 y 0x10000, DIO 40 MHz, sin `erase_flash`, NVS sin tocar:
  «Hash of data verified» ×3; `verify_flash`: «verify OK (digest matched)» ×3.
- Arranque: `App version: 4decf82`, panics 0, `cas: deck en el menu`.

## Prueba (USB y SIO a la vez)

Consola en `T7b.log`, con `cas status` cada 10 s (solo lectura). Tiempos en segundos desde el inicio del registro.

| t (s) | Consola | Lectura |
|---|---|---|
| 81,7 | `menu_fetch … 180 (1986)(Mastertronic)(GB).cas … tape=1` | `.cas` por TNFS a `C:` |
| 90,4 | `segment 1/347, gap, motor off, cuts 0` | cinta montada al inicio |
| 100 → 1010 | `segment 1/347` … `343/347`, `motor on`, `cuts 0` | carga completa, sin cortes |
| 1020,4 | `segment 346/347, gap, motor off` | fin de la cinta |
| 1043,5 | `65XE off … D1 back to the menu, D1-D8 kept` | 65XE apagado |
| 1046,2 | `65XE on` | 65XE encendido, menú |
| 1050,4 | `segment 346/347, gap, motor off` | **P1: apagar no rebobina** |
| 1070,3 | `segment 1/347, gap, motor off, cuts 0` | **`R`: la cinta vuelve al inicio** |

- Pantalla: el responsable informa que vio la prueba («Done, I saw it»). El texto exacto en pantalla
  (` C: REBOBINADA`) no quedó escrito por el responsable.
- Contadores al apagar el 65XE: `ordenes 23`, `ack_fallido 0`, `envio_fallido 0`, `checksum_malo 0`.

## Resultado

- **P1 confirmada:** tras apagar y encender el 65XE, la cinta sigue en 346/347.
- **CA1, en parte:** `R` devolvió la cinta a 1/347 con el mismo `.cas` montado. Diferencias con CA1:
  la cinta estaba al final (346/347), no cortada a mitad; el mensaje de pantalla no quedó transcrito.
- Sin pánicos ni cortes FSK (`cuts 0`) en toda la carga.

## Evidencia (fuera del repo)

`D:\GitHub\Respaldos\FujiNet-RB-menu-sio-cinta-4decf82\`: `artifact.zip`, `pkg\`, `write.log`, `verify.log`,
`T7.log` (primer intento, USB desconectado a los 90 s), `T7b.log`, `MANIFEST.sha256`. Los registros filtran
cualquier línea con datos de red.
