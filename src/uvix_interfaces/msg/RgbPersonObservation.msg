# A person in one RGB frame, with no cross-frame correspondence.
uvix_interfaces/ImageBox person_box
float32 detection_confidence
bool has_face
uvix_interfaces/ImageBox face_box

uint8 FACE_NOT_EVALUATED=0
uint8 FACE_NOT_FOUND=1
uint8 FACE_LOW_QUALITY=2
uint8 IDENTITY_UNKNOWN=3
uint8 IDENTITY_AMBIGUOUS=4
uint8 IDENTITY_CANDIDATE=5
uint8 status

# Populated only for IDENTITY_CANDIDATE. This is a visual hypothesis,
# distinct from IdentityVerification for an identified request.
string person_id
string reason
