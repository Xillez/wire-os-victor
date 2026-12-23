/**
 * File: cubeInfo.h
 *
 * Description: Fork (Xillez/wire-os-victor): the custom cube's info GATT service.
 *              Stock cubes don't have it. Layout (18 bytes, little-endian), from the cube project's
 *              docs/protocol/cube-protocol.md, "Info service":
 *
 *                0  u8   format            1
 *                1  u8   hw_rev
 *                2  u8×3 fw major, minor, patch
 *                5  u8   flags             bit 0: charging
 *                6  u16  battery_mv        0 = unknown
 *                8  u8   battery_percent   0-100, 0xFF = unknown
 *                9  u8   chemistry         0 unknown, 1 alkaline 1.5 V, 2 LiPo 1S
 *               10  u64  serial            identifies the cube: keep it out of logs and DAS
 *
 **/

#ifndef __CubeBleClient_CubeInfo_H__
#define __CubeBleClient_CubeInfo_H__

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace Anki {
namespace Vector {

// Info service and characteristic (read + notify) of the custom cube
const std::string kCubeInfoService_128_BIT_UUID("1D602B64-648D-4B45-92B2-7DBE1E23CDAA");
const std::string kCubeInfo_128_BIT_UUID("7C83EDF1-1510-4BFB-896B-7C6D9EA26296");

struct CubeInfo {
  // Same values as external_interface::CubeBattery::CubeBatteryChemistry
  enum class Chemistry : uint8_t {
    Unknown     = 0,
    Alkaline1V5 = 1,
    Lipo1S      = 2,
  };
  static constexpr uint8_t kPercentUnknown = 0xFF;

  uint8_t   hwRev = 0;
  uint8_t   fwMajor = 0;
  uint8_t   fwMinor = 0;
  uint8_t   fwPatch = 0;
  bool      isCharging = false;
  uint16_t  batteryMv = 0;
  uint8_t   batteryPercent = kPercentUnknown;
  Chemistry chemistry = Chemistry::Unknown;
  uint64_t  serial = 0;

  bool HasPercent() const { return batteryPercent <= 100; }
};

// Parse a value read from (or notified by) the info characteristic. Returns false for anything
// that isn't format 1 with at least 18 bytes, so an unknown format is never half-parsed.
inline bool ParseCubeInfo(const std::vector<uint8_t>& data, CubeInfo& out)
{
  constexpr uint8_t kFormatV1 = 1;
  constexpr size_t  kSizeV1 = 18;
  if (data.size() < kSizeV1 || data[0] != kFormatV1) {
    return false;
  }

  auto u16 = [&data](size_t i) {
    return static_cast<uint16_t>(data[i] | (data[i + 1] << 8));
  };

  CubeInfo info;
  info.hwRev          = data[1];
  info.fwMajor        = data[2];
  info.fwMinor        = data[3];
  info.fwPatch        = data[4];
  info.isCharging     = (data[5] & 0x01) != 0;
  info.batteryMv      = u16(6);
  info.batteryPercent = data[8];
  info.chemistry      = (data[9] <= static_cast<uint8_t>(CubeInfo::Chemistry::Lipo1S)) ?
                        static_cast<CubeInfo::Chemistry>(data[9]) :
                        CubeInfo::Chemistry::Unknown;
  info.serial = 0;
  for (size_t i = 0; i < 8; ++i) {
    info.serial |= static_cast<uint64_t>(data[10 + i]) << (8 * i);
  }
  out = info;
  return true;
}

} // namespace Vector
} // namespace Anki

#endif // __CubeBleClient_CubeInfo_H__
