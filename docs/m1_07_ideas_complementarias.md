# M1-07: ideas complementarias y trabajo faltante del `mission_manager`

M1-07 (issue #62) entrega solo el **punto de admisión**: `/uvix/register_mission`
valida, consulta permisos, acepta o rechaza y devuelve `mission_id`. El propio
issue deja fuera *"la planificación de prioridades y la persistencia robusta con
deduplicación"*. Este documento recoge lo que falta, por qué importa y en qué
issue del plan (`docs/plan_uvix.md`) debería resolverse, para no ampliar el
alcance de M1-07.

Estado de referencia: rama `feature/m1-07-gestor-ordenes`, diciembre de 2026.

## Resumen

| # | Idea / faltante | Riesgo hoy | Dónde va |
|---|---|---|---|
| 1 | Agrupar emergencias repetidas (ráfagas de `attend_help_request`) | Bajo | UVIX-02 |
| 2 | Cola acotada y saturación | Ninguno (aún no hay cola) | UVIX-08 |
| 3 | Persistencia de misiones y `request_id` tras un reinicio | Medio | UVIX-15 / O7 (T7.2), comprobado en M6 |
| 4 | El cliente detecta que falta el gestor | Medio | M1-06 (#61) y M1-10 (#65) |
| 5 | Nombre del servicio en el texto del issue | Ninguno | Corregir texto de #62 |

> UVIX-02, UVIX-08 y UVIX-15 existen en el plan pero, a la fecha, no como
> issues abiertos en GitHub. Al crearlos, copiar aquí su número y pegar en cada
> uno la sección correspondiente como criterio de aceptación.

## 1. Emergencias repetidas (ráfagas de pedir ayuda)

**Situación actual.** `attend_help_request` nunca se deniega: se acepta sin
validar forma, sin consultar permisos y **sin deduplicar** `request_id`. Diez
llamadas seguidas, aunque traigan el mismo `request_id`, crean diez `mission_id`.

**Por qué hoy no es grave.** El gestor todavía no guarda ni ejecuta misiones:
cada llamada solo produce una respuesta y un `CommandEvent`; la memoria no crece.
El problema aparece cuando exista la cola (punto 2): diez misiones de emergencia
iguales la saturarían y desplazarían a otras.

**Idea propuesta: agrupar, no rechazar.** Rechazar una emergencia contradice
"pedir ayuda nunca se deniega". En su lugar:

- Si llega una petición de ayuda del **mismo origen** (misma persona, mismo
  `track_id` o mismo lugar) dentro de una **ventana de repetición** (p. ej. 30 s,
  parámetro), se responde `accepted=true` con el **mismo `mission_id`** ya
  creado y se publica un evento indicando que se unió a la existente.
- Una emergencia de **otra persona u otro lugar** crea su propia misión.
- Con el mismo `request_id`, siempre el mismo `mission_id` (idempotencia).
- Memoria acotada: tabla de emergencias recientes con tamaño fijo y caducidad.

**Dónde va:** UVIX-02 "Recibir, validar y deduplicar eventos", cuyo alcance ya
incluye *"deduplicación y limitación de repetición por fuente"* y cuya evidencia
pide *"pruebas de duplicados… y ráfagas"*.

**Criterios sugeridos:**
- [ ] Cinco peticiones de ayuda del mismo origen dentro de la ventana generan una sola misión y las cinco reciben el mismo `mission_id`.
- [ ] Dos peticiones de ayuda de personas distintas generan dos misiones.
- [ ] La ventana es un parámetro y se prueba con tiempo controlado.
- [ ] Ninguna petición de ayuda recibe `accepted=false`.

## 2. Cola acotada y saturación

**Situación actual.** No hay cola: `max_pending` (16) solo limita las
solicitudes **esperando a `check_permission`**; por encima responde `CODE_BUSY`.
Las emergencias no pasan por ahí.

**Idea propuesta.**
- Cola con tamaño máximo; llena → rechazo explícito (`CODE_BUSY`) para
  misiones no urgentes.
- Las emergencias **nunca** se rechazan por cola llena: desplazan a la misión
  de menor prioridad e interrumpible (que queda aplazada con motivo).
- Empates por FIFO; caducidad por `deadline`; cancelación por `mission_id`.

**Dónde va:** UVIX-08 "Gestionar cola, caducidad y cancelación de misiones"
(*"cola acotada"*, *"la cola llena devuelve un rechazo explícito"*).

**Criterios sugeridos:**
- [ ] Con la cola llena, una misión `PRIORITY_SOCIAL` recibe `CODE_BUSY` y una emergencia se acepta.
- [ ] La misión desplazada queda aplazada y consultable con su motivo.

## 3. Persistencia tras un reinicio

**Situación actual.** Los `request_id` usados se guardan en un FIFO en memoria
(`dedup_capacity`, 512) y se pierden al reiniciar el nodo: tras un reinicio un
`request_id` viejo podría aceptarse otra vez. Las misiones aceptadas tampoco se
guardan.

**Idea propuesta.**
- Guardar misiones registradas y `request_id` usados en almacenamiento local
  (la misma SQLite de `uvix_data` u otra propia), con escritura transaccional.
- Al arrancar, recargar el estado para seguir rechazando duplicados.
- **Reinicio sin movimiento:** tras un reinicio el robot recuerda las misiones
  pendientes pero **no las retoma solo**; quedan en espera hasta que un
  encargado las autorice (plan, O7).
- Pensar el formato junto con la cola (punto 2) para no migrarlo dos veces.

**Dónde va:** UVIX-15 (almacenamiento local, *"los datos sobreviven al
reinicio"*) y O7 / T7.2 *"Persistencia, historial y explicación de decisiones"*;
se demuestra en M6 *"fallos y reinicio controlados"*.

**Criterios sugeridos:**
- [ ] Tras reiniciar el `mission_manager`, un `request_id` ya aceptado recibe `CODE_DUPLICATE_REQUEST`.
- [ ] Las misiones pendientes siguen consultables y ninguna empieza a ejecutarse sin autorización.
- [ ] Una escritura fallida no deja una misión a medio guardar.

## 4. El cliente detecta que falta el gestor

**Situación actual.** Si `uvix_data` no responde, el gestor rechaza con
`code=8` (eso sí está en M1-07). Pero si el que falta es el **propio
`mission_manager`**, nadie le responde al cliente: debe notarlo él.

**Idea propuesta.** Todo cliente de `/uvix/register_mission` usa
`wait_for_service` con timeout y trata la falta de respuesta como **registro
fallido**, nunca como misión aceptada. Para emergencias, reintentar y publicar
una alerta directamente (ver `docs/m1_capacidades.yaml`: *"RegisterMission no
responde → reintentar cada 1 s y publicar Alert EMERGENCY"*).

**Dónde va:** M1-06 (#61) en el código del cliente; se comprueba en M1-10 (#65)
"Verificar la integración y el manejo de fallos".

## 5. Nombre del servicio en el issue

El issue #62 propone `/mission_manager/register`; el código usa
`/uvix/register_mission`, que es el nombre del contrato vigente
(`docs/m1_interfaces.md`, `docs/m1_capacidades.yaml`,
`src/uvix_interfaces/README.md`). Hay que **corregir el texto del issue**, no el
código. Se puede cambiar con el parámetro `register_service` si algún día se
decide otro nombre.
