---
type: plan
title: Plan — Panel web E1, estado de solo lectura
description: CÓMO muestra el panel web el estado de D1–D8, C:, fuentes, Wi-Fi, microSD, paquete y capacidades, sin escribir nada, con presupuesto de heap, RAM interna e IRAM medido contra E0.
tags: [sdd, plan, firmware, web]
timestamp: 2026-12-07T00:00:00Z
topic: sdd
slug: panel-control-web-e1
branch: feat/panel-web-e1
status: draft
---

# Plan — Panel web E1: estado de solo lectura

> Spec: [panel-control-web](../specs/panel-control-web.md), etapa E1 (CA4, CA5; CA2, CA3 y CA11 en todas).
> Base: `main` `2247901` (PR #137, E0 cerrado sin validar del todo). Rama `feat/panel-web-e1`.
> Condición del responsable para E1: presupuesto de memoria y evaluación de IRAM antes de implementar.

## 1. Idea

El panel solo **lee**. La tarea SIO ya conoce el estado; lo publica en una foto pequeña y el servidor la copia
y la sirve. El servidor nunca llama al menú, al reproductor ni a la microSD. No hay POST, ni GPIO, ni puertas, ni
escritura en NVS o microSD.

## 2. Contratos

- **`PanelState`** (componente puro, sin ESP-IDF, en `rb_diag_log` o uno nuevo `rb_panel`):
  - D1–D8: el nombre que muestra el menú (máx. 39 bytes, como la línea del 65XE) y si está protegida;
  - `C:`: nombre, segmento y total (solo si el paquete tiene casetera);
  - fuentes: cuántas y sus nombres (máx. `MenuSources::kMaxName`);
  - Wi-Fi conectada o no (**sin** nombre de red, IP ni MAC); microSD presente o no;
  - paquete (`menu-sio` o `menu-sio-cinta`), versión (commit) y capacidades (casetera sí o no).
- **Publicación sin bloqueo (seqlock):** la tarea SIO escribe la foto solo cuando cambia la versión del menú o de la
  cinta, y sube un contador atómico antes y después. El servidor copia y reintenta si el contador cambió. La tarea
  SIO nunca espera al servidor ni desactiva interrupciones.
- **`formatState(PanelState, out, cap)`:** JSON acotado, con prueba de que cabe en `g_out` (4096 B).
- **Ruta nueva `GET /api/state`** con el mismo token `X-RB-Token` y las mismas reglas que `/api/status`
  (red privada, bloqueo tras fallos). `max_uri_handlers` 3 → 4.
- **Página `/logs`:** una sección «Estado» que consulta `/api/state`. En `menu-sio` no hay sección Cinta (CA5).

## 3. Presupuesto de memoria (contra E0 `873ab4a`, banco USB)

Base medida en E0 con token: `internal` 76 647 B al arrancar y 76 279 B tras uso; `free8` 1 959 019 B;
`min8` 1 933 884 B; IRAM 119 267 B de 131 072 B (91,0 %), según `size.txt`.

| Medida | Presupuesto E1 | Cómo se comprueba |
|---|---|---|
| DRAM estática (`.bss` + `.data`) | ≤ +2 048 B frente a E0 | `size.txt` del paquete `menu-sio`, CI |
| RAM interna al arrancar (`internal`) | ≥ 74 000 B (≤ −2,6 KB) | `mem` en banco USB |
| RAM interna tras 5 min con `/api/state` cada 1 s | ≥ 73 000 B y sin bajar de forma sostenida | `mem` |
| Heap total (`min8`) tras uso | ≥ 1 920 000 B | `mem` |
| IRAM | **+0 B** (ningún `IRAM_ATTR`; tolerancia ≤ +128 B por el enlazador) | `size.txt` |
| Pila del servidor | sin cambio (6144 B); marca de agua ≥ 1024 B libres | `uxTaskGetStackHighWaterMark` en `/api/status` |

Origen del espacio: dos copias de `PanelState` (~700 B cada una: la de la tarea SIO y la del servidor) en `.bss`;
el JSON usa el `g_out` que ya existe. Nada en el heap por petición.

**Se para** la implementación si `size.txt` supera DRAM o IRAM, y la placa si `internal` o `min8` quedan bajo
presupuesto o bajan sin parar. Pasarse exige una decisión del responsable, no un ajuste del plan.

### Evaluación de IRAM (antes de implementar)

- 91 % usado; quedan 11 805 B. E1 no pone código en IRAM: el formato JSON y la copia corren desde flash.
- T0 añade a la CI una comprobación de que IRAM no sube más de 128 B frente a la base fijada en el plan; si
  sube, la CI falla.
- Riesgo fuera de E1: si una etapa futura necesitara IRAM, antes se revisa qué ocupa IRAM hoy (`idf.py size-components`).

## 4. Lo que no cambia

El SIO, el menú del 65XE, las puertas H4/M3a/DATA-IN, la NVS, la microSD, los GPIO y la línea base v1.0.0 + PR #136.
Sin token, el servidor sigue sin escuchar.

## 5. Pruebas

- **Host (TDD):** `PanelState` y `formatState`: JSON válido; cabe en 4096 B con 8 nombres y 8 fuentes al máximo;
  nombres con comillas o controles escapados; sin `C:` cuando no hay casetera (CA5); ninguna cadena de red (CA3).
- **Host:** el seqlock: una lectura durante una escritura reintenta y nunca da una foto mezclada.
- **Host:** `/api/state` con token incorrecto o ausente responde 401 y nada (CA2), igual que `/api/status`.
- **CI:** compilación, tres paquetes en verde, `size.txt` con la diferencia anotada y la comprobación de IRAM.
- **Placa (T4, banco USB, solo con autorización):** CA4 frente a la consola del menú (`sio status`, `cas status`);
  CA2; CA3 en la página **y** en `/api/state` y `/api/logs`; `mem` según §3.
- **CA11 y SIO en el 65XE:** pendientes como en E0 (T2b). Se prueban solo tras una decisión escrita sobre R2, R6 y R7.

## 6. Riesgos

- **Foto incoherente** (el servidor lee mientras la tarea SIO escribe): seqlock con prueba de host.
- **Coste en la tarea SIO:** copiar ~700 B solo cuando cambia la versión. Se mide el paso SIO más lento
  (`SIO diag resumen`) en T4 frente a E0.
- **Filtración de datos de red:** `PanelState` no tiene campos de red; prueba de host y CA3 en placa.

## 7. Tareas

| T | Qué | CA | Riesgo | Comprobación | Dep. |
|---|---|---|---|---|---|
| T0 | Comprobación de IRAM en la CI (falla si sube > 128 B) | — | 1 | CI verde en la base; roja con un `IRAM_ATTR` de prueba local | — |
| T1 | `PanelState` + `formatState` (componente puro) | CA3, CA5 | 1 | pruebas de host rojas → verdes | — |
| T2 | Seqlock de publicación | CA11 (diseño) | 2 | prueba de host de lectura durante escritura | T1 |
| T3 | Tarea SIO publica; ruta `/api/state`; sección en la página | CA2, CA4 | 2 | host + CI + `size.txt` dentro de §3 | T1, T2 |
| T4 | Banco USB: CA2–CA5 y `mem` (flash con autorización) | CA2–CA5 | — | tabla en el FTD frente a E0 | T3 |
| T5 | FTD y PR | — | 0 | revisión independiente | T4 |

## 8. Analyze

- Spec E1 ↔ T1, T3; CA4 ↔ T3, T4; CA5 ↔ T1, T4; CA2 ↔ T3, T4; CA3 ↔ T1, T4 (incluida la exportación, pendiente de E0).
- Condición del responsable (presupuesto e IRAM) ↔ §3, T0, T3, T4.
- Restricciones: solo lectura, sin GPIO, sin puertas, rama propia, flash solo con autorización ↔ §1, §4, T4.

## 9. Decisiones para el responsable

- Aprobar este plan y los números del presupuesto de §3.
- Autorizar más adelante, en T4, los flasheos por USB (E1 y la vuelta a `menu-sio-cinta`).
