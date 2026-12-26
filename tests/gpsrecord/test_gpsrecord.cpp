#include "gpsrecord.h"

#include <cassert>
#include <limits>

class TestRecord : public GpsRecord {
public:
  using GpsRecord::reset;
  using GpsRecord::setPosition;
  using GpsRecord::setVelocity;
  using GpsRecord::setHdop;

  void set3dFix(uint8_t flags) {
    // UBX fix type 3 denotes a 3D solution.
    setInfo(8, static_cast<decltype(getFixStatus())>(3), flags);
  }
};

int main() {
  TestRecord record;
  record.reset(0, 0, 0);
  assert(record.getHdopHundredths() == 0);
  assert(record.getLatString().empty());
  assert(record.getLongString().empty());

  record.setPosition(-1, -9999999, 0, 0);
  assert(record.getLongString() == "-0.0000001");
  assert(record.getLatString() == "-0.9999999");

  record.setPosition(12345678, -23456789, 12340, 2345);
  assert(record.horizontalAccuracyMm() == 2345);
  assert(record.getLongString() == "1.2345678");
  assert(record.getLatString() == "-2.3456789");
  assert(record.getAltitudeMetersString() == "12.34");

  record.setPosition(std::numeric_limits<int32_t>::min(), 1, 0, 1234);
  assert(record.getLongString() == "-214.7483648");
  assert(record.getLatString() == "0.0000001");

  record.setVelocity(1000, 9000000);
  record.setHdop(99);
  assert(record.getHdopHundredths() == 99);
  assert(record.getSpeedKmHString() == "36.0");
  assert(record.getCourseString() == "90.00000");
  assert(record.getHdopString() == "0.99");

  record.set3dFix(0x02); // Differential solution alone is insufficient.
  assert(!record.hasValidFix());
  record.set3dFix(0x03); // GPSfixOK and differential solution.
  assert(record.hasValidFix());
  record.reset(0, 0, 0);
  assert(!record.hasValidFix());
  assert(record.getFixStatusFlags() == 0);
  assert(record.horizontalAccuracyMm() == 0);
}
