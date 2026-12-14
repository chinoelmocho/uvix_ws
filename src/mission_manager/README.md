# mission_manager

Punto de admisión de misiones de UVIX (**M1-07**, issue #62). Recibe una
`MissionSpec`, la **acepta o la rechaza de forma explícita** con un código y, si
la acepta, devuelve el `mission_id`. **Solo registra:** una respuesta aceptada
no significa que la misión se haya ejecutado. La ejecución, la cola de prioridades
y la persistencia van en hitos posteriores.

## Arquitectura

### Dónde está en el sistema (grafo de nodos ROS 2)

Óvalos = nodos, rectángulos = topics, hexágonos = servicios. Las flechas van en
el sentido de la petición o del mensaje.

```mermaid
flowchart LR
    %% Clientes que piden registrar misiones
    INT([command_interpreter<br/>órdenes de voz/texto, M1-06])
    PER([uvix_perception<br/>caída detectada])
    SYS([power_manager / horario<br/>misiones internas])

    REG{{"/uvix/register_mission<br/>RegisterMission"}}
    MM([mission_manager])

    CHK{{"/uvix/check_permission<br/>CheckPermission"}}
    DATA([uvix_data_node<br/>personas y roles, SQLite])
    IDQ{{"/uvix/get_request_identity<br/>GetRequestIdentity"}}
    IDN([identity_manager<br/>o identidad_ficticia.py])

    EVT["/uvix/command_events<br/>CommandEvent"]
    OUT([bitácora, interfaz,<br/>gestor de órdenes])

    INT -- MissionSpec ORIGIN_STAFF/PATIENT --> REG
    PER -- MissionSpec ORIGIN_DETECTION --> REG
    SYS -- MissionSpec ORIGIN_SYSTEM/SCHEDULE --> REG
    REG --> MM
    MM -- request_id + mission_type --> CHK
    CHK --> DATA
    DATA -- request_id --> IDQ
    IDQ --> IDN
    MM -- REGISTERED / REJECTED --> EVT
    EVT --> OUT
```

El `mission_manager` es la **única puerta de entrada** de misiones: nadie más
asigna `mission_id` ni prioridad. No sabe nada de rostros ni de la base de
datos: le pregunta a `uvix_data` "¿quien hizo `request_id` puede pedir esta
operación?", y `uvix_data` a su vez obtiene la identidad del componente de
identificación. Así la identidad nunca viaja en la petición y no se puede
falsificar declarándola.

Para ver el grafo real con todo arrancado:

```bash
rqt_graph                          # nodos y topics (no dibuja servicios)
ros2 node info /mission_manager    # servicios que ofrece y que usa
```

### Recorrido de una orden (secuencia)

```mermaid
sequenceDiagram
    autonumber
    participant C as Cliente (interpreter)
    participant M as mission_manager
    participant D as uvix_data_node
    participant I as identidad
    participant E as /uvix/command_events

    C->>M: RegisterMission(MissionSpec, request_id=R1, requested_by=juan)
    M->>M: validate_spec() y ¿R1 ya usado?
    alt forma inválida o R1 repetido
        M-->>C: accepted=false, code 1/2/3/6, causa
    else forma válida
        M->>D: CheckPermission(R1, "dispense_vitamins")
        D->>I: GetRequestIdentity(R1)
        I-->>D: person_id=juan, VERIFIED
        D-->>M: allowed, evaluated_person_id=juan
        M->>M: ¿evaluated_person_id == requested_by?
        M-->>C: accepted=true, code 0, mission_id=mis-…
    end
    M->>E: CommandEvent REGISTERED / REJECTED
```

Si `uvix_data` no está o no responde en `permission_timeout_s`, el paso 4 se
corta y la respuesta es `code=8`: **nunca se asume permiso**. Las misiones
`attend_help_request` y las de origen interno (`DETECTION`, `SCHEDULE`,
`SYSTEM`) saltan directamente a la respuesta, sin consultar permisos.

### Por dentro del nodo

```mermaid
flowchart TB
    subgraph lib[mission_validator · librería sin rclcpp, probada con gtest]
        V[validate_spec<br/>forma y catálogo]
        P[evaluate_permission<br/>CheckPermission → código]
        PR[assign_priority]
        ID[make_id<br/>mis-/evt- + UUID v4]
        R[RequestIdRegistry<br/>FIFO de request_id usados]
    end
    subgraph node[MissionManagerNode · rclcpp]
        S[on_register<br/>callback del servicio]
        PEN[(pending_<br/>solicitudes esperando permiso)]
        T[temporizador 100 ms<br/>vence timeouts]
        F[finish<br/>responde + publica evento]
    end
    S --> V
    S --> R
    S -- consulta asíncrona --> PEN
    PEN -- llega respuesta --> P
    T -- vence plazo --> F
    P --> F
    S -- sin consulta --> F
    F --> ID
    F --> PR
    F --> R
```

- **Dos capas.** Todas las reglas (qué es válido, cómo se traduce un código de
  permisos, la prioridad) están en `mission_validator`, que no depende de
  ROS en ejecución: se prueban con `test/test_mission_validator.cpp` sin
  arrancar nada. El nodo solo hace la parte de ROS: recibir, preguntar,
  esperar y responder.
- **Respuesta diferida.** El servicio no contesta dentro del callback cuando
  tiene que preguntar permisos: guarda la solicitud en `pending_`, lanza
  `CheckPermission` de forma asíncrona y responde después con
  `send_response`. Así un solo hilo atiende muchas solicitudes a la vez sin
  bloquearse.
- **Timeouts.** Un único temporizador revisa `pending_` cada 100 ms; lo que
  pasa de `permission_timeout_s` se rechaza con `code=8`. El temporizador se
  apaga cuando no hay nada pendiente.
- **Un solo punto de salida.** `finish()` es el único sitio que responde:
  asigna `mission_id` si se acepta, marca el `request_id` como usado y
  publica el `CommandEvent`. Por eso toda decisión, aceptada o rechazada,
  queda en la bitácora.

## Interfaces

| Tipo | Nombre | Tipo ROS | Notas |
|---|---|---|---|
| Servicio (servidor) | `/uvix/register_mission` | `uvix_interfaces/srv/RegisterMission` | Contrato M1-02 |
| Servicio (cliente) | `/uvix/check_permission` | `uvix_interfaces/srv/CheckPermission` | Lo sirve `uvix_data` |
| Topic (pub) | `/uvix/command_events` | `uvix_interfaces/msg/CommandEvent` | `STATE_REGISTERED` o `STATE_REJECTED` con `code` y `request_id` |

El issue proponía `/mission_manager/register`; se usa `/uvix/register_mission`
porque es el nombre del contrato vigente (`uvix_interfaces/README.md`,
`docs/m1_capacidades.yaml`). Se puede cambiar con el parámetro `register_service`.

## Cómo decide

Orden de las comprobaciones (las locales primero porque son baratas):

1. **Forma de la solicitud** (`validate_spec`, sin consultar a nadie):
   - `mission_type` del catálogo → si no, `CODE_UNKNOWN_MISSION_TYPE` (2).
   - `mission_id` vacío (lo asigna el manager) y `origin` válido → si no, `CODE_INVALID_SPEC` (1).
   - Origen `STAFF`/`PATIENT`: `request_id` y `requested_by` obligatorios → `CODE_MISSING_PARAMETER` (3).
   - Origen `DETECTION`/`SCHEDULE`/`SYSTEM`: `requested_by` vacío → si no, `CODE_INVALID_SPEC`.
   - `reminder_round` con 2 o más destinatarios, `personal_reminder` con exactamente 1; sin ids vacíos ni repetidos.
   - Parámetros obligatorios del catálogo (`item`, `dose`, `message`, `song`, `track_id`), sin claves repetidas.
   - `max_duration_s >= 0`, `deadline > start_time`, `ORIGIN_SCHEDULE` con `start_time`, `report_on_failure` con `report_to`.
2. **Un solo uso por `request_id`** → `CODE_DUPLICATE_REQUEST` (6), también si otra solicitud con el mismo id sigue en trámite.
3. **Permisos** (solo orígenes `STAFF`/`PATIENT`): `CheckPermission(request_id, mission_type)`.

   | `CheckPermission.code` | `RegisterMission.code` |
   |---|---|
   | 0, 1 (y `evaluated_person_id == requested_by`) | `CODE_OK` |
   | 0, 1 con otra persona | `CODE_IDENTITY_MISMATCH` (10) |
   | 10, 14, 15 | `CODE_NOT_AUTHORIZED` (4) |
   | 11 | `CODE_UNKNOWN_MISSION_TYPE` (2) |
   | 12 | `CODE_IDENTITY_NOT_VERIFIED` (5) |
   | 13 | `CODE_IDENTITY_EXPIRED` (9) |
   | 16 | `CODE_INVALID_SPEC` (1) |
   | 20, 21, otro, sin respuesta en `permission_timeout_s`, servicio caído | `CODE_INTERNAL_ERROR` (8): nunca se asume permiso |

4. Si acepta: `mission_id = mis-<UUID v4>`, el `request_id` queda usado y se
   publica `CommandEvent` `STATE_REGISTERED`. La prioridad la fija el manager
   según el catálogo (la del solicitante se ignora; `go_charge` solo sube a 1 si
   el origen es `SYSTEM`).

**Pedir ayuda (`attend_help_request`) nunca se deniega**: se acepta al instante,
sin esperar a `check_permission` ni aplicar las comprobaciones de forma, aunque
no haya identidad ni `uvix_data` en marcha.

## Limitaciones conocidas (fuera de M1-07)

- **Pedir ayuda no se deduplica.** Como `attend_help_request` nunca se
  deniega, tampoco se rechaza por `request_id` repetido: 10 llamadas con el
  mismo `request_id` crean 10 misiones. Unificarlas es trabajo de la cola de
  prioridades / deduplicación robusta (hito posterior).
- **Los `request_id` usados viven solo en memoria.** Se recuerdan los últimos
  `dedup_capacity` (512) y se pierden al reiniciar el nodo; tras un reinicio un
  `request_id` viejo podría aceptarse otra vez. La persistencia de misiones va
  en un hito posterior.
- **El cliente detecta solo la falta del gestor.** Si el `mission_manager` no
  está, es el cliente quien debe notarlo con su propio timeout
  (`wait_for_service`); ver "Cliente sin gestor" más abajo.

## Parámetros (`config/mission_manager.yaml`)

| Parámetro | Defecto | Para qué |
|---|---|---|
| `register_service` | `/uvix/register_mission` | Nombre del servicio |
| `check_permission_service` | `/uvix/check_permission` | Servicio de permisos |
| `command_events_topic` | `/uvix/command_events` | Bitácora de órdenes |
| `permission_timeout_s` | `3.0` | Espera máxima a `check_permission` |
| `dedup_capacity` | `512` | `request_id` recordados (FIFO; memoria acotada) |
| `max_pending` | `16` | Solicitudes esperando permisos; más → `CODE_BUSY` |
| `skip_permission_check` | `false` | **Solo pruebas** sin `uvix_data` |

## Optimización para la Jetson

- **C++ (rclcpp) en lugar de Python:** el nodo ocupa del orden de 10 MB de RSS,
  frente a unos 40–50 MB de un nodo rclpy equivalente. Medir en el robot con
  `ps -o rss,cmd -C mission_manager_node`.
- **Un solo hilo y respuesta diferida:** el servicio responde con
  `send_response` cuando llega `check_permission`, así que no bloquea el
  ejecutor ni necesita `MultiThreadedExecutor` ni hilos extra.
- **Componente:** `mission_manager::MissionManagerNode` se puede cargar en un
  contenedor compartido (`container:=<nombre>`), así comparte proceso y
  participante DDS con otros nodos (ver `docs/optimizacion_ram_jetson.md`, 1.5 y 2.1).
- **Memoria acotada:** catálogo en tabla estática, `request_id` usados en un
  FIFO de tamaño fijo (`dedup_capacity`), tope de solicitudes en trámite
  (`max_pending`) y un único temporizador que se apaga si no hay nada pendiente.
- Sin publicador de `/parameter_events` en el ejecutable propio y compilación
  `Release` por defecto.

## Compilar y probar

```bash
cd ~/uvix_ws
colcon build --packages-up-to mission_manager
colcon test --packages-select mission_manager && colcon test-result --verbose
```

`test/test_mission_validator.cpp` prueba las reglas sin arrancar ROS: catálogo,
forma, parámetros, tiempos, ayuda, mapeo de códigos de permisos, prioridad,
formato de `mission_id` y la deduplicación acotada.

## Demostración manual

Cada bloque en su terminal, con el mismo `ROS_DOMAIN_ID` y `UVIX_DATA_DB` (base
con las personas ficticias; ver `uvix_data/README.md`, sección 9):

```bash
# 1) Identidad ficticia y registro de personas
python3 ~/uvix_ws/src/uvix_data/test/identidad_ficticia.py \
  ~/uvix_ws/install/mission_manager/share/mission_manager/examples/identidades_m107.json
ros2 run uvix_data uvix_data_node

# 2) Gestor
ros2 launch mission_manager mission_manager.launch.py

# 3) Comprobaciones
ros2 service list | grep register_mission
ros2 topic echo /uvix/command_events &
EX=~/uvix_ws/install/mission_manager/share/mission_manager/examples
ros2 service call /uvix/register_mission uvix_interfaces/srv/RegisterMission "$(cat $EX/01_valida_vitaminas.yaml)"
```

| Ejemplo | Resultado esperado |
|---|---|
| `01_valida_vitaminas.yaml` | `accepted=True, code=0, mission_id='mis-…'`; repetirlo → `code=6` |
| `02_invalida_falta_parametro.yaml` | `accepted=False, code=3`, sin `mission_id` |
| `03_invalida_tipo_desconocido.yaml` | `code=2` |
| `04_invalida_ronda_un_paciente.yaml` | `code=1` |
| `05_ayuda_sin_identidad.yaml` | `accepted=True` (también sin `uvix_data`) |
| `06_sistema_ir_a_cargar.yaml` | `accepted=True` sin consultar permisos |
| `07_rechazo_identidad_distinta.yaml` | `code=10` |
| `08_rechazo_solo_candidato.yaml` | `code=5` |
| `01` con `uvix_data_node` detenido | `code=8` de inmediato (servicio no disponible) |

**Cliente sin gestor:** si se detiene el `mission_manager`, un cliente que llame a
`/uvix/register_mission` debe detectar la falta de servicio con su propio
timeout (`wait_for_service`); el gestor de órdenes (M1-06) lo trata como fallo
de registro y no como misión aceptada.
