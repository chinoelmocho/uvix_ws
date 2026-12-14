"""
Arranca el mission_manager (M1-07).

Por defecto, como proceso propio con un solo hilo. Con container:=<nombre> se
carga como componente en un contenedor ya existente (p. ej. el de la base de
ordenes), asi comparte proceso y participante DDS con otros nodos.
"""

import os

from ament_index_python.packages import get_package_share_directory
from launch import LaunchDescription
from launch.actions import DeclareLaunchArgument
from launch.conditions import IfCondition, UnlessCondition
from launch.substitutions import LaunchConfiguration, PythonExpression
from launch_ros.actions import LoadComposableNodes, Node
from launch_ros.descriptions import ComposableNode


def generate_launch_description():
    default_params = os.path.join(
        get_package_share_directory('mission_manager'), 'config', 'mission_manager.yaml')

    params_file = LaunchConfiguration('params_file')
    container = LaunchConfiguration('container')
    skip = LaunchConfiguration('skip_permission_check')
    use_container = PythonExpression(["'", container, "' != ''"])

    overrides = {'skip_permission_check': skip}

    return LaunchDescription([
        DeclareLaunchArgument('params_file', default_value=default_params),
        DeclareLaunchArgument(
            'container', default_value='',
            description='Contenedor de componentes donde cargarlo; vacio = proceso propio'),
        DeclareLaunchArgument(
            'skip_permission_check', default_value='false',
            description='true solo en pruebas sin uvix_data'),

        Node(
            package='mission_manager',
            executable='mission_manager_node',
            name='mission_manager',
            output='screen',
            parameters=[params_file, overrides],
            condition=UnlessCondition(use_container),
        ),
        LoadComposableNodes(
            target_container=container,
            composable_node_descriptions=[ComposableNode(
                package='mission_manager',
                plugin='mission_manager::MissionManagerNode',
                name='mission_manager',
                parameters=[params_file, overrides],
            )],
            condition=IfCondition(use_container),
        ),
    ])
