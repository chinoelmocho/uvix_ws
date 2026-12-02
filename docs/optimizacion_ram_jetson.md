# Optimizaciones de RAM para la Jetson (UVIX)

Revisión estática de `origin/develop` @ `e6b9547` (merge del PR #71, m1-05).
Fuera de alcance: `uvix_sim` (solo corre en el PC).
Las cifras de MB son órdenes de magnitud orientativos: **medir antes y después** (sección 0).

Prioridad: 🔴 gran ahorro · 🟠 ahorro medio · 🟢 menor / buena práctica.

## Estado (rama `feature/optimizacion-ram-jetson`)

**Aplicado en código:**

- 1.2 / 5.1: RViz opcional en `display.launch.py` (`use_rviz:=false` por defecto).
- 2.1: Nav2 compuesto por defecto (`use_composition:=True`) y creación del contenedor `nav2_container` que faltaba.
- 2.3: `depth_clear.raytrace_max_range` 15 → 4.
- 2.4: `debug_trajectory_details: False`.
- 2.5 (parcial): `vy_samples: 1`.
- 2.6: `publish_voxel_map: False`.
- 2.7: `always_send_full_costmap: False` (local y global).
- 3.3 / 3.4 (parcial): `minimum_travel_distance/heading: 0.5`, `scan_buffer_size: 10` (valores por defecto de slam_toolbox) en `uvix_slam/config/slam_params.yaml`.
- 4.1 + 4.2: `uvix_data_project/settings_ros.py` (DEBUG apagado, sin admin/web), que usan `uvix_data_node` y `uvix_enroll_face_sim`. El admin, `migrate` y los tests siguen con `settings.py`. Medido: ~48 → ~46 MB de pico al importar; lo importante es que la memoria ya no crece con cada consulta SQL.
- 6.3: `COLCON_IGNORE` en `m-explore-ros2/map_merge`.

**Pendiente (requiere decisión o prueba en el robot, no se cambió):**

- 1.x: ajustes del sistema operativo de la Jetson (escritorio, servicios, swap, DDS, `MALLOC_ARENA_MAX`).
- 2.2: una sola fuente de nube de puntos / decimación (cambia cómo se limpian obstáculos; probar).
- 2.5: bajar `vx_samples` / `vtheta_samples` (afecta la suavidad del control; probar).
- 2.8 / 2.9: recortar plugins del BT y quitar `waypoint_follower` / `smoother_server` (comprobar primero qué BT XML se usa).
- 2.10: resolución del costmap global.
- 3.1: AMCL o localización en operación (decisión de arquitectura).
- 3.2: `max_laser_range` según el LiDAR real.
- 4.3 / 4.5: con `settings_ros` el grafo de migraciones ya es pequeño; los 4 hilos del ejecutor se mantienen porque `check_permission` bloquea un hilo esperando a `get_request_identity` (con menos hilos podría agotar el tiempo).
- 6.2: `visualize` de explore_lite (se usa al mapear en simulación).

---

## 0. Cómo medir (hacerlo primero, para comparar)

```bash
tegrastats --interval 1000                     # RAM total, SWAP, GPU en la Jetson
ps -eo pid,rss,comm --sort=-rss | head -25     # RSS (KB) por proceso
ros2 node list | wc -l                         # nodos vivos
```

Anotar la RAM con: sistema solo, + ros2_control, + nav2, + slam, + uvix_data.

---

## 1. Sistema (Jetson) — lo que más ahorra

| # | Prio | Acción | Por qué |
|---|------|--------|---------|
| 1.1 | 🔴 | Arrancar sin escritorio: `sudo systemctl set-default multi-user.target` | El entorno gráfico (gdm + gnome) consume varios cientos de MB. El robot no lo necesita. |
| 1.2 | 🔴 | **RViz nunca en la Jetson.** Correrlo en el PC por red (mismo `ROS_DOMAIN_ID`) | RViz2 usa ~200–400 MB + GPU. `uvix_description/launch/display.launch.py` lo lanza siempre → añadir argumento `use_rviz` (default `false`). |
| 1.3 | 🟠 | Desactivar servicios no usados (`snapd`, `docker`, `nvargus-daemon` si no hay cámara CSI, `cups`, `bluetooth` si no se usa) | Cada demonio ocupa RAM residente. |
| 1.4 | 🟠 | Swap en NVMe (no en SD) además del zram que ya trae JetPack | Evita que el OOM killer mate nav2 en un pico. Es red de seguridad, no solución. |
| 1.5 | 🟠 | Elegir DDS y limitarlo: probar `RMW_IMPLEMENTATION=rmw_cyclonedds_cpp`, o Fast DDS con perfil XML reduciendo el transporte SHM | Cada participante DDS (≈ cada proceso) reserva buffers y segmentos de memoria compartida. Menos procesos ⇒ menos participantes (ver 2.1). |
| 1.6 | 🟢 | `export MALLOC_ARENA_MAX=2` en el entorno de los nodos | glibc crea una arena por hilo; en procesos multihilo (MultiThreadedExecutor, nav2) infla el RSS por fragmentación. |

---

## 2. Navegación — `uvix_nav` (`config/nav2_params.yaml`, `launch/uvix_navigation_launch.py`)

| # | Prio | Acción | Por qué |
|---|------|--------|---------|
| 2.1 | 🔴 | **Usar composición**: `use_composition:=True` y crear el contenedor (`component_container_isolated` llamado `nav2_container`) en el launch | Hoy son 8 procesos (controller, smoother, planner, behavior, bt_navigator, waypoint_follower, velocity_smoother, lifecycle_manager). En un solo proceso se comparten librerías, rclcpp y un único participante DDS. Ojo: el launch actual carga `LoadComposableNodes` pero **no crea el contenedor** → hay que añadir el `Node(package='rclcpp_components', executable='component_container_isolated', name='nav2_container')`. |
| 2.2 | 🔴 | Nube de puntos de la cámara: `depth_mark` y `depth_clear` se suscriben **dos veces** a `/camera_lower/points` | Dos suscripciones = dos colas de PointCloud2 (una nube 640×480 son ~10 MB). Opciones: una sola fuente con `marking: True` y `clearing: True`; y/o bajar resolución/decimar la nube antes del costmap (decimation en la cámara o `depth_image_proc` con imagen reducida); QoS depth 1. |
| 2.3 | 🟠 | `depth_clear.raytrace_max_range: 15.0` → `4.0` | El costmap local es 4×4 m; trazar 15 m es trabajo y memoria inútiles. |
| 2.4 | 🟠 | `FollowPath.debug_trajectory_details: True` → `False` | Publica todas las trayectorias evaluadas (20×20 = 400) a 20 Hz. |
| 2.5 | 🟠 | DWB: `vy_samples: 5` → `1` (robot diferencial); `vx_samples: 20` → ~10; `vtheta_samples: 20` → ~15 | Menos trayectorias generadas por ciclo. |
| 2.6 | 🟠 | `voxel_layer.publish_voxel_map: True` → `False` | Solo sirve para visualizar en RViz. |
| 2.7 | 🟠 | `always_send_full_costmap: True` → `False` en local y global | Con `False` se envían solo actualizaciones; el global completo se reenvía cada segundo hoy. |
| 2.8 | 🟠 | `bt_navigator.plugin_lib_names`: dejar solo los plugins que usa el BT XML real | En Humble la lista reemplaza a la por defecto; hoy se cargan 47 librerías (`*_bt_node`), varias no usadas (`assisted_teleop`, `drive_on_heading`, `is_battery_charging`…). |
| 2.9 | 🟠 | Quitar nodos que no se usen: `waypoint_follower` (si no hay rutas de waypoints), `smoother_server` (el BT por defecto no llama a `SmoothPath`), behavior `assisted_teleop` | Cada nodo es un proceso (o, compuesto, menos memoria igualmente). |
| 2.10 | 🟢 | Global costmap a `resolution: 0.10` si el mapa es grande | Cada capa (static, obstacle, inflation, master) guarda su propia rejilla; a 0.10 m son 4× menos celdas. Evaluar si la precisión del plan sigue bien en pasillos. |
| 2.11 | 🟢 | Limpiar secciones no usadas (`amcl`, `map_server`, `map_saver`) **o** decidir AMCL vs slam_toolbox (ver 3.1) | El launch de nav no lanza amcl ni map_server; si se usan, no correr a la vez slam_toolbox en localización. |

---

## 3. SLAM / localización — `uvix_slam` (`config/slam_params.yaml`, `launch/`)

| # | Prio | Acción | Por qué |
|---|------|--------|---------|
| 3.1 | 🔴 | **En operación normal: localizar, no mapear.** Mapear una vez (idealmente con el PC/bag) y en la Jetson usar `localization` o, más ligero aún, **AMCL + map_server** con el `.yaml/.pgm` | En `mapping` slam_toolbox guarda todos los scans del grafo en RAM y crece sin límite. Cargar un `.posegraph` grande (el `PASILLO_ext.posegraph` pesaba ~23 MB en disco) también ocupa bastante más en RAM. AMCL + mapa estático es la opción más barata. |
| 3.2 | 🟠 | `max_laser_range: 25.0` → alcance real del LiDAR (p. ej. 10–12 m; AMCL ya usa 10) | Rangos mayores agrandan las rejillas de correlación y los scans guardados. |
| 3.3 | 🟠 | `minimum_travel_distance: 0.3` → ~0.5 y `minimum_travel_heading: 0.15` → ~0.5 | Menos nodos en el grafo ⇒ menos RAM al mapear. |
| 3.4 | 🟢 | `scan_buffer_size: 25` → ~10–15; `tf_buffer_duration: 30.0` → 10 | Buffers más cortos. |
| 3.5 | 🟢 | `stack_size_to_use: 40000000` (40 MB): mantener solo si se serializan mapas grandes | Es la pila del hilo de guardado. |
| 3.6 | 🟢 | `slam_launch.py` toma parámetros y `slam_prereq_checker` de **`uvix_sim`** y mapas de `~/uvix_ws/src/uvix_sim/maps` | No es RAM, pero obliga a instalar `uvix_sim` (Gazebo, modelos) en la Jetson. Mover config/mapas/checker a `uvix_slam` o `uvix_bringup` para no compilar ni instalar simulación en el robot. |
| 3.7 | 🟢 | `transform_publish_period: 0.02` (50 Hz) → 0.05 | CPU más que RAM. |

---

## 4. Datos — `uvix_data` (m1-05)

| # | Prio | Acción | Por qué |
|---|------|--------|---------|
| 4.1 | 🔴 | **`DEBUG = False`** en `uvix_data_project/settings.py` (o por variable de entorno) | Con `DEBUG=True` Django guarda cada consulta SQL en `connection.queries` (hasta 9000 por conexión, y hay una conexión por hilo del ejecutor). En un nodo que corre días es memoria que solo crece. |
| 4.2 | 🟠 | Un `settings_ros.py` mínimo para los nodos: `INSTALLED_APPS = ['django.contrib.contenttypes', 'ros2_django', 'people.apps.PeopleConfig']`, sin `MIDDLEWARE`, `TEMPLATES`, `staticfiles`, `admin`, `sessions`, `messages` | Los nodos ROS no sirven web; esas apps se importan igual. El admin puede seguir usando el `settings.py` completo. (Comprobar que `comprobar_base` siga bien: con menos apps solo verifica las migraciones de las apps instaladas.) |
| 4.3 | 🟠 | `comprobar_base()` construye el grafo completo de migraciones (`MigrationExecutor`) al arrancar | Pico de memoria al inicio que Python luego no devuelve al sistema. Alternativa ligera: consultar `django_migrations` y comparar con el nombre de la última migración de `people`, o hacer la comprobación en un subproceso. |
| 4.4 | 🟠 | `uvix_data_node` y `uvix_enroll_face_sim` son **dos procesos Python** con Django + rclpy cada uno | Cada proceso Python+rclpy+Django parte de varias decenas de MB. El simulado no debe lanzarse en el robot; cuando exista el enrolamiento real, valorar un solo proceso con ambos servicios/acción. |
| 4.5 | 🟢 | `MultiThreadedExecutor(num_threads=4)` → 2 | Solo hay 2 servicios (y 1 acción en el otro nodo). Menos hilos = menos pilas y arenas malloc (ver 1.6). |
| 4.6 | 🟢 | `CMakeLists.txt` busca `rosidl_default_generators` sin generar interfaces | No afecta RAM en ejecución; limpieza de dependencias de build. |
| 4.7 | 🟢 | Cuando lleguen embeddings faciales reales: **no** cargarlos todos en memoria en cada consulta; cachearlos en un único proceso (el de identificación) y como arrays `float32`/`float16` | Previsión para M1-03/m1-05 real. |

---

## 5. Hardware / control — `uvix_hadware`, `uvix_description`

| # | Prio | Acción | Por qué |
|---|------|--------|---------|
| 5.1 | 🔴 | `display.launch.py`: RViz opcional (ver 1.2) | |
| 5.2 | 🟢 | `uvix_system.cpp` está bien (sin asignaciones en `read/write`). Mantenerlo así en la versión real: nada de `new`, `std::string` ni logs en el bucle de 100 Hz | Asignaciones en tiempo real fragmentan memoria y causan jitter. |
| 5.3 | 🟢 | `Uvix_controllers.yaml` está duplicado en `uvix_sim` y `uvix_description` | No es RAM; riesgo de divergencia. |
| 5.4 | 🟢 | `update_rate: 100` y `publish_rate: 50` son razonables; `joint_state_broadcaster.extra_joints` (8 ruedas locas) añade carga mínima | Sin cambio necesario. |

---

## 6. Exploración — `m-explore-ros2`

| # | Prio | Acción | Por qué |
|---|------|--------|---------|
| 6.1 | 🟠 | `explore_lite` solo durante el mapeo; nunca en operación | Otro proceso suscrito al mapa completo. |
| 6.2 | 🟢 | `visualize: true` → `false` en la Jetson | Markers solo para RViz. |
| 6.3 | 🟢 | `map_merge` es multi-robot: añadir `COLCON_IGNORE` en `m-explore-ros2/map_merge` (o `--packages-skip map_merge`) | No se usa; ahorra compilación, dependencias (OpenCV) y disco en la Jetson. |

---

## 7. Paquetes vacíos aún (`uvix_bringup`, `mission_manager`, `command_interpreter`) — reglas desde ya

1. **`uvix_bringup` = un launch del robot real**: ros2_control + nav2 compuesto + localización + uvix_data, **sin RViz, sin Gazebo, sin `uvix_sim`**. Argumentos para encender/apagar cada bloque.
2. Nodos C++ nuevos como **componentes** (`rclcpp_components`) para poder meterlos en un contenedor común.
3. Agrupar los nodos Python ligeros (mission_manager, command_interpreter) en **un solo proceso** con varios nodos en un ejecutor, en vez de un proceso por nodo.
4. QoS para mensajes grandes (imágenes, nubes): `depth=1`, `best_effort`, nunca `KEEP_ALL`.
5. Modelos de IA (voz, rostros, LLM): **cargar una sola vez** en un único proceso servidor; usar TensorRT/FP16 o INT8 en la Jetson; descargar los que no estén en uso.
6. Logs: nivel `info`/`warn` en producción; nada de `debug` permanente.
7. Toda nueva feature anota en su PR la RAM medida (`ps -o rss`) del/los procesos que añade.

---

## Orden sugerido (de más a menos ahorro / esfuerzo)

1. Sin escritorio + sin RViz en la Jetson (1.1, 1.2)
2. `DEBUG=False` en uvix_data (4.1)
3. AMCL/localización en vez de mapping en operación (3.1)
4. Nav2 compuesto (2.1)
5. Una sola suscripción a la nube de puntos + decimar (2.2)
6. Ajustes de parámetros nav2/slam (2.3–2.9, 3.2–3.4)
7. `uvix_bringup` real sin dependencias de simulación (3.6, 7.1)
