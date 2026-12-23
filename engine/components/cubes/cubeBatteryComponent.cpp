/**
 * File: cubeBatteryComponent.cpp
 *
 * Author: Matt Michini
 * Created: 08/15/2018
 *
 * Description: Manages raw battery voltage messages from the cube and interfaces with external components.
 *
 * Copyright: Anki, Inc. 2018
 *
 **/

#include "engine/components/cubes/cubeBatteryComponent.h"

#include "engine/components/cubes/cubeCommsComponent.h"
#include "engine/externalInterface/externalMessageRouter.h"
#include "engine/externalInterface/gatewayInterface.h"
#include "engine/robot.h"

#include "clad/externalInterface/messageCubeToEngine.h"

#include "coretech/common/engine/utils/timer.h"

#include "proto/external_interface/shared.pb.h"

#include "util/console/consoleInterface.h"
#include "util/logging/DAS.h"
#include "util/logging/logging.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

// Fork: report fixed, non-default values in the new CubeBattery fields (chemistry LIPO_1S,
// percent 42, is_charging true), so the EventStream test can tell "sent" from "dropped".
// Off by default: never leave it on with a real cube.
CONSOLE_VAR(bool, kCubeBatteryFakeForkFields, "CubeBattery", false);

namespace Anki {
namespace Vector {
  
namespace {
  // According to VIC-5510, the conversion from raw ADC counts to volts goes according to the following:
  // volts = rawCnts * 3.6 / 1024
  constexpr float kBatteryRawCntsToVolts = 3.6f / 1024.f;
  
  // According to hardware team, this is a rough indication of when the cube is "low battery"
  const float kCubeLowBatteryThresh_volts = 1.1f;
  
  // After this many consecutive low battery readings, send a message out indicating "low battery"
  const int kMaxNumConsecutiveLowReadings = 5;

  // Fork: rough linear map from a 1.5 V alkaline cell's voltage to percent. Below the 1.1 V
  // "low" threshold there is little left, so the curve ends at 1.0 V.
  constexpr float kAlkalineEmpty_volts = 1.0f;
  constexpr float kAlkalineFull_volts  = 1.5f;

  // Fork: re-send CubeBattery this often while a cube is connected (with is_snapshot = true)
  constexpr float kSnapshotInterval_sec = 10.f;

  // Fork: only treat a percent change this big as "changed", so ADC noise doesn't flood the stream
  constexpr int kPercentChangeToBroadcast = 5;

  // Fork: a cube with a usable info record counts as "low" below this percent
  constexpr uint8_t kCubeInfoLowBattery_percent = 15;

  // Fork: after a low-battery event, the next one needs the percent back at or above this
  // (or the cube charging), so a percent wobbling around 15 % doesn't repeat the event
  constexpr uint8_t kCubeInfoLowBatteryRearm_percent = 20;

  // Fork: values reported when kCubeBatteryFakeForkFields is on (all non-default on the wire)
  constexpr uint32_t kFakePercent = 42;
}
  
CubeBatteryComponent::CubeBatteryComponent()
: IDependencyManagedComponent(this, RobotComponentID::CubeBattery)
{
}


void CubeBatteryComponent::InitDependent(Vector::Robot* robot, const RobotCompMap& dependentComps)
{
  _robot = robot;
  
  if( robot->HasGatewayInterface() ) {
    _gi = robot->GetGatewayInterface();
  }
}


void CubeBatteryComponent::UpdateDependent(const RobotCompMap& dependentComps)
{
  BroadcastConnectedCubeBatteryIfNeeded();
}


std::unique_ptr<external_interface::CubeBattery> CubeBatteryComponent::GetCubeBatteryMsg()
{
  if (_robot == nullptr) {
    return nullptr;
  }
  
  const auto& cubeComms = _robot->GetCubeCommsComponent();
  
  BleFactoryId cubeToSend = "";
  if (cubeComms.IsConnectedToCube()) {
    const auto& connectedCube = cubeComms.GetConnectedCubeFactoryId();
    if (_cubeBatteryInfo.find(connectedCube) != _cubeBatteryInfo.end()) {
      cubeToSend = connectedCube;
    }
  } else {
    // Not currently connected to any cube, so send information of the most recently heard-from cube
    auto mostRecentIt = std::max_element(_cubeBatteryInfo.begin(),
                                         _cubeBatteryInfo.end(),
                                         [](const std::pair<BleFactoryId, CubeBatteryInfo>& p1,
                                            const std::pair<BleFactoryId, CubeBatteryInfo>& p2) {
                                           return p1.second.timeOfLastReading_sec < p2.second.timeOfLastReading_sec;
                                         });
    if (mostRecentIt != _cubeBatteryInfo.end()) {
      cubeToSend = mostRecentIt->first;
    }
  }
  
  if (cubeToSend.empty()) {
    return nullptr;
  }
  
  // Create the message
  const auto& cubeInfo = _cubeBatteryInfo[cubeToSend];
  using namespace external_interface;
  auto msg = std::make_unique<CubeBattery>();
  // A custom cube with a usable info record: level from its percent (a LiPo at 3.8 V is not
  // "normal" just for being above the alkaline 1.1 V threshold). Otherwise the stock rule.
  const CubeInfo* usableInfo = GetUsableCubeInfo(cubeToSend);
  const bool isLow = (usableInfo != nullptr) ?
                     (usableInfo->batteryPercent < kCubeInfoLowBattery_percent) :
                     (cubeInfo.batteryVolts <= kCubeLowBatteryThresh_volts);
  msg->set_level(isLow ? CubeBattery_CubeBatteryLevel_Low : CubeBattery_CubeBatteryLevel_Normal);
  msg->set_factory_id(cubeToSend);
  msg->set_battery_volts(cubeInfo.batteryVolts);
  const auto now_sec = BaseStationTimer::getInstance()->GetCurrentTimeInSeconds();
  msg->set_time_since_last_reading_sec(now_sec - cubeInfo.timeOfLastReading_sec);
  SetForkFields(*msg, cubeToSend, cubeInfo);
  return msg;
}


void CubeBatteryComponent::SetForkFields(external_interface::CubeBattery& msg,
                                         const BleFactoryId& factoryId,
                                         const CubeBatteryInfo& info) const
{
  using namespace external_interface;

  if (kCubeBatteryFakeForkFields) {
    msg.set_chemistry(CubeBattery_CubeBatteryChemistry_LIPO_1S);
    msg.set_percent(kFakePercent);
    msg.set_is_charging(true);
    return;
  }

  // A custom cube that knows its chemistry and percent reports them through its info service
  const CubeInfo* usableInfo = GetUsableCubeInfo(factoryId);
  if (usableInfo != nullptr) {
    const auto& cubeInfo = *usableInfo;
    msg.set_chemistry(cubeInfo.chemistry == CubeInfo::Chemistry::Lipo1S ?
                      CubeBattery_CubeBatteryChemistry_LIPO_1S :
                      CubeBattery_CubeBatteryChemistry_ALKALINE_1V5);
    msg.set_percent(cubeInfo.batteryPercent);
    msg.set_is_charging(cubeInfo.isCharging);
    return;
  }

  // Otherwise all we have is the stock protocol's VOLTAGE_DATA, which means a 1.5 V alkaline
  // cell (stock cubes, and custom cubes that don't know their percent).
  const float fraction = (info.batteryVolts - kAlkalineEmpty_volts) /
                         (kAlkalineFull_volts - kAlkalineEmpty_volts);
  const float clamped = std::min(std::max(fraction, 0.f), 1.f);
  msg.set_chemistry(CubeBattery_CubeBatteryChemistry_ALKALINE_1V5);
  msg.set_percent(static_cast<uint32_t>(std::lround(100.f * clamped)));
  msg.set_is_charging(false);
}


void CubeBatteryComponent::BroadcastConnectedCubeBatteryIfNeeded()
{
  if (_robot == nullptr || _gi == nullptr) {
    return;
  }

  // Only the connected cube: a disconnected cube's battery doesn't change, and re-sending a
  // stale reading every few seconds would only add noise.
  const auto& cubeComms = _robot->GetCubeCommsComponent();
  if (!cubeComms.IsConnectedToCube()) {
    // Forget what was sent, so the first broadcast after a (re)connect is a change, not a snapshot
    _lastBroadcast = LastBroadcast{};
    return;
  }
  const auto& factoryId = cubeComms.GetConnectedCubeFactoryId();
  const auto infoIt = _cubeBatteryInfo.find(factoryId);
  if (infoIt == _cubeBatteryInfo.end()) {
    return; // No voltage reading from this cube yet
  }

  // This runs every engine tick: only build a message when there is a new reading to compare,
  // or a snapshot is due.
  const float now_sec = BaseStationTimer::getInstance()->GetCurrentTimeInSeconds();
  const bool newReading = (infoIt->second.timeOfLastReading_sec != _lastComparedReading_sec);
  const bool snapshotDue = (_lastBroadcast.time_sec >= 0.f) &&
                           ((now_sec - _lastBroadcast.time_sec) >= kSnapshotInterval_sec);
  if (!newReading && !snapshotDue) {
    return;
  }
  _lastComparedReading_sec = infoIt->second.timeOfLastReading_sec;

  auto msg = GetCubeBatteryMsg();
  if (msg == nullptr || msg->factory_id() != factoryId) {
    return;
  }

  const int percent = static_cast<int>(msg->percent());
  const bool changed = (_lastBroadcast.time_sec < 0.f) ||
                       (_lastBroadcast.factoryId != factoryId) ||
                       (_lastBroadcast.level != msg->level()) ||
                       (_lastBroadcast.chemistry != msg->chemistry()) ||
                       (_lastBroadcast.isCharging != msg->is_charging()) ||
                       (std::abs(_lastBroadcast.percent - percent) >= kPercentChangeToBroadcast);
  if (!changed && !snapshotDue) {
    return;
  }

  msg->set_is_snapshot(!changed);

  // A falling battery can give two non-snapshot broadcasts: this one when the level flips to Low,
  // and stock's low-battery broadcast after kMaxNumConsecutiveLowReadings. Both carry the same data.
  //
  // On a snapshot, keep the last broadcast values as the baseline, so slow drift still adds up
  // to a "changed" broadcast once it reaches kPercentChangeToBroadcast.
  if (changed) {
    _lastBroadcast.factoryId = factoryId;
    _lastBroadcast.level = msg->level();
    _lastBroadcast.chemistry = msg->chemistry();
    _lastBroadcast.percent = percent;
    _lastBroadcast.isCharging = msg->is_charging();
  }
  _lastBroadcast.time_sec = now_sec;

  _gi->Broadcast(ExternalMessageRouter::Wrap(msg.release()));
}


const CubeInfo* CubeBatteryComponent::GetUsableCubeInfo(const BleFactoryId& factoryId) const
{
  const auto it = _cubeInfo.find(factoryId);
  if ((it == _cubeInfo.end()) ||
      (it->second.chemistry == CubeInfo::Chemistry::Unknown) ||
      !it->second.HasPercent()) {
    return nullptr;
  }
  return &it->second;
}


void CubeBatteryComponent::HandleCubeInfo(const BleFactoryId& factoryId, const CubeInfo& info)
{
  _cubeInfo[factoryId] = info;

  // A usable record is a battery reading of its own, so CubeBattery works without the stock
  // VOLTAGE_DATA (which can't carry a LiPo's 3-4.2 V)
  if ((GetUsableCubeInfo(factoryId) != nullptr) && (info.batteryMv > 0)) {
    auto& battInfo = _cubeBatteryInfo[factoryId];
    battInfo.batteryVolts = info.batteryMv / 1000.f;
    battInfo.timeOfLastReading_sec = BaseStationTimer::getInstance()->GetCurrentTimeInSeconds();
    battInfo.numConsecutiveLowReadings = 0;

    // The info-record version of stock's "5 low readings" event: once per drop below 15 %.
    // The EventStream already gets the level flip through the change broadcast.
    const bool isLow = (info.batteryPercent < kCubeInfoLowBattery_percent) && !info.isCharging;
    if (isLow && !battInfo.infoLowReported) {
      battInfo.infoLowReported = true;
      PRINT_NAMED_WARNING("CubeBatteryComponent.HandleCubeInfo.LowCubeBattery",
                          "Low cube battery detected. %u %%, %u mV, factoryId %s",
                          info.batteryPercent, info.batteryMv, factoryId.c_str());
      // Same event and fields as stock (no serial)
      DASMSG(cube_low_battery, "cube.low_battery", "Indicates that the connected cube has reported a low battery voltage");
      DASMSG_SET(i1, (int) info.batteryMv, "Cube battery voltage (mV)");
      DASMSG_SET(s1, factoryId, "Cube factory ID");
      DASMSG_SEND();
    } else if (info.isCharging || (info.batteryPercent >= kCubeInfoLowBatteryRearm_percent)) {
      battInfo.infoLowReported = false;
    }
  }

  // Compare again on the next tick, so a change (e.g. charging started) is broadcast right away
  // instead of waiting for the next voltage reading
  _lastComparedReading_sec = -1.f;
}


float CubeBatteryComponent::GetCubeBatteryVoltage(const BleFactoryId& factoryId)
{
  const auto cubeIt = _cubeBatteryInfo.find(factoryId);
  if (cubeIt == _cubeBatteryInfo.end()) {
    PRINT_NAMED_WARNING("CubeBatteryComponent.GetCubeBatteryVoltage.CubeNotFound",
                        "We have never received a battery voltage message from cube with factory ID %s",
                        factoryId.c_str());
    return -1.f;
  }
  return cubeIt->second.batteryVolts;
}


void CubeBatteryComponent::HandleCubeVoltageData(const BleFactoryId& factoryId,
                                                 const CubeVoltageData& voltageData)
{
  // Fork: for a cube with a usable info record, the record is the battery source. VOLTAGE_DATA
  // then only shows the cube is alive: refresh the reading time, no range check, no warning.
  if (GetUsableCubeInfo(factoryId) != nullptr) {
    const auto it = _cubeBatteryInfo.find(factoryId);
    if (it != _cubeBatteryInfo.end()) {
      it->second.timeOfLastReading_sec = BaseStationTimer::getInstance()->GetCurrentTimeInSeconds();
    }
    return;
  }

  // Convert from raw ADC counts to volts
  const float batteryVolts = voltageData.railVoltageCnts * kBatteryRawCntsToVolts;
  
  // Reject invalid readings
  if (!Util::InRange(batteryVolts, 0.5f, 2.5f)) {
    PRINT_NAMED_WARNING("CubeBatteryComponent.HandleCubeVoltageData.InvalidCubeVoltage",
                        "Ignoring invalid cube voltage of %.2f (raw value %u) for cube with factory ID %s",
                        batteryVolts, voltageData.railVoltageCnts, factoryId.c_str());
    return;
  }
  
  // If this is the first time we are getting info for this cube, then log its battery voltage now
  const bool hasBattInfo = (_cubeBatteryInfo.find(factoryId) != _cubeBatteryInfo.end());
  if (!hasBattInfo) {
    DASMSG(cube_battery_voltage, "cube.battery_voltage", "Records the cube's battery voltage if this is the first information we are receiving from it");
    DASMSG_SET(i1, (int) std::round(1000.f * batteryVolts), "Cube battery voltage (mV)");
    DASMSG_SET(s1, factoryId, "Cube factory ID");
    DASMSG_SEND();
  }
  
  auto& battInfo = _cubeBatteryInfo[factoryId];
  
  battInfo.batteryVolts = batteryVolts;
  battInfo.timeOfLastReading_sec = BaseStationTimer::getInstance()->GetCurrentTimeInSeconds();
  
  // Send a "cube low battery" message if we have crossed the low battery threshold
  const bool isLowBattery = batteryVolts < kCubeLowBatteryThresh_volts;
  if (isLowBattery) {
    ++battInfo.numConsecutiveLowReadings;
    
    // If we have received too many consecutive low battery readings, send the "low battery" message
    if (battInfo.numConsecutiveLowReadings == kMaxNumConsecutiveLowReadings) {
      PRINT_NAMED_WARNING("CubeBatteryComponent.HandleCubeVoltageData.LowCubeBattery",
                          "Low cube battery detected. Voltage %.3f, factoryId %s",
                          batteryVolts, factoryId.c_str());
      DASMSG(cube_low_battery, "cube.low_battery", "Indicates that the connected cube has reported a low battery voltage");
      DASMSG_SET(i1, (int) std::round(1000.f * batteryVolts), "Cube battery voltage (mV)");
      DASMSG_SET(s1, factoryId, "Cube factory ID");
      DASMSG_SEND();
      // Send gateway message
      auto* cubeBatteryMsg = GetCubeBatteryMsg().release();
      DEV_ASSERT(cubeBatteryMsg != nullptr, "CubeBatteryComponent::HandleCubeVoltageData.NullCubeBatteryMsg");
      _gi->Broadcast(ExternalMessageRouter::Wrap(cubeBatteryMsg));
    }
  } else {
    battInfo.numConsecutiveLowReadings = 0;
  }
}
  

}
}
