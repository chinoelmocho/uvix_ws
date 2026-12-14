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

#include <memory>

#include "rclcpp/rclcpp.hpp"

#include "mission_manager/mission_manager_node.hpp"

int main(int argc, char ** argv)
{
  rclcpp::init(argc, argv);
  // Ahorro en la Jetson: sin publicador de /parameter_events y un solo hilo.
  rclcpp::NodeOptions options;
  options.start_parameter_event_publisher(false);
  auto node = std::make_shared<mission_manager::MissionManagerNode>(options);
  rclcpp::executors::SingleThreadedExecutor executor;
  executor.add_node(node);
  executor.spin();
  rclcpp::shutdown();
  return 0;
}
