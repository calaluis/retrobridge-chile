---
type: spec
title: Spec — Montar en C: un .cas de una carpeta TNFS
description: QUÉ y POR QUÉ de elegir un .cas en una carpeta TNFS del menú y dejarlo en C: para cargarlo en el 65XE (Issue #132, CA3).
tags: [sdd, spec, firmware, menu, cassette, tnfs]
timestamp: 2026-12-02T00:00:00Z
topic: sdd
slug: menu-cinta-red
branch: feat/cinta-por-red
status: approved
---

# Spec — Montar en C: un .cas de una carpeta TNFS

> Slug: `menu-cinta-red` · Estado: **aprobada** por el responsable el 2026-12-02 («Apruebo») · Creada: 2026-12-02
> Rama: `feat/cinta-por-red`, desde `fix/tnfs-stat-mudo` `e48a799`.
> Base: `menu-cinta` (C: desde la microSD), `menu-tnfs` (carpetas TNFS), `menu-tnfs-persistente`,
> FTD `tnfs-stat-mudo` (CA1 y CA2 de la Issue #132). Cierra el CA3 de la Issue #132.

## Problema y por qué

Desde `71a2c5d` el menú lista los `.cas` de una carpeta TNFS. El responsable lo vio en el 65XE con
`/Juegos_Calaluis/Roms_CAS` (457 cintas). Pero al elegir una y pulsar C, el menú dice
« CINTA POR RED: AUN NO SE PUEDE MONTAR» y no hace nada.

Causa: la casetera solo abre nombres de la raíz de la microSD (`TapeDeck::mount(name)`). Las 457 cintas están
en el servidor TNFS, no en la tarjeta. Para jugarlas hoy hay que sacar la microSD y copiarlas a mano en un PC.

El objetivo del producto es `.CAS` y Wi-Fi/TNFS al 100 % en la FujiNet, sin PC.

## ¿Qué pasa si no lo construimos?

- Las cintas del servidor se ven en el menú pero no se pueden cargar.
- Cada cinta nueva exige sacar la microSD y copiarla en un PC.

## La alternativa más barata

- **Copiar a mano a la microSD.** Funciona hoy. Exige PC y tarjeta fuera de la FujiNet.
- **No construirlo.** CA3 queda abierto.

Ninguna deja elegir una cinta del servidor desde el 65XE. Por eso se construye.

## Objetivos

- En una carpeta TNFS, elegir un `.cas`, pulsar C y que quede en `C:`, igual que una cinta de la microSD.
- Encender el 65XE con START y que cargue esa cinta, cuando las puertas M3a y H4 lo permitan (como hoy).
- Discos, `.XEX`, cintas de la microSD y TNFS siguen igual.

## Usuarios y contexto

El dueño del 65XE con la FujiNet (placa FN32ROV-1.3-Q24) en el SIO y su servidor TNFS en la red local. Sin PC.

## Qué podrá hacer el usuario

- En una carpeta TNFS, mover el cursor a un `.cas`, pulsar ENTER y luego C. El menú trae la cinta con
  porcentaje, como un disco, y la deja en `C:`.
- Cancelar la carga con Esc o Break. `C:` sigue con la cinta que tenía.
- Ver en la línea `C:` el nombre de la cinta de red.
- Expulsar la cinta de red como cualquier otra.

## Qué resultado obtiene

- `C:` muestra la cinta. El mensaje es el mismo que con una de la microSD: « CINTA EN C:, ENCIENDE CON START»,
  o « CINTA EN C:, AUN NO PUEDE CARGARSE» si las puertas están cerradas.
- Con las puertas abiertas, START carga la cinta en el 65XE.

## Qué debe respetar

- **Sin cambios de comportamiento** para cintas de la microSD, discos, `.XEX` y listados TNFS.
- **Puertas de hardware sin ampliar** (M3a, H4): una cinta de red se monta igual que una local y juega solo
  si `gatesOpen()`. Este spec no abre ninguna puerta ni cambia la línea DATA IN compartida (#126, #131).
- **Nada de red mientras la cinta juega**: la cinta se trae entera antes de quedar en `C:`.
  Durante la carga en el 65XE no hay tráfico TNFS por esta función.
- **Fallo sin daño**: un error (sin red, no existe, no cabe, no es un `.cas` válido, sin respuesta) deja
  `C:` como estaba y lo dice en pantalla.
- **Un disco no va en C: y una cinta no va en un disco**: un `.cas` de red con un número de unidad se rechaza.
- **Memoria (ADR-011)**: el hilo SIO no reserva memoria. Hay un tamaño máximo de cinta (ver clarify).
- **Sin código de FujiNet** (ADR-012).

## Cómo lo prueba

Pruebas de host (TDD, `ctest`), y después el responsable en el 65XE si autoriza el flash.

## Criterios de aceptación

- **CA3.1** En una carpeta TNFS, ENTER sobre un `.cas` y luego C trae la cinta y la deja en `C:`. La línea `C:`
  muestra su nombre y el mensaje es el de una cinta local.
- **CA3.2** Mientras la trae se ve el porcentaje. Esc o Break cancelan; `C:` sigue igual.
- **CA3.3** Un error al traerla (sin red, no existe, sin respuesta, no cabe) deja `C:` igual y dice por qué,
  con los textos de error TNFS de siempre.
- **CA3.4** Una cinta traída que la casetera rechaza (no válida, sin memoria) deja `C:` igual y dice
  « CINTA NO VALIDA» o « SIN MEMORIA PARA LA CINTA».
- **CA3.5** Un `.cas` más grande que el máximo se rechaza sin traerlo entero y dice « CINTA DEMASIADO GRANDE».
- **CA3.6** Un `.cas` de red con un número de unidad (1–8) se rechaza con el texto que ya existe: « UNA CINTA VA EN C: (ELIGELA Y PULSA C)».
- **CA3.7** Tras reiniciar, `C:` hace lo que se decida en clarify (pregunta 3). Nunca toma el nombre de red
  como si fuera un nombre de la microSD.
- **CA3.8** Cintas de la microSD: todas las pruebas de `menu-cinta` siguen en verde.
- **CA3.9** En el 65XE (solo con autorización de flash): una cinta de `/Juegos_Calaluis/Roms_CAS` queda en `C:`.
  Si las puertas permiten jugar, START la carga.

## Fuera de alcance

- Abrir o ampliar las puertas M3a/H4, o cambiar la línea DATA IN (#126, #131).
- Leer la cinta por partes desde el servidor mientras juega (streaming).
- Copiar cintas del servidor a la microSD.
- Escribir cintas.
- Flash, pruebas físicas, push o PR sin autorización expresa.

## Clarify (respuestas del responsable, 2026-12-02)

1. **Dónde vive la cinta traída: RAM (PSRAM).** No se escribe en la microSD. Se pierde al apagar.
2. **Tamaño máximo: 512 KB** (524 288 bytes). Más grande: « CINTA DEMASIADO GRANDE», sin reservar memoria.
3. **Tras reiniciar: `C:` vacía.** Una cinta de red se guarda como `C:` vacía. El formato de la NVS no cambia (v3).
4. **Mensajes:** uno nuevo, « CINTA DEMASIADO GRANDE». El resto reutiliza textos existentes.

Suposiciones tomadas (no cambian qué se construye):

- La línea `C:` muestra el nombre de la cinta como lo muestra la carpeta TNFS.
- Elegir una cinta de red sin casetera en el paquete dice « CASETERA NO DISPONIBLE», como una local.
- Al cambiar de cinta, la memoria de la anterior se libera solo cuando la nueva queda en `C:`.
