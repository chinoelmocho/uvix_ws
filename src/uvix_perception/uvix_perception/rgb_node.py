"""ROS adapter for frame-level RGB identity at one observation per second."""
import os
from pathlib import Path
import time

import cv2
from cv_bridge import CvBridge, CvBridgeError
import rclpy
from rclpy.executors import ExternalShutdownException
from rclpy.node import Node
from rclpy.qos import QoSProfile, ReliabilityPolicy
from sensor_msgs.msg import Image
from uvix_interfaces.msg import ImageBox, RgbPersonObservation, RgbPersonObservations

from .rgb_identity import FaceModels, Gallery, PersonDetector, RgbIdentity


ASSET_SUBDIR = 'uvix/identidad_rgb'
STATUSES = {
    'SIN_EVALUAR': RgbPersonObservation.FACE_NOT_EVALUATED,
    'SIN_ROSTRO': RgbPersonObservation.FACE_NOT_FOUND,
    'CALIDAD_INSUFICIENTE': RgbPersonObservation.FACE_LOW_QUALITY,
    'DESCONOCIDO': RgbPersonObservation.IDENTITY_UNKNOWN,
    'DUDOSO': RgbPersonObservation.IDENTITY_AMBIGUOUS,
    'CANDIDATO': RgbPersonObservation.IDENTITY_CANDIDATE,
}


def installed_engine():
    data = Path(os.environ.get('XDG_DATA_HOME') or Path.home()/'.local/share')/ASSET_SUBDIR
    required = tuple(data/name for name in ('personas.onnx', 'yunet.onnx', 'sface.onnx'))
    missing = [str(model) for model in required if not model.is_file()]
    if missing:
        raise FileNotFoundError('Faltan recursos de percepción RGB: '+', '.join(missing))
    gallery_file = data/'referencias.json'
    gallery = Gallery.load(gallery_file) if gallery_file.is_file() else None
    arc = data/'arcface_mbf.onnx'
    has_arc = gallery is not None and gallery.arcface is not None and arc.is_file()
    if gallery is not None and gallery.arcface is not None and not arc.is_file():
        raise FileNotFoundError(f'Gallery expects secondary model at {arc}')
    face = FaceModels(data/'yunet.onnx', data/'sface.onnx', arc if has_arc else None)
    return RgbIdentity(PersonDetector(data/'personas.onnx'), face, gallery,
                       mode='cascade' if has_arc else 'sface')


def image_box(box):
    x, y, w, h = box
    return ImageBox(center_x_px=x+w/2, center_y_px=y+h/2, width_px=float(w), height_px=float(h))


def message_from_frame(image, observations):
    output = RgbPersonObservations(header=image.header, image_width=image.width, image_height=image.height)
    for item in observations['subjects']:
        person = RgbPersonObservation(
            person_box=image_box(item['person_box']), detection_confidence=item['person_score'],
            has_face=item['face_box'] is not None, status=STATUSES[item['status']],
            person_id=item['person_id'] or '', reason=item['reason'])
        if item['face_box'] is not None:
            person.face_box = image_box(item['face_box'])
        output.people.append(person)
    return output


class RgbIdentityNode(Node):
    def __init__(self, engine):
        super().__init__('rgb_identity')
        self.declare_parameter('image_topic', '/camera_upper/image_raw')
        self.engine = engine
        self.bridge = CvBridge()
        self.pending_image = None
        qos = QoSProfile(depth=1, reliability=ReliabilityPolicy.BEST_EFFORT)
        self.create_subscription(Image, self.get_parameter('image_topic').value, self.on_image, qos)
        self.publisher = self.create_publisher(RgbPersonObservations, '/uvix/perception/rgb_observations', 5)
        self.create_timer(1.0, self.process_latest)

    def on_image(self, msg):
        self.pending_image = msg, time.monotonic()

    def process_latest(self):
        pending, self.pending_image = self.pending_image, None
        if pending is None or time.monotonic()-pending[1] > 1.0:
            return
        msg = pending[0]
        try:
            bgr = self.bridge.imgmsg_to_cv2(msg, desired_encoding='bgr8')
            observations = self.engine.observe(bgr)
            self.publisher.publish(message_from_frame(msg, observations))
        except (CvBridgeError, ValueError, cv2.error, TypeError) as error:
            self.get_logger().error(f'No se pudo procesar el frame RGB: {error}', throttle_duration_sec=2.0)


def main(args=None):
    cv2.setNumThreads(2)
    rclpy.init(args=args)
    node = None
    try:
        node = RgbIdentityNode(installed_engine())
        rclpy.spin(node)
    except (KeyboardInterrupt, ExternalShutdownException):
        pass
    finally:
        if node is not None:
            node.destroy_node()
        rclpy.try_shutdown()
