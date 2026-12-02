"""Settings mínimos para los nodos ROS de uvix_data (uvix_data_node, uvix_enroll_face_sim).

Los nodos no sirven web: sin admin, sesiones, mensajes, plantillas ni estáticos.
Así se importa menos código y se ahorra RAM en la Jetson. La base de datos es la
misma que en settings.py (UVIX_DATA_DB o la ruta habitual).

Para el admin, migrate y los tests se sigue usando uvix_data_project.settings.
"""
import os

from .settings import *  # noqa: F401,F403

# Con DEBUG=True Django guarda cada consulta SQL en connection.queries (hasta
# 9000 por conexión, una conexión por hilo): en un nodo que corre días es
# memoria que solo crece. UVIX_DJANGO_DEBUG=1 lo reactiva para depurar.
DEBUG = os.environ.get("UVIX_DJANGO_DEBUG") == "1"

INSTALLED_APPS = [
    "django.contrib.contenttypes",
    "ros2_django",
    "people.apps.PeopleConfig",
]

MIDDLEWARE = []
TEMPLATES = []
AUTH_PASSWORD_VALIDATORS = []
ROOT_URLCONF = None
