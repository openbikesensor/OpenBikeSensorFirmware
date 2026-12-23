/*
 * Copyright (C) 2019-2021 OpenBikeSensor Contributors
 * Contact: https://openbikesensor.org
 *
 * This file is part of the OpenBikeSensor firmware.
 *
 * The OpenBikeSensor firmware is free software: you can
 * redistribute it and/or modify it under the terms of the GNU
 * Lesser General Public License as published by the Free Software
 * Foundation, either version 3 of the License, or (at your option)
 * any later version.
 *
 * OpenBikeSensor firmware is distributed in the hope that
 * it will be useful, but WITHOUT ANY WARRANTY; without even the
 * implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR
 * PURPOSE.  See the GNU Lesser General Public License for more
 * details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with the OpenBikeSensor firmware.  If not,
 * see <http://www.gnu.org/licenses/>.
 */

#include "gps.h"
#include "utils/gpsCapture.h"
#include "utils/gpsrecoverystate.h"
#include "utils/timeutils.h"
#include <cstring>
#include <cinttypes>
#include <iterator>

/* Most input from u-blox6_ReceiverDescrProtSpec_(GPS.G6-SW-10018)_Public.pdf */

// Typical bicycle speed and acceleration fit the u-blox pedestrian model;
// use it consistently across GPS generations.
constexpr uint8_t GPS_DYNAMIC_MODEL_PEDESTRIAN = 3;
constexpr int8_t GPS_RX_PIN = 16;
constexpr int8_t GPS_TX_PIN = 17;
constexpr uint32_t TIMEGPS_POLL_INTERVAL_MS = 2000;
constexpr uint32_t RECOVERY_STAGE1_S = 90;
constexpr uint32_t RECOVERY_STAGE2_S = 240;
constexpr uint32_t RECOVERY_REPEAT_S = 900;

const String Gps::INF_SEVERITY_STRING[] = {
  String("ERR"), String("WRN"), String("NTC"),
  String("TST"), String("DBG")
};

bool Gps::is_neo6() const {
  return std::strncmp(hwString.data(), "0004", 4) == 0;
}

bool Gps::is_neo8() const {
  return std::strncmp(hwString.data(), "0008", 4) == 0;
}

bool Gps::is_neo10() const {
  return std::strncmp(hwString.data(), "000A", 4) == 0;
}

String Gps::hw() const {
  if (is_neo6()){
    return "Neo6";
  }
  if (is_neo8()){
    return "Neo8";
  }
  if (is_neo10()) {
    return "NeoA";
  }
  String name = "Neo";
  if (std::memchr(hwString.data(), '\0', 4) == nullptr) {
    name += hwString[3];
  }
  return name;
}

void Gps::begin() {
  setBaud();
  if (is_neo6()) {
    checkBackupData();
  }
  softResetGps();
  // Polls CFG-RINV and waits for its ACK, which follows the response, so
  // mGpsNeedsConfigUpdate is up to date afterwards.
  pollStatistics();
  if (mGpsNeedsConfigUpdate) {
    configureGpsModule();
  }
  if (is_neo6()) {
    disableSbas();
  }
  if (!usesValset()) {
    // Legacy modules (Neo6, M7, M8) start hot. A stuck module is handled by
    // the staged recovery (nav reset, then cold start) while the wait screen
    // is shown. Unidentified modules keep the old boot cold start.
    if (!usesRecoveryLadder()) {
      log_i("Coldstarting GPS because the module is not identified.");
      coldStartGps();
    }
    pollStatistics();
  }

  if (is_neo6()) {
    enableAlpIfDataIsAvailable();
  }

  const uint8_t timeGpsInterval = (mLastTimeTimeSet == 0) ? 1 : 240;
  mTimeGpsInterval = timeGpsInterval;
  log_i("Requesting NAV-TIMEGPS every %u navigation cycles", unsigned(timeGpsInterval));
  if (usesValset()) {
    setMessageInterval(UBX_CFG_KEY_ID::CFG_MSGOUT_UBX_NAV_TIMEGPS_UART1, timeGpsInterval);
  } else {
    setMessageInterval(UBX_MSG::NAV_TIMEGPS, timeGpsInterval);
  }

  if (usesRecoveryLadder()) {
    loadRecoveryState();
  }

  //Serial.updateBaudRate(9600);
  //mSerial.begin(9600, SERIAL_8N1);
  // Debug - forward gps serial to normal serial
  /*
  log_e("--------_STARTING LOOP");
  while(1)
  {
    int val = mSerial.read();
    if(val >= 0)
      Serial.write(val);
    val = Serial.read();
    if(val >= 0)
      mSerial.write(val);
  }*/
}

void Gps::sendUbx(UBX_MSG ubxMsgId, const uint8_t payload[], uint16_t length) {
  sendUbx(static_cast<uint16_t>(ubxMsgId), payload, length);
}

void Gps::sendUbx(uint16_t ubxMsgId, const uint8_t payload[], uint16_t length) {
  // We copy over all in one go, assume to be more efficient than byte by byte to serial
  uint8_t buffer[length + 8];
  uint8_t chkA = 0;
  uint8_t chkB = 0;

  buffer[0] = 0xb5;
  buffer[1] = 0x62;
  buffer[2] = ubxMsgId & 0xFFU;
  chkA += buffer[2]; chkB += chkA;
  buffer[3] = ubxMsgId >> 8;
  chkA += buffer[3]; chkB += chkA;
  buffer[4] = length & 0xFFU;
  chkA += buffer[4]; chkB += chkA;
  buffer[5] = length >> 8;
  chkA += buffer[5]; chkB += chkA;
  for (int i = 0; i < length; i++) {
    const uint8_t data = payload[i];
    buffer[i + 6] = data;
    chkA += data; chkB += chkA;
  }
  buffer[6 + length] = chkA;
  buffer[7 + length] = chkB;
  mSerial.write(buffer, length + 8);
}

// Send a CFG_VALSET ubx command to write a configuration
// Only available on modules with protocol version 27+ (M9 and newer)
void Gps::sendUbxCfg(enum UBX_CFG_LAYER layer, UBX_CFG_KEY_ID keyId, uint32_t value)
{
  uint8_t ubxCfgMsg[] = {0x00, layer, 0x00, 0x00,
    (uint8_t)((uint32_t)keyId), (uint8_t)(((uint32_t)keyId)>>8), (uint8_t)(((uint32_t)keyId)>>16), (uint8_t)(((uint32_t)keyId)>>24),
    (uint8_t)((uint32_t)value), (uint8_t)(((uint32_t)value)>>8), (uint8_t)(((uint32_t)value)>>16), (uint8_t)(((uint32_t)value)>>24)};
  uint16_t length = 0;
  uint8_t lengthId = (((uint32_t)keyId)>>28)&0x07;
  if(lengthId == 0x01 || lengthId == 0x02)
    length = 1;
  else if(lengthId == 0x03)
    length = 2;
  else if(lengthId == 0x04)
    length = 4;
  sendUbx(UBX_MSG::CFG_VALSET, ubxCfgMsg, length + 8);
}

/* Method sends the message in the receive buffer! */
void Gps::sendUbxDirect() {
  const uint16_t length = mGpsBuffer.ubxHeader.length;
  uint8_t chkA = 0;
  uint8_t chkB = 0;
  for (int i = 2; i < length + 6; i++) {
    chkA += mGpsBuffer.u1Data[i]; chkB += chkA;
  }
  mGpsBuffer.u1Data[length + 6] = chkA;
  mGpsBuffer.u1Data[length + 7] = chkB;
  const size_t didSend = mSerial.write(mGpsBuffer.u1Data, length + 8);
  if (didSend != (length + 8)) {
    log_e("GPS, did send: %d expected %d", didSend, length + 8);
  }
}

/* Marker we leave in the module (CFG-RINV) to detect if the config was
 * written by this firmware version. CFG-RINV holds at most 30 bytes, longer
 * markers (e.g. "openbikesensor.org/v0.23-RC1234") never matched before and
 * the module got reconfigured on every boot.
 */
String Gps::configMarker() {
  return (String("openbikesensor.org/") + OBSVersion).substring(0, RINV_MAX_DATA_LENGTH);
}

/* Compares the marker read from the module with ours. */
void Gps::checkConfigMarker(const String &marker) {
  addStatisticsMessage(String("RINV: ") + marker);
  if (!marker.equals(configMarker())) {
    log_i("GPS config from %s outdated - will trigger update.", marker.c_str());
    mGpsNeedsConfigUpdate = true;
  } else {
    mGpsNeedsConfigUpdate = false;
  }
}

static void appendCfgKey(uint8_t *buffer, size_t &pos, uint32_t keyId) {
  for (int i = 0; i < 4; i++) {
    buffer[pos++] = (uint8_t) (keyId >> (8 * i));
  }
}

/* Size of the value of a configuration item, encoded in its key ID. */
static size_t cfgValueSize(uint32_t keyId) {
  switch ((keyId >> 28) & 0x07) {
    case 0x01: // L, stored as U1
    case 0x02: return 1;
    case 0x03: return 2;
    case 0x04: return 4;
    case 0x05: return 8;
    default: return 0;
  }
}

/* UBX-CFG-RINV is no longer supported by newer CFG-VALSET modules
 * (F10 with SPG 7.0x NAKs it), the same data is available as
 * CFG-RINV-* configuration items. Written to RAM, configureGpsModule()
 * persists it with the rest of the config.
 */
void Gps::writeConfigMarkerValset() {
  const String marker = configMarker();
  uint8_t payload[4 + 3 * (4 + 1) + 4 * (4 + 8)] = {0x00, UBX_CFG_LAYER::RAM, 0x00, 0x00};
  size_t pos = 4;
  appendCfgKey(payload, pos, (uint32_t) UBX_CFG_KEY_ID::CFG_RINV_DUMP);
  payload[pos++] = 1; // same as the flags of the UBX-CFG-RINV message
  appendCfgKey(payload, pos, (uint32_t) UBX_CFG_KEY_ID::CFG_RINV_BINARY);
  payload[pos++] = 0;
  appendCfgKey(payload, pos, (uint32_t) UBX_CFG_KEY_ID::CFG_RINV_DATA_SIZE);
  payload[pos++] = (uint8_t) marker.length();
  for (uint32_t chunk = 0; chunk < 4; chunk++) {
    appendCfgKey(payload, pos, (uint32_t) UBX_CFG_KEY_ID::CFG_RINV_CHUNK0 + chunk);
    for (uint32_t i = 0; i < 8; i++) {
      const uint32_t index = chunk * 8 + i;
      payload[pos++] = index < marker.length() ? (uint8_t) marker[index] : 0;
    }
  }
  sendAndWaitForAck(UBX_MSG::CFG_VALSET, payload, pos);
}

/* Polls the CFG-RINV-* items from the current config (RAM layer), the
 * response is handled in handleUbxCfgValget() and arrives before the ACK.
 */
void Gps::pollConfigMarkerValset() {
  uint8_t payload[4 + 5 * 4] = {0x00, 0x00 /* RAM layer */, 0x00, 0x00};
  size_t pos = 4;
  appendCfgKey(payload, pos, (uint32_t) UBX_CFG_KEY_ID::CFG_RINV_DATA_SIZE);
  for (uint32_t chunk = 0; chunk < 4; chunk++) {
    appendCfgKey(payload, pos, (uint32_t) UBX_CFG_KEY_ID::CFG_RINV_CHUNK0 + chunk);
  }
  sendAndWaitForAck(UBX_MSG::CFG_VALGET, payload, pos);
}

/* UBX-CFG-VALGET response, we only poll the CFG-RINV-* items. */
void Gps::handleUbxCfgValget() {
  const uint8_t *data = &mGpsBuffer.u1Data[6];
  const size_t length = mGpsPayloadLength;
  if (length < 4) {
    return;
  }
  char chunks[4 * 8 + 1] = {};
  bool sizeFound = false;
  size_t size = 0;
  size_t pos = 4; // skip version, layer and position
  while (pos + 4 <= length) {
    const uint32_t keyId = data[pos] | (data[pos + 1] << 8) | (data[pos + 2] << 16)
                           | ((uint32_t) data[pos + 3] << 24);
    pos += 4;
    const size_t valueSize = cfgValueSize(keyId);
    if (valueSize == 0 || pos + valueSize > length) {
      break;
    }
    const uint32_t chunk0 = (uint32_t) UBX_CFG_KEY_ID::CFG_RINV_CHUNK0;
    if (keyId == (uint32_t) UBX_CFG_KEY_ID::CFG_RINV_DATA_SIZE) {
      size = data[pos];
      sizeFound = true;
    } else if (keyId >= chunk0 && keyId < chunk0 + 4) {
      memcpy(&chunks[(keyId - chunk0) * 8], &data[pos], 8);
    }
    pos += valueSize;
  }
  if (!sizeFound) {
    return;
  }
  chunks[size < RINV_MAX_DATA_LENGTH ? size : RINV_MAX_DATA_LENGTH] = 0;
  checkConfigMarker(String(chunks));
}

/* Resets the stored GPS config and stores our config! */
void Gps::configureGpsModule() {
  // The CFG_CFG_CLR caused trouble on newer modules - connection settings get reset.
  // no CFG_CFG_CLR for now if this fails we might need more fine-grained
  // reset
  // const uint8_t UBX_CFG_CFG_CLR[] = {
  //   0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  //   0xFE, 0xFF, 0x00, 0x00, 0x03
  // };
  log_i("Start GPS CFG");
  mConfigWasResent = true;
  if (!usesValset()) {
    // INF messages via UBX only
    const uint8_t UBX_CFG_INF_UBX[] = {
      0x00, 0x00, 0x00, 0x00, 0x00, 0xef, 0x00, 0x00, 0x00, 0x00,
    };
    sendAndWaitForAck(UBX_MSG::CFG_INF, UBX_CFG_INF_UBX, sizeof(UBX_CFG_INF_UBX));

    // INF messages via UBX only
    const uint8_t UBX_CFG_INF_NMEA[] = {
      0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    };
    sendAndWaitForAck(UBX_MSG::CFG_INF, UBX_CFG_INF_NMEA, sizeof(UBX_CFG_INF_NMEA));

    // Only required for legacy modules, NMEA is globally deactivated for VALSET modules in setBaud()
    setMessageInterval(UBX_MSG::NMEA_GGA, 0);
    setMessageInterval(UBX_MSG::NMEA_RMC, 0);
    setMessageInterval(UBX_MSG::NMEA_GLL, 0);
    setMessageInterval(UBX_MSG::NMEA_GSA, 0);
    setMessageInterval(UBX_MSG::NMEA_GSV, 0);
    setMessageInterval(UBX_MSG::NMEA_VTG, 0);
  }
  setStatisticsIntervalInSeconds(0);
  if (is_neo6()) {
    setMessageInterval(UBX_MSG::AID_ALPSRV, 0);
  }
  enableSbas();

  if (usesValset()) {
    // Enable Glonass if supported (not available on F10), GPS and Galileo are enabled by default
    if (mSupportsGlonass) {
      sendCfgAndWaitForAck(UBX_CFG_LAYER::RAM, UBX_CFG_KEY_ID::CFG_SIGNAL_GLO_ENA, 1);
    }

    setMessageInterval(UBX_CFG_KEY_ID::CFG_MSGOUT_UBX_NAV_SBAS_UART1, 59);
    setMessageInterval(UBX_CFG_KEY_ID::CFG_MSGOUT_UBX_NAV_POSLLH_UART1, 1);
    setMessageInterval(UBX_CFG_KEY_ID::CFG_MSGOUT_UBX_NAV_DOP_UART1, 1);
    setMessageInterval(UBX_CFG_KEY_ID::CFG_MSGOUT_UBX_NAV_VELNED_UART1, 1);
    // SOL not available in M10, the message NAV-PVT is used instead
    setMessageInterval(UBX_CFG_KEY_ID::CFG_MSGOUT_UBX_NAV_PVT_UART1, 1);
    setMessageInterval(UBX_CFG_KEY_ID::CFG_MSGOUT_UBX_NAV_TIMEGPS_UART1, 1);

    sendCfgAndWaitForAck(UBX_CFG_LAYER::RAM, UBX_CFG_KEY_ID::CFG_NAVSPG_DYNMODEL, GPS_DYNAMIC_MODEL_PEDESTRIAN);
    // Timepulse (GPS LED) is not configured, as OBSPro does not have a GPS LED
  } else {
    configureLegacyNavigation();
  }

  // Leave our version in the GPS module, pollStatistics() compares it to
  // decide if the config must be re-sent.
  if (usesValset()) {
    writeConfigMarkerValset();
  } else {
    String inv = String("\x01") + configMarker();
    sendAndWaitForAck(UBX_MSG::CFG_RINV, reinterpret_cast<const uint8_t *>(inv.c_str()),
                      inv.length());
  }

  // Persist configuration
  const uint8_t UBX_CFG_CFG_SAVE_LEGACY[] = {
    0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x17
  };
  const uint8_t UBX_CFG_CFG_SAVE_VALSET[] = {
    0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF,
    0x00, 0x00, 0x00, 0x00, 0x03
  };
  static_assert(sizeof(UBX_CFG_CFG_SAVE_LEGACY) == sizeof(UBX_CFG_CFG_SAVE_VALSET), "CFG-CFG payloads differ in size");
  const uint8_t *UBX_CFG_CFG_SAVE = usesValset() ? UBX_CFG_CFG_SAVE_VALSET : UBX_CFG_CFG_SAVE_LEGACY;
  // write cfg takes longer.
  if (sendAndWaitForAck(UBX_MSG::CFG_CFG, UBX_CFG_CFG_SAVE, sizeof(UBX_CFG_CFG_SAVE_LEGACY), 3000)) {
    addStatisticsMessage("OBS: Did update GPS settings.");
  } else {
    addStatisticsMessage("OBS: Failed to save updated GPS settings.");
  }
  handle(20);
  log_i("Config GPS done!");
}

void Gps::configureLegacyNavigation() {
  setMessageInterval(UBX_MSG::NAV_SBAS, 59);
  setMessageInterval(UBX_MSG::NAV_POSLLH, 1);
  setMessageInterval(UBX_MSG::NAV_DOP, 1);
  setMessageInterval(UBX_MSG::NAV_SOL, 1);
  setMessageInterval(UBX_MSG::NAV_VELNED, 1);
  setMessageInterval(UBX_MSG::NAV_TIMEGPS, 1);

  // "dynModel" - "3: pedestrian"
  // "static hold" - 80cm/s == 2.88 km/h
  // "staticHoldMaxDist" - 20m (not supported by our GPS receivers)
  const uint8_t UBX_CFG_NAV5[] = {
    0xff, 0xff, GPS_DYNAMIC_MODEL_PEDESTRIAN, 0x03, 0x00, 0x00, 0x00, 0x00,
    0x10, 0x27, 0x00, 0x00, 0x05, 0x00, 0xfa, 0x00,
    0xfa, 0x00, 0x64, 0x00, 0x2c, 0x01, 0x50, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x14, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00
  };
  sendAndWaitForAck(UBX_MSG::CFG_NAV5, UBX_CFG_NAV5, sizeof(UBX_CFG_NAV5));
  if (!is_neo6()) {
    // On M8N enable all navigation systems except BeiDou, which conflicts with Galileo.
    const uint8_t UBX_CFG_GNSS[] = {
        0x00, 0x20, 0x20, 0x07, 0x00, 0x08, 0x10, 0x00, 0x01, 0x00, 0x01, 0x00, 0x01, 0x01, 0x03,
        0x00, 0x01, 0x00, 0x01, 0x00, 0x02, 0x04, 0x08, 0x00, 0x01, 0x00, 0x01, 0x00, 0x03, 0x08,
        0x10, 0x00, 0x00, 0x00, 0x01, 0x00, 0x03, 0x00, 0x08, 0x00, 0x00, 0x00, 0x01, 0x00, 0x05,
        0x00, 0x03, 0x00, 0x01, 0x00, 0x01, 0x00, 0x06, 0x08, 0x0e, 0x00, 0x01, 0x00, 0x01, 0x00
    };
    const bool success = sendAndWaitForAck(UBX_MSG::CFG_GNSS, UBX_CFG_GNSS, sizeof(UBX_CFG_GNSS));
    if (success) {
      addStatisticsMessage("Successfully set GNSS");
    } else {
      addStatisticsMessage("GNSS not configured, likely older GPS");
    }
  }

  // "timepulse" - affecting the led, switching to 10ms pulse every 10sec,
  //   to be clearly differentiable from the default (100ms each second)
  const uint8_t UBX_CFG_TP[] = {
    0x80, 0x96, 0x98, 0x00, 0x10, 0x27, 0x00, 0x00,
    0x01, 0x01, 0x00, 0x00, 0x32, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00
  };
  if (is_neo6()) {
    if (sendAndWaitForAck(UBX_MSG::CFG_TP, UBX_CFG_TP, sizeof(UBX_CFG_TP))) {
      addStatisticsMessage("Successfully set timepulse for Neo6");
    } else {
      addStatisticsMessage("Failed to set timepulse for Neo6");
    }
  } else {
    // M7/M8 modules use TP5 for timepulse configuration.
    const uint8_t UBX_CFG_TP5[] = { 0x00, 0x01, 0x00, 0x00, 0x32, 0x00, 0x00, 0x00, 0x40, 0x42, 0x0f, 0x00, 0x40, 0x42, 0x0f, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x27, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x77, 0x00, 0x00, 0x00};
    if (sendAndWaitForAck(UBX_MSG::CFG_TP5, UBX_CFG_TP5, sizeof(UBX_CFG_TP5))) {
      addStatisticsMessage("Successfully set timepulse for newer gps");
    } else {
      addStatisticsMessage("No ack for setting timepulse in either new or old format");
    }
  }

  if (is_neo6()) {
    // Store GPS AID data every 3 minutes+
    setMessageInterval(UBX_MSG::AID_INI, 185);
  }
}

bool Gps::softResetGps() {
  log_i("Soft-RESET GPS!");
  handle();
  const uint8_t UBX_CFG_RST[] = {0x00, 0x00, 0x02, 0x00}; // HOT START
  // we had the case where the reset took several seconds
  // see https://github.com/openbikesensor/OpenBikeSensorFirmware/issues/309
  // Newer firmware (like M10 and likely also M8) will not ack this
  // message so we do not wait for the ACK
  sendUbx(UBX_MSG::CFG_RST, UBX_CFG_RST, 4);
  firstFixMs = 0;
  return waitForRestart(2000);
}

bool Gps::coldStartGps() {
  log_i("Cold-Start GPS!");
  handle();
  const uint8_t UBX_CFG_RST[] = {0xFF, 0xFF, 0x00, 0x00}; 
  // we had the case where the reset took several seconds
  // see https://github.com/openbikesensor/OpenBikeSensorFirmware/issues/309
  // Newer firmware (like M10 and likely also M8) will not ack this
  // message so we do not wait for the ACK
  sendUbx(UBX_MSG::CFG_RST, UBX_CFG_RST, 4);
  firstFixMs = 0;
  return waitForRestart(3000);
}

/* Reset the module to its factory defaults (all variants): clear the saved
 * config without loading it (the connection stays at our baud rate until the
 * restart), then cold start with a hardware reset so the defaults get loaded.
 * The module talks its default baud rate afterwards, the next boot finds it
 * there and configures it again. Also clears our stored recovery state.
 */
bool Gps::factoryReset() {
  log_w("Factory reset GPS!");
  handle();
  const uint8_t UBX_CFG_CFG_CLR_LEGACY[] = {
    0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x17
  };
  const uint8_t UBX_CFG_CFG_CLR_VALSET[] = {
    0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x03
  };
  static_assert(sizeof(UBX_CFG_CFG_CLR_LEGACY) == sizeof(UBX_CFG_CFG_CLR_VALSET), "CFG-CFG payloads differ in size");
  const uint8_t *UBX_CFG_CFG_CLR = usesValset() ? UBX_CFG_CFG_CLR_VALSET : UBX_CFG_CFG_CLR_LEGACY;
  const bool cleared = sendAndWaitForAck(UBX_MSG::CFG_CFG, UBX_CFG_CFG_CLR, sizeof(UBX_CFG_CFG_CLR_LEGACY), 3000);
  if (!cleared) {
    log_e("GPS did not ack clearing the saved config");
  }
  coldStartGps();
  if (!GpsRecoveryState::clear()) {
    log_e("Could not clear GPS recovery state");
  }
  mNoFixBaseS = 0;
  mRecoveryStage = 0;
  mRecoveryLastColdS = 0;
  mRecoveryLastPersistS = 0;
  mRecoveryStartMs = millis();
  addStatisticsMessage(cleared ? "OBS: GPS factory reset, power cycle the OBS."
                               : "OBS: GPS factory reset, clear not acked.");
  log_w("Factory reset GPS done, saved config %s", cleared ? "cleared" : "NOT cleared");
  return cleared;
}

bool Gps::waitForRestart(const uint16_t timeoutMs) {
  mSerial.flush();
  delay(100);

  while (mSerial.available() > 0) {
    mSerial.read();
  }
  mReceiverState = GPS_NULL;
  mGpsBufferBytePos = 0;
  mMonVerReceived = false;

  const uint32_t start = millis();
  while (millis() - start < timeoutMs) {
    mMonVerReceived = false;
    sendUbx(UBX_MSG::MON_VER);
    mSerial.flush();

    const uint32_t pollStart = millis();
    while (!mMonVerReceived && millis() - pollStart < 400
           && millis() - start < timeoutMs) {
      if (!handle()) {
        delay(1);
      }
    }
    if (mMonVerReceived) {
      log_i("GPS restarted after %dms", millis() - start);
      return true;
    }
  }

  log_w("No MON-VER response after GPS reset within %dms", timeoutMs);
  return false;
}

/* Configure the operational EGNOS satellites for Europe. PRN 123 is currently
 * in test mode; PRN 121 and 136 are operational. Update the mask if this changes.
 * https://egnos-user-support.essp-sas.eu/egnos-system/realtime
 */
void Gps::enableSbas() {// Enable SBAS subsystem!
  if (usesValset()) {
    // UBX-CFG-SBAS is not supported (NAK) here. SBAS is enabled by default
    // (CFG-SIGNAL-SBAS_ENA) and searches all PRNs (CFG-SBAS-PRNSCANMASK).
    return;
  }
  const uint8_t UBX_CFG_SBAS[] = {
    0x01, // ON
    0x03, // Ranging | Correction | !integrity (like default)
    0x02, // max 2 sats, default is 3
    // scanmode2, then scanmode1: PRN 121 and 136
    0x00, 0x02, 0x00, 0x01, 0x00
  };
  sendAndWaitForAck(UBX_MSG::CFG_SBAS, UBX_CFG_SBAS, sizeof(UBX_CFG_SBAS));
  sendAndWaitForAck(UBX_MSG::CFG_SBAS); // get setting once
}

void Gps::disableSbas() {
  const uint8_t UBX_CFG_SBAS[] = {
    0x00, // OFF
    0x00, // no usage
    0x00, // no SBAS satellites
    0x00, 0x00, 0x00, 0x00, 0x00
  };
  sendAndWaitForAck(UBX_MSG::CFG_SBAS, UBX_CFG_SBAS, sizeof(UBX_CFG_SBAS));
}

/* ALP (AssistNow Offline via AID) is only available on NEO-6 modules,
 * the caller makes sure to call this only for them. */
void Gps::enableAlpIfDataIsAvailable() {
  if (AlpData::available()) {
    log_i("Enable ALP");
    setMessageInterval(UBX_MSG::AID_ALPSRV, 1); // logs an error if not acknowledged
    handle(100);
  } else {
    log_w("Disable ALP - no data!");
    setMessageInterval(UBX_MSG::AID_ALPSRV, 0);
  }
}

/* Poll or refresh one time statistics, also spends some time
 * to collect the results.
 */

void Gps::pollStatistics() {
  handle();
  sendUbx(UBX_MSG::MON_VER);
  handle(20);
  if (is_neo6()){
    // AID_ALP is a neo6-only thing
    sendUbx(UBX_MSG::AID_ALP);
  }
  handle();
  sendUbx(UBX_MSG::MON_HW);
  handle();
  sendUbx(UBX_MSG::NAV_STATUS);
  handle();
  if (!usesValset()) {
    // not supported by CFG-VALSET modules (NAK)
    sendAndWaitForAck(UBX_MSG::CFG_NAV5);
    handle();
  }
  if (usesValset()) {
    pollConfigMarkerValset();
  } else {
    sendAndWaitForAck(UBX_MSG::CFG_RINV);
  }
  handle(40);
  if (is_neo6() && !mCfgRxmPollSent) {
    mCfgRxmPollSent = true;
    sendAndWaitForAck(UBX_MSG::CFG_RXM); // poll, response arrives before the ACK
    if (mCfgRxmPollReceived && mCfgRxmLpMode != 0) {
      const uint8_t UBX_CFG_RXM[] = {0x00, 0x00};
      if (sendAndWaitForAck(UBX_MSG::CFG_RXM, UBX_CFG_RXM, sizeof(UBX_CFG_RXM))) {
        addStatisticsMessage("CFG-RXM: set Max Performance mode");
        mGpsNeedsConfigUpdate = true;
      } else {
        addStatisticsMessage("CFG-RXM: failed to set Max Performance mode");
      }
    }
  }
}

void Gps::checkBackupData() {
  mBbrAlmCount = 0;
  mBbrEphCount = 0;
  mBbrRtcValid = false;
  mBbrAlmReplies = 0;
  mBbrEphReplies = 0;
  mBbrTimeReplied = false;
  mCheckingBackupData = true;
  const uint32_t baudRate = mSerial.baudRate();
  const uint32_t waitScale = baudRate > 0 && baudRate < 115200 ? 115200 / baudRate : 1;

  // The module answers each poll with 32 messages (one per SV). It ignores
  // further polls while it is still sending, so wait for all replies.
  sendUbx(UBX_MSG::AID_ALM);
  uint32_t start = millis();
  while (mBbrAlmReplies < 32 && millis() - start < 800 * waitScale) {
    handle();
  }
  sendUbx(UBX_MSG::AID_EPH);
  start = millis();
  while (mBbrEphReplies < 32 && millis() - start < 1000 * waitScale) {
    handle();
  }
  sendUbx(UBX_MSG::NAV_TIMEGPS);
  start = millis();
  while (!mBbrTimeReplied && millis() - start < 300 * waitScale) {
    handle();
  }

  mCheckingBackupData = false;
  addStatisticsMessage(String("BBR: alm ") + String(mBbrAlmCount)
                       + " eph " + String(mBbrEphCount)
                       + " rtc " + (mBbrRtcValid ? "ok" : "no"));
}

String Gps::getStartupBackupSummary() const {
  const bool detected = mBbrAlmCount > 0 || mBbrEphCount > 0 || mBbrRtcValid;
  const bool complete = mBbrAlmReplies >= 32 && mBbrEphReplies >= 32 && mBbrTimeReplied;
  String summary = detected ? "Detected" : complete ? "None detected" : "Inconclusive";
  if (detected && !complete) {
    summary += " (partial)";
  }
  summary += "<br>Almanac ";
  summary += String(mBbrAlmCount);
  summary += " / Ephemeris ";
  summary += String(mBbrEphCount);
  summary += " / Time ";
  summary += mBbrTimeReplied ? (mBbrRtcValid ? "valid" : "invalid") : "unknown";
  return summary;
}

void Gps::loadRecoveryState() {
  uint32_t noFixS = 0;
  uint8_t stage = 0;
  if (!GpsRecoveryState::load(noFixS, stage)) {
    noFixS = 0;
    stage = 0;
  }
  mNoFixBaseS = noFixS;
  mRecoveryStage = stage <= 2 ? stage : 2;
  mRecoveryLastPersistS = mNoFixBaseS;
  if (mRecoveryStage == 2) {
    mRecoveryLastColdS = mNoFixBaseS >= RECOVERY_STAGE2_S
                    ? RECOVERY_STAGE2_S + ((mNoFixBaseS - RECOVERY_STAGE2_S) / RECOVERY_REPEAT_S) * RECOVERY_REPEAT_S
                    : RECOVERY_STAGE2_S;
  } else {
    mRecoveryLastColdS = 0;
  }
  mRecoveryStartMs = millis();
}

void Gps::persistRecoveryState(uint32_t accumulatedS) {
  if (!GpsRecoveryState::save(accumulatedS, mRecoveryStage)) {
    log_e("Could not save GPS recovery state; continuing in RAM only");
  }
  mRecoveryLastPersistS = accumulatedS;
}

void Gps::resetNavData() {
  const uint8_t UBX_CFG_RST[] = {0x31, 0x01, 0x02, 0x00};
  sendUbx(UBX_MSG::CFG_RST, UBX_CFG_RST, sizeof(UBX_CFG_RST));
  waitForRestart(2000);
}

void Gps::clearRecoveryStateIfFixed() {
  if (!usesRecoveryLadder() || !mCurrentGpsRecord.hasValidFix()
      || (mNoFixBaseS == 0 && mRecoveryStage == 0 && mRecoveryLastPersistS == 0)) {
    return;
  }
  if (!GpsRecoveryState::clear()) {
    log_e("Could not clear GPS recovery state after fix");
    return;
  }
  mNoFixBaseS = 0;
  mRecoveryStage = 0;
  mRecoveryLastColdS = 0;
  mRecoveryLastPersistS = 0;
  mRecoveryStartMs = millis();
}

void Gps::superviseAcquisition() {
  if (!usesRecoveryLadder()) {
    return;
  }
  if (mCurrentGpsRecord.hasValidFix()) {
    clearRecoveryStateIfFixed();
    return;
  }

  const uint32_t accumulatedS = mNoFixBaseS + (millis() - mRecoveryStartMs) / 1000;
  if (mRecoveryStage == 0 && accumulatedS >= RECOVERY_STAGE1_S) {
    mRecoveryStage = 1;
    persistRecoveryState(accumulatedS);
    resetNavData();
    addStatisticsMessage(String("GPS recovery: navigation reset at ")
                         + String(accumulatedS) + "s accumulated");
  } else if (mRecoveryStage == 1 && accumulatedS >= RECOVERY_STAGE2_S) {
    mRecoveryStage = 2;
    mRecoveryLastColdS = accumulatedS;
    persistRecoveryState(accumulatedS);
    coldStartGps();
    if (is_neo6()) {
      disableSbas();
    }
    addStatisticsMessage(String("GPS recovery: cold start at ")
                         + String(accumulatedS) + "s accumulated");
  } else if (mRecoveryStage == 2 && accumulatedS - mRecoveryLastColdS >= RECOVERY_REPEAT_S) {
    mRecoveryLastColdS = accumulatedS;
    persistRecoveryState(accumulatedS);
    coldStartGps();
    if (is_neo6()) {
      disableSbas();
    }
    addStatisticsMessage(String("GPS recovery: repeated cold start at ")
                         + String(accumulatedS) + "s accumulated");
  } else if (accumulatedS - mRecoveryLastPersistS >= 30) {
    persistRecoveryState(accumulatedS);
  }
}

/* Prefer to subscribe to messages rather than polling. This lets
 * the GPS module decide when to send the informative, none essential
 * messages.
 * Zero seconds means never.
 */
void Gps::setStatisticsIntervalInSeconds(uint16_t seconds) {
  if (usesValset()) {
    setMessageInterval(UBX_CFG_KEY_ID::CFG_MSGOUT_UBX_NAV_STATUS_UART1, seconds);
    setMessageInterval(UBX_CFG_KEY_ID::CFG_MSGOUT_UBX_MON_HW_UART1, seconds);
  } else {
    setMessageInterval(UBX_MSG::NAV_STATUS, seconds);
    setMessageInterval(UBX_MSG::MON_HW, seconds);
    if (is_neo6()) {
      // NAV-SVINFO is the largest periodic message (up to ~200 bytes), it is
      // only shown on the wait screen, so half the rate is enough.
      const uint16_t svInfoSeconds = seconds * 2;
      setMessageInterval(UBX_MSG::NAV_SVINFO, svInfoSeconds > 255 ? 255 : svInfoSeconds);
    }
  }
}

bool Gps::setMessageInterval(UBX_MSG msgId, uint8_t seconds, bool waitForAck) {
  uint8_t ubxCfgMsg[] = {
    0x0A, 0x09, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00
  };
  ubxCfgMsg[0] = ((uint16_t) msgId) & 0xFFU;
  ubxCfgMsg[1] = ((uint16_t) msgId) >> 8U;
  ubxCfgMsg[3] = seconds;
  bool result;
  if (waitForAck) {
    result = sendAndWaitForAck(UBX_MSG::CFG_MSG, ubxCfgMsg, sizeof(ubxCfgMsg));
  } else {
    result = true;
    sendUbx(UBX_MSG::CFG_MSG, ubxCfgMsg, sizeof(ubxCfgMsg));
  }
  if (!result) {
    log_e("Failed for CFG_MSG of 0x%04x!", msgId);
  }
  return result;
}

bool Gps::setMessageInterval(UBX_CFG_KEY_ID msgId, uint8_t seconds, bool waitForAck) {
  bool result;
  if (waitForAck) {
    result = sendCfgAndWaitForAck(UBX_CFG_LAYER::RAM, msgId, seconds);
  } else {
    result = true;
    sendUbxCfg(UBX_CFG_LAYER::RAM, msgId, seconds);
  }
  if (!result) {
    log_e("Failed for sendUbxCfg of 0x%08x!", msgId);
  }
  return result;
}

/* Find the GPS module, identify it and make it talk 115200.
 * The module is searched at 115200 (already configured by us), 38400
 * (default of u-blox F10 modules) and 9600 baud (default of most other
 * modules). If 115200 is not on by default the module is also configured,
 * otherwise it is assumed that we have already configured the module.
 */
bool Gps::setBaud() {
  mSerial.end();
  // RX ring buffer of the UART driver, lives in heap. The burst at the start
  // of each second is ~300 bytes (M8) to ~500 bytes (Neo6 incl. NAV-SVINFO),
  // 1024 holds two bursts. More is useless, handle() drops data > 600ms old.
  mSerial.setRxBufferSize(1024);

  mSerial.begin(115200, SERIAL_8N1, GPS_RX_PIN, GPS_TX_PIN);
  // end() removes the callback, so it must be set again after begin().
  mSerial.onReceiveError([this](hardwareSerial_error_t error) {
    if (error == UART_BUFFER_FULL_ERROR || error == UART_FIFO_OVF_ERROR) {
      mRxOverflowCount++;
    }
  });
  while(mSerial.read() >= 0) ;

  const uint32_t baudRates[] = {115200, 38400, 9600};
  uint32_t foundBaudRate = 0;
  for (const uint32_t baudRate : baudRates) {
    setSerialBaud(baudRate);
    if (checkCommunication()) {
      foundBaudRate = baudRate;
      break;
    }
  }
  if (foundBaudRate == 0) {
    log_e("NO GPS????");
    delay(5000);
    return false;
  }
  mFoundBaudRate = foundBaudRate;
  log_i("Connected to GPS at %d baud", foundBaudRate);

  identifyModule();

  if (foundBaudRate == 115200) {
    log_i("GPS startup already 115200");
    return true;
  }

  // switch to 115200 "blind", switch off NMEA
  const uint8_t UBX_CFG_PRT[] = {
    0x01, 0x00, 0x00, 0x00, 0xd0, 0x08, 0x00, 0x00,
    0x00, 0xc2, 0x01, 0x00, 0x03, 0x00, 0x01, 0x00,
    0x00, 0x00, 0x00, 0x00
  };
  if (usesValset()) {
    sendCfgAndWaitForAck(UBX_CFG_LAYER::RAM, UBX_CFG_KEY_ID::CFG_UART1OUTPROT_NMEA, 0);  // Disable NMEA
    sendUbxCfg(UBX_CFG_LAYER::RAM, UBX_CFG_KEY_ID::CFG_UART1_BAUDRATE, 115200);  // Blindly set baudrate
    log_i("Blindly switched to 115200 baud rate");
  } else {
    sendUbx(UBX_MSG::CFG_PRT, UBX_CFG_PRT, sizeof(UBX_CFG_PRT));
  }
  mSerial.flush();
  setSerialBaud(115200);

  // check if connected:
  if (!checkCommunication()) {
    log_e("Switch to 115200 was not possible, back to %d.", foundBaudRate);
    setSerialBaud(foundBaudRate);
    if (checkCommunication()
        && !usesValset() && sendAndWaitForAck(UBX_MSG::CFG_PRT, UBX_CFG_PRT, sizeof(UBX_CFG_PRT))) {
      setSerialBaud(115200);
    }
  }
  if (checkCommunication()) {
    configureGpsModule();
  }
  return checkCommunication();
}

/* Decide how to configure the module, based on the MON-VER response
 * received in checkCommunication(): modules with protocol version 27 or
 * newer (u-blox M9, M10, F10, ...) are configured via CFG-VALSET keys,
 * older ones via the legacy UBX-CFG messages.
 */
void Gps::identifyModule() {
  mCfgMode = (mProtocolVersion >= 2700) ? CfgMode::VALSET : CfgMode::LEGACY;
  log_i("GPS configuration mode: %s", usesValset() ? "CFG-VALSET" : "legacy");
  addStatisticsMessage(String("GPS: ") + hw() + " protocol " + String(mProtocolVersion / 100.0, 2)
                       + ", configured via " + (usesValset() ? "CFG-VALSET" : "legacy UBX-CFG"));
}

/* Poll MON-VER as "ping" and check, if we get a response. MON-VER is
 * answered by all u-blox generations and its response is needed to
 * identify the module anyway. */
bool Gps::checkCommunication() {
  const int tries = 2;
  for (int i = 0; i < tries; i++) {
    handle();
    mMonVerReceived = false;
    sendUbx(UBX_MSG::MON_VER);
    mSerial.flush();
    const auto start = millis();
    // MON-VER of newer modules has ~230 bytes, ~250ms at 9600 baud
    while (!mMonVerReceived && millis() - start < 400) {
      if (!handle()) {
        delay(1);
      }
    }
    if (mMonVerReceived) {
      return true;
    }
  }
  log_w("No MON-VER response at %d baud.", mSerial.baudRate());
  return false;
}

bool Gps::sendAndWaitForAck(UBX_MSG ubxMsgId, const uint8_t *buffer, size_t size, const uint16_t timeoutMs) {
  const int tries = 2;
  auto start = millis();

  bool result = false;
  for (int i = 0; i < tries; i++) {
    handle();
    auto const loopStart = millis();
    mNakReceived = false;
    mAckReceived = false;
    mLastAckMsgId = 0;

    sendUbx(ubxMsgId, buffer, size);
    mSerial.flush();
    handle();
    while (mLastAckMsgId != (uint16_t) ubxMsgId
      && millis() - loopStart < timeoutMs) {
      if (!handle()) {
        delay(1);
      }
    }
    if (mAckReceived || mNakReceived) {
      result = mAckReceived;
      break;
    }
    log_w("Retry to send 0x%04x after %dms.", ubxMsgId, millis() - loopStart);
  }
  if (result) {
    log_d("Success in sending. 0x%04x took %dms", ubxMsgId, millis() - start);
  } else {
    log_e("Failed to send. 0x%04x NAK: %d after %dms", ubxMsgId, mNakReceived, millis() - start);
  }
  return result;
}

bool Gps::sendCfgAndWaitForAck(enum UBX_CFG_LAYER layer, UBX_CFG_KEY_ID keyId, uint32_t value, const uint16_t timeoutMs) {
  const int tries = 2;
  auto start = millis();

  bool result = false;
  for (int i = 0; i < tries; i++) {
    handle();
    auto const loopStart = millis();
    mNakReceived = false;
    mAckReceived = false;
    mLastAckMsgId = 0;

    sendUbxCfg(layer, keyId, value);
    mSerial.flush();
    handle();
    while (mLastAckMsgId != (uint16_t) UBX_MSG::CFG_VALSET && millis() - loopStart < timeoutMs) {
      if (!handle()) {
        delay(1);
      }
    }
    if (mAckReceived || mNakReceived) {
      result = mAckReceived;
      break;
    }
    log_w("Retry to send cfg 0x%08x after %dms.", keyId, millis() - loopStart);
  }
  if (result) {
    log_d("Success in sending cfg. 0x%08x took %dms", keyId, millis() - start);
  } else {
    log_e("Failed to send cfg. 0x%08x NAK: %d after %dms", keyId, mNakReceived, millis() - start);
  }
  return result;
}


/* Will delay for the given number of ms and handle GPS if needed. */
void Gps::handle(uint32_t milliSeconds) {
  const auto end = millis() + milliSeconds;
  while (end > millis()) {
    if (!handle()) {
      delay(1);
    }
  }
}

GpsCapture gpsCapture;

bool Gps::handle() {
  const bool capture = gpsCapture.active();
  auto handleStart = millis();
  auto messageStarted = mMessageStarted;
  auto lastCallDelayMs = handleStart - messageStarted;
  const auto bytesAvailable = mSerial.available();

  if (bytesAvailable > 0 && lastCallDelayMs > 600) { // we would get only old data
    addStatisticsMessage(String("readGPSData(clear: ") + String(bytesAvailable)
                         + " bytes in buffer, lastCall " + String(lastCallDelayMs)
                         + "ms ago, at " + TimeUtils::dateTimeToString() + ")");
    mMessageStarted = handleStart;
    for (int i = 0; i < bytesAvailable; i++) {
      mSerial.read();
    }
    handleStart = millis();
  } else if (bytesAvailable > 250) {
    addStatisticsMessage(String("readGPSData(av: ") + String(bytesAvailable)
                         + " bytes in buffer, lastCall " + String(lastCallDelayMs)
                         + "ms ago, at " + TimeUtils::dateTimeToString() + ")");
  }
  boolean gotGpsData = false;
  int bytesProcessed = 0;
  int data;
#ifdef GPS_TRANSPARENT_UART
  // Redicrect data to GPS
  while((data = Serial.read()) >= 0)
    mSerial.write(data);
#endif
  while ((data = mSerial.read()) >= 0) {
    if (capture) gpsCapture.push(data);
    bytesProcessed++;

#ifdef GPS_TRANSPARENT_UART
    // Redicrect data from GPS
    Serial.write(data);
#endif

#ifdef GPS_LOW_LEVEL_DEBUGGING
    log_w("GPS in: 0x%02x", data);
#endif
    if (encode(data)) {
      gotGpsData = true;
      if (bytesProcessed > 2048) {
        log_e("break after %d bytes", bytesProcessed);
        break;
      }
    }
  }
  auto between = handleStart - messageStarted;
  // ~150ms is needed if we write to SD
  if ((between > 160 && bytesProcessed > 0) || bytesProcessed > 1024) {
    addStatisticsMessage(String("readGPSData(longDelay: ") + String(between)
      + "ms received " + String(bytesProcessed) + "(" + String(bytesAvailable) + ") in " + String(millis() - handleStart) + "ms)");
  }
  if (mSerial.available() == 0) {
    mMessageStarted = millis(); // buffer empty next message might already start now
  }
  clearRecoveryStateIfFixed();
  // TODO: Add dead device detection re-init if no data for 60 seconds...
  return gotGpsData;
}

bool Gps::waitForData(const uint16_t timeoutMs) {
  if (mSerial.available() > 0) {
    return true;
  }
  auto end = millis() + timeoutMs;
  while (mSerial.available() <= 0 && millis() < end) {
    delay(1);
  }
  return mSerial.available() > 0;
}

static const String STATIC_MSG_PREFIX[] = {
  "DBG: San Vel ", "DBG: San Pos ", "DBG: San Alt ", "NTC: ANTSTATUS=", "readGPSData", "TIMEGPS set:",
  "NAV-PVT flags=", "NAV-SOL flags="
};

void Gps::addStatisticsMessage(String newMessage) {
  int prefix = -1;
  for (int i = 0; i < static_cast<int>(std::size(STATIC_MSG_PREFIX)); i++) {
    if (newMessage.startsWith(STATIC_MSG_PREFIX[i])) {
      prefix = i;
    }
  }
  for (int i = 0; i < mMessages.size(); i++) {
    if (mMessages[i] == newMessage) {
      newMessage.clear();
      break;
    }
    if (prefix >= 0 && mMessages[i].startsWith(STATIC_MSG_PREFIX[prefix])) {
      log_i("Update: %s", newMessage.c_str());
      mMessages[i] = newMessage;
      newMessage.clear();
      break;
    }
  }
  if (!newMessage.isEmpty()) {
    mMessages.push_back(newMessage);
    log_i("New: %s", newMessage.c_str());
  }
  newMessage.clear();
  if (mMessages.size() > 20) {
    mMessages.erase(mMessages.cbegin());
  }
}

bool Gps::isInsidePrivacyArea() {
  // quite accurate haversine formula
  // consider using simplified flat earth calculation to save time

  // TODO: Config must not be read from the globals here!
  const double lon = mCurrentGpsRecord.getLongitude();
  const double lat = mCurrentGpsRecord.getLatitude();

  for (auto pa : config.privacyAreas) {
    double distance = haversine(
      lat, lon, pa.transformedLatitude, pa.transformedLongitude);
    if (distance < pa.radius) {
      return true;
    }
  }
  return false;
}

double Gps::haversine(double lat1, double lon1, double lat2, double lon2) {
  // https://www.geeksforgeeks.org/haversine-formula-to-find-distance-between-two-points-on-a-sphere/
  // distance between latitudes and longitudes
  double dLat = (lat2 - lat1) * M_PI / 180.0;
  double dLon = (lon2 - lon1) * M_PI / 180.0;

  // convert to radians
  lat1 = (lat1) * M_PI / 180.0;
  lat2 = (lat2) * M_PI / 180.0;

  // apply formulae
  double a = pow(sin(dLat / 2), 2) + pow(sin(dLon / 2), 2) * cos(lat1) * cos(lat2);
  double rad = 6371000;
  double c = 2 * asin(sqrt(a));
  return rad * c;
}

void Gps::randomOffset(PrivacyArea &p) {
  randomSeed(analogRead(0));
  // Offset in degree and distance
  int offsetAngle = random(0, 360);
  int offsetDistance = random(p.radius / 10.0, p.radius / 10.0 * 9.0);
  //Offset in m
  int dLatM = sin(offsetAngle / 180.0 * M_PI ) * offsetDistance;
  int dLongM = cos(offsetAngle / 180.0 * M_PI ) * offsetDistance;
#ifdef DEVELOP
  Serial.print(F("offsetAngle = "));
  Serial.println(String(offsetAngle));

  Serial.print(F("offsetDistance = "));
  Serial.println(String(offsetDistance));

  Serial.print(F("dLatM = "));
  Serial.println(String(dLatM));

  Serial.print(F("dLongM = "));
  Serial.println(String(dLongM));
#endif
  //Earth’s radius, sphere
  double R = 6378137.0;

  //Coordinate offsets in radians
  double dLat = dLatM / R;
  double dLon = dLongM / (R * cos(M_PI * p.latitude / 180.0));
#ifdef DEVELOP
  Serial.print(F("dLat = "));
  Serial.println(String(dLat, 5));

  Serial.print(F("dLong = "));
  Serial.println(String(dLon, 5));
#endif
  //OffsetPosition, decimal degrees
  p.transformedLatitude = p.latitude + dLat * 180.0 / M_PI;
  p.transformedLongitude = p.longitude + dLon * 180.0 / M_PI ;
#ifdef DEVELOP
  Serial.print(F("p.transformedLatitude = "));
  Serial.println(String(p.transformedLatitude, 5));

  Serial.print(F("p.transformedLongitude = "));
  Serial.println(String(p.transformedLongitude, 5));
#endif
}

PrivacyArea Gps::newPrivacyArea(double latitude, double longitude, int radius) {
  PrivacyArea newPrivacyArea;
  newPrivacyArea.latitude = latitude;
  newPrivacyArea.longitude = longitude;
  newPrivacyArea.radius = radius;
  randomOffset(newPrivacyArea);
  return newPrivacyArea;
}

bool Gps::hasFix(DisplayDevice *display) const {
  bool result = false;
  if (mCurrentGpsRecord.hasValidFix() && mLastTimeTimeSet) {
    log_d("Got location...");
    display->showTextOnGrid(2, 4, "Got location");
    result = true;
  }
  return result;
}

int32_t Gps::getValidMessageCount() const {
  return mValidMessagesReceived;
}

int32_t Gps::getMessagesWithFailedCrcCount() const {
  return mMessagesWithFailedCrcReceived;
}

uint32_t Gps::getRxOverflowCount() const {
  return mRxOverflowCount;
}

void Gps::showWaitStatus(DisplayDevice const * display) const {
  static bool clear = false;
  if (!clear) {
     obsDisplay->clear();
     clear = true;
  }
  if (is_neo6()) {
    showNeo6WaitStatus();
    return;
  }
  String satellitesString[2];
  if (mValidMessagesReceived == 0) { // could not get any valid char from GPS module
    satellitesString[0] = "OFF?";
  } else if (mLastTimeTimeSet == 0) {
    satellitesString[0] = "aGain:" + String(mLastGain);
    satellitesString[1] = String(mCurrentGpsRecord.mSatellitesUsed) + "sats SN:" + String(mLastNoiseLevel);
  } else {
    satellitesString[0] = String(hw()).substring(1) + TimeUtils::timeToString();
    satellitesString[1] = String(mCurrentGpsRecord.mSatellitesUsed) + "sats SN:" + String(mLastNoiseLevel);
  }
  obsDisplay->showTextOnGrid(2, display->currentLine() - 1, satellitesString[0]);
  obsDisplay->showTextOnGrid(2, display->currentLine(), satellitesString[1]);
  obsDisplay->showTextOnGrid(0, 1, String(hw())+" GPS");
  obsDisplay->showTextOnGrid(2, 1, "HDOP: " + getHdopAsString() + "D");

  obsDisplay->showTextOnGrid(0, 2, "Jam: " + String(mLastJamInd));
  obsDisplay->showTextOnGrid(2, 2, "Msgs: " + String(mValidMessagesReceived));
  obsDisplay->showTextOnGrid(2, 3, "Fix: " + String(mCurrentGpsRecord.mFixStatus) + "D");
  obsDisplay->showTextOnGrid(0, 3, "lat,lon:");


  obsDisplay->showTextOnGrid(0, 4, String(mCurrentGpsRecord.mLatitude));
  obsDisplay->showTextOnGrid(0, 5, String(mCurrentGpsRecord.mLongitude));
}

void Gps::showNeo6WaitStatus() const {
  String hardwareLine;
  if (moduleIdentified()) {
    hardwareLine = String(hw()) + " " + mSwVersionShort + " " + String(mFoundBaudRate);
  } else {
    hardwareLine = mValidMessagesReceived == 0 ? "OFF?" : "GPS ?";
  }
  if (mConfigWasResent) {
    hardwareLine += " cfg!";
  }
  obsDisplay->showTextOnGrid(0, 0, hardwareLine);
  obsDisplay->showTextOnGrid(0, 1, String("Up ") + String(mGpsUptime / 1000)
                                    + "s  T:" + (mLastTimeTimeSet ? "ok" : "no"));
  obsDisplay->showTextOnGrid(0, 2, String("Sat ") + String(mSvSeen) + "/"
                                    + String(mSvStrong) + "/" + String(mSvUsed)
                                    + " best " + String(mSvBestCno));
  if (mBbrAlmCount == 0 && mBbrEphCount == 0 && !mBbrRtcValid) {
    obsDisplay->showTextOnGrid(0, 3, "BBR empty");
  } else {
    obsDisplay->showTextOnGrid(0, 3, String("BBR a") + String(mBbrAlmCount)
                                      + " e" + String(mBbrEphCount)
                                      + " rtc " + (mBbrRtcValid ? "ok" : "no"));
  }
  const uint32_t accumulatedS = mNoFixBaseS + (millis() - mRecoveryStartMs) / 1000;
  const char *stageName = mRecoveryStage == 0 ? "hot" : mRecoveryStage == 1 ? "reset" : "cold";
  obsDisplay->showTextOnGrid(0, 4, String("Stage ") + stageName + " "
                                    + String(accumulatedS) + "s");
}

bool Gps::moduleIsAlive() const {
  return mValidMessagesReceived > 0;
}

uint8_t Gps::getValidSatellites() const {
  return mCurrentGpsRecord.mSatellitesUsed;
}

double Gps::getSpeed() const {
  return (double) mCurrentGpsRecord.mSpeed * (60.0 * 60.0) / 100.0 / 1000.0;
}

String Gps::getHdopAsString() const {
  return mCurrentGpsRecord.getHdopString();
}

String Gps::getMessages() const {
  String theGpsMessage = "";
  for (const String& msg : mMessages) {
    theGpsMessage += " // ";
    theGpsMessage += msg;
  }
  return theGpsMessage;
}

String Gps::popMessage() {
  String theGpsMessage = "";
  if (mMessages.size() > 0) {
    theGpsMessage = mMessages[0];
    mMessages.erase(mMessages.begin());
  }
  return theGpsMessage;
}

String Gps::getMessage(uint16_t idx) const {
  String theGpsMessage = "";
  if (mMessages.size() > idx) {
    theGpsMessage = mMessages[idx];
  }
  return theGpsMessage;
}

String Gps::getMessagesHtml() const {
  String theGpsMessage = "";
  for (const String& msg : mMessages) {
    theGpsMessage += "<br/>";
    theGpsMessage += ObsUtils::encodeForXmlText(msg);
  }
  return theGpsMessage;
}

/* This is the last received uptime info, this might
 * lag behind only updated with statistic messages.
 */
uint32_t Gps::getUptime() const {
  return mGpsUptime;
}

/* Read data as received form the GPS module. */
bool Gps::encode(uint8_t data) {
  bool result = false;
  // TODO: Detect delay while inside a message
  checkForCharThatCausesMessageReset(data);
  if (mReceiverState == GPS_NULL) {
    mGpsBufferBytePos = 0;
  }
  mGpsBuffer.u1Data[mGpsBufferBytePos++] = data;
  switch (mReceiverState) {
    case GPS_NULL:
      if (data == 0xB5) {
        mReceiverState = UBX_SYNC;
        mUbxChA = 0;
        mUbxChB = 0;
      } else if (data == '$') {
        mReceiverState = NMEA_START;
        mNmeaChk = 0;
      } else {
        if (data != 0) {
          log_v("Unexpected GPS char in state null: %02x %c", data, data);
          mUnexpectedCharReceivedCount++;
        }
      }
      break;
    case UBX_SYNC:
      if (data == 0x62) {
        mReceiverState = UBX_SYNC1;
      } else {
        log_w("Unexpected GPS char in state ubx sync: %02x", data);
        mUnexpectedCharReceivedCount++;
        mReceiverState = GPS_NULL;
      }
      break;
    case UBX_SYNC1:
      mUbxChA += data;
      mUbxChB += mUbxChA;
      if (mGpsBufferBytePos == 6) {
        mGpsPayloadLength = mGpsBuffer.ubxHeader.length;
        if (mGpsPayloadLength + 6 > MAX_MESSAGE_LENGTH) {
          log_w("Message claims to be %d (0x%04x) bytes long. Will ignore it, reset.",
                mGpsPayloadLength, mGpsPayloadLength);
          mReceiverState = GPS_NULL;
        } else {
          mReceiverState = UBX_PAYLOAD;
          log_v("Expecting UBX Payload: %d bytes", mGpsPayloadLength);
        }
      }
      break;
    case UBX_PAYLOAD:
      mUbxChA += data;
      mUbxChB += mUbxChA;
      if (mGpsBufferBytePos == 6 + mGpsPayloadLength) {
        mReceiverState = UBX_CHECKSUM;
      }
      break;
    case UBX_CHECKSUM:
      if (mUbxChA != data) {
        mMessagesWithFailedCrcReceived++;
        log_w("UBX CK_A error: %02x != %02x after %d bytes for 0x%04x",
              mUbxChA, data, mGpsBufferBytePos, mGpsBuffer.ubxHeader.ubxMsgId);
        mReceiverState = GPS_NULL;
      } else {
        mReceiverState = UBX_CHECKSUM1;
      }
      break;
    case UBX_CHECKSUM1:
      mReceiverState = GPS_NULL;
      if (mUbxChB != data) {
        mMessagesWithFailedCrcReceived++;
        log_w("UBX CK_B error: %02x != %02x after %b bytes for 0x%04x",
              mUbxChB, data, mGpsBufferBytePos, mGpsBuffer.ubxHeader.ubxMsgId);
      } else {
        mValidMessagesReceived++;
        result = true;
        parseUbxMessage();
      }
      break;
    case NMEA_START:
      if (mGpsBufferBytePos == 6) {
        log_v("Start of %c%c%c%c%c", mGpsBuffer.u1Data[1], mGpsBuffer.u1Data[2],
              mGpsBuffer.u1Data[3], mGpsBuffer.u1Data[4], mGpsBuffer.u1Data[5]);
        mReceiverState = NMEA_DATA;
      }
      mNmeaChk ^= data;
      break;
    case NMEA_DATA:
      if (data == '*') {
        mReceiverState = NMEA_CHECKSUM1;
        mGpsPayloadLength = mGpsBufferBytePos;
      } else {
        mNmeaChk ^= data;
      }
      break;
    case NMEA_CHECKSUM1:
      if (mNmeaChk >> 4U == hexCharToInt(data)) {
        mReceiverState = NMEA_CHECKSUM2;
      } else {
        log_w("NMEA chk 1st char error: %cX != %02x msg: %s",
              data, mNmeaChk,
              String(mGpsBuffer.charData).substring(0, mGpsBufferBytePos).c_str());
        mMessagesWithFailedCrcReceived++;
        mReceiverState = GPS_NULL;
      }
      break;
    case NMEA_CHECKSUM2:
      if ((mNmeaChk & 0x0F) == hexCharToInt(data)) {
        mValidMessagesReceived++;
        mReceiverState = NMEA_CR;
        result = true;
        // terminate string
        mGpsBuffer.u1Data[mGpsBufferBytePos] = 0;
        parseNmeaMessage();
      } else {
        // ERROR!
        log_w("NMEA chk 1st char error: %cX != %02x msg: %s",
              data, mNmeaChk,
              String(mGpsBuffer.charData).substring(0, mGpsBufferBytePos).c_str());
        mMessagesWithFailedCrcReceived++;
        mReceiverState = GPS_NULL;
      }
      break;
    case NMEA_CR:
      if (data == '\r') {
        mReceiverState = NMEA_LF;
      } else {
        log_i("Expected NMEA CR END but got %0x '%c'", data, data);
        mReceiverState = GPS_NULL;
      }
      break;
    case NMEA_LF:
      if (data != '\n') {
        log_i("Expected NMEA LF END but got %0x '%c'", data, data);
      }
      mReceiverState = GPS_NULL;
      break;
    default:
      log_e("Unexpected state: %d", mReceiverState);
      mReceiverState = GPS_NULL;
  }
  return result;
}

/* Early quick check of data on the serial that causes the current
 * collected data to be thrown away and listen to a possible new
 * message start,
 */
void Gps::checkForCharThatCausesMessageReset(uint8_t data) {
  if (mReceiverState >= NMEA_START && mReceiverState < NMEA_CR
      && !validNmeaMessageChar(data)) {
    log_w("Invalid char in NMEA message, reset: %02x '%c' \nMSG: '%s'",
          data, data,
          String(mGpsBuffer.charData).substring(0, mGpsBufferBytePos).c_str());
    mReceiverState = GPS_NULL;
    mUnexpectedCharReceivedCount++;
  }
  if (mReceiverState == NMEA_CR && data != '\r') {
    log_w("Invalid char while expecting \\r in NMEA message, reset: %02x '%c'",
          data, data);
    mReceiverState = GPS_NULL;
    mUnexpectedCharReceivedCount++;
  }
  if (mReceiverState == NMEA_LF && data != '\n') {
    log_w("Invalid char while expecting \\n in NMEA message, reset: %02x '%c'",
          data, data);
    mReceiverState = GPS_NULL;
    mUnexpectedCharReceivedCount++;
  }
  if (mReceiverState >= UBX_SYNC
      && mReceiverState <= UBX_PAYLOAD
      && mGpsBufferBytePos < 3
      && (data == 0xB5 || data == '$' /* 0x24 */)) {
    log_w("Message start char ('%c') early in UBX message (pos: %d), reset.",
          data, mGpsBufferBytePos);
    mReceiverState = GPS_NULL;
    mUnexpectedCharReceivedCount++;
  }
}

void Gps::logFixFlags(const char *source, uint8_t flags) {
  const uint8_t bits = flags & (GpsRecord::FIX_OK | GpsRecord::DIFF_SOLN);
  if (bits == mLastFixBits) {
    return;
  }
  mLastFixBits = bits;
  // Keep the latest state for each message type, independent of GPS time.
  char message[64];
  snprintf(message, sizeof(message), "%s flags=0x%02X fixOK=%d diff=%d",
           source, flags, (bits & GpsRecord::FIX_OK) != 0,
           (bits & GpsRecord::DIFF_SOLN) != 0);
  addStatisticsMessage(message);
}

/* Note: splitting this up eats memory */
void Gps::parseUbxMessage() {
  const uint32_t receivedMs = millis();
  const uint32_t delayMs = receivedMs - mMessageStarted;
  switch (mGpsBuffer.ubxHeader.ubxMsgId) {
    case (uint16_t) UBX_MSG::ACK_ACK: {
      if (mLastAckMsgId != 0) {
        log_e("ACK overrun had ack: %d for 0x%04x", mAckReceived, mLastAckMsgId);
      }
      log_v("ACK-ACK 0x%04x", mGpsBuffer.ack.ubxMsgId);
      mAckReceived = true;
      mNakReceived = false;
      mLastAckMsgId = mGpsBuffer.ack.ubxMsgId;
    }
      break;
    case (uint16_t) UBX_MSG::ACK_NAK: {
      if (mLastAckMsgId != 0) {
        log_e("ACK-NAK overrun had ack: %d for 0x%04x", mAckReceived, mLastAckMsgId);
      }
      log_e("ACK-NAK 0x%04x", mGpsBuffer.ack.ubxMsgId);
      mAckReceived = false;
      mNakReceived = true;
      mLastAckMsgId = mGpsBuffer.ack.ubxMsgId;
    }
      break;
    case (uint16_t) UBX_MSG::CFG_PRT:
      log_i("CFG-PRT Port: %d, Baud: %d",
            mGpsBuffer.cfgPrt.portId, mGpsBuffer.cfgPrt.baudRate);
      break;
    case (uint16_t) UBX_MSG::CFG_RINV: {
      mGpsBuffer.u1Data[mGpsBufferBytePos - 2] = 0;
      log_v("CFG-RINV flags: %02x, Message %s",
            mGpsBuffer.cfgRinv.flags, &mGpsBuffer.cfgRinv.data);
      checkConfigMarker(String(mGpsBuffer.cfgRinv.data));
    }
      break;
    case (uint16_t) UBX_MSG::CFG_VALGET:
      handleUbxCfgValget();
      break;
    case (uint16_t) UBX_MSG::MON_VER: {
// a bit a hack - but do not let the strings none zero terminated.
      mGpsBuffer.monVer.swVersion[sizeof(mGpsBuffer.monVer.swVersion) - 1] = 0;
      mGpsBuffer.monVer.hwVersion[sizeof(mGpsBuffer.monVer.hwVersion) - 1] = 0;

      const String softwareVersion(mGpsBuffer.monVer.swVersion);
      const int versionEnd = softwareVersion.indexOf(' ');
      mSwVersionShort = versionEnd < 0 ? softwareVersion : softwareVersion.substring(0, versionEnd);

      addStatisticsMessage("swVersion: " + String(mGpsBuffer.monVer.swVersion));
      addStatisticsMessage("hwVersion: " + String(mGpsBuffer.monVer.hwVersion));

      // 30 byte blocks after swVersion and hwVersion, e.g. "PROTVER=40.00" or "GPS;GAL;BDS"
      const size_t maxExtensions = std::size(mGpsBuffer.monVer.extension);
      size_t extensions = mGpsPayloadLength > 40 ? (mGpsPayloadLength - 40) / 30 : 0;
      if (extensions > maxExtensions) {
        extensions = maxExtensions;
      }
      mProtocolVersion = 0;
      mSupportsGlonass = true; // unless we find a list of supported GNSS without GLONASS
      for (size_t i = 0; i < extensions; i++) {
        char *extension = mGpsBuffer.monVer.extension[i];
        extension[sizeof(mGpsBuffer.monVer.extension[i]) - 1] = 0;
        addStatisticsMessage("extension: " + String(extension));
        if (strncmp(extension, "PROTVER", 7) == 0) {
          // "PROTVER=18.00" (M8 and newer), "PROTVER 14.00" (M7)
          const char *version = extension + 7;
          while (*version && !isdigit(*version)) {
            version++;
          }
          char *end;
          const long major = strtol(version, &end, 10);
          const long minor = (*end == '.') ? strtol(end + 1, nullptr, 10) : 0;
          mProtocolVersion = major * 100 + minor;
        } else if (strstr(extension, "GPS") != nullptr) {
          mSupportsGlonass = strstr(extension, "GLO") != nullptr;
        }
      }
      mMonVerReceived = true;
      log_i("MON-VER protocol version %d.%02d, GLONASS %s",
            mProtocolVersion / 100, mProtocolVersion % 100, mSupportsGlonass ? "yes" : "no");
      log_d("MON-VER SW Version: %s, HW Version %s, len %d",
            String(mGpsBuffer.monVer.swVersion).c_str(),
            String(mGpsBuffer.monVer.hwVersion).c_str(),
            mGpsBuffer.ubxHeader.length);
      for (size_t i = 0; i < hwString.size() && i < sizeof(mGpsBuffer.monVer.hwVersion) ; i++) {
        hwString[i]=mGpsBuffer.monVer.hwVersion[i];
      }
    }
      break;
    case (uint16_t) UBX_MSG::MON_HW: {
      [[maybe_unused]] const char* antennaStatusText;
      if (is_neo6()) {
        switch (mGpsBuffer.monHw.aStatus) {
          case mGpsBuffer.monHw.INIT: antennaStatusText = "init"; break;
          case mGpsBuffer.monHw.DONTKNOW: antennaStatusText = "?"; break;
          case mGpsBuffer.monHw.OK: antennaStatusText = "ok"; break;
          case mGpsBuffer.monHw.SHORT: antennaStatusText = "short"; break;
          case mGpsBuffer.monHw.OPEN: antennaStatusText = "open"; break;
          default: antennaStatusText = "invalid";
        }
        log_d("MON-HW Antenna Status %d %s, Antenna Power %d, Gain (0-8191) %d, noise level %d", mGpsBuffer.monHw.aStatus, antennaStatusText, mGpsBuffer.monHw.aPower, mGpsBuffer.monHw.agcCnt, mGpsBuffer.monHw.noisePerMs);
        mLastNoiseLevel = mGpsBuffer.monHw.noisePerMs;
        mLastGain = mGpsBuffer.monHw.agcCnt;
        mLastJamInd = mGpsBuffer.monHw.jamInd;
      } else {
        switch (mGpsBuffer.monHwNew.aStatus) {
          case mGpsBuffer.monHwNew.INIT: antennaStatusText = "init"; break;
          case mGpsBuffer.monHwNew.DONTKNOW: antennaStatusText = "?"; break;
          case mGpsBuffer.monHwNew.OK: antennaStatusText = "ok"; break;
          case mGpsBuffer.monHwNew.SHORT: antennaStatusText = "short"; break;
          case mGpsBuffer.monHwNew.OPEN: antennaStatusText = "open"; break;
          default: antennaStatusText = "invalid";
        }
        log_d("MON-HW Antenna Status %d %s, Antenna Power %d, Gain (0-8191) %d, noise level %d", mGpsBuffer.monHwNew.aStatus, antennaStatusText, mGpsBuffer.monHwNew.aPower, mGpsBuffer.monHwNew.agcCnt, mGpsBuffer.monHwNew.noisePerMs);
        mLastNoiseLevel = mGpsBuffer.monHwNew.noisePerMs;
        mLastGain = mGpsBuffer.monHwNew.agcCnt;
        mLastJamInd = mGpsBuffer.monHwNew.jamInd;
      }
    }
      break;
    case (uint16_t) UBX_MSG::NAV_STATUS: {
      log_v("NAV-STATUS uptime: %d, timeToFix: %d, gpsFix: %02x",
            mGpsBuffer.navStatus.msss, mGpsBuffer.navStatus.ttff,
            mGpsBuffer.navStatus.gpsFix);
      mGpsUptime = mGpsBuffer.navStatus.msss;
      firstFixMs = mGpsBuffer.navStatus.ttff;
      if (mGpsBuffer.navStatus.ttff != 0) {
        addStatisticsMessage("TimeToFix: " + String(mGpsBuffer.navStatus.ttff) + "ms");
      } else if (!mAidIniSent and is_neo6()) {
        mAidIniSent = true;
        aidIni();
      }
    }
      break;
    case (uint16_t) UBX_MSG::NAV_SVINFO:
      handleUbxNavSvInfo();
      break;
    case (uint16_t) UBX_MSG::NAV_DOP: {
      log_v("DOP: iTOW: %u, gDop: %04d, pDop: %04d, tDop: %04d, "
            "vDop: %04d, hDop: %04d, nDop: %04d, eDop: %04d",
            mGpsBuffer.navDop.iTow, mGpsBuffer.navDop.gDop, mGpsBuffer.navDop.pDop,
            mGpsBuffer.navDop.tDop, mGpsBuffer.navDop.vDop, mGpsBuffer.navDop.hDop,
            mGpsBuffer.navDop.nDop, mGpsBuffer.navDop.eDop);
      prepareGpsData(mGpsBuffer.navDop.iTow, mMessageStarted);
      mIncomingGpsRecord.setHdop(mGpsBuffer.navDop.hDop);
    }
      break;
    case (uint16_t) UBX_MSG::NAV_SOL: {
      log_d("SOL: iTOW: %u, gpsFix: %d, flags: %02x, numSV: %d, pDop: %04d.",
            mGpsBuffer.navSol.iTow, mGpsBuffer.navSol.gpsFix, mGpsBuffer.navSol.flags,
            mGpsBuffer.navSol.numSv, mGpsBuffer.navSol.pDop);
      if (mGpsBuffer.navSol.flags & 4) { // WKNSET
        if (mLastGpsWeek != mGpsBuffer.navSol.week) {
          // debugging #294
          addStatisticsMessage(String("NAVSOL gps week changed: ")
                               + mLastGpsWeek + " -> " + mGpsBuffer.navSol.week
                               + " at " + TimeUtils::dateTimeToString());
        }
        mLastGpsWeek = mGpsBuffer.navSol.week;
        mIncomingGpsRecord.setWeek(mLastGpsWeek);
      }
      prepareGpsData(mGpsBuffer.navSol.iTow, mMessageStarted);
      mIncomingGpsRecord.setInfo(mGpsBuffer.navSol.numSv, mGpsBuffer.navSol.gpsFix, mGpsBuffer.navSol.flags);
      logFixFlags("NAV-SOL", mGpsBuffer.navSol.flags);
    }
      break;
    case (uint16_t) UBX_MSG::NAV_PVT: {
      log_d("PVT: iTOW: %u, fixType: %d, flags: %02x, numSV: %d, pDop: %04d.",
            mGpsBuffer.navPvt.iTow, mGpsBuffer.navPvt.fixType, mGpsBuffer.navPvt.flags,
            mGpsBuffer.navPvt.numSV, mGpsBuffer.navPvt.pDOP);
      prepareGpsData(mGpsBuffer.navPvt.iTow, mMessageStarted);
      mIncomingGpsRecord.setInfo(mGpsBuffer.navPvt.numSV, mGpsBuffer.navPvt.fixType, mGpsBuffer.navPvt.flags);
      logFixFlags("NAV-PVT", mGpsBuffer.navPvt.flags);
      if (usesValset() && mLastTimeTimeSet == 0 && mCurrentGpsRecord.hasValidFix()
          && delayMs < 100 && receivedMs - mLastTimeGpsActivityMs >= TIMEGPS_POLL_INTERVAL_MS) {
        // Poll alongside a fresh navigation solution if periodic TIMEGPS output is missing.
        mLastTimeGpsActivityMs = receivedMs;
        log_i("Valid GPS fix but no recent TIMEGPS, polling receiver");
        sendUbx(UBX_MSG::NAV_TIMEGPS);
      }
    }
      break;
    case (uint16_t) UBX_MSG::NAV_VELNED: {
      log_d("VELNED: iTOW: %u, speed: %d cm/s, gSpeed: %d cm/s, heading: %d,"
            " speedAcc: %d, cAcc: %d",
            mGpsBuffer.navVelned.iTow, mGpsBuffer.navVelned.speed, mGpsBuffer.navVelned.gSpeed,
            mGpsBuffer.navVelned.heading, mGpsBuffer.navVelned.sAcc, mGpsBuffer.navVelned.cAcc);
      prepareGpsData(mGpsBuffer.navVelned.iTow, mMessageStarted);
      mIncomingGpsRecord.setVelocity(mGpsBuffer.navVelned.gSpeed, mGpsBuffer.navVelned.heading);
    }
      break;
    case (uint16_t) UBX_MSG::NAV_POSLLH: {
      log_d("POSLLH: iTOW: %u lon: %d lat: %d height: %d hMsl %d, hAcc %d, vAcc %d delay %dms",
            mGpsBuffer.navPosllh.iTow, mGpsBuffer.navPosllh.lon, mGpsBuffer.navPosllh.lat,
            mGpsBuffer.navPosllh.height, mGpsBuffer.navPosllh.hMsl, mGpsBuffer.navPosllh.hAcc,
            mGpsBuffer.navPosllh.vAcc, delayMs);
      prepareGpsData(mGpsBuffer.navPosllh.iTow, mMessageStarted);
      mIncomingGpsRecord.setPosition(mGpsBuffer.navPosllh.lon, mGpsBuffer.navPosllh.lat, mGpsBuffer.navPosllh.hMsl);
    }
      break;
    case (uint16_t) UBX_MSG::NAV_TIMEGPS:
      handleUbxNavTimeGps(mGpsBuffer.navTimeGps, receivedMs, delayMs);
      break;
    case (uint16_t) UBX_MSG::NAV_TIMEUTC: {
      prepareGpsData(mGpsBuffer.navTimeUtc.iTow, mMessageStarted);
      log_d("TIMEUTC: iTOW: %u acc: %uns nano: %d %04u-%02u-%02uT%02u:%02u:%02u valid 0x%02x delay %dms",
            mGpsBuffer.navTimeUtc.iTow, mGpsBuffer.navTimeUtc.tAcc, mGpsBuffer.navTimeUtc.nano,
            mGpsBuffer.navTimeUtc.year, mGpsBuffer.navTimeUtc.month, mGpsBuffer.navTimeUtc.day,
            mGpsBuffer.navTimeUtc.hour, mGpsBuffer.navTimeUtc.minute, mGpsBuffer.navTimeUtc.sec,
            mGpsBuffer.navTimeUtc.valid, delayMs);
    }
      break;
    case (uint16_t) UBX_MSG::NAV_SBAS: {
      prepareGpsData(mGpsBuffer.navSbas.iTow, mMessageStarted);
      log_d("SBAS: iTOW: %u geo: %u, mode: %u, sys: %u, service: %02x, cnt: %d",
            mGpsBuffer.navSbas.iTow, mGpsBuffer.navSbas.geo, mGpsBuffer.navSbas.mode,
            mGpsBuffer.navSbas.sys, mGpsBuffer.navSbas.service, mGpsBuffer.navSbas.cnt);
      addStatisticsMessage(String("SBAS: mode: ")
                           + String((int16_t) mGpsBuffer.navSbas.mode)
                           + " System: " + String((int16_t) mGpsBuffer.navSbas.sys)
                           + " cnt: " + String((int16_t) mGpsBuffer.navSbas.cnt));
    }
      break;
    case (uint16_t) UBX_MSG::AID_INI:
      handleUbxAidIni(mGpsBuffer.aidIni);
      break;
    case (uint16_t) UBX_MSG::AID_ALM:
      if (mCheckingBackupData) {
        mBbrAlmReplies++;
        if (mGpsPayloadLength > 8) {
          mBbrAlmCount++;
        }
      }
      break;
    case (uint16_t) UBX_MSG::AID_EPH:
      if (mCheckingBackupData) {
        mBbrEphReplies++;
        if (mGpsPayloadLength > 8) {
          mBbrEphCount++;
        }
      }
      break;
    case (uint16_t) UBX_MSG::AID_HUI:
      handleUbxAidHui(mGpsBuffer.aidHui);
      break;
    case (uint16_t) UBX_MSG::AID_ALPSRV: {
      uint16_t startOffset
        = mGpsBuffer.aidAlpsrvClientReq.idSize + 6;
      if (mGpsBuffer.aidAlpsrvClientReq.type != 0xFF) {
        log_d("AID-ALPSRV-REQ Got data request %d for type %d, offset %d, size %d",
              mGpsBuffer.aidAlpsrvClientReq.idSize,
              mGpsBuffer.aidAlpsrvClientReq.type,
              mGpsBuffer.aidAlpsrvClientReq.ofs,
              mGpsBuffer.aidAlpsrvClientReq.size);

        mGpsBuffer.aidAlpsrvClientReq.fileId = 2;
        uint16_t length = (uint16_t) MAX_MESSAGE_LENGTH - startOffset;
        if (length > 2 * mGpsBuffer.aidAlpsrvClientReq.size) {
          length = 2 * mGpsBuffer.aidAlpsrvClientReq.size;
        }
        mGpsBuffer.aidAlpsrvClientReq.dataSize =
          mAlpData.fill(&mGpsBuffer.u1Data[startOffset],
                        2u * mGpsBuffer.aidAlpsrvClientReq.ofs,
                        length);
        if (mGpsBuffer.aidAlpsrvClientReq.dataSize > 0) {
          mGpsBuffer.ubxHeader.length
            = mGpsBuffer.aidAlpsrvClientReq.dataSize + mGpsBuffer.aidAlpsrvClientReq.idSize;
          sendUbxDirect();
          mAlpBytesSent += mGpsBuffer.aidAlpsrvClientReq.dataSize;
          log_d("Did send %d bytes Pos: 0x%x",
                mGpsBuffer.ubxHeader.length,
                2 * mGpsBuffer.aidAlpsrvClientReq.ofs);
        }
#ifdef RANDOM_ACCESS_FILE_AVAILAVLE
        } else {
          log_e("AID-ALPSRV-REQ Got store data request %d for type %d, offset %d, size %d, file %d",
                mGpsBuffer.aidAlpsrvClientReq.idSize,
                mGpsBuffer.aidAlpsrvClientReq.type,
                mGpsBuffer.aidAlpsrvClientReq.ofs,
                mGpsBuffer.aidAlpsrvClientReq.size,
                mGpsBuffer.aidAlpsrvClientReq.fileId);
          // Check boundaries!
          mAlpData.save(&mGpsBuffer.u1Data[startOffset],
                        2 * mGpsBuffer.aidAlpsrvClientReq.ofs,
                        2 * mGpsBuffer.aidAlpsrvClientReq.size);
          log_e("save %d bytes took %d ms", 2 * mGpsBuffer.aidAlpsrvClientReq.size, millis() - start);
#endif
      }
    }
      break;
    case (uint16_t) UBX_MSG::AID_ALP: {
      log_d("AID-ALP status data age %d duration %d valid from %s to %s",
            mGpsBuffer.aidAlpStatus.age,
            mGpsBuffer.aidAlpStatus.predDur,
            TimeUtils::dateTimeToString(
              TimeUtils::gpsToUtc(mGpsBuffer.aidAlpStatus.predWno, mGpsBuffer.aidAlpStatus.predTow)).c_str(),
            TimeUtils::dateTimeToString(
              TimeUtils::gpsToUtc(mGpsBuffer.aidAlpStatus.predWno,
                     mGpsBuffer.aidAlpStatus.predDur + mGpsBuffer.aidAlpStatus.predTow)).c_str());
      if (mGpsBuffer.aidAlpStatus.predWno != 0) {
        addStatisticsMessage(String("ALP Data valid from: ") +
                               TimeUtils::dateTimeToString(
                                 TimeUtils::gpsToUtc(mGpsBuffer.aidAlpStatus.predWno, mGpsBuffer.aidAlpStatus.predTow)));
        addStatisticsMessage(String("ALP Data valid to: ") +
                               TimeUtils::dateTimeToString(
                               TimeUtils::gpsToUtc(mGpsBuffer.aidAlpStatus.predWno,
                                      mGpsBuffer.aidAlpStatus.predDur + mGpsBuffer.aidAlpStatus.predTow)).c_str());
      }
    }
      break;
    case (uint16_t) UBX_MSG::INF_ERROR:
    case (uint16_t) UBX_MSG::INF_WARNING:
    case (uint16_t) UBX_MSG::INF_NOTICE:
    case (uint16_t) UBX_MSG::INF_TEST:
    case (uint16_t) UBX_MSG::INF_DEBUG: {
      mGpsBuffer.u1Data[mGpsBufferBytePos - 2] = 0;
      log_d("INF %d message: %s",
            mGpsBuffer.ubxHeader.ubxMsgId, String(mGpsBuffer.inf.message).c_str());
      addStatisticsMessage(
        INF_SEVERITY_STRING[mGpsBuffer.u1Data[3]] + ": " + String(mGpsBuffer.inf.message));
    }
      break;
    case (uint16_t) UBX_MSG::CFG_SBAS:
      log_d("CFG_SBAS");
      break;
    case (uint16_t) UBX_MSG::CFG_RXM:
      if (mGpsPayloadLength >= 2) {
        mCfgRxmLpMode = mGpsBuffer.cfgRxm.lpMode;
        mCfgRxmPollReceived = true;
        addStatisticsMessage(String("CFG-RXM lpMode: ") + String(mCfgRxmLpMode));
      }
      break;
    case (uint16_t) UBX_MSG::CFG_NAV5:
      log_d("CFG_NAV5");
      break;
    case (uint16_t) UBX_MSG::CFG_GNSS:
      log_d("CFG_GNSS");
      break;
    default:
      log_e("Got unparsed UBX_MESSAGE! Id: 0x%04x Len %d iTOW %d", mGpsBuffer.ubxHeader.ubxMsgId,
            mGpsBuffer.ubxHeader.length, mGpsBuffer.navStatus.iTow);
  }
}

void Gps::handleUbxNavSvInfo() {
  mSvSeen = 0;
  mSvStrong = 0;
  mSvUsed = 0;
  mSvBestCno = 0;
  if (!is_neo6() || mGpsPayloadLength < 8) {
    return;
  }
  const size_t channelsInMessage = (mGpsPayloadLength - 8)
                                   / sizeof(mGpsBuffer.navSvInfo.channels[0]);
  size_t channelsToParse = mGpsBuffer.navSvInfo.numCh;
  if (channelsToParse > channelsInMessage) {
    channelsToParse = channelsInMessage;
  }
  if (channelsToParse > mGpsBuffer.navSvInfo.channels.size()) {
    channelsToParse = mGpsBuffer.navSvInfo.channels.size();
  }
  for (size_t i = 0; i < channelsToParse; i++) {
    const auto &channel = mGpsBuffer.navSvInfo.channels[i];
    mSvSeen++;
    if (channel.cno >= 30) {
      mSvStrong++;
    }
    if (channel.flags & 0x01) {
      mSvUsed++;
    }
    if (channel.cno > mSvBestCno) {
      mSvBestCno = channel.cno;
    }
  }
}

void Gps::handleUbxNavTimeGps(const GpsBuffer::UbxNavTimeGps &message, const uint32_t receivedMs, const uint32_t delayMs) {
  mLastTimeGpsActivityMs = receivedMs;
  if (mCheckingBackupData) {
    mBbrTimeReplied = true;
    mBbrRtcValid = (message.valid & 0x03) == 0x03;
  }
  prepareGpsData(message.iTow, mMessageStarted);
  log_i("TIMEGPS: iTOW: %u, fTOW: %d, week %d, leapS: %d, valid: 0x%02x (%s%s%s), tAcc %uns, UTC: %s, delay %dms",
        message.iTow, message.fTow, message.week, message.leapS, message.valid,
        message.valid & 1 ? "TOW" : "",
        message.valid & 2 ? " WEEK" : "",
        message.valid & 4 ? " LEAPS" : "",
        message.tAcc,
        TimeUtils::dateTimeToString(TimeUtils::gpsToUtc(message.week, message.iTow / 1000)).c_str(),
        delayMs);
  const bool weekValid = (message.valid & 2) && message.week >= 0;
  if (weekValid) {
    if (mLastGpsWeek != message.week) {
      // debugging #294
      addStatisticsMessage(String("TIMEGPS gps week changed: ")
                           + mLastGpsWeek + " -> " + message.week);
    }
    mLastGpsWeek = message.week;
    mIncomingGpsRecord.setWeek(mLastGpsWeek);
  }
  // A poll response can arrive in a separate UART burst. For initial sync
  // on these receivers, include the time since the navigation epoch arrived.
  const uint32_t timeDelayMs = usesValset() && mLastTimeTimeSet == 0
    ? receivedMs - mIncomingGpsRecord.getCreatedAtMillisTicks()
    : delayMs;
  if (!weekValid || !(message.valid & 1)
      || timeDelayMs >= 1000
      || message.tAcc >= (20 * 1000 * 1000 /* 20ms */)
      || (mLastTimeTimeSet != 0
          && (mLastTimeTimeSet + (2 * 60 * 1000 /* 2 minutes */)) >= receivedMs)) {
    return;
  }
  String oldTime = TimeUtils::dateTimeToString();
  TimeUtils::setClockByGps(message.iTow, message.fTow, message.week);
  String newTime = TimeUtils::dateTimeToString();
  if (oldTime != newTime) {
    log_i("TIMEGPS set: %s -> %s", oldTime.c_str(), newTime.c_str());
    addStatisticsMessage(String("TIMEGPS set: ")
                         + oldTime + " -> " + newTime + " delay " + String(timeDelayMs)
                         + "ms. tAcc:" + String(message.tAcc) + "ns");
  }
  if (mLastTimeTimeSet != 0) {
    mLastTimeTimeSet = receivedMs;
    return;
  }
  int timeMessageInterval = 5;
  if (timeDelayMs < 100) { // keep mLastTimeTimeSet at 0 unless reasonable delay
    mLastTimeTimeSet = receivedMs;
    timeMessageInterval = 4 * 60; // every 4 minutes
  }
  // Only send if the interval changes, otherwise every TIMEGPS with a
  // too high delay re-sent CFG-MSG (unwaited ACK -> "ACK overrun").
  if (timeMessageInterval != mTimeGpsInterval) {
    mTimeGpsInterval = timeMessageInterval;
    if (usesValset()) {
      setMessageInterval(UBX_CFG_KEY_ID::CFG_MSGOUT_UBX_NAV_TIMEGPS_UART1, timeMessageInterval, false);
    } else {
      setMessageInterval(UBX_MSG::NAV_TIMEGPS, timeMessageInterval, false);
    }
  }
}

void Gps::handleUbxAidIni(const GpsBuffer::AidIni &message) {
  log_d("AidIni received Status: 0x%04x, Location valid: %d.", message.flags,
        (message.flags & GpsBuffer::AidIni::POS));
  if ((message.flags & GpsBuffer::AidIni::POS)
      && message.posAcc < 50000) {
    const uint32_t now = millis();
    if (mLastAidIniSaveMs == 0 || now - mLastAidIniSaveMs >= 30UL * 60UL * 1000UL) {
      AlpData::saveMessage(mGpsBuffer.u1Data, mGpsPayloadLength + 6);
      mLastAidIniSaveMs = now;
      log_d("Stored new AidIni data.");
    }
  }
}

void Gps::handleUbxAidHui(const GpsBuffer::AidHui &massage) const {
  if ((uint32_t) massage.flags & (uint32_t) GpsBuffer::AidHui::Flags::utc) {
    log_i("AID_HUI received Flags: %04x, Current Leap Seconds %d"
          " Event week: %d, day: %d, Leap Seconds after Event: %d",
          massage.flags, massage.utcLS, massage.utcWNF, massage.utcDN, massage.utcLSF);
  }
}

bool Gps::validNmeaMessageChar(uint8_t chr) {
  return (chr >= 0x20 && chr <= 0x7e && chr != '$');
}

uint8_t Gps::hexCharToInt(uint8_t data) {
  if (data >= '0' && data <='9') {
    return data - '0';
  }
  if (data >= 'A' && data <='F') {
    return data - 'A' + 10;
  }
  if (data >= 'a' && data <='f') {
    return data - 'a' + 10;
  }
  return 99; // ERROR
}

void Gps::parseNmeaMessage() const {
  log_w("Unparsed NMEA %c%c%c%c%c: %s", mGpsBuffer.u1Data[1], mGpsBuffer.u1Data[2],
        mGpsBuffer.u1Data[3], mGpsBuffer.u1Data[4], mGpsBuffer.u1Data[5],
        mGpsBuffer.charData);
}

void Gps::aidIni() {
  if (AlpData::loadMessage(mGpsBuffer.u1Data, 48 + 8) > 48) {
    log_i("Will send AID_INI");
    const uint32_t storedFlags = mGpsBuffer.aidIni.flags;
    mGpsBuffer.aidIni.posAcc = 500000; // 5km
    uint32_t flags = GpsBuffer::AidIni::POS | (storedFlags & GpsBuffer::AidIni::LLA);
    if (storedFlags & GpsBuffer::AidIni::CLOCK_D) {
      flags |= GpsBuffer::AidIni::CLOCK_D;
    }

    uint16_t week = 0;
    uint32_t towMs = 0;
    const bool validTime = TimeUtils::systemTimeToGpsWeek(week, towMs);
    if (validTime) {
      flags |= GpsBuffer::AidIni::TIME;
    }
    mGpsBuffer.aidIni.wn = week;
    mGpsBuffer.aidIni.tow = towMs;
    mGpsBuffer.aidIni.towNs = 0;
    mGpsBuffer.aidIni.tAccMs = validTime ? 1000 : 0;
    mGpsBuffer.aidIni.tAccNs = 0;
    mGpsBuffer.aidIni.flags = static_cast<GpsBuffer::AidIni::FLAGS>(flags);
    sendUbxDirect();
    handle(5);
  } else {
    log_e("Will not send AID_INI - invalid data on SD?");
  }
}

uint16_t Gps::getLastNoiseLevel() const {
  return mLastNoiseLevel;
}

uint16_t Gps::getLastAntennaGain() const {
  return mLastGain;
}

uint8_t Gps::getLastJamInd() const {
  return mLastJamInd;
}

uint32_t Gps::getBaudRate() {
  return mSerial.baudRate();
}

void Gps::resetMessages() {
  mMessages.clear();
}

/* Prepare the GPS data record for incoming data for the given tow. */
void Gps::prepareGpsData(uint32_t tow, uint32_t messageStartedMillisTicks) {
  if (mIncomingGpsRecord.mCollectTow == tow) {
    // fine already prepared
  } else if (mIncomingGpsRecord.mCollectTow == 0) {
    // new tow
    mIncomingGpsRecord.reset(tow, mLastGpsWeek, messageStartedMillisTicks);
  } else {
    if (mIncomingGpsRecord.mCollectTow > tow) {
      log_e("TOW getting smaller -  published: %d, received: %d",
            mIncomingGpsRecord.mCollectTow, tow);
    }
    if (!mIncomingGpsRecord.isAllSet()) {
      log_w("Had to switch incomplete record tow: %d"
            " pos: %d, info: %d, hdop: %d, vel: %d, started at %d",
            mIncomingGpsRecord.mCollectTow,
            mIncomingGpsRecord.mPositionSet,
            mIncomingGpsRecord.mInfoSet,
            mIncomingGpsRecord.mHdopSet,
            mIncomingGpsRecord.mVelocitySet,
            mIncomingGpsRecord.mCreatedAtMillisTicks);
    }
    mCurrentGpsRecord = mIncomingGpsRecord;
    mIncomingGpsRecord.reset(tow, mLastGpsWeek, messageStartedMillisTicks);
  }
}

GpsRecord Gps::getIncomingGpsRecord() const {
  return mIncomingGpsRecord;
}

bool Gps::currentTowEquals(uint32_t tow) const {
  return mIncomingGpsRecord.mCollectTow == tow;
};

bool Gps::hasTowTicks() const {
  return mIncomingGpsRecord.mCollectTow != 0
    || mIncomingGpsRecord.mCollectTow != mCurrentGpsRecord.mCollectTow;
};

GpsRecord Gps::getCurrentGpsRecord() const {
  return mCurrentGpsRecord;
}

uint32_t Gps::getNumberOfAlpBytesSent() const {
  return mAlpBytesSent;
}

uint32_t Gps::getUnexpectedCharReceivedCount() const {
  return mUnexpectedCharReceivedCount;
}
