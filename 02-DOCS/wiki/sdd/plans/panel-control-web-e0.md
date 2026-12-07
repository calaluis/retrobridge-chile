---
type: plan
title: Plan — Panel web E0, servidor de diagnóstico también en menu-sio
description: CÓMO se enciende el servidor diag-web existente en el paquete menu-sio, sin cambiar código, GPIO ni puertas, midiendo RAM y SIO antes de E1.
tags: [sdd, plan, firmware, web, diag]
timestamp: 2026-12-07T00:00:00Z
topic: sdd
slug: panel-control-web-e0
branch: feat/panel-web-e0
status: draft
---

# Plan — Panel web E0: servidor de diagnóstico también en `menu-sio`

> Spec: [panel-control-web](../specs/panel-control-web.md) (aprobada y aclarada 2026-12-06). Etapa E0 (P1: E0 → E5;
> P3: un plan, una rama y una prueba por etapa). Base: `main` `a07e417` (PR #136). Rama `feat/panel-web-e0`.

## 1. Idea

El servidor ya existe: `main/diag_web.cpp` (`CONFIG_RB_DIAG_WEB`). Hoy solo lo lleva `sdkconfig.menu-sio-cinta`.
E0 lo enciende también en `sdkconfig.menu-sio`. No se escribe código nuevo.

Lo que el servidor ya cumple (sin cambios):
- Solo GET, solo red local, `/logs` en el puerto 80.
- Sin token válido en `/sd/retrobridge-diag.txt` (16–64 caracteres) no escucha (CA2).
- Redacta nombre y clave de la Wi-Fi, MAC e IP en cada línea (CA3).
- Núcleo 0, prioridad `idle + 1`, pila 6144 B: por debajo de `rb_net` y de la tarea SIO (CA11).

## 2. Contratos

- `sdkconfig.menu-sio`: `CONFIG_RB_DIAG_WEB=y`; `CONFIG_RB_DIAG_WEB_LINES` queda en 160 (por defecto).
- `menu-sio-cinta`: sin cambios. `bench-c8a`: sin el servidor (no lleva `RB_MENU_SIO`).
- `ControlOps`: sin cambios en E0. Lo usa E2 (con la cola FreeRTOS aplazada desde `control-rebobinado-cas`).

## 3. Lo que no cambia

Código, GPIO, puertas H4/M3a/DATA-IN, NVS, el SIO del menú y la línea base de v1.0.0 + PR #136. Sin token, el
servidor no escucha; solo queda en RAM el anillo de registros (160 × 128 B ≈ 20 KB, en `.bss`).

## 4. Pruebas

- **Host (TDD):** prueba en `tools/tests/` que lee los `sdkconfig.*`: `menu-sio` y `menu-sio-cinta` llevan
  `CONFIG_RB_DIAG_WEB=y`; `bench-c8a` no. Roja antes de T1.
- **CI:** compilación ESP-IDF y los tres paquetes con `firmware_package.py verify` en verde.
- **Tamaño (sin placa):** `reports/size.txt` del paquete `menu-sio` antes (`a07e417`) y después: diferencia de
  DRAM (`.bss`/`.data`) y de flash. Se anota en el FTD.
- **Placa (T2, solo con autorización):** ver §6.

## 5. Riesgos

- **RAM interna en `menu-sio`** (anillo ~20 KB y pila del servidor 6 KB). Se mide en dos pasos: la diferencia
  estática de DRAM por `size.txt` (T1) y, en la placa, `RAM interna libre` de la línea de arranque de la casetera y
  el heap libre y mínimo de la página de estado del propio servidor (T2).
- **Red compartida** (Wi-Fi + TNFS + servidor). Se cubre con CA11 en T2.

## 6. Tareas

| T | Qué | CA | Riesgo | Comprobación | Dep. |
|---|---|---|---|---|---|
| T0 | Prueba roja de `sdkconfig` en `tools/tests/` | CA1 | 0 | roja, luego verde con T1 | — |
| T1 | `CONFIG_RB_DIAG_WEB=y` en `sdkconfig.menu-sio` | CA1 | 1 | CI ESP-IDF + 3 paquetes en verde; diferencia de `size.txt` anotada | T0 |
| T2 | Prueba en la placa con `menu-sio` (flash con autorización) | CA1–3, CA11 | — | ver abajo | T1 |
| T3 | FTD con evidencia y PR | — | 0 | revisión | T2 |

T2, en orden:
1. Sin token: el arranque dice `diag web off`; menú, D1–D8 y carga de una ATR como en v1.0.0.
2. Con token: `/logs` responde (CA1); con un token incorrecto, nada (CA2); sin clave, MAC, SSID ni IP (CA3).
3. Con un juego cargando, abrir la página: sin «EL HOST NO RESPONDE» (CA11).
4. Anotar `RAM interna libre` del arranque, el heap libre y mínimo de la página de estado, y el paso SIO más lento
   (`SIO diag resumen`).

**Se para** si aparece `ack_fallido` o `envio_fallido` mayor que 0, «EL HOST NO RESPONDE», o cualquier cambio de
comportamiento frente a v1.0.0. Los números de RAM los decide el responsable antes de E1.

## 7. Analyze

- Spec E0 ↔ T1 (servidor en ambos paquetes); CA1 ↔ T0, T2.1–2; CA2, CA3 ↔ T2.2; CA11 ↔ T2.3.
- Riesgo «RAM y CPU en `menu-sio`: medir en E0» ↔ T1 (`size.txt`) y T2.4.
- Restricciones: sin GPIO nuevos, sin puertas, rama propia, flash solo con autorización ↔ §3, T2.

## 8. Decisiones para el responsable

- Aprobar este plan.
- Autorizar el flash de `menu-sio` para T2 cuando llegue.
