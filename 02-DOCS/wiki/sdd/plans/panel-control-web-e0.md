---
type: plan
title: Plan — Panel web E0, servidor de diagnóstico también en menu-sio
description: CÓMO se enciende el servidor diag-web existente en el paquete menu-sio, moviendo sus tres ajustes al sdkconfig común, sin código, GPIO ni puertas, midiendo heap, RAM interna y SIO contra a07e417.
tags: [sdd, plan, firmware, web, diag]
timestamp: 2026-12-07T00:00:00Z
topic: sdd
slug: panel-control-web-e0
branch: feat/panel-web-e0
status: approved
---

# Plan — Panel web E0: servidor de diagnóstico también en `menu-sio`

> Spec: [panel-control-web](../specs/panel-control-web.md) (aprobada y aclarada 2026-12-06). Etapa E0 (P1: E0 → E5;
> P3: un plan, una rama y una prueba por etapa). Base: `main` `a07e417` (PR #136). Rama `feat/panel-web-e0`. Plan aprobado por el
> responsable el 2026-12-07 («I approve E0»).

## 1. Idea

El servidor ya existe: `main/diag_web.cpp` (`CONFIG_RB_DIAG_WEB`). Hoy sus tres ajustes están solo en
`sdkconfig.menu-sio-cinta`. E0 los mueve a `sdkconfig.menu-sio`, el común de los dos paquetes. No se escribe código
ni se añade ninguna función: E0 solo habilita el diagnóstico existente.

Lo que el servidor ya cumple (sin cambios):
- Solo GET, solo red local, `/logs` en el puerto 80.
- Sin token válido en `/sd/retrobridge-diag.txt` (16–64 caracteres) no escucha (CA2).
- Redacta nombre y clave de la Wi-Fi, MAC e IP en cada línea (CA3).
- Núcleo 0, prioridad `idle + 1`, pila 6144 B: por debajo de `rb_net` y de la tarea SIO (CA11).

## 2. Contratos

- Los tres ajustes pasan, con sus comentarios, de `sdkconfig.menu-sio-cinta` a `sdkconfig.menu-sio`:
  - `CONFIG_RB_DIAG_WEB=y` (`CONFIG_RB_DIAG_WEB_LINES` queda en 160, por defecto);
  - `CONFIG_ESP_SYSTEM_EVENT_TASK_STACK_SIZE=3584` (pila de la tarea de eventos, que registra el evento de IP);
  - `CONFIG_LWIP_LOCAL_HOSTNAME="retrobridge"` (el nombre que lista el router).
- `sdkconfig.menu-sio-cinta` queda solo con `CONFIG_RB_MENU_SIO_TAPE_OUTPUT=y`. Su configuración efectiva no cambia,
  porque se aplica después de `sdkconfig.menu-sio`.
- `bench-c8a` no lleva `sdkconfig.menu-sio`: sin cambios. La compilación de prueba `cas-fujinet` de la CI sí lo
  lleva y pasa a compilar con el servidor (solo compilación; no es un paquete).
- `ControlOps`: sin cambios en E0. Lo usa E2 (con la cola FreeRTOS aplazada desde `control-rebobinado-cas`).

## 3. Lo que no cambia

Código, GPIO, puertas H4/M3a/DATA-IN, NVS, el SIO del menú y la línea base de v1.0.0 + PR #136. Sin token, el
servidor no escucha; solo queda en RAM el anillo de registros (160 × 128 B ≈ 20 KB, en `.bss`).

## 4. Pruebas

- **Host (TDD):** prueba en `tools/tests/` que lee los `sdkconfig.*`: `sdkconfig.menu-sio` lleva los tres
  ajustes con sus valores; `sdkconfig.menu-sio-cinta` no los repite; `sdkconfig.bench-c8` no los lleva. Roja antes
  de T1.
- **CI:** compilación ESP-IDF y los tres paquetes con `firmware_package.py verify` en verde.
- **Tamaño (sin placa):** `reports/size.txt` del paquete `menu-sio` antes (`a07e417`) y después: diferencia de
  DRAM (`.bss`/`.data`) y de flash. Se anota en el FTD.
- **Placa (T2, solo con autorización):** ver §6.

## 5. Riesgos

- **RAM en `menu-sio`** (anillo ~20 KB en `.bss`, pila del servidor 6 KB, pila de eventos mayor). Dos medidas
  distintas, con la orden de consola `mem` que ya existe en los dos firmwares:
  - **heap total** (`free8`, `min8`, `largest8`: incluye la PSRAM);
  - **RAM interna** (`internal`), la que usan las pilas y el anillo.
  Más la diferencia estática de DRAM por `size.txt` (T1).
- **Red compartida** (Wi-Fi + TNFS + servidor). Se cubre con CA11 en T2.

## 6. Tareas

| T | Qué | CA | Riesgo | Comprobación | Dep. |
|---|---|---|---|---|---|
| T0 | Prueba roja de `sdkconfig` en `tools/tests/` | CA1 | 0 | roja, luego verde con T1 | — |
| T1 | Mover los tres ajustes a `sdkconfig.menu-sio` | CA1 | 1 | CI ESP-IDF + 3 paquetes en verde; diferencia de `size.txt` anotada | T0 |
| T2 | Línea base y E0 en la placa con `menu-sio` (flash con autorización) | CA1–3, CA11 | — | ver abajo | T1 |
| T3 | FTD con evidencia y PR | — | 0 | revisión | T2 |

T2, en orden (misma microSD, misma ATR, mismo 65XE):
1. **Línea base `a07e417`** (paquete `menu-sio` de su CI): arranque, menú, montar y cargar una ATR. Anotar `mem`
   tras el arranque y tras la carga; `D1 ready at … ms`; `first COMMAND frame after power-on`; `SIO diag resumen`
   y `SIO diag resumen menu` (`ordenes`, `reintentos`, `ack_fallido`, `envio_fallido`, `checksum_malo`,
   `respuesta maxima`, paso SIO más lento).
2. **E0 sin token:** el arranque dice `diag web off`; repetir 1 y anotar lo mismo.
3. **E0 con token:** `/logs` responde (CA1); con un token incorrecto, nada (CA2); sin clave, MAC, SSID ni IP (CA3);
   el router lista `retrobridge`. Repetir la carga con la página abierta: sin «EL HOST NO RESPONDE» (CA11); anotar
   lo mismo que en 1.
4. Tabla en el FTD: `a07e417` frente a E0 sin token y con token (heap total, RAM interna, tiempos, contadores SIO).

**Se para** si, frente a `a07e417`, aparece `ack_fallido`, `envio_fallido` o `checksum_malo` mayor que 0, sube
`reintentos`, «EL HOST NO RESPONDE», o cambia el comportamiento del menú o de la carga. Los números de RAM los decide
el responsable antes de E1.

## 7. Analyze

- Spec E0 ↔ T1 (servidor en ambos paquetes); CA1 ↔ T0, T2.3; CA2, CA3 ↔ T2.3; CA11 ↔ T2.3.
- Riesgo «RAM y CPU en `menu-sio`: medir en E0» ↔ T1 (`size.txt`) y T2.1–4 (`mem`, contadores SIO).
- Línea base funcional: T2.1 frente a T2.2–3.
- Restricciones: sin GPIO nuevos, sin puertas, rama propia, flash solo con autorización ↔ §3, T2.

## 8. Decisiones para el responsable

- Aprobar este plan.
- Autorizar en T2 dos flasheos de `menu-sio` (`a07e417` y E0) y la vuelta a `menu-sio-cinta` `a07e417` al final.
