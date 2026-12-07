
import os

from ament_index_python.packages import get_package_share_directory

from launch import LaunchDescription
from launch.actions import (DeclareLaunchArgument, LogInfo, OpaqueFunction,
                            RegisterEventHandler)
from launch.event_handlers import OnProcessExit
from launch.substitutions import LaunchConfiguration
from launch_ros.actions import Node

MAPS_DIR = os.path.expanduser('~/uvix_ws/src/uvix_sim/maps')


def resolve_map(name):
    """'PASILLO' → MAPS_DIR/PASILLO; ruta absoluta se deja igual; quita extensión."""
    if not name:
        return ''
    path = name if os.path.isabs(name) else os.path.join(MAPS_DIR, name)
    root, ext = os.path.splitext(path)
    return root if ext in ('.posegraph', '.data', '.yaml', '.pgm') else path


def launch_setup(context):
    mode = LaunchConfiguration('mode').perform(context).strip().lower()
    map_file = resolve_map(LaunchConfiguration('map').perform(context).strip())
    start_pose = LaunchConfiguration('start_pose').perform(context).strip()
    sim_txt = LaunchConfiguration('use_sim_time').perform(context).strip().lower()

    if sim_txt not in ('true', 'false'):
        return [LogInfo(msg=f"[slam_launch] ERROR: use_sim_time:={sim_txt} no válido "
                            "(usa true o false)")]
    # true  = simulación (reloj de Gazebo en /clock)
    # false = robot real (reloj del sistema). Los topics son los mismos.
    use_sim_time = sim_txt == 'true'

    if mode not in ('mapping', 'localization'):
        return [LogInfo(msg=f"[slam_launch] ERROR: mode:={mode} no válido "
                            "(usa mapping o localization)")]
    if mode == 'localization' and not map_file:
        return [LogInfo(msg='[slam_launch] ERROR: mode:=localization necesita map:=<nombre>')]
    if map_file and not os.path.isfile(map_file + '.posegraph'):
        return [LogInfo(msg=f'[slam_launch] ERROR: no existe {map_file}.posegraph')]

    overrides = {'use_sim_time': use_sim_time, 'mode': mode}
    if map_file:
        overrides['map_file_name'] = map_file
        if start_pose:
            overrides['map_start_pose'] = [float(v) for v in start_pose.replace(',', ' ').split()]
            overrides['map_start_at_dock'] = False
        else:
            overrides['map_start_at_dock'] = True

    prereq_checker = Node(
        package='uvix_sim',
        executable='slam_prereq_checker',
        name='slam_prereq_checker',
        output='screen',
        parameters=[{'use_sim_time': use_sim_time,
                     'timeout': LaunchConfiguration('prereq_timeout')}],
    )

    slam_toolbox = Node(
        package='slam_toolbox',
        executable=('localization_slam_toolbox_node' if mode == 'localization'
                    else 'async_slam_toolbox_node'),
        name='slam_toolbox',
        output='screen',
        parameters=[LaunchConfiguration('slam_params'), overrides],
    )

    desc = (f'{mode}, ' + (f'mapa {map_file}' if map_file else 'mapa nuevo')
            + (', tiempo simulado' if use_sim_time else ', tiempo real'))

    def on_checker_exit(event, context):
        if event.returncode == 0:
            return [LogInfo(msg=f'[slam_launch] Sensores + EKF listos → slam_toolbox ({desc})'),
                    slam_toolbox]
        origen = 'sim_launch.py' if use_sim_time else 'el bringup del robot'
        return [LogInfo(msg='[slam_launch] ERROR: sensores/EKF no listos. '
                            f'¿Está corriendo {origen}? Revisa la tabla del checker.')]

    start_slam = RegisterEventHandler(OnProcessExit(
        target_action=prereq_checker,
        on_exit=on_checker_exit,
    ))

    return [prereq_checker, start_slam]


def generate_launch_description():

    # Antes apuntaba a uvix_sim/config/slam_params.yaml, que no existe.
    pkg_share = get_package_share_directory('uvix_slam')
    default_slam_params = os.path.join(pkg_share, 'config', 'slam_params.yaml')

    declare_slam_params = DeclareLaunchArgument(
        'slam_params', default_value=default_slam_params,
        description='Parámetros de slam_toolbox',
    )
    declare_use_sim_time = DeclareLaunchArgument(
        'use_sim_time', default_value='true',
        description='true = simulación (reloj de Gazebo), false = robot real (reloj del sistema)',
    )
    declare_mode = DeclareLaunchArgument(
        'mode', default_value='mapping',
        description='mapping (crear/ampliar mapa) o localization (solo localizarse)',
    )
    declare_map = DeclareLaunchArgument(
        'map', default_value='',
        description='Mapa serializado: nombre en maps/ o ruta absoluta, sin extensión. '
                    'Vacío = mapa nuevo (solo en mapping)',
    )
    declare_start_pose = DeclareLaunchArgument(
        'start_pose', default_value='',
        description='"x y yaw" inicial en el mapa cargado. Vacío = pose del dock del mapa',
    )
    declare_prereq_timeout = DeclareLaunchArgument(
        'prereq_timeout', default_value='120.0',
        description='Segundos máximos esperando sensores + EKF antes de abortar SLAM',
    )

    return LaunchDescription([
        declare_slam_params,
        declare_use_sim_time,
        declare_mode,
        declare_map,
        declare_start_pose,
        declare_prereq_timeout,
        OpaqueFunction(function=launch_setup),
    ])
