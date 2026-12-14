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

#include "mission_manager/mission_manager_node.hpp"

#include <algorithm>
#include <memory>
#include <string>
#include <utility>

#include "rclcpp_components/register_node_macro.hpp"

namespace mission_manager
{

MissionManagerNode::MissionManagerNode(const rclcpp::NodeOptions & options)
: Node("mission_manager", options),
  used_request_ids_(static_cast<std::size_t>(
      std::max<int64_t>(1, declare_parameter<int64_t>("dedup_capacity", 512)))),
  rng_(std::random_device{}())
{
  const auto register_service =
    declare_parameter<std::string>("register_service", "/uvix/register_mission");
  const auto permission_service =
    declare_parameter<std::string>("check_permission_service", "/uvix/check_permission");
  const auto events_topic =
    declare_parameter<std::string>("command_events_topic", "/uvix/command_events");
  const double timeout_s = declare_parameter<double>("permission_timeout_s", 3.0);
  skip_permission_check_ = declare_parameter<bool>("skip_permission_check", false);
  max_pending_ = static_cast<std::size_t>(
    std::max<int64_t>(1, declare_parameter<int64_t>("max_pending", 16)));

  permission_timeout_ = std::chrono::duration_cast<std::chrono::nanoseconds>(
    std::chrono::duration<double>(std::max(0.1, timeout_s)));

  // Bitacora de ordenes: fiable y con cola corta (mensajes pequenos y poco frecuentes).
  events_pub_ = create_publisher<CommandEvent>(events_topic, rclcpp::QoS(10).reliable());

  permission_client_ = create_client<CheckPermission>(permission_service);

  // Firma con rmw_request_id_t: respuesta diferida (se contesta con send_response).
  service_ = create_service<RegisterMission>(
    register_service,
    [this](
      std::shared_ptr<Service> service, std::shared_ptr<rmw_request_id_t> header,
      std::shared_ptr<RegisterMission::Request> request) {
      on_register(service, header, request);
    });

  // Un solo temporizador para todos los plazos; se apaga cuando no hay nada pendiente.
  timeout_timer_ = create_wall_timer(
    std::chrono::milliseconds(100), [this]() {on_timeout_check();});
  timeout_timer_->cancel();

  if (skip_permission_check_) {
    RCLCPP_WARN(
      get_logger(),
      "skip_permission_check=true: se aceptan órdenes de personas SIN consultar permisos. "
      "Solo para pruebas; nunca en el robot.");
  }
  RCLCPP_INFO(
    get_logger(), "Servicio %s listo (permisos: %s, timeout %.1f s)",
    service_->get_service_name(),
    skip_permission_check_ ? "desactivados" : permission_client_->get_service_name(),
    std::max(0.1, timeout_s));
}

void MissionManagerNode::on_register(
  std::shared_ptr<Service>/*service*/,
  std::shared_ptr<rmw_request_id_t> header,
  std::shared_ptr<RegisterMission::Request> request)
{
  const MissionSpec & spec = request->mission;
  const bool help = is_help_request(spec);

  Verdict verdict = validate_spec(spec);
  if (!verdict.ok()) {
    finish(*header, *request, verdict);
    return;
  }

  // Un request_id autoriza una sola mision (tambien mientras otra esta en tramite).
  if (!help && !spec.request_id.empty()) {
    bool in_flight = false;
    for (const auto & item : pending_) {
      if (item.second.request->mission.request_id == spec.request_id) {
        in_flight = true;
        break;
      }
    }
    if (in_flight || used_request_ids_.contains(spec.request_id)) {
      finish(
        *header, *request,
        Verdict{RegisterMission::Response::CODE_DUPLICATE_REQUEST,
          "request_id '" + spec.request_id + "' ya se usó"});
      return;
    }
  }

  // Pedir ayuda se acepta al instante: una emergencia no espera a la consulta de
  // permisos (nunca se deniega). Los origenes internos no tienen persona que verificar.
  if (help || !needs_permission(spec) || skip_permission_check_) {
    finish(*header, *request, Verdict{});
    return;
  }
  if (!permission_client_->service_is_ready()) {
    finish(*header, *request, permission_unavailable(spec, "servicio no disponible"));
    return;
  }
  if (pending_.size() >= max_pending_) {
    finish(
      *header, *request,
      Verdict{RegisterMission::Response::CODE_BUSY, "demasiadas solicitudes en trámite"});
    return;
  }

  auto check = std::make_shared<CheckPermission::Request>();
  check->request_id = spec.request_id;
  check->operation = spec.mission_type;

  const uint64_t key = next_key_++;
  auto sent = permission_client_->async_send_request(
    check, [this, key](rclcpp::Client<CheckPermission>::SharedFuture future) {
      on_permission(key, future.get());
    });
  pending_.emplace(
    key, Pending{header, request, Clock::now() + permission_timeout_, sent.request_id});
  if (timeout_timer_->is_canceled()) {
    timeout_timer_->reset();
  }
}

void MissionManagerNode::on_permission(
  uint64_t key, CheckPermission::Response::SharedPtr response)
{
  auto it = pending_.find(key);
  if (it == pending_.end()) {
    return;  // ya se respondio por timeout
  }
  Pending item = std::move(it->second);
  pending_.erase(it);
  finish(*item.header, *item.request, evaluate_permission(item.request->mission, *response));
}

void MissionManagerNode::on_timeout_check()
{
  const auto now = Clock::now();
  for (auto it = pending_.begin(); it != pending_.end(); ) {
    if (now < it->second.deadline) {
      ++it;
      continue;
    }
    Pending item = std::move(it->second);
    it = pending_.erase(it);
    permission_client_->remove_pending_request(item.client_request_id);
    finish(
      *item.header, *item.request,
      permission_unavailable(item.request->mission, "sin respuesta dentro del timeout"));
  }
  if (pending_.empty()) {
    timeout_timer_->cancel();
  }
}

void MissionManagerNode::finish(
  rmw_request_id_t & header, const RegisterMission::Request & request,
  const Verdict & verdict)
{
  const MissionSpec & spec = request.mission;
  RegisterMission::Response response;
  response.code = verdict.code;
  response.accepted = verdict.ok();

  if (response.accepted) {
    response.mission_id = make_id("mis-", rng_);
    if (!is_help_request(spec)) {
      used_request_ids_.insert(spec.request_id);
    }
    // Solo registro: la ejecucion es de otro hito.
    response.message = "Misión " + response.mission_id + " registrada (" + spec.mission_type +
      ", prioridad " + std::to_string(assign_priority(spec)) + "); aún no se ha ejecutado";
    RCLCPP_INFO(
      get_logger(), "ACEPTADA request_id=%s tipo=%s -> %s", spec.request_id.c_str(),
      spec.mission_type.c_str(), response.mission_id.c_str());
  } else {
    response.message = verdict.message;
    RCLCPP_WARN(
      get_logger(), "RECHAZADA request_id=%s tipo=%s code=%u: %s", spec.request_id.c_str(),
      spec.mission_type.c_str(), static_cast<unsigned>(verdict.code), verdict.message.c_str());
  }
  service_->send_response(header, response);

  CommandEvent event;
  event.header.stamp = now();
  event.event_id = make_id("evt-", rng_);
  event.request_id = spec.request_id;
  event.mission_id = response.mission_id;
  event.source = get_name();
  event.state = response.accepted ? CommandEvent::STATE_REGISTERED : CommandEvent::STATE_REJECTED;
  event.code = response.code;
  event.detail = response.message;
  events_pub_->publish(event);
}

}  // namespace mission_manager

RCLCPP_COMPONENTS_REGISTER_NODE(mission_manager::MissionManagerNode)
