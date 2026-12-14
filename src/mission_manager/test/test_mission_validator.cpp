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

#include <gtest/gtest.h>

#include <cmath>
#include <random>
#include <regex>
#include <set>
#include <string>

#include "mission_manager/mission_validator.hpp"

using mission_manager::CheckPermission;
using mission_manager::MissionSpec;
using mission_manager::RegisterMission;
using Code = RegisterMission::Response;

namespace
{

uvix_interfaces::msg::KeyValue kv(const std::string & key, const std::string & value)
{
  uvix_interfaces::msg::KeyValue out;
  out.key = key;
  out.value = value;
  return out;
}

// Orden valida de un encargado (ejemplo dispensar_vitaminas del README).
MissionSpec staff_vitamins()
{
  MissionSpec s;
  s.mission_type = MissionSpec::TYPE_DISPENSE_VITAMINS;
  s.origin = MissionSpec::ORIGIN_STAFF;
  s.request_id = "req-0001";
  s.requested_by = "staff_juan";
  s.target_person_ids = {"pat_maria", "pat_pedro"};
  s.parameters = {kv("item", "vitamina C"), kv("dose", "1")};
  return s;
}

CheckPermission::Response allowed(const std::string & person)
{
  CheckPermission::Response r;
  r.allowed = true;
  r.code = CheckPermission::Response::CODE_ALLOWED;
  r.evaluated_person_id = person;
  return r;
}

CheckPermission::Response denied(uint16_t code)
{
  CheckPermission::Response r;
  r.allowed = false;
  r.code = code;
  return r;
}

}  // namespace

TEST(Catalog, AllMissionSpecTypesAreKnown)
{
  for (const char * t : {"attend_fall", "attend_help_request", "dispense_vitamins",
      "deliver_item", "reminder_round", "personal_reminder", "dance", "chat", "go_charge"})
  {
    EXPECT_NE(mission_manager::find_mission_type(t), nullptr) << t;
  }
  EXPECT_EQ(mission_manager::find_mission_type("fly"), nullptr);
}

TEST(Validate, MinimalValidStaffOrder)
{
  EXPECT_TRUE(mission_manager::validate_spec(staff_vitamins()).ok());
}

TEST(Validate, UnknownAndEmptyType)
{
  auto s = staff_vitamins();
  s.mission_type = "fly";
  EXPECT_EQ(mission_manager::validate_spec(s).code, Code::CODE_UNKNOWN_MISSION_TYPE);
  s.mission_type = "";
  EXPECT_EQ(mission_manager::validate_spec(s).code, Code::CODE_MISSING_PARAMETER);
}

TEST(Validate, MissionIdMustBeEmpty)
{
  auto s = staff_vitamins();
  s.mission_id = "mis-x";
  EXPECT_EQ(mission_manager::validate_spec(s).code, Code::CODE_INVALID_SPEC);
}

TEST(Validate, PersonOriginNeedsRequestIdAndRequestedBy)
{
  auto s = staff_vitamins();
  s.request_id = "";
  EXPECT_EQ(mission_manager::validate_spec(s).code, Code::CODE_MISSING_PARAMETER);
  s = staff_vitamins();
  s.requested_by = "";
  EXPECT_EQ(mission_manager::validate_spec(s).code, Code::CODE_MISSING_PARAMETER);
}

TEST(Validate, OriginRules)
{
  auto s = staff_vitamins();
  s.origin = MissionSpec::ORIGIN_UNKNOWN;
  EXPECT_EQ(mission_manager::validate_spec(s).code, Code::CODE_INVALID_SPEC);
  s.origin = 42;
  EXPECT_EQ(mission_manager::validate_spec(s).code, Code::CODE_INVALID_SPEC);

  MissionSpec charge;
  charge.mission_type = MissionSpec::TYPE_GO_CHARGE;
  charge.origin = MissionSpec::ORIGIN_SYSTEM;
  EXPECT_TRUE(mission_manager::validate_spec(charge).ok());
  charge.requested_by = "staff_juan";
  EXPECT_EQ(mission_manager::validate_spec(charge).code, Code::CODE_INVALID_SPEC);
}

TEST(Validate, MissingRequiredParameter)
{
  auto s = staff_vitamins();
  s.parameters = {kv("item", "vitamina C")};
  EXPECT_EQ(mission_manager::validate_spec(s).code, Code::CODE_MISSING_PARAMETER);
  s.parameters = {kv("item", "vitamina C"), kv("dose", "")};
  EXPECT_EQ(mission_manager::validate_spec(s).code, Code::CODE_MISSING_PARAMETER);
  s.parameters = {kv("item", "a"), kv("dose", "1"), kv("item", "b")};
  EXPECT_EQ(mission_manager::validate_spec(s).code, Code::CODE_INVALID_SPEC);
}

TEST(Validate, TargetShape)
{
  MissionSpec round;
  round.mission_type = MissionSpec::TYPE_REMINDER_ROUND;
  round.origin = MissionSpec::ORIGIN_STAFF;
  round.request_id = "req-2";
  round.requested_by = "staff_juan";
  round.parameters = {kv("message", "hora de comer")};
  round.target_person_ids = {"pat_maria"};
  EXPECT_EQ(mission_manager::validate_spec(round).code, Code::CODE_INVALID_SPEC);
  round.target_person_ids = {"pat_maria", "pat_maria"};
  EXPECT_EQ(mission_manager::validate_spec(round).code, Code::CODE_INVALID_SPEC);
  round.target_person_ids = {"pat_maria", "pat_pedro"};
  EXPECT_TRUE(mission_manager::validate_spec(round).ok());

  MissionSpec personal = round;
  personal.mission_type = MissionSpec::TYPE_PERSONAL_REMINDER;
  personal.origin = MissionSpec::ORIGIN_PATIENT;
  EXPECT_EQ(mission_manager::validate_spec(personal).code, Code::CODE_INVALID_SPEC);
  personal.target_person_ids = {"pat_maria"};
  EXPECT_TRUE(mission_manager::validate_spec(personal).ok());
  personal.target_person_ids = {""};
  EXPECT_EQ(mission_manager::validate_spec(personal).code, Code::CODE_INVALID_SPEC);
}

TEST(Validate, Times)
{
  auto s = staff_vitamins();
  s.max_duration_s = -1.0F;
  EXPECT_EQ(mission_manager::validate_spec(s).code, Code::CODE_INVALID_SPEC);
  s.max_duration_s = std::nanf("");
  EXPECT_EQ(mission_manager::validate_spec(s).code, Code::CODE_INVALID_SPEC);

  s = staff_vitamins();
  s.start_time.sec = 100;
  s.deadline.sec = 100;
  EXPECT_EQ(mission_manager::validate_spec(s).code, Code::CODE_INVALID_SPEC);
  s.deadline.sec = 101;
  EXPECT_TRUE(mission_manager::validate_spec(s).ok());

  MissionSpec sched;
  sched.mission_type = MissionSpec::TYPE_REMINDER_ROUND;
  sched.origin = MissionSpec::ORIGIN_SCHEDULE;
  sched.target_person_ids = {"pat_maria", "pat_pedro"};
  sched.parameters = {kv("message", "medicinas")};
  EXPECT_EQ(mission_manager::validate_spec(sched).code, Code::CODE_MISSING_PARAMETER);
  sched.start_time.sec = 1000;
  EXPECT_TRUE(mission_manager::validate_spec(sched).ok());
}

TEST(Validate, ReportOnFailureNeedsReportTo)
{
  auto s = staff_vitamins();
  s.report_on_failure = true;
  EXPECT_EQ(mission_manager::validate_spec(s).code, Code::CODE_MISSING_PARAMETER);
  s.report_to = "staff_juan";
  EXPECT_TRUE(mission_manager::validate_spec(s).ok());
}

TEST(Help, NeverDenied)
{
  MissionSpec help;
  help.mission_type = MissionSpec::TYPE_ATTEND_HELP_REQUEST;
  help.origin = MissionSpec::ORIGIN_UNKNOWN;  // incluso sin origen ni identidad
  help.mission_id = "basura";
  EXPECT_TRUE(mission_manager::validate_spec(help).ok());
  EXPECT_TRUE(
    mission_manager::evaluate_permission(
      help, denied(CheckPermission::Response::CODE_NOT_AUTHORIZED)).ok());
  EXPECT_TRUE(mission_manager::permission_unavailable(help, "caido").ok());
}

TEST(Permission, AllowedAndMismatch)
{
  const auto s = staff_vitamins();
  EXPECT_TRUE(mission_manager::evaluate_permission(s, allowed("staff_juan")).ok());
  EXPECT_EQ(
    mission_manager::evaluate_permission(s, allowed("staff_ana")).code,
    Code::CODE_IDENTITY_MISMATCH);
}

TEST(Permission, CodeMapping)
{
  using P = CheckPermission::Response;
  const auto s = staff_vitamins();
  const std::pair<uint16_t, uint16_t> table[] = {
    {P::CODE_NOT_AUTHORIZED, Code::CODE_NOT_AUTHORIZED},
    {P::CODE_PERSON_NOT_FOUND, Code::CODE_NOT_AUTHORIZED},
    {P::CODE_PERSON_INACTIVE, Code::CODE_NOT_AUTHORIZED},
    {P::CODE_UNKNOWN_OPERATION, Code::CODE_UNKNOWN_MISSION_TYPE},
    {P::CODE_IDENTITY_NOT_VERIFIED, Code::CODE_IDENTITY_NOT_VERIFIED},
    {P::CODE_IDENTITY_EXPIRED, Code::CODE_IDENTITY_EXPIRED},
    {P::CODE_INVALID_REQUEST, Code::CODE_INVALID_SPEC},
    {P::CODE_IDENTITY_UNAVAILABLE, Code::CODE_INTERNAL_ERROR},
    {P::CODE_STORAGE_UNAVAILABLE, Code::CODE_INTERNAL_ERROR},
    {99, Code::CODE_INTERNAL_ERROR},
  };
  for (const auto & row : table) {
    EXPECT_EQ(mission_manager::evaluate_permission(s, denied(row.first)).code, row.second)
      << "check_permission code " << row.first;
  }
  // allowed=true con codigo de denegacion: incoherente, nunca permiso.
  auto weird = allowed("staff_juan");
  weird.code = P::CODE_IDENTITY_UNAVAILABLE;
  EXPECT_EQ(mission_manager::evaluate_permission(s, weird).code, Code::CODE_INTERNAL_ERROR);
  EXPECT_EQ(
    mission_manager::permission_unavailable(s, "timeout").code, Code::CODE_INTERNAL_ERROR);
}

TEST(Priority, ManagerDecides)
{
  auto s = staff_vitamins();
  s.priority = MissionSpec::PRIORITY_EMERGENCY;  // el solicitante no manda
  EXPECT_EQ(mission_manager::assign_priority(s), MissionSpec::PRIORITY_CARE);

  MissionSpec help;
  help.mission_type = MissionSpec::TYPE_ATTEND_HELP_REQUEST;
  help.origin = MissionSpec::ORIGIN_PATIENT;
  EXPECT_EQ(mission_manager::assign_priority(help), MissionSpec::PRIORITY_EMERGENCY);

  MissionSpec charge;
  charge.mission_type = MissionSpec::TYPE_GO_CHARGE;
  charge.origin = MissionSpec::ORIGIN_SYSTEM;
  EXPECT_EQ(mission_manager::assign_priority(charge), MissionSpec::PRIORITY_BACKGROUND);
  charge.priority = MissionSpec::PRIORITY_EMERGENCY;  // bateria critica
  EXPECT_EQ(mission_manager::assign_priority(charge), MissionSpec::PRIORITY_EMERGENCY);
  charge.origin = MissionSpec::ORIGIN_STAFF;
  EXPECT_EQ(mission_manager::assign_priority(charge), MissionSpec::PRIORITY_BACKGROUND);
}

TEST(Ids, UuidV4Format)
{
  std::mt19937_64 rng(42);
  const std::regex re("^mis-[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$");
  std::set<std::string> seen;
  for (int i = 0; i < 1000; ++i) {
    const auto id = mission_manager::make_id("mis-", rng);
    EXPECT_TRUE(std::regex_match(id, re)) << id;
    seen.insert(id);
  }
  EXPECT_EQ(seen.size(), 1000U);
}

TEST(Registry, BoundedFifo)
{
  mission_manager::RequestIdRegistry reg(3);
  reg.insert("a");
  reg.insert("b");
  reg.insert("c");
  reg.insert("a");  // repetido: no ocupa sitio
  EXPECT_EQ(reg.size(), 3U);
  reg.insert("d");  // expulsa a "a"
  EXPECT_FALSE(reg.contains("a"));
  EXPECT_TRUE(reg.contains("b"));
  EXPECT_TRUE(reg.contains("d"));
  EXPECT_EQ(reg.size(), 3U);
  reg.insert("");
  EXPECT_EQ(reg.size(), 3U);
}
