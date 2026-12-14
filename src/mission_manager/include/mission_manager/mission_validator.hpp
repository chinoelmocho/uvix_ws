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

// Reglas de admision de RegisterMission (M1-07), sin dependencias de rclcpp:
// se pueden probar con gtest sin arrancar ROS.

#ifndef MISSION_MANAGER__MISSION_VALIDATOR_HPP_
#define MISSION_MANAGER__MISSION_VALIDATOR_HPP_

#include <cstddef>
#include <cstdint>
#include <deque>
#include <random>
#include <string>
#include <unordered_set>

#include "uvix_interfaces/msg/mission_spec.hpp"
#include "uvix_interfaces/srv/check_permission.hpp"
#include "uvix_interfaces/srv/register_mission.hpp"

namespace mission_manager
{

using MissionSpec = uvix_interfaces::msg::MissionSpec;
using RegisterMission = uvix_interfaces::srv::RegisterMission;
using CheckPermission = uvix_interfaces::srv::CheckPermission;

/// Resultado de una comprobacion: code usa las constantes de RegisterMission.
struct Verdict
{
  uint16_t code{RegisterMission::Response::CODE_OK};
  std::string message;

  bool ok() const {return code == RegisterMission::Response::CODE_OK;}
};

/// Entrada del catalogo de misiones (README de uvix_interfaces, seccion 1.3).
struct MissionTypeInfo
{
  const char * type;
  uint8_t priority;
  const char * const * required_params;  // terminado en nullptr
};

/// Devuelve la entrada del catalogo o nullptr si el tipo no existe.
const MissionTypeInfo * find_mission_type(const std::string & mission_type);

/// attend_help_request: nunca se deniega (seguridad primero).
bool is_help_request(const MissionSpec & spec);

/// Solo los origenes con persona (STAFF, PATIENT) se autorizan con CheckPermission.
bool needs_permission(const MissionSpec & spec);

/// Comprobaciones locales y baratas (tipo, origen, forma, parametros, tiempos).
/// No consulta a nadie: se hace antes de llamar a /uvix/check_permission.
Verdict validate_spec(const MissionSpec & spec);

/// Prioridad que fija el manager; la del solicitante se ignora.
uint8_t assign_priority(const MissionSpec & spec);

/// Traduce la respuesta de CheckPermission y comprueba requested_by.
Verdict evaluate_permission(const MissionSpec & spec, const CheckPermission::Response & resp);

/// CheckPermission no disponible o sin respuesta: nunca se asume permiso.
Verdict permission_unavailable(const MissionSpec & spec, const std::string & why);

/// Identificador "<prefijo>" + UUID v4 (mis-..., evt-...).
std::string make_id(const char * prefix, std::mt19937_64 & rng);

/// Conjunto acotado de request_id ya usados: la memoria no crece sin limite.
/// Al llenarse olvida el mas antiguo (FIFO).
class RequestIdRegistry
{
public:
  explicit RequestIdRegistry(std::size_t capacity);

  bool contains(const std::string & request_id) const;
  void insert(const std::string & request_id);
  std::size_t size() const {return order_.size();}

private:
  std::size_t capacity_;
  std::deque<std::string> order_;
  std::unordered_set<std::string> ids_;
};

}  // namespace mission_manager

#endif  // MISSION_MANAGER__MISSION_VALIDATOR_HPP_
