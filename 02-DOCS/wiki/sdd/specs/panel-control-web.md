---
type: spec
title: Spec — Panel de administración web en la FujiNet
description: QUÉ y POR QUÉ de una aplicación web integral para administrar unidades, archivos, fuentes TNFS, Wi-Fi, cintas y diagnóstico, por etapas, en ambos paquetes, sobre el servidor del diagnóstico web y la capa común de operaciones.
tags: [sdd, spec, firmware, web, wifi]
timestamp: 2026-12-06T00:00:00Z
topic: sdd
slug: panel-control-web
branch: feat/panel-web-e1
status: approved
---

# Spec — Panel de administración web en la FujiNet

> Slug: `panel-control-web` · Estado: **aprobada** por el responsable el 2026-12-06 («Apruebo, a clarify»)
> Base: v1.0.0 (`13de91c`). FTD `02-DOCS/wiki/ftd/diag-web-logs.md`. Capa común: `control-rebobinado-cas`.

## Problema y por qué

Hoy todo se administra desde el menú del 65XE o la consola por COM3. Para cambiar unidades, fuentes TNFS, Wi-Fi,
archivos o la cinta hay que tener el Atari encendido o un PC con cable. El diagnóstico web solo lee registros.

## Qué pasa si no lo construimos

- Todo se sigue administrando desde el menú del 65XE o la consola por COM3: hay que tener el Atari encendido o un
  PC con cable (ver «Problema y por qué»). El diagnóstico web solo lee registros.

## La alternativa más barata

- Quedarse en E0 (diagnóstico de solo lectura) y seguir usando el menú del 65XE y la consola por COM3. No cuesta
  nada nuevo, pero no resuelve administrar sin el Atari ni sin cable. *Redactado al adaptar el formato de la spec
  al gate del harness (2026-12-07); revisión del responsable pendiente.*

## Objetivos

- **Meta final:** una aplicación web de administración integral: unidades D1–D8 y `C:`, archivos de la microSD,
  fuentes TNFS, Wi-Fi, cintas y diagnóstico.
- Construirla **por etapas**, cada una aprobada y probada aparte.
- **Ambos paquetes**, `menu-sio` y `menu-sio-cinta`, cada uno con lo que tiene.
- Toda acción pasa por la **capa común de operaciones**: el panel no duplica lógica del menú.

## Usuarios y contexto

- El dueño, con un notebook o móvil en la misma red local.

## Fuera de alcance

- Acceso desde Internet.
- Mostrar clave Wi-Fi, MAC, SSID o IP en página, registro o exportación. Nunca.
- Pines, puertas de hardware y tiempos del SIO.
- Actualizar el firmware por la web (OTA).

## Comportamiento (por etapas)

| Etapa | Contenido | Escribe |
|---|---|---|
| E0 | Servidor en ambos paquetes (hoy solo en `menu-sio-cinta`); diagnóstico actual sin cambios | No |
| E1 | Estado: D1–D8, `C:`, fuentes, Wi-Fi (conectado o no, señal), microSD, paquete y capacidades; explorar (solo ver) carpetas de la microSD y de las fuentes TNFS | No |
| E2 | Operaciones de unidades y cinta: montar, desmontar, rebobinar, expulsar, volver al menú | NVS, como el menú |
| E3 | Fuentes TNFS: agregar, editar, borrar (como `menu-editar-servidor`, `menu-borrar-fuente`) | microSD/NVS, como el menú |
| E4 | Archivos de la microSD: subir, borrar, crear ATR (listar pasó a E1) | microSD |
| E5 | Wi-Fi: cambiar red y clave (la clave solo entra, nunca sale) | microSD/NVS |

## Capacidades por paquete y puertas

- **`menu-sio`:** unidades D1–D8, fuentes, Wi-Fi, archivos. Sin casetera: las operaciones de cinta responden «no
  disponible» y no se muestran. H4 sin firmar (R2, R7 no aceptados; R6 solo por USB).
- **`menu-sio-cinta`:** todo lo anterior más `C:`. DATA IN compartido solo por la aceptación de riesgo del dueño
  para su placa (`aceptacion-data-in-casete-2026-11-26.md`); MOTOR por M3a (R1).
- El panel **nunca** abre una puerta ni cambia un GPIO. Solo pide operaciones que el paquete ya tiene.

## Qué podrá hacer el usuario

Abrir `http://retrobridge/`, escribir el token y, según la etapa, ver y
administrar unidades, cinta, fuentes, archivos y Wi-Fi, y leer el diagnóstico.

## Qué resultado obtiene

La página muestra lo mismo que el menú del 65XE. Una acción web se ve en el menú del
Atari al volver a él, y al revés.

## Qué debe respetar

Token; sin token, apagado. Prioridad baja, núcleo 0: nunca retrasar el SIO. Sin datos
sensibles. Acciones solo por la capa común, ejecutadas en la tarea SIO. Sin acciones durante una carga activa que
las rechace. v1.0.0 intacta. Sin copiar código de FujiNet (ADR-012).

## Cómo lo demuestra

Pruebas del host de cada ruta y operación (como `test_diag_log`). Por etapa, con
autorización: solo USB; luego en el 65XE, midiendo la tarea SIO como en diag-web.

## Criterios de aceptación (página web y pantalla del Atari)

- **CA1 (E0)** — Dado `menu-sio` con token en la microSD, cuando se abre la página, entonces muestra el
  diagnóstico, igual que hoy en `menu-sio-cinta`.
- **CA2 (E0–E5)** — Dado un token incorrecto o ausente, la página no muestra nada y ninguna acción se aplica.
- **CA3 (E0–E5)** — Página, registros y exportación no contienen clave, MAC, SSID ni IP.
- **CA4 (E1)** — La página muestra D1–D8, `C:` y las fuentes con los mismos nombres que el menú del 65XE.
- **CA5 (E1, cambiado por el responsable en T4, 2026-12-07)** — `C:` aparece en ambos paquetes con su nombre,
  el bloque y el estado del MOTOR leído. En `menu-sio` dice «No se reproduce en este paquete»: ni la página ni el
  firmware cambian DATA IN ni ningún GPIO. Sin acciones en E1: rebobinar, montar y expulsar siguen en E2.
- **CA6 (E2)** — Cuando se monta una ATR en D2 desde la web, entonces al volver al menú del 65XE D2 la muestra y
  sigue tras apagar y encender.
- **CA7 (E2)** — El botón «Rebobinar» deja `C: REBOBINADA` en el menú (misma operación que la tecla `R`).
- **CA8 (E3)** — Una fuente agregada en la web aparece en el menú del 65XE.
- **CA9 (E4)** — Un `.cas` subido a la microSD aparece en la lista de la fuente local.
- **CA10 (E5)** — Tras cambiar la Wi-Fi, la FujiNet se conecta y la página no muestra la clave.
- **CA11 (todas)** — Con un juego cargando en el 65XE, usar la página no causa «EL HOST NO RESPONDE».

## Qué existe y qué falta

**Existe:** servidor HTTP de diag-web (`main/diag_web.cpp`, solo GET, token `/sd/retrobridge-diag.txt`,
`rb_diag_log`, `CONFIG_RB_DIAG_WEB` solo en `menu-sio-cinta`); `MenuController`, `MenuStation` (`returnToMenu`),
`DriveBay`; `MenuSources`, `TnfsFolder`, `HostImageRepository`; `WifiConfig`, `main/wifi_station.cpp`;
`DriveMemory`, `DriveMemoryLink`, `DriveSlotStore` (NVS); `CasTapeDeck`, `CassetteCommands` (`cas rewind`);
`MemoryImageStore`; `create_atr`.

**Falta:** el servidor en `menu-sio`; rutas de estado; la capa común de operaciones con buzón entre tareas;
POST con token y protección de origen (CSRF); subida de archivos acotada en tamaño; escritura de Wi-Fi sin
devolver la clave; páginas.

## Dependencias

- Usa la capa común de `control-rebobinado-cas` (E2 en adelante).
- Comparte estado con los LED de `controles-fisicos-fujinet`.

## Restricciones

- `main` cerrado; rama propia por etapa. Sin flash ni prueba física sin autorización cada vez. Sin GPIO nuevos.

## Riesgos

- Token filtrado = cambios por red. Mitigar: solo red local, token de escritura aparte, POST con origen comprobado.
- RAM y CPU en `menu-sio` (hoy sin servidor). Mitigar: medir en E0 antes de seguir.
- Escritura simultánea en NVS o microSD desde menú y web. Mitigar: todo por la tarea SIO.
- Subida de archivos grande durante una carga. Mitigar: rechazar con carga activa.

## Aclaraciones (clarify, 2026-12-06)

- 2026-12-06 — P1: ¿orden? → E0 → E1 → E2 → E3 → E4 → E5. Wi-Fi al final.
- 2026-12-06 — P2: ¿token? → Token de escritura aparte del de lectura (`/sd/retrobridge-diag.txt`), exigido desde E2.
  Ninguno se muestra ni se registra.
- 2026-12-06 — P3: ¿forma? → Esta spec es la meta. Un plan, una rama y una prueba por etapa.
- 2026-12-06 — P4: ¿límite de subida? → Se fija en el `plan` de E4, medido contra la RAM libre.
- 2026-12-07 — P5: ¿el mockup es solo forma? → No: «es un planteamiento funcional que debe desarrollarse». E1 ve y explora en solo lectura (plan E1 revisión 4, aprobada «Aprobar revisión 4»).

## Puntos a clarificar

- **suposición tomada** El token de escritura vive en la microSD, junto al de lectura, con el mismo formato (16–64 caracteres).
  *Base:* el responsable ya administra así el de lectura. *Riesgo:* se revisa en el plan de E2.
- **suposición tomada** E0 en `menu-sio` no cambia el SIO de v1.0.0: el servidor queda apagado sin token, como en `menu-sio-cinta`.
