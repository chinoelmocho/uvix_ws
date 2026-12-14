cmake_minimum_required(VERSION 3.8)
project(mission_manager)

# Release por defecto: binario mas pequeno y rapido en la Jetson.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

if(NOT CMAKE_CXX_STANDARD)
  set(CMAKE_CXX_STANDARD 17)
endif()

if(CMAKE_COMPILER_IS_GNUCXX OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

find_package(ament_cmake REQUIRED)
find_package(rclcpp REQUIRED)
find_package(rclcpp_components REQUIRED)
find_package(uvix_interfaces REQUIRED)

# Reglas de admision sin rclcpp (las usan el nodo y las pruebas).
add_library(mission_validator SHARED src/mission_validator.cpp)
target_include_directories(mission_validator PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:include>)
ament_target_dependencies(mission_validator uvix_interfaces)

# Componente: se puede cargar en un contenedor compartido (un proceso y un
# participante DDS para varios nodos) o lanzar como ejecutable propio.
add_library(mission_manager_component SHARED src/mission_manager_node.cpp)
target_link_libraries(mission_manager_component mission_validator)
ament_target_dependencies(mission_manager_component rclcpp rclcpp_components uvix_interfaces)
rclcpp_components_register_nodes(mission_manager_component
  "mission_manager::MissionManagerNode")

add_executable(mission_manager_node src/main.cpp)
target_link_libraries(mission_manager_node mission_manager_component)
ament_target_dependencies(mission_manager_node rclcpp)

install(TARGETS mission_validator mission_manager_component
  ARCHIVE DESTINATION lib
  LIBRARY DESTINATION lib
  RUNTIME DESTINATION bin)
install(TARGETS mission_manager_node DESTINATION lib/${PROJECT_NAME})
install(DIRECTORY include/ DESTINATION include)
install(DIRECTORY config launch examples DESTINATION share/${PROJECT_NAME})

if(BUILD_TESTING)
  find_package(ament_cmake_gtest REQUIRED)
  ament_add_gtest(test_mission_validator test/test_mission_validator.cpp)
  target_link_libraries(test_mission_validator mission_validator)

  find_package(ament_lint_auto REQUIRED)
  # the following line skips the linter which checks for copyrights
  # comment the line when a copyright and license is added to all source files
  set(ament_cmake_copyright_FOUND TRUE)
  # the following line skips cpplint (only works in a git repo)
  # comment the line when this package is in a git repo and when
  # a copyright and license is added to all source files
  set(ament_cmake_cpplint_FOUND TRUE)
  ament_lint_auto_find_test_dependencies()
endif()

ament_export_include_directories(include)
ament_export_libraries(mission_validator)
ament_export_dependencies(uvix_interfaces)
ament_package()
