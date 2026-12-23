/**
 * File: cubeBatteryComponent.h
 *
 * Author: Matt Michini
 * Created: 08/15/2018
 *
 * Description: Manages raw battery voltage messages from the cube and interfaces with external components.
 *
 * Copyright: Anki, Inc. 2018
 *
 **/

#ifndef __Engine_Components_CubeBatteryComponent_H__
#define __Engine_Components_CubeBatteryComponent_H__

#include "engine/cozmoObservableObject.h"
#include "engine/robotComponents_fwd.h"

#include "coretech/common/shared/types.h"

#include "cubeBleClient/cubeBleClient.h" // alias BleFactoryId (should be moved to CLAD)

#include "util/entityComponent/iDependencyManagedComponent.h"
#include "util/helpers/noncopyable.h"

#include <memory>

namespace Anki {
namespace Vector {

namespace external_interface {
  class CubeBattery;
}
  
struct CubeVoltageData;
class IGatewayInterface;
class Robot;

class CubeBatteryComponent : public IDependencyManagedComponent<RobotComponentID>, private Util::noncopyable
{
public:
  CubeBatteryComponent();
  virtual ~CubeBatteryComponent() = default;

  //////
  // IDependencyManagedComponent functions
  //////
  virtual void InitDependent(Robot* robot, const RobotCompMap& dependentComps) override;
  virtual void GetInitDependencies(RobotCompIDSet& dependencies) const override {
    dependencies.insert(RobotComponentID::CozmoContextWrapper);
  };
  virtual void GetUpdateDependencies(RobotCompIDSet& dependencies) const override {
    dependencies.insert(RobotComponentID::CubeComms);
  };
  virtual void UpdateDependent(const RobotCompMap& dependentComps) override;
  //////
  // end IDependencyManagedComponent functions
  //////

  // Returns an allocated message containing the most recent/relevant cube battery information. If a cube is currently
  // connected, it will return battery information for that cube. Otherwise, it will return battery info (if available)
  // from the most recently heard-from cube. Otherwise, it will return nullptr.
  std::unique_ptr<external_interface::CubeBattery> GetCubeBatteryMsg();
  
  // Get the last reported battery voltage for the given cube. Returns -1 and prints a warning if we have not received
  // a voltage message from the given cube.
  float GetCubeBatteryVoltage(const BleFactoryId& factoryId);
  
  void HandleCubeVoltageData(const BleFactoryId& factoryId,
                             const CubeVoltageData& voltageData);
  
  // Fork: the custom cube's info record. When it has a known chemistry and percent, CubeBattery
  // reports those (and its charging flag) instead of the alkaline voltage map.
  void HandleCubeInfo(const BleFactoryId& factoryId, const CubeInfo& info);

private:
  
  Robot* _robot = nullptr;
  
  IGatewayInterface* _gi = nullptr;

  struct CubeBatteryInfo {
    float batteryVolts = -1.f;
    float timeOfLastReading_sec = -1.f; // basestation timer
    int numConsecutiveLowReadings = 0;
    bool infoLowReported = false; // fork: low-battery event already sent for the info record's percent
  };

  std::map<BleFactoryId, CubeBatteryInfo> _cubeBatteryInfo;

  // Fork: last info record per custom cube (stock cubes never have one)
  std::map<BleFactoryId, CubeInfo> _cubeInfo;

  // Fork: what was last broadcast on the EventStream, so CubeBattery is sent when it changes
  // and re-sent as a snapshot every few seconds while a cube is connected.
  struct LastBroadcast {
    BleFactoryId factoryId;
    int level = -1;
    int chemistry = -1;
    int percent = -1;
    bool isCharging = false;
    float time_sec = -1.f; // basestation timer; < 0 means nothing sent yet
  };
  LastBroadcast _lastBroadcast;
  float _lastComparedReading_sec = -1.f; // timeOfLastReading_sec of the last reading compared

  // Fork: the cube's info record if it knows its chemistry and percent, else nullptr. Such a
  // record replaces the stock voltage message as the battery source for that cube.
  const CubeInfo* GetUsableCubeInfo(const BleFactoryId& factoryId) const;

  // Fill in the fork fields (percent, is_charging, chemistry) from what we know about the cube
  void SetForkFields(external_interface::CubeBattery& msg,
                     const BleFactoryId& factoryId,
                     const CubeBatteryInfo& info) const;

  // Broadcast the connected cube's battery if it changed, or as a snapshot when one is due
  void BroadcastConnectedCubeBatteryIfNeeded();

};

}
}

#endif //__Engine_Components_CubeBatteryComponent_H__
