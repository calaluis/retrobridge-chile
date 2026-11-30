---
author: Calaluis
branch: diag/fsk-cortes
status: in-review
---
# Diagnóstico de cortes FSK en la cinta (#126)

## Intent

Ver en la consola y en `cas status` cada tirada FSK que el reproductor corta y repite desde su pausa, con su causa, para correlacionarla con el resultado del 65XE (CORRECCION, BOOT ERROR o carga correcta). Solo observa: no cambia la reproducción. Un corte registrado no demuestra por sí solo la causa del fallo.

## Evidencia de partida

- `menu-sio-cinta` no usa el motor FujiNet (`CONFIG_RB_CAS_ENGINE_FUJINET` apagado): carga `CassettePlayer` con `EspDataIn`.
- `EspDataIn::underruns_`, `CassettePlayer::fskUnderruns_` y `fskRestarts_` se cuentan, pero no salen en la consola ni en `cas status`. Solo el tramo descartado (`dropRun`) deja un `ESP_LOGE`.
- Carga única del 2026-11-30 (`3083e89`): corte en el bloque 081, sin tráfico SIO ni `dropRun` (comentario en #126).

## Scope

- `rb_cassette/fsk_cut_log`: registro fijo de 16 eventos, un escritor (bucle de la casetera) y un lector, sin cerrojo ni asignación: cargas y almacenamientos atómicos de 32 bits.
- `CassettePlayer::noteCut()`, llamado justo antes de cada `restartRun()` que corta una tirada con señal: cuenta por causa (`dry`, `output`, `loader`, `motor`, `switch`) y registra tiempo (ms del reloj del reproductor), segmento, offset de la tirada y valores preparados (`valuesPrepared`: se cuentan por pieza entera al dársela al codificador, antes de enviarla; no es lo que llegó a DATA IN). Un corte = un evento; un corte de la salida visto con la caída de MOTOR cuenta como `output`, no como `motor`. `load()` pone los contadores a cero.
- `cas status`: `, cuts N` al final; con N > 0, el desglose por causa. La respuesta sigue empezando por `<nombre>: ` (lo único que lee `CasTapeDeck`).
- `cas cuts` (revisión H1): muestra el siguiente evento guardado en RAM, uno por llamada, en el bucle de la casetera y solo con la cinta parada (MOTOR apagado y sin señal saliendo). Mientras suena responde `cuts: tape playing (...)` y conserva los eventos. Dice cuántos se perdieron. Sin tarea propia ni `ESP_LOGW` durante la reproducción.
- Montaje (revisión H3): un `cas mount` correcto descarta los eventos de la cinta anterior (`FskCutLog::discard()`, del lector) y pone a cero las pérdidas, como `load()` hace con los contadores. Un montaje que falla no borra nada.
- `tools/ci/check_atomic_calls.py` y CI: perfil `cutlog` sobre `fsk_cut_log.cpp.obj`.
- Sin cambios: UART2, tiempos, búferes, generación FSK, lógica de repetición, `EspDataIn`.
- No registra el fallo de la puerta de carga antes de la señal (no corta nada que haya salido por DATA IN).

## Checklist

- [x] RED de comportamiento: con la API vacía fallan 4 pruebas del registro, 9 del reproductor y 11 de `cas status`.
- [x] GREEN local: `test_fsk_cut_log` 6/6, `test_rb_cassette_player` 58 (3 ignoradas sin `RB_CAS_SAMPLES`), `test_cassette_commands` 29 (1 ignorada).
- [x] Sin eventos falsos: tiradas enteras, MOTOR caído tras tocar la tirada, tirada en vivo entregada entera, MOTOR caído esperando la puerta.
- [x] El registro no cambia lo que suena: mismo resultado con y sin registro (`test_the_log_changes_nothing_that_plays`).
- [x] Mutante: atribuir siempre a `motor` la caída de MOTOR hace fallar `test_motor_drop_after_an_output_cut_is_one_output_cut`; restaurado, pasa.
- [x] Host completo local: 113/113 (MinGW, sin sanitizers). `tools/tests` 354 OK. `check_layering`, `check_notices`, `check_fujinet_fsk` OK.
- [x] CI de `854e58a` verde (run 46338951027): ESP-IDF build, host ASan/UBSan, capas; perfil `cutlog` OK sobre `fsk_cut_log.cpp.obj` en Xtensa.
- [x] Concurrencia real (`test_fsk_cut_log_concurrency`): productor y consumidor simultáneos, 20 000 eventos por corrida, consumidor rápido y lento, plazo de 30 s. Comprueba campos, orden, sin duplicados y perdidos = números saltados. Local: 30 corridas sin fallos.
- [x] RED por mutantes del registro (3 corridas cada uno, todos fallan): sin comprobación tras copiar, sin ranura de más, perdidos mal contados, salto sin contar, publicar antes de escribir. Restaurado: pasa.
- [x] CI de `69577da` verde (run 46340376029), con el paso ThreadSanitizer (clang, `RB_TSAN`, `__tsan_init` comprobado): 3/3 sin avisos de TSan. GCC rechaza `atomic_thread_fence` con TSan; por eso clang.
- [x] Revisión de `0f49b14`: H1 (`cas_cuts` imprimía durante la señal) y H2 (`valuesPushed` prometía más precisión de la real).
- [x] H1/H2 RED: con `cas cuts` sin implementar fallan 4 pruebas de comandos (3 nuevas y el texto de uso). GREEN: `test_cassette_commands` 32 (1 ignorada); host 114/114; `tools/tests` OK.
- [x] Mutantes de la protección de H1 (todos fallan): sin protección, sin MOTOR, sin señal. Restaurado: pasa.
- [x] Revisión de `25ce865`: H1 y H2 aprobados; H3 (los eventos y las pérdidas pasaban de una cinta a otra) y H4 (nota del banco).
- [x] H3 RED: `test_mounting_a_tape_drops_the_last_tape_cuts` falla sin el descarte. GREEN: más `test_a_failed_mount_keeps_the_cuts` y `test_discard_drops_every_event_so_far`; `test_cassette_commands` 34 (1 ignorada), host 114/114, `tools/tests` 354 OK.
- [x] Mutantes de H3 (todos fallan): `discard()` vacío, sin poner a cero las pérdidas, descartar antes de validar el montaje. Restaurado: pasa.
- [ ] Revisión independiente del nuevo SHA.
- [ ] Prueba física: no autorizada.

## Riesgos

- El registro guarda los 16 cortes más recientes; con más, `cas cuts` pierde los más viejos y dice cuántos. `cas status` los cuenta todos.
- Con MOTOR sin leer (M3a sin firmar), la protección solo mira la señal.
- H4: la respuesta de `cas cuts` se imprime después, en la tarea de la consola; la protección mira la cinta al preguntar, no al imprimir. En el banco físico los eventos se consultan solo después de apagar el Atari, con la FujiNet alimentada por USB todo el tiempo (desconectar el USB la reinicia y borra el registro).
- `cas status` es más largo: un nombre muy largo puede recortar el final de la respuesta (160 B).

## Next

CI y revisión independiente. Después, con autorización: una carga de `international_karate.cas` con la consola grabada y `cas status` al final.
