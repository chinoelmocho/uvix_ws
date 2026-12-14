// Copyright 2026 UVIX
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include "mission_manager/mission_validator.hpp"

#include <cmath>
#include <cstdio>
#include <string>
#include <utility>

namespace mission_manager
{

namespace
{

using Code = RegisterMission::Response;

// Parametros obligatorios por tipo (KeyValue.key), segun el catalogo 1.3.
const char * const kNone[] = {nullptr};
const char * const kFall[] = {"track_id", nullptr};
const char * const kVitamins[] = {"item", "dose", nullptr};
const char * const kItem[] = {"item", nullptr};
const char * const kMessage[] = {"message", nullptr};
const char * const kSong[] = {"song", nullptr};

// Tabla estatica: sin reservas de memoria en tiempo de ejecucion.
const MissionTypeInfo kCatalog[] = {
  {"attend_fall", MissionSpec::PRIORITY_EMERGENCY, kFall},
  {"attend_help_request", MissionSpec::PRIORITY_EMERGENCY, kNone},
  {"dispense_vitamins", MissionSpec::PRIORITY_CARE, kVitamins},
  {"deliver_item", MissionSpec::PRIORITY_CARE, kItem},
  {"reminder_round", MissionSpec::PRIORITY_CARE, kMessage},
  {"personal_reminder", MissionSpec::PRIORITY_SOCIAL, kMessage},
  {"dance", MissionSpec::PRIORITY_SOCIAL, kSong},
  {"chat", MissionSpec::PRIORITY_SOCIAL, kNone},
  {"go_charge", MissionSpec::PRIORITY_BACKGROUND, kNone},
};

Verdict reject(uint16_t code, std::string message)
{
  return Verdict{code, std::move(message)};
}

bool is_zero(const builtin_interfaces::msg::Time & t)
{
  return t.sec == 0 && t.nanosec == 0;
}

bool before_or_equal(
  const builtin_interfaces::msg::Time & a, const builtin_interfaces::msg::Time & b)
{
  return a.sec < b.sec || (a.sec == b.sec && a.nanosec <= b.nanosec);
}

const std::string * find_param(const MissionSpec & spec, const char * key)
{
  for (const auto & kv : spec.parameters) {
    if (kv.key == key) {
      return &kv.value;
    }
  }
  return nullptr;
}

}  // namespace

const MissionTypeInfo * find_mission_type(const std::string & mission_type)
{
  for (const auto & info : kCatalog) {
    if (mission_type == info.type) {
      return &info;
    }
  }
  return nullptr;
}

bool is_help_request(const MissionSpec & spec)
{
  return spec.mission_type == MissionSpec::TYPE_ATTEND_HELP_REQUEST;
}

bool needs_permission(const MissionSpec & spec)
{
  return spec.origin == MissionSpec::ORIGIN_STAFF || spec.origin == MissionSpec::ORIGIN_PATIENT;
}

Verdict validate_spec(const MissionSpec & spec)
{
  if (spec.mission_type.empty()) {
    return reject(Code::CODE_MISSING_PARAMETER, "mission_type vacío");
  }
  const MissionTypeInfo * info = find_mission_type(spec.mission_type);
  if (info == nullptr) {
    return reject(
      Code::CODE_UNKNOWN_MISSION_TYPE, "mission_type '" + spec.mission_type +
      "' no está en el catálogo");
  }
  // Pedir ayuda nunca se deniega: no se aplican las comprobaciones de forma.
  if (is_help_request(spec)) {
    return Verdict{};
  }
  if (!spec.mission_id.empty()) {
    return reject(Code::CODE_INVALID_SPEC, "mission_id debe ir vacío; lo asigna el manager");
  }

  switch (spec.origin) {
    case MissionSpec::ORIGIN_STAFF:
    case MissionSpec::ORIGIN_PATIENT:
      if (spec.request_id.empty()) {
        return reject(Code::CODE_MISSING_PARAMETER, "request_id vacío en una orden de persona");
      }
      if (spec.requested_by.empty()) {
        return reject(Code::CODE_MISSING_PARAMETER, "requested_by vacío en una orden de persona");
      }
      break;
    case MissionSpec::ORIGIN_DETECTION:
    case MissionSpec::ORIGIN_SCHEDULE:
    case MissionSpec::ORIGIN_SYSTEM:
      if (!spec.requested_by.empty()) {
        return reject(
          Code::CODE_INVALID_SPEC,
          "requested_by debe ir vacío en orígenes internos (DETECTION, SCHEDULE, SYSTEM)");
      }
      break;
    default:
      return reject(Code::CODE_INVALID_SPEC, "origin desconocido o sin definir");
  }

  // Destinatarios: sin vacios ni repetidos.
  const auto & targets = spec.target_person_ids;
  for (std::size_t i = 0; i < targets.size(); ++i) {
    if (targets[i].empty()) {
      return reject(Code::CODE_INVALID_SPEC, "target_person_ids contiene un id vacío");
    }
    for (std::size_t j = i + 1; j < targets.size(); ++j) {
      if (targets[i] == targets[j]) {
        return reject(Code::CODE_INVALID_SPEC, "target_person_ids repetido: " + targets[i]);
      }
    }
  }
  if (spec.mission_type == MissionSpec::TYPE_REMINDER_ROUND && targets.size() < 2) {
    return reject(
      Code::CODE_INVALID_SPEC,
      "reminder_round es siempre para un grupo (2 o más target_person_ids)");
  }
  if (spec.mission_type == MissionSpec::TYPE_PERSONAL_REMINDER && targets.size() != 1) {
    return reject(
      Code::CODE_INVALID_SPEC,
      "personal_reminder tiene exactamente un target_person_id");
  }

  // Parametros: claves unicas y obligatorias presentes con valor.
  const auto & params = spec.parameters;
  for (std::size_t i = 0; i < params.size(); ++i) {
    if (params[i].key.empty()) {
      return reject(Code::CODE_INVALID_SPEC, "parameters contiene una clave vacía");
    }
    for (std::size_t j = i + 1; j < params.size(); ++j) {
      if (params[i].key == params[j].key) {
        return reject(Code::CODE_INVALID_SPEC, "parámetro repetido: " + params[i].key);
      }
    }
  }
  for (const char * const * key = info->required_params; *key != nullptr; ++key) {
    const std::string * value = find_param(spec, *key);
    if (value == nullptr || value->empty()) {
      return reject(
        Code::CODE_MISSING_PARAMETER,
        std::string("falta el parámetro '") + *key + "' para " + spec.mission_type);
    }
  }

  // Tiempos.
  if (std::isnan(spec.max_duration_s) || spec.max_duration_s < 0.0F) {
    return reject(Code::CODE_INVALID_SPEC, "max_duration_s debe ser >= 0");
  }
  if (spec.origin == MissionSpec::ORIGIN_SCHEDULE && is_zero(spec.start_time)) {
    return reject(Code::CODE_MISSING_PARAMETER, "ORIGIN_SCHEDULE requiere start_time");
  }
  if (!is_zero(spec.start_time) && !is_zero(spec.deadline) &&
    before_or_equal(spec.deadline, spec.start_time))
  {
    return reject(Code::CODE_INVALID_SPEC, "deadline debe ser posterior a start_time");
  }
  if (spec.report_on_failure && spec.report_to.empty()) {
    return reject(Code::CODE_MISSING_PARAMETER, "report_on_failure requiere report_to");
  }
  return Verdict{};
}

uint8_t assign_priority(const MissionSpec & spec)
{
  const MissionTypeInfo * info = find_mission_type(spec.mission_type);
  if (info == nullptr) {
    return MissionSpec::PRIORITY_UNSET;
  }
  // go_charge por bateria critica: solo un origen interno (power_manager) puede
  // pedir prioridad de emergencia (README, seccion 5).
  if (spec.mission_type == MissionSpec::TYPE_GO_CHARGE &&
    spec.origin == MissionSpec::ORIGIN_SYSTEM &&
    spec.priority == MissionSpec::PRIORITY_EMERGENCY)
  {
    return MissionSpec::PRIORITY_EMERGENCY;
  }
  return info->priority;
}

Verdict evaluate_permission(const MissionSpec & spec, const CheckPermission::Response & resp)
{
  if (is_help_request(spec)) {
    return Verdict{};
  }
  using P = CheckPermission::Response;
  const std::string detail = "check_permission code=" + std::to_string(resp.code) +
    (resp.message.empty() ? std::string() : ": " + resp.message);

  if (resp.allowed) {
    if (resp.code > 9) {
      // Respuesta incoherente: nunca se interpreta como permiso.
      return reject(Code::CODE_INTERNAL_ERROR, "respuesta incoherente de " + detail);
    }
    if (resp.evaluated_person_id != spec.requested_by) {
      return reject(
        Code::CODE_IDENTITY_MISMATCH,
        "requested_by='" + spec.requested_by + "' pero la identidad verificada es '" +
        resp.evaluated_person_id + "'");
    }
    return Verdict{};
  }

  switch (resp.code) {
    case P::CODE_NOT_AUTHORIZED:
    case P::CODE_PERSON_NOT_FOUND:
    case P::CODE_PERSON_INACTIVE:
      return reject(Code::CODE_NOT_AUTHORIZED, detail);
    case P::CODE_UNKNOWN_OPERATION:
      return reject(Code::CODE_UNKNOWN_MISSION_TYPE, detail);
    case P::CODE_IDENTITY_NOT_VERIFIED:
      return reject(Code::CODE_IDENTITY_NOT_VERIFIED, detail);
    case P::CODE_IDENTITY_EXPIRED:
      return reject(Code::CODE_IDENTITY_EXPIRED, detail);
    case P::CODE_INVALID_REQUEST:
      return reject(Code::CODE_INVALID_SPEC, detail);
    default:
      // 20-29 (sin decision) o desconocido: nunca asumir permiso.
      return reject(Code::CODE_INTERNAL_ERROR, "sin decisión de permisos, " + detail);
  }
}

Verdict permission_unavailable(const MissionSpec & spec, const std::string & why)
{
  if (is_help_request(spec)) {
    return Verdict{};
  }
  return reject(Code::CODE_INTERNAL_ERROR, "no se pudo consultar permisos: " + why);
}

std::string make_id(const char * prefix, std::mt19937_64 & rng)
{
  const uint64_t hi = rng();
  const uint64_t lo = rng();
  // UUID v4: version 4 y variante RFC 4122.
  const uint64_t a = (hi & 0xFFFFFFFFFFFF0FFFULL) | 0x0000000000004000ULL;
  const uint64_t b = (lo & 0x3FFFFFFFFFFFFFFFULL) | 0x8000000000000000ULL;
  char buf[48];
  std::snprintf(
    buf, sizeof(buf), "%s%08x-%04x-%04x-%04x-%012llx", prefix,
    static_cast<unsigned>(a >> 32), static_cast<unsigned>((a >> 16) & 0xFFFF),
    static_cast<unsigned>(a & 0xFFFF), static_cast<unsigned>(b >> 48),
    static_cast<unsigned long long>(b & 0xFFFFFFFFFFFFULL));  // NOLINT(runtime/int)
  return std::string(buf);
}

RequestIdRegistry::RequestIdRegistry(std::size_t capacity)
: capacity_(capacity == 0 ? 1 : capacity)
{
  ids_.reserve(capacity_);
}

bool RequestIdRegistry::contains(const std::string & request_id) const
{
  return ids_.count(request_id) > 0;
}

void RequestIdRegistry::insert(const std::string & request_id)
{
  if (request_id.empty() || contains(request_id)) {
    return;
  }
  if (order_.size() >= capacity_) {
    ids_.erase(order_.front());
    order_.pop_front();
  }
  order_.push_back(request_id);
  ids_.insert(request_id);
}

}  // namespace mission_manager
