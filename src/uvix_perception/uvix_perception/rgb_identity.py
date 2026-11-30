"""RGB person and face observations, with optional second-model comparison."""
from dataclasses import dataclass
import json
from pathlib import Path
import time

import cv2
import numpy as np


def unit(vector):
    vector = np.asarray(vector, dtype=np.float32).reshape(-1)
    norm = np.linalg.norm(vector)
    if not np.isfinite(norm) or norm <= 1e-8:
        raise ValueError('Invalid face vector')
    return vector / norm


class PersonDetector:
    """YOLOX COCO person detector. Boxes are x, y, width, height in RGB pixels."""

    def __init__(self, weights, size=416, score=.30):
        self.net = cv2.dnn.readNetFromONNX(str(weights))
        self.size, self.score = size, score
        grids, strides = [], []
        for stride in (8, 16, 32):
            size_in_cells = size//stride
            grid = np.stack(np.meshgrid(np.arange(size_in_cells), np.arange(size_in_cells)), axis=-1)
            grids.append(grid.reshape(-1, 2))
            strides.append(np.full((size_in_cells**2, 1), stride, np.float32))
        self.grid = np.concatenate(grids)
        self.stride = np.concatenate(strides)

    def detect(self, bgr):
        height, width = bgr.shape[:2]
        scale = min(self.size/width, self.size/height)
        shape = (max(1, int(width*scale)), max(1, int(height*scale)))
        letterbox = np.full((self.size, self.size, 3), 114, np.uint8)
        letterbox[:shape[1], :shape[0]] = cv2.resize(bgr, shape)
        self.net.setInput(cv2.dnn.blobFromImage(letterbox))
        results = self.net.forward()[0]
        if results.shape != (len(self.grid), 85):
            raise ValueError(f'Unexpected YOLOX output {results.shape}')
        person = results[:, 4]*results[:, 5]
        ids = np.flatnonzero((person >= self.score) & (results[:, 5] >= results[:, 6:].max(axis=1)))
        if not len(ids):
            return []
        center = (results[ids, :2]+self.grid[ids])*self.stride[ids]/scale
        extent = np.exp(results[ids, 2:4])*self.stride[ids]/scale
        start = np.clip(center-extent/2, 0, (width, height)).round().astype(int)
        end = np.clip(center+extent/2, 0, (width, height)).round().astype(int)
        boxes = np.concatenate((start, end-start), axis=1)
        keep = cv2.dnn.NMSBoxes(boxes.tolist(), person[ids].tolist(), self.score, .45)
        output = [{'box': boxes[i].tolist(), 'score': float(person[ids[i]])}
                  for i in np.asarray(keep, dtype=int).reshape(-1) if min(boxes[i, 2:]) >= 8]
        return sorted(output, key=lambda p: p['score']*p['box'][2]*p['box'][3], reverse=True)


class FaceModels:
    def __init__(self, yunet, sface, arcface=None):
        self.detector = cv2.FaceDetectorYN_create(str(yunet), '', (320, 320), .75, .3, 100)
        self.recognizer = cv2.FaceRecognizerSF_create(str(sface), '')
        self.arc_path = Path(arcface) if arcface else None
        self.arc = None

    def locate(self, bgr, box):
        x, y, w, h = box
        height, width = bgr.shape[:2]
        x0, y0 = max(0, x-int(.08*w)), max(0, y-int(.08*h))
        x1, y1 = min(width, x+w+int(.08*w)), min(height, y+h)
        region = bgr[y0:y1, x0:x1]
        rh, rw = region.shape[:2]
        if min(rh, rw) < 20:
            return None
        scale = min(320/rw, 320/rh)
        resized = cv2.resize(region, (max(1, int(rw*scale)), max(1, int(rh*scale))))
        canvas = np.zeros((320, 320, 3), np.uint8)
        canvas[:resized.shape[0], :resized.shape[1]] = resized
        _, faces = self.detector.detect(canvas)
        if faces is None:
            return None
        adjusted = faces.copy()
        adjusted[:, :14] /= scale
        adjusted[:, [0, 4, 6, 8, 10, 12]] += x0
        adjusted[:, [1, 5, 7, 9, 11, 13]] += y0
        plausible = [f for f in adjusted
                     if x <= f[0]+f[2]/2 <= x+w and y0 <= f[1]+f[3]/2 <= y+h*.72]
        if not plausible:
            return None
        return max(plausible, key=lambda f: float(f[14])*min(1., min(f[2:4])/100))

    def prepare(self, bgr, face):
        eye_a, eye_b, nose = face[4:10].reshape(3, 2)
        axis = eye_b-eye_a
        distance = float(axis@axis)
        if min(face[2:4]) < 32 or distance < 12**2:
            return None, 'ROSTRO_PEQUENO'
        nose_fraction = float((nose-eye_a)@axis)/distance
        if not .08 <= nose_fraction <= .92:
            return None, 'PERFIL_LATERAL'
        aligned = self.recognizer.alignCrop(bgr, face)
        gray = cv2.cvtColor(aligned, cv2.COLOR_BGR2GRAY)
        if float(cv2.Laplacian(gray, cv2.CV_64F).var()) < 20:
            return None, 'ROSTRO_BORROSO'
        return aligned, ''

    def sface_vector(self, aligned):
        return unit(self.recognizer.feature(aligned))

    def arcface_vector(self, aligned):
        if self.arc is None:
            if self.arc_path is None:
                raise ValueError('ArcFace model is not configured')
            self.arc = cv2.dnn.readNetFromONNX(str(self.arc_path))
        # The configured w600k_mbf model expects normalized RGB, 112x112.
        self.arc.setInput(cv2.dnn.blobFromImage(aligned, 1/127.5, (112, 112),
                                                (127.5, 127.5, 127.5), swapRB=True))
        return unit(self.arc.forward())


class Gallery:
    def __init__(self, data):
        if data.get('version') != 1 or not data.get('profiles'):
            raise ValueError('A non-empty version 1 gallery is required')
        profiles = data['profiles']
        self.ids = tuple(item['person_id'] for item in profiles)
        if len(set(self.ids)) != len(self.ids) or any(not item for item in self.ids):
            raise ValueError('Gallery profile IDs must be unique and non-empty')
        self.disputed = frozenset(data.get('disputed_ids', []))
        if self.disputed.difference(self.ids):
            raise ValueError('Every disputed ID must exist in the gallery')
        self.sface = self._vectors(profiles, 'sface', 128)
        self.arcface = self._vectors(profiles, 'arcface', 512)
        if self.sface is None:
            raise ValueError('SFace templates are required')

    @staticmethod
    def _vectors(profiles, key, dimension):
        if not any(key in row for row in profiles):
            return None
        if any(key not in row or len(row[key]) != dimension for row in profiles):
            raise ValueError(f'Every {key} template must have dimension {dimension}')
        return np.stack([unit(row[key]) for row in profiles])

    @classmethod
    def load(cls, path):
        return cls(json.loads(Path(path).read_text(encoding='utf-8')))

    def rank(self, vector, model):
        scores = getattr(self, model)@vector
        order = np.argsort(-scores)
        best = int(order[0])
        second = int(order[1]) if len(order)>1 else None
        return {'candidate': self.ids[best], 'similarity': float(scores[best]),
                'alternative': self.ids[second] if second is not None else None,
                'margin': float(scores[best]-scores[second]) if second is not None else None}


@dataclass(frozen=True)
class DecisionConfig:
    sface_min: float = .48
    sface_margin: float = .10
    arcface_min: float = .42
    arcface_margin: float = .08
    face_budget: int = 1

    def __post_init__(self):
        for value in (self.sface_min, self.sface_margin, self.arcface_min, self.arcface_margin):
            if not 0 <= value <= 1:
                raise ValueError('Identity thresholds must be between 0 and 1')
        if self.face_budget < 1:
            raise ValueError('face_budget must be positive')


def passes_margin(rank, minimum):
    return rank['margin'] is None or rank['margin'] >= minimum


def face_box_in_image(face, image_shape):
    height, width = image_shape[:2]
    x, y, w, h = face[:4]
    x0, y0 = np.clip(np.rint((x, y)), 0, (width, height)).astype(int)
    x1, y1 = np.clip(np.rint((x+w, y+h)), 0, (width, height)).astype(int)
    if x1 <= x0 or y1 <= y0:
        return None
    return [int(v) for v in (x0, y0, x1-x0, y1-y0)]


class RgbIdentity:
    def __init__(self, person, face, gallery, config=None, mode='cascade'):
        if mode not in ('sface', 'cascade', 'both'):
            raise ValueError('mode must be sface, cascade or both')
        if gallery is not None and mode != 'sface' and ((face.arc_path is None) != (gallery.arcface is None)):
            raise ValueError('ArcFace needs both weights and gallery templates')
        self.person, self.face, self.gallery = person, face, gallery
        self.config = config or DecisionConfig()
        self.mode = mode

    def identify(self, aligned):
        if self.gallery is None:
            return {'sface': None, 'arcface': None, 'person_id': None,
                    'status': 'DESCONOCIDO', 'reason': 'SIN_REFERENCIAS'}
        limits = self.config
        s = self.gallery.rank(self.face.sface_vector(aligned), 'sface')
        result = {'sface': s, 'arcface': None, 'person_id': None}
        if s['similarity'] < limits.sface_min:
            return dict(result, status='DESCONOCIDO', reason='SIMILITUD_BAJA')
        disputed = s['candidate'] in self.gallery.disputed
        clear = passes_margin(s, limits.sface_margin)
        available = self.face.arc_path is not None and self.gallery.arcface is not None
        if available and self.mode != 'sface' and (not clear or disputed or self.mode == 'both'):
            a = self.gallery.rank(self.face.arcface_vector(aligned), 'arcface')
            result['arcface'] = a
            if disputed or a['candidate'] in self.gallery.disputed:
                return dict(result, status='DUDOSO', reason='PERFIL_EN_REVISION')
            if (a['candidate'] == s['candidate'] and a['similarity'] >= limits.arcface_min
                    and passes_margin(a, limits.arcface_margin)):
                return dict(result, status='CANDIDATO', reason='MODELOS_DE_ACUERDO', person_id=s['candidate'])
            return dict(result, status='DUDOSO', reason='SEGUNDA_COMPARACION_INSUFICIENTE')
        if disputed:
            return dict(result, status='DUDOSO', reason='PERFIL_EN_REVISION')
        if clear:
            return dict(result, status='CANDIDATO', reason='SFACE', person_id=s['candidate'])
        return dict(result, status='DUDOSO', reason='MARGEN_BAJO')

    def observe(self, bgr):
        """Infer one frame. Subject indexes are local to this frame."""
        started = time.perf_counter()
        subjects = []
        for index, body in enumerate(self.person.detect(bgr)):
            observation = {'subject_index': index, 'person_box': body['box'],
                           'person_score': body['score'], 'face_box': None, 'landmarks': None,
                           'person_id': None, 'sface': None, 'arcface': None}
            if index >= self.config.face_budget:
                subjects.append(dict(observation, status='SIN_EVALUAR', reason='PRESUPUESTO_DE_ROSTROS'))
                continue
            face = self.face.locate(bgr, body['box'])
            if face is None:
                subjects.append(dict(observation, status='SIN_ROSTRO', reason='ROSTRO_NO_DETECTADO'))
                continue
            box = face_box_in_image(face, bgr.shape)
            if box is None:
                subjects.append(dict(observation, status='SIN_ROSTRO', reason='ROSTRO_FUERA_DEL_FRAME'))
                continue
            observation.update(face_box=box,
                               landmarks=face[4:14].round().astype(int).reshape(5, 2).tolist())
            prepared, reason = self.face.prepare(bgr, face)
            if prepared is None:
                subjects.append(dict(observation, status='CALIDAD_INSUFICIENTE', reason=reason))
            else:
                subjects.append(dict(observation, **self.identify(prepared)))
        return {'subjects': subjects, 'elapsed_ms': round(1000*(time.perf_counter()-started), 2)}
