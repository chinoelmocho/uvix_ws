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

#ifndef MISSION_MANAGER__MISSION_MANAGER_NODE_HPP_
#define MISSION_MANAGER__MISSION_MANAGER_NODE_HPP_

#include <chrono>
#include <cstdint>
#include <memory>
#include <random>
#include <string>
#include <unordered_map>

#include "rclcpp/rclcpp.hpp"
#include "uvix_interfaces/msg/command_event.hpp"

#include "mission_manager/mission_validator.hpp"

namespace mission_manager
{

/// Punto de admision de misiones (M1-07).
///
/// Sirve RegisterMission con respuesta diferida: mientras espera a
/// /uvix/check_permission no bloquea el ejecutor ni necesita hilos extra, asi que
/// funciona con SingleThreadedExecutor o dentro de un contenedor de componentes.
/// Solo registra: aceptar una mision no significa que se haya ejecutado.
class MissionManagerNode : public rclcpp::Node
{
public:
  explicit MissionManagerNode(const rclcpp::NodeOptions & options = rclcpp::NodeOptions());

private:
  using Service = rclcpp::Service<RegisterMission>;
  using CommandEvent = uvix_interfaces::msg::CommandEvent;
  using Clock = std::chrono::steady_clock;

  struct Pending
  {
    std::shared_ptr<rmw_request_id_t> header;
    std::shared_ptr<RegisterMission::Request> request;
    Clock::time_point deadline;
    int64_t client_request_id;
  };

  void on_register(
    std::shared_ptr<Service> service,
    std::shared_ptr<rmw_request_id_t> header,
    std::shared_ptr<RegisterMission::Request> request);
  void on_permission(uint64_t key, CheckPermission::Response::SharedPtr response);
  void on_timeout_check();

  /// Cierra una solicitud: asigna mission_id si se acepta, responde y publica el evento.
  void finish(
    rmw_request_id_t & header, const RegisterMission::Request & request,
    const Verdict & verdict);

  // Parametros.
  std::chrono::nanoseconds permission_timeout_;
  bool skip_permission_check_;
  std::size_t max_pending_;

  std::shared_ptr<Service> service_;
  rclcpp::Client<CheckPermission>::SharedPtr permission_client_;
  rclcpp::Publisher<CommandEvent>::SharedPtr events_pub_;
  rclcpp::TimerBase::SharedPtr timeout_timer_;

  RequestIdRegistry used_request_ids_;
  std::unordered_map<uint64_t, Pending> pending_;
  uint64_t next_key_{0};
  std::mt19937_64 rng_;
};

}  // namespace mission_manager

#endif  // MISSION_MANAGER__MISSION_MANAGER_NODE_HPP_
