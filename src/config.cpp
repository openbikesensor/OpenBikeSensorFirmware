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

#include "config.h"
#include "SPIFFS.h"

/* TODO:
 *  - PROPERTY_OBS_NAME should be reset if it has the form "OpenBikeSensor-????"
 *    to have the device Id 8might be was restored from a backup of a different
 *    OBS unit.
 *
 */

const String ObsConfig::PROPERTY_OBS_NAME = String("obsName");
const String ObsConfig::PROPERTY_NAME = String("name");
const String ObsConfig::PROPERTY_BLUETOOTH = String("bluetooth");
const String ObsConfig::PROPERTY_WIRED_BUTTON = String("wiredButton");
const String ObsConfig::PROPERTY_OFFSET = String("offset");
const String ObsConfig::PROPERTY_WIFI_HOSTNAME = String("wifiHostname");
const String ObsConfig::PROPERTY_WIFI_SSID = String("wifiSsid");
const String ObsConfig::PROPERTY_WIFI_PASSWORD = String("wifiPassword");
const String ObsConfig::PROPERTY_WIFI_NETWORKS = String("wifiNetworks");
const String ObsConfig::PROPERTY_WIFI_PRIVATE = String("wifiPrivate");
const String ObsConfig::PROPERTY_PORTAL_URL = String("portalUrl");
const String ObsConfig::PROPERTY_PORTAL_TOKEN = String("portalToken");
const String ObsConfig::PROPERTY_DISPLAY_CONFIG = String("displayConfig");
const String ObsConfig::PROPERTY_CONFIRMATION_TIME_SECONDS = String("confirmationTimeSeconds");
const String ObsConfig::PROPERTY_PRIVACY_CONFIG = String("privacyConfig");
const String ObsConfig::PROPERTY_SELECTED_PRESET = String("selectedPreset");
const String ObsConfig::PROPERTY_PRIVACY_AREA = String("privacyArea");
const String ObsConfig::PROPERTY_PA_LAT = String("lat");
const String ObsConfig::PROPERTY_PA_LONG = String("long");
const String ObsConfig::PROPERTY_PA_LAT_T = String("latT");
const String ObsConfig::PROPERTY_PA_LONG_T = String("longT");
const String ObsConfig::PROPERTY_PA_RADIUS = String("radius");
const String ObsConfig::PROPERTY_HTTP_PIN = String("httpPin");

// Filenames 8.3 here!
static constexpr char CONFIG_PENDING_FILENAME[] = "/cfg.tmp";
const String OLD_CONFIG_FILENAME = "/config.txt";
const String ObsConfig::CONFIG_OLD_FILENAME = "/cfg.old";
const String ObsConfig::CONFIG_FILENAME = "/cfg.obs";

bool ObsConfig::loadConfig() {
  bool loaded = false;
  loadedFromBackup = false;

  jsonData.clear();
  if (SPIFFS.exists(CONFIG_FILENAME)) {
    loaded = loadConfig(CONFIG_FILENAME);
  }
  // problem with the current config, use the last config
  if (!loaded && SPIFFS.exists(CONFIG_OLD_FILENAME)) {
    loaded = loadConfig(CONFIG_OLD_FILENAME);
    loadedFromBackup = loaded;
  }
  // still no luck, do we have a previous version file?
  if (!loaded && SPIFFS.exists(OLD_CONFIG_FILENAME)) {
    loaded = loadOldConfig(OLD_CONFIG_FILENAME);
  }
#ifdef CUSTOM_OBS_DEFAULT_CONFIG
  if (!loaded) {
    if(parseJsonFromString(jsonData, CUSTOM_OBS_DEFAULT_CONFIG)) {
      log_i("Read complied-in default config.");
      } else {
      log_e("Failed to load compiled-in default config!");
    }
  }
#endif
  makeSureSystemDefaultsAreSet();
  return loaded;
}

bool ObsConfig::saveConfig() {
  if (jsonData.overflowed()) return false;
  log_d("Saving config to SPIFFS %s space %luk used space %luk",
        CONFIG_FILENAME.c_str(), SPIFFS.totalBytes() / 1024, SPIFFS.usedBytes() / 1024);
  // Finish the write before rotating either of the bootable files.
  File file = SPIFFS.open(CONFIG_PENDING_FILENAME, FILE_WRITE);
  if (!file) return false;
  const auto size = serializeJson(jsonData, file);
  file.close();
  File check = SPIFFS.open(CONFIG_PENDING_FILENAME);
  const bool complete = size && size == measureJson(jsonData) && check && check.size() == size;
  check.close();
  if (!complete) {
    SPIFFS.remove(CONFIG_PENDING_FILENAME);
    return false;
  }
  if (SPIFFS.exists(CONFIG_FILENAME)) {
    // Never rotate a corrupt primary over the backup we recovered from.
    const bool ready = loadedFromBackup
      ? SPIFFS.remove(CONFIG_FILENAME)
      : (!SPIFFS.exists(CONFIG_OLD_FILENAME) || SPIFFS.remove(CONFIG_OLD_FILENAME))
        && SPIFFS.rename(CONFIG_FILENAME, CONFIG_OLD_FILENAME);
    if (!ready) {
      SPIFFS.remove(CONFIG_PENDING_FILENAME);
      return false;
    }
  }
  // loadConfig also accepts cfg.old if the final rename fails.
  if (!SPIFFS.rename(CONFIG_PENDING_FILENAME, CONFIG_FILENAME)) {
    SPIFFS.remove(CONFIG_PENDING_FILENAME);
    return false;
  }
  loadedFromBackup = false;
  return true;
}

String ObsConfig::asJsonString() const {
  String result;
  serializeJson(jsonData, result);
  return result;
}

void ObsConfig::resetJson() {
  jsonData.clear();
  jsonData["obs"].to<JsonArray>().add<JsonObject>();
}

void ObsConfig::makeSureSystemDefaultsAreSet() {
  auto profiles = jsonData["obs"].as<JsonArray>();
  if (profiles.isNull()) {
    profiles = jsonData["obs"].to<JsonArray>();
  }
  if (profiles.size() == 0) {
    profiles.add<JsonObject>();
  }
  JsonObject data = profiles[0];
  ensureSet(data, PROPERTY_OBS_NAME, "OpenBikeSensor-" + String((uint16_t)(ESP.getEfuseMac() >> 32), 16));
  ensureSet(data, PROPERTY_NAME, "default");
  ensureSet(data, PROPERTY_BLUETOOTH, false);
  ensureSet(data, PROPERTY_WIRED_BUTTON, true);
  data[PROPERTY_OFFSET][0] = data[PROPERTY_OFFSET][0] | 35;
  data[PROPERTY_OFFSET][1] = data[PROPERTY_OFFSET][1] | 35;
  if (ensureSet(data, PROPERTY_WIFI_SSID, "")) {
    data[PROPERTY_WIFI_PASSWORD] = "";
  }
  ensureSet(data, PROPERTY_PORTAL_URL, "https://portal.openbikesensor.org");
  ensureSet(data, PROPERTY_HTTP_PIN, ""); // we choose and save a new default when we need it

  const String &token = getProperty<const char*>(PROPERTY_PORTAL_TOKEN);
  if (token && token.equals("5e8f2f43e7e3b3668ca13151")) {
    log_e("Ignored old default API-KEY.");
    setProperty(0, PROPERTY_PORTAL_TOKEN, "");
  }
  ensureSet(data, PROPERTY_PORTAL_TOKEN, "");
  ensureSet(data, PROPERTY_DISPLAY_CONFIG, (DisplaySimple | DisplayDistanceDetail));
  if (getProperty<int>(PROPERTY_DISPLAY_CONFIG) == 0) {
    data[PROPERTY_DISPLAY_CONFIG] = (DisplaySimple | DisplayDistanceDetail);
  }
  ensureSet(data, PROPERTY_PRIVACY_CONFIG, AbsolutePrivacy);
  if (getProperty<int>(PROPERTY_PRIVACY_CONFIG) == 0) {
    data[PROPERTY_PRIVACY_CONFIG] = AbsolutePrivacy;
  }
  ensureSet(data, PROPERTY_CONFIRMATION_TIME_SECONDS, 5);
  if (getProperty<int>(PROPERTY_CONFIRMATION_TIME_SECONDS) == 0) {
    data[PROPERTY_CONFIRMATION_TIME_SECONDS] = 5;
  }
  ensureSet(data, PROPERTY_SELECTED_PRESET, 0);
  if (data[PROPERTY_PRIVACY_AREA].isUnbound()) {
    data[PROPERTY_PRIVACY_AREA].to<JsonArray>();
  }
}

template< typename T>
bool ObsConfig::ensureSet(JsonObject data, const String &key, T value) {
  bool result = data[key].isNull() || data[key].as<String>().isEmpty();
  if (result) {
    log_d("Value for %s not found, setting to default.", key.c_str());
    log_d("Testing for null gives %d", data[key] == nullptr);
    data[key] = value;
  }
  return result;
}

bool ObsConfig::setBitMaskProperty(int profile, String const &key, uint const value, bool state) {
  const uint currentValue = jsonData["obs"][profile][key];
  uint newValue;
  if (state) {
    newValue = (currentValue | value);
  } else {
    newValue = (currentValue & ~value);
  }
  jsonData["obs"][profile][key] = newValue;
  return currentValue != newValue;
}

uint ObsConfig::getBitMaskProperty(int profile, String const &key, uint const value) const {
  return ((uint) jsonData["obs"][profile][key]) & value;
}

template< typename T>
bool ObsConfig::setProperty(int profile, String const &key, T const &value) {
  // auto oldValue = jsonData["obs"][profile][key];
  jsonData["obs"][profile][key] = value;
  return true; // value == oldValue;
}

bool ObsConfig::setProperty(int profile, String const &key, bool const &value) {
  jsonData["obs"][profile][key] = value;
  return value == jsonData["obs"][profile][key];
}

bool ObsConfig::setProperty(int profile, String const &key, int const &value) {
  jsonData["obs"][profile][key] = value;
  return value == jsonData["obs"][profile][key];
}

bool ObsConfig::setProperty(int profile, String const &key, String const &value) {
  jsonData["obs"][profile][key] = value;
  return value == jsonData["obs"][profile][key];
}

bool ObsConfig::setProperty(int profile, String const &key, std::string const &value) {
  jsonData["obs"][profile][key] = value;
  return value == jsonData["obs"][profile][key];
}

bool ObsConfig::setOffsets(int profile, const std::vector<int> &offsets) {
  bool changed = false;
  auto jOffsets = jsonData["obs"][profile][PROPERTY_OFFSET].to<JsonArray>();
  for (int i = 0; i < offsets.size(); i++) {
    changed = changed | (offsets[i] != jOffsets[i]);
    jOffsets[i] = offsets[i];
  }
  return changed;
}

bool ObsConfig::removePrivacyArea(int profile, int paId) {
  getProfile(profile)[PROPERTY_PRIVACY_AREA].remove(paId);
  return true;
}

bool ObsConfig::addPrivacyArea(int profile, const PrivacyArea &pa) {
  auto data = getProfile(profile);
  return setPrivacyArea(profile, data[PROPERTY_PRIVACY_AREA].size(), pa);
}

bool ObsConfig::setPrivacyArea(int profile, int paId, const PrivacyArea &pa) {
  auto data = getProfile(profile);
  auto &&areas = data[PROPERTY_PRIVACY_AREA];
  auto &&paEntry = areas[paId];
  paEntry[PROPERTY_PA_LAT] = pa.latitude;
  paEntry[PROPERTY_PA_LONG] = pa.longitude;
  paEntry[PROPERTY_PA_LAT_T] = pa.transformedLatitude;
  paEntry[PROPERTY_PA_LONG_T] = pa.transformedLongitude;
  paEntry[PROPERTY_PA_RADIUS] = pa.radius;
  return true;
}

PrivacyArea ObsConfig::getPrivacyArea(int profile, int i) const {
  auto data = getProfileConst(profile)[PROPERTY_PRIVACY_AREA][i];
  PrivacyArea pa;
  pa.longitude = data[PROPERTY_PA_LONG];
  pa.latitude = data[PROPERTY_PA_LAT];
  pa.transformedLongitude = data[PROPERTY_PA_LONG_T];
  pa.transformedLatitude = data[PROPERTY_PA_LAT_T];
  pa.radius = data[PROPERTY_PA_RADIUS];
  return pa;
}

int ObsConfig::getNumberOfPrivacyAreas(int profile) const {
  return getProfileConst(profile)[PROPERTY_PRIVACY_AREA].size();
}

JsonObject ObsConfig::getProfile(int profile) {
  return jsonData["obs"][profile];
}

JsonObjectConst ObsConfig::getProfileConst(int profile) const {
  return jsonData["obs"][profile];
}

void ObsConfig::printConfig() const {
#ifdef DEVELOP
  Serial.printf(
    "Dumping current configuration, current selected profile is %d:\n",
    selectedProfile);
  serializeJsonPretty(jsonData, Serial);
  Serial.println();
#endif
}

bool ObsConfig::loadOldConfig(const String &filename) {
  log_d("Loading old config json from %s.", filename.c_str());
  JsonDocument doc;
  bool success = loadJson(doc, filename);
  if (success) {
    parseOldJsonDocument(doc);
  }
  return success;
}

bool ObsConfig::loadConfig(const String &filename) {
  log_d("Loading config json from %s.", filename.c_str());
  return loadJson(jsonData, filename);
}

bool ObsConfig::loadConfig(File &file) {
  log_d("Loading config json from %s.", file.name());
  return loadJson(jsonData, file);
}

bool ObsConfig::loadJson(JsonDocument &jsonDocument, const String &filename) {
  bool success = SPIFFS.exists(filename);
  if (success) {
    File file = SPIFFS.open(filename);
    success = loadJson(jsonDocument, file);
    file.close();
  }
  return success;
}

bool ObsConfig::loadJson(JsonDocument &jsonDocument, File &file) {
  bool success = false;
  jsonDocument.clear();
  DeserializationError error = deserializeJson(jsonDocument, file);
  if (error) {
    log_w("Failed to read file %s, using default configuration got %s.\n",
          file.name(), error.c_str());
    jsonDocument.clear();
  } else {
    success = true;
  }
#ifdef DEVELOP
  log_d("Config found in file '%s':", file.name());
  serializeJsonPretty(jsonDocument, Serial);
  log_d("------------------------------------------");
#endif
  file.close();
  return success;
}

bool ObsConfig::parseJsonFromString(JsonDocument &jsonDocument, const String &jsonAsString) {
  bool success = false;
  jsonDocument.clear();
  DeserializationError error = deserializeJson(jsonDocument, jsonAsString);
  if (error) {
    log_w("Failed to parse configuration: %s", error.c_str());
    jsonDocument.clear();
  } else {
    success = true;
  }
#ifdef DEVELOP
  log_i("Json data:");
  serializeJsonPretty(jsonDocument, Serial);
  log_i("------------------------------------------");
#endif
  return success;
}

void ObsConfig::fill(Config &cfg) const {
  strlcpy(cfg.obsName, getProperty<const char*>(PROPERTY_OBS_NAME), sizeof(cfg.obsName));
  cfg.sensorOffsets.clear();
  for (int i : getIntegersProperty(PROPERTY_OFFSET)) {
    cfg.sensorOffsets.push_back(i);
  }
  strlcpy(cfg.obsUserID, getProperty<const char*>(PROPERTY_PORTAL_TOKEN), sizeof(cfg.obsUserID));
  strlcpy(cfg.hostname, getProperty<const char*>(PROPERTY_PORTAL_URL), sizeof(cfg.hostname));
  cfg.displayConfig = getProperty<uint>(PROPERTY_DISPLAY_CONFIG);
  cfg.confirmationTimeWindow = getProperty<int>(PROPERTY_CONFIRMATION_TIME_SECONDS);
  cfg.privacyConfig = getProperty<int>(PROPERTY_PRIVACY_CONFIG);
  cfg.bluetooth = getProperty<bool>(PROPERTY_BLUETOOTH);
  cfg.privacyAreas.clear();
  if (selectedProfile != 0) { // not sure if we ever support PAs per profile.
    for (int i = 0; i < jsonData["obs"][selectedProfile][PROPERTY_PRIVACY_AREA].size(); i++) {
      cfg.privacyAreas.push_back(getPrivacyArea(selectedProfile, i));
    }
  }
  for (int i = 0; i < jsonData["obs"][0][PROPERTY_PRIVACY_AREA].size(); i++) {
    cfg.privacyAreas.push_back(getPrivacyArea(0, i));
  }
}

bool ObsConfig::parseJson(const String &json, bool restoring) {
  JsonDocument doc;
  if (!parseJsonFromString(doc, json) || !doc.is<JsonObject>()) return false;
  if (!doc["obs"].isUnbound()) {
    const auto profile = doc["obs"][0].as<JsonObjectConst>();
    if (restoring && !profile[PROPERTY_OBS_NAME].is<const char *>() &&
        !profile[PROPERTY_OFFSET].is<JsonArrayConst>() &&
        !profile[PROPERTY_DISPLAY_CONFIG].is<int>()) return false;
    jsonData = std::move(doc);
  } else {
    // Default configuration uses {} internally. Do not mistake unrelated JSON
    // for a legacy backup and replace saved Wi-Fi settings with defaults.
    if (restoring && doc["numSensors"].isUnbound() && doc["offsetInfo0"].isUnbound() &&
        doc["ssid"].isUnbound() && doc["obsUserID"].isUnbound() &&
        doc["displayConfig"].isUnbound() && doc["privacyConfig"].isUnbound()) return false;
    // Counts drive legacy conversion loops. A backup must contain the corresponding entries.
    if ((doc["numSensors"] | 0) > int(doc.size()) + 2 ||
        (doc["numPrivacyAreas"] | 0) > int(doc.size())) return false;
    resetJson();
    parseOldJsonDocument(doc);
  }
  makeSureSystemDefaultsAreSet();
  return !jsonData.overflowed();
}

void ObsConfig::parseOldJsonDocument(const JsonDocument &doc) {
  int numSensors = doc["numSensors"] | 2;
  std::vector<int> offsets;
  for (int idx = 0; idx < numSensors; ++idx) {
    int offsetTemp = doc["offsetInfo" + String(idx)] | 35;
    offsets.push_back(offsetTemp);
  }
  setOffsets(0, offsets);
  setProperty(0, PROPERTY_WIFI_SSID, doc["ssid"] | String(""));
  setProperty(0, PROPERTY_WIFI_PASSWORD, doc["password"] | String(""));
  setProperty(0, PROPERTY_PORTAL_TOKEN, doc["obsUserID"] | String("5e8f2f43e7e3b3668ca13151"));
  setProperty(0, PROPERTY_DISPLAY_CONFIG, doc["displayConfig"] | (DisplaySimple | DisplayDistanceDetail));
  setProperty(0, PROPERTY_CONFIRMATION_TIME_SECONDS, doc["confirmationTimeWindow"] | 5);
  setProperty(0, PROPERTY_PRIVACY_CONFIG, doc["privacyConfig"] | AbsolutePrivacy);
  setProperty(0, PROPERTY_BLUETOOTH, doc["bluetooth"] | false);

  int numPrivacyAreas = doc["numPrivacyAreas"] | 0;
  // Append new values to the privacy-vector
  for (int idx = 0; idx < numPrivacyAreas || !doc["privacyLatitude" + String(idx)].isUnbound(); ++idx) {
    PrivacyArea privacyAreaTemp;
    privacyAreaTemp.latitude = doc["privacyLatitude" + String(idx)] | 51.0;
    privacyAreaTemp.longitude = doc["privacyLongitude" + String(idx)] | 9.0;
    privacyAreaTemp.transformedLatitude = doc["privacyTransformedLatitude" + String(idx)] | 51.0;
    privacyAreaTemp.transformedLongitude = doc["privacyTransformedLongitude" + String(idx)] | 9.0;
    privacyAreaTemp.radius = doc["privacyRadius" + String(idx)] | 500.0;
    setPrivacyArea(0, idx, privacyAreaTemp);
  }

  // after parseOld
  log_d("After parse old:");
  printConfig();
}

JsonVariantConst ObsConfig::getPropertyValue(const String &key) const {
  const auto value = getProfileConst(selectedProfile)[key];
  return value.isUnbound() ? getProfileConst(0)[key] : value;
}

std::vector<int> ObsConfig::getIntegersProperty(const String &key) const {
  auto ints = getPropertyValue(key).as<JsonArrayConst>();
  std::vector<int> result;
  for (int i : ints) {
    result.push_back(i);
  }
  return result;
}

void ObsConfig::releaseJson() {
  jsonData.clear(); // should we just shrink?
}

bool ObsConfig::removeConfig() {
  SPIFFS.remove(CONFIG_PENDING_FILENAME);
  SPIFFS.remove(OLD_CONFIG_FILENAME);
  SPIFFS.remove(CONFIG_OLD_FILENAME);
  SPIFFS.remove(CONFIG_FILENAME);

  return !SPIFFS.exists(CONFIG_PENDING_FILENAME)
    && !SPIFFS.exists(OLD_CONFIG_FILENAME)
    && !SPIFFS.exists(CONFIG_OLD_FILENAME)
    && !SPIFFS.exists(CONFIG_FILENAME);
}

WifiConfig ObsConfig::getWifiConfig(int wifiId) const {
  WifiConfig result;
  auto data = getProfileConst(selectedProfile)[PROPERTY_WIFI_NETWORKS][wifiId];

  // legacy data single wifi
  if (wifiId == 0 && data.isNull()) {
    result.ssid = getProperty<String>(PROPERTY_WIFI_SSID);
    result.password = getProperty<String>(PROPERTY_WIFI_PASSWORD);
    result.trusted = false;
    return result;
  }
  result.ssid = data[PROPERTY_WIFI_SSID].as<String>();
  result.password = data[PROPERTY_WIFI_PASSWORD].as<String>();
  result.trusted = data[PROPERTY_WIFI_PRIVATE].as<bool>();
  return result;
}

int ObsConfig::getNumberOfWifiConfigs() const {
  uint result = getProfileConst(selectedProfile)[PROPERTY_WIFI_NETWORKS].size();

  log_i("getNumberOfWifiConfigs: %d", result);
  log_i("PROPERTY_WIFI_SSID: %s", getProperty<const char*>(PROPERTY_WIFI_SSID));
  log_i("getProperty<String>(PROPERTY_WIFI_SSID): %s", getProperty<String>(PROPERTY_WIFI_SSID).c_str());

  if (result == 0 && getProperty<String>(PROPERTY_WIFI_SSID).length() > 0) {
    result = 1;
  }
  return (int) result;
}

bool ObsConfig::removeWifiConfig(int wifiId) {
  if (wifiId < 0 || wifiId >= getNumberOfWifiConfigs()) {
    return false;
  }

  auto profile = getProfile(selectedProfile);
  auto networks = profile[PROPERTY_WIFI_NETWORKS].as<JsonArray>();
  networks.remove(wifiId);
  if (networks.size() == 0) {
    // Clear legacy credentials so deleting the last network cannot expose the fallback.
    profile[PROPERTY_WIFI_SSID] = "";
    profile[PROPERTY_WIFI_PASSWORD] = "";
  }
  return true;
}

bool ObsConfig::saveVerifiedWifi(const String &ssid, const String &password) {
  const int count = getNumberOfWifiConfigs();
  int index = 0;
  WifiConfig network{ssid, password, false};
  for (; index < count; ++index) {
    const auto existing = getWifiConfig(index);
    if (existing.ssid == ssid) {
      if (existing.password == password) return true;
      network.trusted = existing.trusted;
      break;
    }
  }

  // Commit in memory only after the new profile is durable.
  ObsConfig candidate(*this);
  if (candidate.jsonData.overflowed()) return false;
  const bool updated = index == count ? candidate.addWifiConfig(network)
                                      : candidate.setWifiConfig(index, network);
  return updated && commitCandidate(candidate);
}

bool ObsConfig::saveWifiHostname(const String &name) {
  const char *saved = getProperty<const char *>(PROPERTY_WIFI_HOSTNAME);
  if (saved && name == saved) return true;
  ObsConfig candidate(*this);
  if (!candidate.setProperty(selectedProfile, PROPERTY_WIFI_HOSTNAME, name)) return false;
  return commitCandidate(candidate);
}

bool ObsConfig::commitCandidate(ObsConfig &candidate) {
  if (!candidate.saveConfig()) return false;
  swap(jsonData, candidate.jsonData);
  loadedFromBackup = candidate.loadedFromBackup;
  return true;
}

bool ObsConfig::addWifiConfig(const WifiConfig &wifiConfig) {
  auto profile = getProfile(selectedProfile);
  int index = profile[PROPERTY_WIFI_NETWORKS].size();
  // Materialize the legacy fallback before the first append hides it.
  if (!index && getNumberOfWifiConfigs() == 1) {
    if (!setWifiConfig(0, getWifiConfig(0))) return false;
    ++index;
  }
  return setWifiConfig(index, wifiConfig);
}

bool ObsConfig::setWifiConfig(int wifiId, const WifiConfig &wifiConfig) {
  auto profile = getProfile(selectedProfile);
  auto data = profile[PROPERTY_WIFI_NETWORKS][wifiId];
  if (data.isNull()) data.to<JsonObject>();
  if (!data.is<JsonObject>()) return false;
  data[PROPERTY_WIFI_SSID] = wifiConfig.ssid;
  data[PROPERTY_WIFI_PASSWORD] = wifiConfig.password;
  data[PROPERTY_WIFI_PRIVATE] = wifiConfig.trusted;
  if (wifiId == 0) {
    profile[PROPERTY_WIFI_SSID] = "";
    profile[PROPERTY_WIFI_PASSWORD] = "";
  }
  return !jsonData.overflowed();
}
