---
author: Calaluis
branch: diag/uart-conformidad
status: in-review
---
# Diseño: transmisión UART continua de los registros `data` (#126)

## Intent

Proponer una corrección general para que los bytes de cada registro `data` de un `.cas` salgan por DATA IN seguidos, como en FujiNet, con cualquier longitud y velocidad. Solo diseño: no cambia producción, no genera firmware, no flashea. Base de evidencia: pruebas `REAL` de `930c215` (`uart-conformidad.md`), medidas en el simulador `fake_idf`, no en el hardware.

## Diagnóstico (simulador)

| # | Causa en `CassettePlayer` | Efecto medido |
|---|---|---|
| C1 | `playBytes` libera el byte k solo cuando el reloj virtual acumula k × 10/baud. Casi nunca hay más de un byte por delante de la línea. | AC1/AC2: pausas de 666–1333 µs con turnos exactos; hasta 2431 µs con jitter. |
| C2 | Un `send()` rechazado descarta el tiempo (`scaled_` se recorta a un byte). | TC4: el rechazo sale entero en la línea (5333 µs). |
| C3 | El registro termina cuando se acepta el último byte, no cuando la línea se vacía. | AC3: «cola» de −13 a −18 ms; el gap empieza a contar con el último byte aún saliendo. |
| C4 | Al empezar la fase `Bytes`, el primer byte espera un byte de presupuesto. | AC3: «presupuesto» de 14–18 ms; es la mayor parte del exceso de unos 20 ms. |

La referencia (FujiNet cf3382f, `lib/device/sio/cassette.cpp`, descrita sin copiar código) escribe el registro de una vez, espera a que la línea se vacíe y después cuenta el gap.

## Restricciones que el diseño respeta

- UART2 compartida con el disco (decisión 3): `sharedRoom()` admite como mucho `kSharedInFlight` = 32 bytes en vuelo (FIFO + desplazamiento), y nada mientras el anillo no esté vacío.
- PR #130 / #125: `ringEmpty()` y `txEmpty()` = anillo vacío y `uart_wait_tx_done(0)`. `setBaud()`, `drained()`, `pump()` y la entrega del pin al RMT (`takePin()` solo con `txEmpty()`) no cambian. La puerta de CI de `firmware_package.py` (1 `uart_wait_tx_done` en `esp_data_in.cpp`) no cambia.
- Salidas que no marcan el ritmo (`DiscardByteOut`, tras `changeOutputs`) deben seguir avanzando la cinta a su velocidad.
- Sin excepciones por archivo: longitudes de 2 a 22 869 B, de 571 a 853 baud, gaps de 0 a 20 s (ver «Regresión»).

## Alternativas

| | Idea | A favor | En contra | Veredicto |
|---|---|---|---|---|
| A | **Ritmo por la línea**: con una salida que marca el ritmo (UART), el reproductor ofrece en cada turno todos los bytes que caben, y el registro termina cuando la línea se vacía. | Misma estructura que FujiNet (escribir y vaciar). Vale para cualquier longitud y velocidad. Margen frente a jitter de unos 30 bytes. Sin cambios en `EspDataIn`. | Cambia el contrato de `ByteOut` y la máquina de fases de `CassettePlayer`. | **Recomendada** |
| B | Reloj virtual con N bytes de adelanto. | Cambio pequeño. | La línea va más lenta que el reloj virtual (16 667 frente a 16 666,7 µs a 600 baud), el recorte por rechazo sigue y C3/C4 quedan. N depende de la velocidad. | Descartada |
| C | Registro entero al anillo, como FujiNet al pie de la letra. | Continuidad máxima. | Rompe la decisión 3: 8192 B a 798 baud son 103 s en vuelo. MOTOR y el disco quedarían esperando ese tiempo. Los registros mayores que el anillo (2048) igual necesitan trozos. | Descartada |
| D | Recarga por interrupción o evento TX de UART2. | No depende del turno de 2 ms. | Toca las interrupciones de UART2, que son del controlador del disco. Riesgo alto. | Futuro, si A no basta |

## Diseño recomendado (A)

### Cambios indispensables

1. **`ByteOut::paced()`**, virtual, por defecto `false`; `EspDataIn` devuelve `true` (la UART marca el ritmo). Cualquier otra salida conserva el comportamiento actual.
2. **Fase `Bytes` con salida que marca el ritmo**: en cada turno ofrece `min(restantes, kMaxSend)` bytes. Si `send()` los rechaza, prueba con menos hasta lo que admita `sharedRoom()`: nunca más de 32 en vuelo. Nada se pierde y no hay presupuesto de tiempo: un rechazo solo significa «más tarde» (corrige C1, C2 y C4).
3. **Fin del registro al vaciarse la línea**: una vez aceptado el último byte, el reproductor espera `bytes.drained()` (`txEmpty()`: anillo vacío y `uart_wait_tx_done(0)`, PR #130). Solo entonces pasa al segmento siguiente, con el presupuesto sobrante a cero, así que el gap cuenta desde el vaciado (corrige C3). `setBaud()` del registro siguiente ya exige `txEmpty()`.
4. **Sin cambios** en `EspDataIn` (`sharedRoom`, `kSharedInFlight`, `ringEmpty`, `txEmpty`, `push`, `pump`, `takePin`), en la instalación y rutas de UART2 ni en el RMT. Las tiradas FSK siguen esperando `txEmpty()` antes de tomar el pin.

### Optimizaciones opcionales

- O1: gap de 999 µs por ms, como FujiNet (diferencia del 0,1 %).
- O2: adelanto máximo configurable por debajo de 32, para acotar lo que sigue saliendo si MOTOR cae a mitad de un registro (a cambio de menos margen frente al jitter).
- O3: contador de hambre de línea en `EspDataIn`: registro con bytes pendientes y `txEmpty()` cierto. Daría evidencia en el hardware sin analizador lógico (diagnóstico, no corrección).
- O4: revisar periodo o prioridad de `cas_loop` solo si O3 muestra hambre en el banco.

### Continuidad frente a jitter, interrupciones y rechazos

- Condición: entre dos turnos que llegan a escribir pasa Δt; no hay pausa si lo que había en cola lo cubre: Q × 10/baud ≥ Δt, con Q ≈ 30 bytes (32 menos el registro de desplazamiento y el byte de reserva de `sharedRoom`).
- Margen con Q = 30: 522 ms a 574 baud, 400 ms a 750 y 352 ms a 853. Cubre el régimen AC6 (jitter ≤ 3 ms, paradas ≤ 100 ms) con más de tres veces de margen.
- Rechazos: con el anillo no vacío o la FIFO llena, el rechazo llega con bytes todavía en la FIFO. No vacía la línea mientras dure menos que el margen.
- Lo que no garantiza: paradas de `cas_loop` mayores que el margen (Wi-Fi, TNFS, panel web) ni el tráfico del disco sobre UART2 a mitad de registro. Sigue igual que hoy, y O3 lo haría visible.

## Riesgos

| # | Riesgo | Mitigación |
|---|---|---|
| R1 | Más bytes en vuelo (≤ 32 en lugar de 1–2): un comando de disco a mitad de registro espera hasta 32 bytes (≤ 557 ms a 574 baud). | Ya es la cota de la decisión 3; O2 si hiciera falta. |
| R2 | MOTOR cae a mitad de registro: siguen saliendo hasta unos 31 bytes. FujiNet termina el registro entero. | Decisión del responsable: mantener «sin bytes nuevos con MOTOR apagado» (hoy) u O2. |
| R3 | El IDF real puede pasar el anillo a la FIFO por umbral, y el falso lo hace al instante: habría más rechazos en el hardware. | El rechazo llega con la FIFO no vacía; verificar con O3 en el banco. |
| R4 | El gap empieza en el turno que ve `drained()`: hasta un turno tarde. | Cabe en la ventana AC3; O1 compensa la mitad de la diferencia de base. |
| R5 | El jitter real de `cas_loop` en la placa no está medido. | Margen ≥ 352 ms; O3. |
| R6 | La corrección puede no ser la causa del BOOT ERROR. | Solo el ensayo físico, con autorización aparte, lo dirá. |

## Regresión con archivos originales

Los archivos quedan fuera de Git y de los artefactos. Se piden con una carpeta (`RB_CAS_ORIGINALS`) y un manifiesto de nombre y SHA-256 en la prueba. Un archivo ausente o con otro SHA-256 falla, como en H1; sin la variable, IGNORE.

| Archivo | SHA-256 | Baud | Lo que cubre |
|---|---|---|---|
| international_karate.cas | `58ee0da3c158a9ed70e3614e80b7a913c93d5554fb59c72eb95744339c86bf80` | 600 + 750 | Cambio de velocidad, 132/257/844 B, FSK entre registros |
| Boulder Dash (1984)(First Star Software)(US)[a].cas | `6c0d9dcc09fef34789cf2fe946700b7f26efdd95f28a5bc4159c8d279c642287` | 574 | Registros de 133 B (no 132), la velocidad más baja |
| Bounce Ball (1989)(Kasenberg, Jerzy)(PL).cas | `47040f8e0677dc9062d08949ef77396b1b305f032d98d8cfb72705c144df4030` | 853 | La velocidad más alta |
| Centurion - Defender of Rome (1995)(Sikor Soft)(PL).cas | `f0c85658236c46b1842ce51d27a272202beff7e624bc2535195e5ef55f22720a` | 591 | 259 B: cruza el límite de 256 |
| Alfa-Boot (1994)(StanBit)(PL)(Side A).cas | `53465a77ab7dad3063a5bd3b0ca79a60c13005a7ba3a1a5ceda4c40f3e6ab492` | 581 | 4099 B: más que `kMaxSend` y que el anillo |
| Drop It! (1993-09)(Sonix)(PL)(en).cas | `e582a90217abae0d3f3649fc6a226c8ae6589a82c7bc853b785415fa2fa02b6f` | 591 | Registros de 2 B y de 2051 B |
| Feud - The Graphic Adventure (1987)(Bulldog Software)(GB)[h Radiokomputer].cas | `2e8548c89fa323db158a3ccd6004d52a01247c90d595e3e6c05041a6e654a81f` | 798 | 8192 B y 4 gaps de 0 ms |
| Cywilizacja (1993)(Mirage)(PL).cas | `b6aba4176eaf4ee444b479ffebecc90811f2a3218a37763ab34a401f65d13432` | 606 | Un registro de 22 869 B |
| Bank Bang! (1992-09)(Mirage)(PL).cas | `ff439f7473110cd5d5581319ae77859a2c0df420b6293a8e31bc53024f61c3b2` | 585 | Registros de 6 B entre 5 tiradas FSK |
| Barahir (1993-08)(L.K. Avalon)(PL).cas | `ef9c6caa3023076ab0c3eb87e7fea7897f53e3ec7cbd88fe0c0b6e42e07c174b` | 722 | 566 registros: cinta larga |
| Fort Apocalypse (1982)(Synapse Software)(US).cas | `8fa424f16b325f75e6810e136f42441c9c15db0c2671ff501b416d4d84db7eb2` | 607 | Cinta estándar de 132 B |

Fuera de alcance: el archivo con `pwms/pwmc/pwmd` (turbo).

Por archivo: TC7 (oráculo y mutante, contados), TC1 (turnos exactos), TC2 (jitter 0,5/1/3 ms), TC3 (paradas de 5/20/100 ms), TC4 (rechazo de 3 ms) y TC6 (AC3, AC4), más AC5 en todos. Además, pruebas unitarias de `CassettePlayer` con una salida que marca el ritmo:

- longitudes 1, 2, 133, 256, 257, 4099, 8192 y 22 869;
- cambio de velocidad entre registros;
- gap 0;
- rechazos en el primer byte, a mitad y en el último;
- MOTOR que cae a mitad de registro.

## AC3 en la corrección

AC3 sigue siendo un criterio del simulador: la ventana sobre la inactividad UART, con el desglose de TC6. Con el diseño A, la cola deja de ser negativa y el presupuesto desaparece. Se espera un exceso del orden del turno, pero eso se comprobará al implementar, no se supone. Ningún número del simulador vale como medida de la placa. En el hardware, la evidencia es el ensayo físico autorizado (y O3 si se adopta).

## Criterios de aceptación de la corrección

- CA1: AC1 y AC2 sin registros fallidos en todos los archivos de la tabla, en TC1–TC4, con los criterios actuales sin cambios.
- CA2: AC3 dentro de la ventana en todas las transiciones (simulador; documentado como tal).
- CA3: AC4 sin violaciones; AC5 en todos los bytes.
- CA4: TC7 en cada archivo: oráculo sin fallos, mutante con AC1 en todos sus registros.
- CA5: suite normal y pruebas de la PR #130 (`test_esp_data_in_shared`, `test_esp_sio_uart`) en verde sin tocarlas; puertas de `firmware_package.py` iguales.
- CA6: salidas que no marcan el ritmo (`DiscardByteOut`): el tiempo de cinta es idéntico al actual (pruebas existentes de `CassettePlayer`).
- CA7: el diff no toca `EspDataIn` (salvo O3, si se aprueba aparte), UART2 ni el RMT.
- CA8: el ensayo físico, si se autoriza, es una decisión aparte; la corrección no se da por buena en el hardware sin él.

## Estado

- CI de `930c215`: run 46354716186, `success` (compilación ESP-IDF, capas y avisos, pruebas host con ASan/UBSan; paquetes de firmware omitidos).
- Pendiente de aprobación: alternativa A, decisión sobre R2 y opcionales O1–O3. Sin implementación, firmware, flash, PR ni fusión.
