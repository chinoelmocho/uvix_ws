# M1-03: percepción visual (contratos y fixtures)

## Entradas de cámara

| Entrada | Tipo | Uso |
|---|---|---|
| `/camera/color/image_raw` | `sensor_msgs/msg/Image` | Imagen y timestamp de adquisición. |
| `/camera/color/camera_info` | `sensor_msgs/msg/CameraInfo` | Intrínsecos, distorsión y frame óptico. |
| `/camera/depth/points` | `sensor_msgs/msg/PointCloud2` (opcional) | Geometría 3D cuando la fuente y TF sean válidos. |

Un bbox usa píxeles de la imagen indicada por `camera_id` y el `header`. No se infiere profundidad de un bbox. Las poses declaran `COORDINATES_PIXELS_2D` o `COORDINATES_METERS_3D`; una articulación ausente lleva `present=false` y visibilidad cero.

## Topics

| Topic | Tipo | Asociación |
|---|---|---|
| `/perception/people` | `uvix_interfaces/msg/PeopleObservations` | `track_id` temporal, `camera_id`, `source_id`, `tracker_session_id`, bbox, calidad y posición 3D opcional. |
| `/perception/body_poses` | `uvix_interfaces/msg/BodyPoseArray` | `track_id`, articulaciones, frame y espacio de coordenadas. |
| `/perception/face_matches` | `uvix_interfaces/msg/FaceMatchArray` | `track_id` y resultado `CANDIDATE`, `KNOWN`, `UNKNOWN` o `INSUFFICIENT_QUALITY`. No contiene permisos. |
| `/perception/gestures` | `uvix_interfaces/msg/GestureEvent` | Evento final con `event_id`, track/session, calidad, persistencia y vencimiento. |

`person_id` puede quedar vacío. Las fuentes no asignan la identidad mirando la cara más cercana ni convierten una cara conocida en autorización. Las matrices y eventos llevan `valid_for=1 s`; los consumidores comprueban `header.stamp + valid_for` y no conservan datos vencidos. Los topics de fixture usan QoS confiable; el de eventos también retiene el último evento para suscriptores tardíos, que deben descartar eventos vencidos.

## Gestos iniciales y duplicados

Vocabulario: `HAND_RAISED`, `WAVE`, `HELP_SIGN`. Se requieren 0.5 s de persistencia. El evento se publica una vez mientras el gesto siga presente; para emitirlo de nuevo debe desaparecer y volver a detectarse. La clave de deduplicación es `(tracker_session_id, track_id, gesture)`.

## Proveedores sintéticos

`synthetic_perception.launch.py` recorre `known`, `unknown`, `partial_pose`, `gesture`, `low_quality` y `empty`; se puede seleccionar un caso con `scenario:=...`. La salida se identifica como `synthetic_fixture`. Los fixtures validan los contratos y la caducidad de observaciones; no son inferencias de visión.

```bash
ros2 launch uvix_perception synthetic_perception.launch.py scenario:=all
ros2 topic echo /perception/people
ros2 topic echo /perception/body_poses
ros2 topic echo /perception/face_matches
ros2 topic echo /perception/gestures
```

## Observaciones RGB sin seguimiento

El nodo `rgb_identity` recibe `sensor_msgs/msg/Image` de la cámara compartida. La
entrada predeterminada en Gazebo es `/camera_upper/image_raw`. Cada segundo toma
el frame más reciente y publica `RgbPersonObservations` en
`/uvix/perception/rgb_observations`. El mensaje conserva el timestamp, el frame
óptico y el tamaño de la imagen. Las cajas de persona y rostro reutilizan
`ImageBox`: centro, ancho y alto en píxeles de esa imagen. El índice del arreglo
solo tiene significado dentro del frame. El presupuesto inicial evalúa el rostro
del cuerpo principal y distingue los demás cuerpos como `FACE_NOT_EVALUATED`.

YuNet localiza el rostro y sus puntos de alineación. SFace compara el recorte
con las referencias inscritas. La segunda comparación se ejecuta cuando el
resultado es ambiguo y el recurso ArcFace está instalado. Un `person_id` sale
únicamente como hipótesis `IDENTITY_CANDIDATE` y conserva su estado. La verificación
de una orden corresponde a `IdentityVerification` y se vincula a `request_id`.

Los recursos locales de instalación están en `uvix/identidad_rgb` dentro de
`XDG_DATA_HOME` o de `~/.local/share`. El nodo busca `personas.onnx` (YOLOX Nano),
`yunet.onnx` (YuNet compatible con OpenCV instalado), `sface.onnx` y, si las
referencias contienen ese descriptor, `arcface_mbf.onnx` (w600k_mbf). El archivo
`referencias.json` contiene `version: 1`, `profiles` con `person_id` y un vector
`sface` de 128 elementos y, de forma opcional y consistente para todo el registro,
un vector `arcface` de 512. `disputed_ids` permite mantener candidatos en revisión.
Si aún faltan referencias, el nodo sigue publicando las cajas y devuelve
identidad desconocida para rostros evaluables. El paquete contiene la inferencia y
el adaptador ROS. La preparación de datos de validación y las plantillas de prueba
se ejecutan en un entorno separado.

### Instalación y comprobación

Desde la raíz del workspace ROS 2 Humble:

```bash
source /opt/ros/humble/setup.bash
rosdep install --from-paths src/uvix_interfaces src/uvix_perception --ignore-src -r -y
colcon build --packages-up-to uvix_perception
source install/setup.bash
```

Instalar localmente estos tres pesos con los nombres requeridos por el nodo.
Las revisiones y sumas corresponden a los archivos probados con OpenCV 4.5.4.

```bash
assets="${XDG_DATA_HOME:-$HOME/.local/share}/uvix/identidad_rgb"
mkdir -p "$assets"
cd "$assets"
zoo=https://media.githubusercontent.com/media/opencv/opencv_zoo/7e062e54cf5410c09b795ff71b4a255e58498c79
curl -fL https://github.com/Megvii-BaseDetection/YOLOX/releases/download/0.1.1rc0/yolox_nano.onnx -o personas.onnx
curl -fL "$zoo/models/face_detection_yunet/face_detection_yunet_2022mar.onnx" -o yunet.onnx
curl -fL "$zoo/models/face_recognition_sface/face_recognition_sface_2021dec.onnx" -o sface.onnx
sha256sum -c <<'SUMS'
c789161ed43c8269fcd4e67c67eeeb4e80c622da2eb296a20bc6007bd18a0b7d  personas.onnx
50ef07f702a31741ca46a4c0d947773b64143b9362780237bf0d427d6c79bab7  yunet.onnx
0ba9fbfa01b5270c96627c4ef784da859931e02f04419c829e83484087c34e79  sface.onnx
SUMS
```

La segunda comparación es opcional. Para el ensayo se usó `w600k_mbf.onnx` de
[`buffalo_sc.zip` de InsightFace v0.7](https://github.com/deepinsight/insightface/releases/tag/v0.7)
como `arcface_mbf.onnx`. Su SHA-256 es
`9cc6e4a75f0e2bf0b1aed94578f144d15175f357bdc05e815e5c4a02b319eb4f`.
Los pesos publicados por InsightFace se ofrecen para
[investigación no comercial](https://github.com/deepinsight/insightface/tree/master/python-package#license).
Verificar los términos de los pesos elegidos antes del despliegue.

Con un publicador RGB activo, ejecutar:

```bash
ros2 run uvix_perception rgb_identity --ros-args -p image_topic:=/camera_upper/image_raw
ros2 topic echo /uvix/perception/rgb_observations
```

Una persona visible produce una caja con el timestamp de la imagen. Con los
tres pesos básicos y sin referencias inscritas, el estado de una cara evaluable
es `IDENTITY_UNKNOWN`. Una imagen sin personas produce `people: []`. Los perfiles
inscritos y sus descriptores se provisionan por separado. El proveedor sintético
conserva sus topics y mensajes habituales.

## Pendiente que hay que acordar con SLAM y navegación

- Acordar el tipo y nombre del topic de seguimiento. El catálogo propone
  `vision_msgs/Detection3DArray` para `/uvix/perception/person_tracks`. Definir
  cómo representar una observación que solo tiene caja 2D y cómo enlazarla con
  su `track_id` y `tracker_session_id` en el futuro.
- Cuando esté disponible la profundidad, asociar una medición válida con la
  persona por tiempo, calibración y TF. Acordar posición métrica, incertidumbre,
  timestamp y vigencia. Una caja RGB sola carece de distancia observable.
- Probar una capa de visualización de personas sobre el mapa de SLAM. Mostrar
  una marca con posición en `map`, `track_id` e identidad opcional si está
  confirmada. Retirar la marca al caducar la pista. Mantener esa capa dinámica
  separada de la ocupación estática de SLAM.
