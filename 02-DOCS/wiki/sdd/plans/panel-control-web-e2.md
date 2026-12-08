---
title: Plan panel-control-web E2 — operaciones de unidades y cinta
description: CÓMO construir E2 del panel web (montar, desmontar, volver al menú, rebobinar, expulsar) sobre la capa común de control-rebobinado-cas, con token de escritura, POST con origen comprobado y ejecución en la tarea SIO.
type: plan
status: draft
---

# Plan panel-control-web E2 — operaciones (revisión 1, borrador)

> Spec: `02-DOCS/wiki/sdd/specs/panel-control-web.md` (E2, CA2, CA3, CA6, CA7, CA11). Base: `main` `55ebeaf`
> (E1 integrado en parte, PR #138). Rama `feat/panel-web-e2`. Capa común: `control-rebobinado-cas` (PR #136).

## 1. Qué entrega E2

Desde el panel, con el token de escritura:

| Operación | Dónde se pide | Paquete | Qué reutiliza |
|---|---|---|---|
| Montar una imagen en D1–D8 | Explorador (microSD o TNFS): «Montar en…» en una fila `.atr`/`.xex` | ambos | lo que hace el menú al elegir una entrada (`mountOn`, `startJob` para TNFS) |
| Desmontar D2–D8 | Unidades: «Desmontar» en cada fila | ambos | `emptyDrive` del menú |
| Volver al menú (D1) | Unidades | ambos | `ControlOp::ReturnToMenu` (ya existe) |
| Montar un `.cas` en `C:` | Explorador: «Montar en C:» | solo `menu-sio-cinta` | `chooseTape` del menú |
| Rebobinar `C:` | Tarjeta `C:` | solo `menu-sio-cinta` | `ControlOp::RewindTape` (ya existe, igual que `R`) |
| Expulsar `C:` | Tarjeta `C:` | solo `menu-sio-cinta` | `ejectTape` del menú |

En `menu-sio` las operaciones de cinta responden «no disponible» y sus botones no se muestran (spec, capacidades).
Fuera de E2: fuentes (E3), archivos (E4), Wi-Fi (E5), crear ATR.

## 2. Diseño

### 2.1 Una sola puerta: la capa común

- `ControlOp` gana `MountDrive`, `UnmountDrive`, `MountTape`, `EjectTape`. Una orden lleva sus datos en un
  `ControlRequest` fijo: unidad (1–8 o `C:`), fuente (1 = microSD, 2… = TNFS) y ruta (≤ 255 bytes, como `/api/dir`).
  Sin memoria dinámica (ADR-011).
- `ControlMailbox` lleva el `ControlRequest`; el ESP32 lo implementa sobre una cola FreeRTOS de **2 huecos**
  (la web espera su respuesta antes de pedir otra; dos huecos cubren web y botón físico futuro). Huecos en DRAM:
  2 × ~264 B.
- La tarea SIO llama `serve(box, motorOn)` entre dos pasos, como hoy `R` y ButtonA. `ControlOps` delega montar,
  desmontar y la cinta en el menú (`MenuController`) por una interfaz nueva y estrecha (`MenuOps`), con métodos
  públicos que llaman lo mismo que las teclas. El menú, la web y la NVS (`DriveSlotStore`) ven el mismo estado:
  CA6 sale de reutilizar el camino del menú, no de copiarlo.
- Resultado por ticket: los de hoy más `NotFound` (ruta o entrada que ya no está), `Refused` (unidad o tipo no
  válido) y `Loading` (rechazada por carga activa, §2.3). Montar desde TNFS es asíncrono: `Pending` hasta que el
  trabajo del menú termina (descarga y montaje), luego su resultado.

### 2.2 HTTP

- `POST /api/op` con cuerpo `op=…&drive=…&src=…&path=…` (application/x-www-form-urlencoded, ≤ 384 B; más: 413).
  Responde `202 {"ticket":N}` o el rechazo inmediato (400, 403, 409 ocupado, 503 no disponible).
- `GET /api/op?ticket=N`: `{"result":"pending|done|…"}`; la página consulta cada 500 ms hasta el final (máx. 15 s;
  TNFS puede tardar, plan E1 §T4: 10 s de plazo).
- **Token de escritura** aparte, en `X-RB-Write`; archivo `/sd/retrobridge-diag-escritura.txt`, una línea de 16–64
  caracteres, mismo trato que el de lectura (nunca se muestra ni se registra; sin archivo, toda orden da 403 y la
  página no muestra botones). Toda orden exige **también** el token de lectura.
- **Origen (CSRF):** se acepta solo si `Origin` (o, sin él, `Referer`) tiene el mismo host que `Host`. El token
  viaja en una cabecera propia, que un formulario de otro sitio no puede poner: es la segunda barrera.
- La página pide el token de escritura aparte («Desbloquear acciones»), lo guarda en `sessionStorage` como el de
  lectura y lo borra con «Salir».

### 2.3 Cuándo se rechaza (CA11)

- Mientras el menú tiene un trabajo en curso (lista, descarga TNFS): `Loading`.
- Unidad con tráfico SIO en los últimos 2 s (el 65XE la está leyendo): `Loading`. D1 durante el menú no cuenta.
- Cinta: MOTOR encendido → `TapeInUse` (como `R`, doble comprobación ya existente).
- Una sola orden web en curso: la segunda da 409.

### 2.4 Página

- Explorador: en cada imagen, botón «Montar en…» con selector D1–D8 (y `C:` para `.cas` en `menu-sio-cinta`).
- Unidades: «Desmontar» por fila (D2–D8) y «Volver al menú». Tarjeta `C:`: «Rebobinar» y «Expulsar».
- Mientras la orden corre: botón deshabilitado y «Aplicando…»; al terminar, el texto del resultado y la vista se
  refresca desde `/api/state`. Sin token de escritura: sin botones (nota «Acciones bloqueadas»).

## 3. Presupuesto (frente a E1, `3e42a46`)

- Imagen: +16 KiB como tope en cada paquete (acumulado frente a E0: ≤ 48 KiB + 16 KiB; se pide confirmar el tope).
- DRAM estática: ≤ +1 024 B. IRAM: +0. Heap por orden: ≤ 1 KB. `internal` ≥ 74 000 al arrancar, ≥ 73 000 tras uso;
  `min8` ≥ 1 920 000; pila HTTP libre ≥ 1 024 B.
- Tarea SIO: `serve` no bloquea; la captura máxima de la tarea SIO no sube más de 10 % frente a E1.

## 4. Riesgos

- Token de escritura filtrado → cambios por red. Mitigación: §2.2 (dos tokens, cabecera propia, origen).
- Montar sobre una unidad que el 65XE lee → carga corrupta. Mitigación: §2.3.
- CA7 en placa necesita `menu-sio-cinta`, que no se flashea antes de T9b: en E2 CA7 se acredita en host y queda
  **pendiente en placa**.
- Camino del menú que asume la tarea SIO y el 6502 en pantalla (textos `say`). Mitigación: `MenuOps` solo llama la
  parte que cambia estado; los textos del menú se rehacen al volver.

## 5. Tareas

| T | Qué | CA | Riesgo | Hecho cuando |
|---|---|---|---|---|
| T1 | `ControlRequest`, nuevas `ControlOp` y resultados; `InlineControlMailbox` con datos | CA6, CA7 | 1 | pruebas de host de la capa: cada op, ocupado, no disponible |
| T2 | `MenuOps` en `MenuController` (montar microSD/TNFS, desmontar, cinta) y rechazo por carga (§2.3) | CA6, CA11 | 2 | host: tras montar desde la «web», el menú muestra la unidad y la NVS la guarda |
| T3 | Cola FreeRTOS + `serve` en la tarea SIO (`menu_sio.cpp`) | CA11 | 2 | compila en ambos paquetes; host de la cola (contrato) |
| T4 | `POST /api/op`, `GET /api/op`, token de escritura, origen, límites | CA2, CA3 | 2 | host: 403 sin token / con origen ajeno, 413, 409, 202 y resultado |
| T5 | Página: botones, desbloqueo, estados | CA6, CA7 | 1 | pruebas de cadenas cerradas + simulador local |
| T6 | Presupuesto en ambos paquetes; banco USB `menu-sio` (con autorización); CA6 en el 65XE | todos | 2 | tabla de tamaño y memoria; responsable ve D2 en el menú del 65XE |
| T7 | FTD `panel-control-web-e2.md`, PR | — | 0 | PR abierta, sin fusionar |

Revisión por tarea según `rsc risk`; T2–T4 con panel de 3 lentes.

## 6. Decisiones que pide este plan

1. Archivo del token de escritura: `/sd/retrobridge-diag-escritura.txt` (propuesto).
2. Tope de imagen de E2: +16 KiB frente a E1 (propuesto).
3. CA7 en placa queda pendiente hasta T9b (no se flashea `menu-sio-cinta`).
