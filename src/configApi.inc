// SPDX-License-Identifier: LGPL-3.0-or-later
// Included once by configServer.cpp. The authenticated dispatcher owns the lock.
namespace api {
using C = ObsConfig;

void reply(Response *res, const JsonDocument &doc) {
  if (doc.overflowed()) { res->error(503); return; }
  res->setHeader("Content-Type", "application/json");
  serializeJson(doc, *res);
}

void fail(Response *res, const String &code, int status = 400) {
  JsonDocument doc;
  doc["error"] = code;
  res->setStatusCode(status);
  reply(res, doc);
}

void ok(Response *res) {
  res->setHeader("Content-Type", "application/json");
  res->print("{\"ok\":true}");
}

void status(Request *, Response *res) {
  JsonDocument d;
  d["name"] = theObsConfig->getProperty<String>(C::PROPERTY_OBS_NAME);
  d["firmware"] = OBSVersion;
  d["flash"] = Firmware::getFlashAppVersion();
  d["variant"] = obsVariantName();
  d["hardware"] = isObsPro() ? "Pro" : "Classic";
  d["portal"] = theObsConfig->getProperty<String>(C::PROPERTY_PORTAL_TOKEN).length() > 0;
  d["online"] = WiFi.status() == WL_CONNECTED;
  reply(res, d);
}

void update(Request *, Response *res) {
  JsonDocument d;
  String flashBuild;
  d["flash"] = Firmware::getFlashAppVersion(&flashBuild);
  d["flashBuild"] = flashBuild;
  d["firmwareBuild"] = Firmware::runningBuild();
  d["firmware"] = OBSVersion;
  d["result"] = firmwareDownloadStatus;
  d["failed"] = firmwareDownloadFailed;
  reply(res, d);
}

void sensorValues(JsonDocument &d) {
  d["Left (cm)"] = sensorManager->getRawMedianDistance(LEFT_SENSOR_ID);
  d["Right (cm)"] = sensorManager->getRawMedianDistance(RIGHT_SENSOR_ID);
  d["Left raw"] = sensorManager->reading(LEFT_SENSOR_ID).rawDistance;
  d["Right raw"] = sensorManager->reading(RIGHT_SENSOR_ID).rawDistance;
}

void sensors(Request *, Response *res) {
  JsonDocument d;
  sensorValues(d);
  reply(res, d);
}

// Never probe the bus while polling. Pro 2.1 uses GPIO21 for a sensor.
void displayValues(JsonDocument &d) {
  const auto variant = obsVariant();
  d["variant"] = obsVariantName();
  const auto &recovery = obsDisplay->diagnostics();
  const auto &stats = recovery.stats();
  const uint32_t now = millis();
  d["displayMaxUs"] = stats.maxUs;
  if (stats.fullUs) {
    d["displayFullUs"] = stats.fullUs;
    d["displayFullAgeMs"] = now - stats.fullAt;
  }
  if (variant == ObsVariant::Pro21) {
    d["displayBus"] = "spi";
    d["panel"] = "ST7567 · SPI";
    return;
  }
  d["panel"] = "SSD1306 · I²C";
#ifdef OBS_BMP280
  d["displayBus"] = "shared";
#else
  d["displayBus"] = "dedicated";
  d["displayPending"] = recovery.pending();
  d["displayFailures"] = stats.failures;
  d["displayRecoveries"] = stats.recoveries;
  if (stats.failures) {
    d["displayLastError"] = stats.lastError;
    d["displayErrorAgeMs"] = recovery.errorAge(now);
  }
#endif
  if (variant == ObsVariant::Classic) d["displayAck"] = obsDisplay->startupAck();
  d["i2cError"] = obsDisplay->i2cError();
  d["i2cClock"] = DisplayDevice::i2cClockHz / 1000;
  d["i2cTimeout"] = DisplayDevice::i2cTimeoutMs;
}

// Observe the server loop without consuming button events or writing to the card.
void selfTestValues(JsonDocument &d) {
  sensorValues(d);
  displayValues(d);
  d["buttonChanged"] = button.lastChangeMillis();
  d["buttonDown"] = button.getState() == HIGH;
  d["messages"] = gps.getValidMessageCount();
  d["fix"] = gps.getCurrentGpsRecord().hasValidFix();
  d["sd"] = ensureSdIsAvailable().isEmpty();
  d["sdMHz"] = ObsSD::clockMHz();
  if (voltageMeter) d["voltage"] = voltageMeter->read();
}

void selfTest(Request *, Response *res) {
  JsonDocument d;
  selfTestValues(d);
  reply(res, d);
}

void displayFrame(Request *, Response *res) {
  res->setHeader("Content-Type", "application/octet-stream");
  res->send(reinterpret_cast<const char *>(obsDisplay->frame()), 128 * 8);
}

void testDisplay(Request *, Response *res) {
  const uint32_t duration = obsDisplay->testTransfer();
  if (!duration) return fail(res, "displayUnavailable", 503);
  JsonDocument d;
  d["transferUs"] = duration;
  reply(res, d);
}

void testSd(Request *, Response *res) {
  // Only the explicit SD test updates the display. Keep the timed write
  // free of display traffic and leave self-test polling passive.
  obsDisplay->showTextOnGrid(0, 4, "SD test");
  obsDisplay->drawProgressBar(5, 0);
  const uint32_t elapsed = ObsSD::testWriteMicros();
  obsDisplay->drawProgressBar(5, elapsed ? 100 : 0);
  obsDisplay->showTextOnGrid(0, 4, elapsed ? "SD OK" : "SD error");
  if (!elapsed) return fail(res, "sdTestFailed", 503);
  JsonDocument d;
  d["bytes"] = ObsSD::testBytes;
  d["writeUs"] = elapsed;
  reply(res, d);
}

void scan(Request *, Response *res) {
  // A station interface is required even when connected via the OBS hotspot.
  const bool apOnly = WiFi.getMode() == WIFI_MODE_AP;
  if (apOnly && esp_wifi_set_mode(WIFI_MODE_APSTA) != ESP_OK) return fail(res, "scanFailed", 503);
  wifi_scan_config_t cfg{};
  cfg.scan_time.active.max = 100;
  auto result = esp_wifi_scan_start(&cfg, true);
  JsonDocument d;
  auto networks = d["networks"].to<JsonArray>();
  if (result == ESP_OK) {
    // IDF returns strongest first. Drain one record at a time to bound memory.
    wifi_ap_record_t record{};
    while (networks.size() < 24 && esp_wifi_scan_get_ap_record(&record) == ESP_OK) {
      if (!record.ssid[0]) continue;
      const String name(reinterpret_cast<const char *>(record.ssid));
      bool seen = false;
      for (JsonObject item : networks) if (item["ssid"] == name) seen = true;
      if (seen) continue;
      auto item = networks.add<JsonObject>();
      item["ssid"] = name;
      item["rssi"] = record.rssi;
    }
    esp_wifi_clear_ap_list();
  }
  if (apOnly) esp_wifi_set_mode(WIFI_MODE_AP);
  if (result != ESP_OK) return fail(res, "scanFailed", 503);
  reply(res, d);
}

// Requested explicitly. Keep local network details out of the support report.
void technicalDetails(Request *req, Response *res) {
  JsonDocument d;
  auto system = d["hardware"].to<JsonObject>();
  system["Chip"] = ESP.getChipModel();
  system["Chip id"] = chipId();
  system["buttonDown"] = button.getState() == HIGH;
  system["System millis"] = millis();
  system["Revision"] = ESP.getChipRevision();
  system["CPU (MHz)"] = ESP.getCpuFreqMHz();
  system["cores"] = ESP.getChipCores();
  system["Flash (KiB)"] = ESP.getFlashChipSize() / 1024;
  system["Heap (B)"] = ESP.getHeapSize();
  system["SPIFFS (B)"] = SPIFFS.totalBytes();
  system["SPIFFS used (B)"] = SPIFFS.usedBytes();
  system["Card (MiB)"] = SD.cardSize() >> 20;
  system["SD"] = sdCardTypeName();
  system["SD SPI (MHz)"] = ObsSD::clockMHz();
  system["Arduino"] = ESP_ARDUINO_VERSION_MAJOR + String(".") +
                      ESP_ARDUINO_VERSION_MINOR + String(".") + ESP_ARDUINO_VERSION_PATCH;
  system["clock"] = TimeUtils::systemTimeIsSet() ? TimeUtils::dateTimeToString() : String("Clock not set");
  auto build = d["buildInfo"].to<JsonObject>();
  build["App size (B)"] = ESP.getSketchSize();
  build["App space (B)"] = ESP.getFreeSketchSpace();
#ifdef DEVELOP
  build["DEVELOP"] = true;
#else
  build["DEVELOP"] = false;
#endif
#ifdef CONFIG_LOG_DEFAULT_LEVEL
  build["Log default level"] = CONFIG_LOG_DEFAULT_LEVEL;
#endif
#ifdef CORE_DEBUG_LEVEL
  build["Core debug level"] = CORE_DEBUG_LEVEL;
#endif
  auto dir = SPIFFS.open("/");
  if (dir) {
    auto files = d["spiffsFiles"].to<JsonArray>();
    while (auto file = dir.openNextFile()) {
      auto entry = files.add<JsonObject>();
      entry["name"] = file.name();
      entry["size"] = file.size();
      const auto changed = file.getLastWrite();
      if (changed > 0) entry["modified"] = TimeUtils::dateTimeToString(changed);
    }
    dir.close();
  } else {
    d["spiffsFiles"] = nullptr;
  }
  certificateDetails(d["httpsCertificate"].to<JsonObject>());
  auto partitions = d["partitions"].to<JsonObject>();
  const auto *running = esp_ota_get_running_partition();
  if (running) partitions["running"] = running->label;
  for (auto type : {ESP_PARTITION_SUBTYPE_APP_OTA_0, ESP_PARTITION_SUBTYPE_APP_OTA_1}) {
    const auto *part = esp_partition_find_first(ESP_PARTITION_TYPE_APP, type, nullptr);
    if (!part) continue;
    partitions[String(part->label) + " (KiB)"] = part->size / 1024;
    partitions[part->label] = appVersion(part);
  }
  if (!isObsPro()) {
    auto sensors = d["sensors"].to<JsonObject>();
    for (auto id : {LEFT_SENSOR_ID, RIGHT_SENSOR_ID}) {
      String side = id == LEFT_SENSOR_ID ? "Left" : "Right";
      const auto minimum = sensorManager->getMinDurationUs(id);
      if (minimum != UINT32_MAX) sensors[side + " min (µs)"] = minimum;
      sensors[side + " max (µs)"] = sensorManager->getMaxDurationUs(id);
      sensors[side + " delay (µs)"] = sensorManager->getLastDelayTillStartUs(id);
    }
  }
  auto receiver = d["gps"].to<JsonObject>();
  auto fix = gps.getCurrentGpsRecord();
  receiver["Fix status"] = "0x" + String(fix.getFixStatus(), HEX);
  receiver["Fix flags"] = "0x" + String(fix.getFixStatusFlags(), HEX);
  receiver["ALP (B)"] = gps.getNumberOfAlpBytesSent();
  if (gps.is_neo6()) receiver["gpsBackup"] = gps.getStartupBackupSummary();
  auto net = d["connection"].to<JsonObject>();
  net["modeWifi"] = wifiModeAsString();
  net["channel"] = WiFi.channel();
  if (WiFi.getMode() & WIFI_MODE_AP) {
    net["AP Hostname"] = WiFi.softAPgetHostname();
    net["AP SSID"] = WiFi.softAPSSID();
    net["AP IP"] = WiFi.softAPIP().toString();
    net["AP MAC"] = WiFi.softAPmacAddress();
    net["clients"] = WiFi.softAPgetStationNum();
  }
  if (WiFi.getMode() & WIFI_MODE_STA) {
    net["Hostname"] = WiFiClass::getHostname();
    net["AutoReconnect"] = WiFi.getAutoReconnect() != 0;
    net["SSID"] = WiFi.SSID();
    net["Status"] = wifiSatusAsString();
    net["RSSI (dBm)"] = WiFi.RSSI();
    net["MAC"] = WiFi.macAddress();
    net["BSSID"] = WiFi.BSSIDstr();
    net["Gateway"] = WiFi.gatewayIP().toString();
    net["subnet"] = WiFi.subnetMask().toString();
    net["DNS"] = WiFi.dnsIP().toString();
  }
  auto http = d["HTTP"].to<JsonObject>();
  http["Language"] = req->header("Accept-Language");
  http["Host"] = req->header("host");
  http["Client IP"] = req->clientIp().toString();
  http["User-Agent"] = req->header("user-agent");
  http["protocol"] = req->isOnListener(secureServer) ? "HTTPS" : "HTTP";
  if (req->isOnListener(secureServer)) {
    http["preHttpsMinimum"] = preHttpsMinimum;
    if (firstTlsMinimum != SIZE_MAX) http["firstTlsMinimum"] = firstTlsMinimum;
    http["listenerHeap"] = listenerFreeBytes;
    http["tlsHeap"] = tlsFreeBytes;
  }
  reply(res, d);
}

void diagnostics(Request *req, Response *res) {
  if (req->query("details", "") == "1") return technicalDetails(req, res);
  JsonDocument d;
  d["Flash App"] = Firmware::getFlashAppVersion();
  displayValues(d);
  d["ESP-IDF"] = esp_get_idf_version();
  d["Uptime (s)"] = millis() / 1000;
  if (voltageMeter) d["Battery (V)"] = voltageMeter->read();
  d["Free heap"] = ESP.getFreeHeap();
  d["Minimum heap"] = ESP.getMinFreeHeap();
  d["Largest block"] = heap_caps_get_largest_free_block(internalHeap);
  d["SD (MiB)"] = SD.totalBytes() >> 20;
  d["SD used (MiB)"] = SD.usedBytes() >> 20;
  sensorValues(d);
  if (!isObsPro()) {
    d["Left errors"] = sensorManager->getNoSignalReadings(LEFT_SENSOR_ID);
    d["Right errors"] = sensorManager->getNoSignalReadings(RIGHT_SENSOR_ID);
  }
  if (req->isOnListener(secureServer)) {
    d["listenerHeap"] = listenerFreeBytes;
    d["tlsHeap"] = tlsFreeBytes;
  }
  d["Internal free"] = heap_caps_get_free_size(internalHeap);
  d["Internal minimum"] = heap_caps_get_minimum_free_size(internalHeap);
  d["Server stack minimum"] = uxTaskGetStackHighWaterMark(nullptr);
  d["IP"] = getIp();
  d["Fingerprint"] = activeFingerprint;
  reply(res, d);
}

void receiver(Request *req, Response *res) {
  JsonDocument d;
  auto fix = gps.getCurrentGpsRecord();
  d["Receiver"] = gps.receiverModel();
  d["Version"] = gps.receiverVersion();
  d["Baud"] = gps.configuredBaudRate();
  d["UART readback"] = gps.getBaudRate();
  d["Alive"] = gps.moduleIsAlive();
  d["Fix"] = fix.hasValidFix();
  d["Satellites"] = gps.getValidSatellites();
  d["HDOP"] = gps.getHdopAsString();
  d["Uptime (ms)"] = gps.getUptime();
  if (gps.firstFixMs) d["First fix (ms)"] = gps.firstFixMs;
  d["Messages"] = gps.getValidMessageCount();
  d["Checksum failures"] = gps.getMessagesWithFailedCrcCount();
  d["Receive buffer overflows"] = gps.getRxOverflowCount();
  d["Unexpected characters"] = gps.getUnexpectedCharReceivedCount();
  d["Noise"] = gps.getLastNoiseLevel();
  d["Antenna gain"] = gps.getLastAntennaGain();
  d["Jamming"] = gps.getLastJamInd();
  if (fix.hasValidFix()) {
    d["altitude"] = fix.getAltitudeMetersString();
    d["lat"] = fix.getLatitude();
    d["lon"] = fix.getLongitude();
  }
  if (req->query("log", "1") != "0") {
    const auto messages = gps.getMessages();
    d["log"] = messages.length() > 1536 ? messages.substring(messages.length() - 1536) : messages;
  }
  reply(res, d);
}

void settings(Request *, Response *res) {
  auto &c = *theObsConfig;
  JsonDocument d;
  d["name"] = c.getProperty<String>(C::PROPERTY_OBS_NAME);
  d["url"] = c.getProperty<String>(C::PROPERTY_PORTAL_URL);
  d["tokenSet"] = c.getProperty<String>(C::PROPERTY_PORTAL_TOKEN).length() > 0;
  auto offsets = c.getIntegersProperty(C::PROPERTY_OFFSET);
  if (offsets.size() >= 2) {
    d["left"] = offsets[1];
    d["right"] = offsets[0];
  }
  d["seconds"] = c.getProperty<int>(C::PROPERTY_CONFIRMATION_TIME_SECONDS);
  d["presets"] = c.getProperty<JsonArrayConst>("bikePresets");
  d["display"] = c.getProperty<uint>(C::PROPERTY_DISPLAY_CONFIG);
  d["privacy"] = c.getProperty<uint>(C::PROPERTY_PRIVACY_CONFIG);
  d["bluetooth"] = c.getProperty<bool>(C::PROPERTY_BLUETOOTH);
  auto accessories = d["accessories"].to<JsonArray>();
  for (const auto &accessory : AccessoryStore::load()) {
    auto entry = accessories.add<JsonObject>();
    entry["id"] = accessory.id();
    entry["name"] = String(accessory.name);
    entry["kind"] = AccessoryKind(accessory.kind) == AccessoryKind::Remote ? "remote" : "shutter";
  }
  d["accessoryLimit"] = AccessoryStore::MAX_ACCESSORIES;
  const auto wired = AccessoryStore::wiredButton();
  if (wired == AccessoryStore::WiredButton::Unknown) d["wiredButton"] = nullptr; // not answered yet
  else d["wiredButton"] = wired == AccessoryStore::WiredButton::Connected;
  static const char *const pairing[] = {"", "paired", "notFound", "failed", "cancelled"};
  d["pairing"] = pairing[std::min<size_t>(size_t(lastPairing), 4)];
  d["ssid"] = WiFi.SSID();
  d["rssi"] = WiFi.RSSI();
  auto networks = d["wifi"].to<JsonArray>();
  for (int i = 0; i < c.getNumberOfWifiConfigs(); ++i) {
    auto entry = networks.add<JsonObject>();
    auto w = c.getWifiConfig(i);
    entry["ssid"] = w.ssid;
    entry["trusted"] = w.trusted;
  }
  auto zones = d["zones"].to<JsonArray>();
  for (int i = 0; i < c.getNumberOfPrivacyAreas(0); ++i) {
    auto entry = zones.add<JsonObject>();
    auto z = c.getPrivacyArea(0, i);
    entry["lat"] = z.latitude;
    entry["lon"] = z.longitude;
    entry["radius"] = z.radius;
  }
  reply(res, d);
}

bool number(const String &value, double low, double high, bool integer = true) {
  if (integer && strspn(value.c_str(), "0123456789") != value.length()) return false;
  char *end;
  double n = strtod(value.c_str(), &end);
  return value.length() && !*end && n >= low && n <= high && (!integer || trunc(n) == n);
}

void displayPreview(Request *req, Response *res) {
  const String bits = req->query("bits", "");
  if (!number(bits, 0, display::OptionsMask)) return fail(res, "invalid");
  res->setHeader("Content-Type", "application/octet-stream");
  const auto data = display::previewData(bits.toInt(), req->query("stand", "") == "1");
  display::writePreview(data, [&](const uint8_t *row, size_t size) {
    return res->write(row, size) == size;
  });
}

bool clean(const String &s, size_t max) {
  return s.length() <= max && s.indexOf('\r') < 0 && s.indexOf('\n') < 0;
}

bool validWifiCredentials(const String &ssid, const String &password) {
  return !ssid.isEmpty() && clean(ssid, 32) && clean(password, 64);
}

bool edit(C &c, Request *req, const String &section) {
  auto get = [&](const char *name) { return getParameter(req->fields, name); };
  auto checked = [&](const char *name) { return get(name) == "on"; };
  if (section == "portal") {
    String url = get("url"), token = get("token");
    while (url.endsWith("/")) url.remove(url.length() - 1);
    if (!clean(url, 255) || !clean(token, 255) || !url.startsWith("https://") ||
        url.length() <= 8 || url.indexOf('@') >= 0 || url.indexOf(' ') >= 0) return false;
    if (token.isEmpty() && !checked("clear") && url != c.getProperty<String>(C::PROPERTY_PORTAL_URL)
        && c.getProperty<String>(C::PROPERTY_PORTAL_TOKEN).length()) return false;
    c.setProperty(0, C::PROPERTY_PORTAL_URL, url);
    if (checked("clear") || token.length()) c.setProperty(0, C::PROPERTY_PORTAL_TOKEN, checked("clear") ? String() : token);
  } else if (section == "wifi") {
    int count = c.getNumberOfWifiConfigs();
    if (!number(get("index"), 0, count)) return false;
    int i = get("index").toInt();
    if (checked("remove")) return i < count && c.removeWifiConfig(i);
    WifiConfig w;
    w.ssid = get("ssid");
    w.password = get("password");
    w.trusted = checked("trusted");
    if (!validWifiCredentials(w.ssid, w.password)) return false;
    if (i < count && w.password.isEmpty() && !checked("clear")) {
      auto old = c.getWifiConfig(i);
      if (old.ssid != w.ssid) return false;
      w.password = old.password;
    }
    if (checked("clear")) w.password.clear();
    return i == count ? c.addWifiConfig(w) : c.setWifiConfig(i, w);
  } else if (section == "bike") {
    String name = get("name"), presets = get("presets");
    JsonDocument bikes;
    if (!clean(name, 31) || name.isEmpty() || strpbrk(name.c_str(), "\"/\\") ||
        !number(get("left"), 0, 500) || !number(get("right"), 0, 500) ||
        !number(get("seconds"), 1, 120) || presets.length() > 2048 ||
        deserializeJson(bikes, presets) || !bikes.is<JsonArray>()) return false;
    for (JsonObjectConst bike : bikes.as<JsonArrayConst>()) {
      if (!bike["name"].is<const char *>() || !number(bike["left"].as<String>(), 0, 500) ||
          !number(bike["right"].as<String>(), 0, 500)) return false;
    }
    c.setProperty(0, C::PROPERTY_OBS_NAME, name);
    c.setBikePresets(bikes.as<JsonArrayConst>());
    c.setOffsets(0, {int(get("right").toInt()), int(get("left").toInt())});
    c.setProperty(0, C::PROPERTY_CONFIRMATION_TIME_SECONDS, int(get("seconds").toInt()));
    c.setBitMaskProperty(0, C::PROPERTY_DISPLAY_CONFIG, DisplaySwapSensors, checked("swap"));
  } else if (section == "display" || section == "privacy") {
    const bool isDisplay = section == "display";
    auto &key = isDisplay ? C::PROPERTY_DISPLAY_CONFIG : C::PROPERTY_PRIVACY_CONFIG;
    uint mask = isDisplay ? (display::OptionsMask ^ DisplaySwapSensors) : 15u;
    if (!number(get("bits"), 0, isDisplay ? display::OptionsMask : 15)) return false;
    uint bits = get("bits").toInt();
    if (!isDisplay && (bits % 8 != 1 && bits % 8 != 2 && bits % 8 != 4)) return false;
    c.setProperty(0, key, int((c.getProperty<uint>(key) & ~mask) | (bits & mask)));
  } else if (section == "zone") {
    int count = c.getNumberOfPrivacyAreas(0);
    if (!number(get("index"), 0, count)) return false;
    int i = get("index").toInt();
    if (checked("remove")) return i < count && c.removePrivacyArea(0, i);
    if (!number(get("lat"), -90, 90, false) || !number(get("lon"), -180, 180, false) ||
        !number(get("radius"), 1, 100000)) return false;
    auto z = Gps::newPrivacyArea(get("lat").toDouble(), get("lon").toDouble(), get("radius").toInt());
    return c.setPrivacyArea(0, i, z);
  } else if (section == "bluetooth") {
    c.setProperty(0, C::PROPERTY_BLUETOOTH, checked("bluetooth"));
  } else if (section == "security") {
    auto pin = get("pin");
    if (pin.length() < 3 || pin.length() > 8 || strspn(pin.c_str(), "0123456789") != pin.length()) return false;
    c.setProperty(0, C::PROPERTY_HTTP_PIN, pin);
  } else return false;
  return true;
}

void save(Request *req, Response *res, const char *section) {
  auto &c = *theObsConfig;
  String previous = c.asJsonString();
  if (previous.isEmpty()) return fail(res, "memory", 503);
  if (!edit(c, req, section)) return fail(res, "invalid");
  if (!c.saveConfig()) {
    c.parseJson(previous);
    return fail(res, "storage", 500);
  }
  c.fill(config);
  ok(res);
}

// A second TLS handshake can exhaust the ESP32 heap while HTTPS is active.
// Acknowledge one operation, then run it with both listeners stopped.
static String portalId, uploadPath;
static bool portalPending;
static JsonDocument portalResult;

void queuePortal(Response *res, const String &path = {}) {
  if (WiFi.status() != WL_CONNECTED) return fail(res, "offlinePortal", 503);
  JsonDocument ack;
  const String id(esp_random(), HEX);
  ack["job"] = id;
  res->setStatusCode(202);
  reply(res, ack);
  if (res->finalize() != ESP_OK) return;
  portalId = id;
  uploadPath = path;
  portalPending = true;
}

void portalStatus(Request *req, Response *res) {
  if (portalId.isEmpty() || req->query("job", "") != portalId) return fail(res, "unknown", 404);
  if (portalResult["error"].is<String>()) res->setStatusCode(503);
  reply(res, portalResult);
}

void runPortal() {
  portalResult.clear();
  String url = theObsConfig->getProperty<String>(C::PROPERTY_PORTAL_URL);
  while (url.endsWith("/")) url.remove(url.length() - 1);
  if (uploadPath.length()) {
    Uploader uploader(url, theObsConfig->getProperty<String>(C::PROPERTY_PORTAL_TOKEN));
    if (!uploader.upload(uploadPath)) {
      portalResult["error"] = uploader.getLastStatusMessage();
      return;
    }
    portalResult["location"] = uploader.getLastLocation();
    if (!uploadPath.startsWith("/uploaded/")) {
      SDFileSystem.mkdir("/uploaded");
      portalResult["moved"] = moveToUploaded(uploadPath);
    }
    return;
  }
  TimeUtils::setClockByNtpAndWait();
  ObsClient client;
  if (!client.open(url + "/api/info", String("OBS/") + OBSVersion, 10000) || !client.headers()) {
    portalResult["error"] = client.error;
    return;
  }
  if (client.status != 200) {
    portalResult["error"] = "portalHttp";
    portalResult["status"] = client.status;
    return;
  }
  char body[512];
  JsonDocument d;
  int n = esp_http_client_read_response(client.handle, body, sizeof(body));
  if (n <= 0 || deserializeJson(d, body, n) || !d["version"].is<const char *>())
    portalResult["error"] = "portalResponse";
  else portalResult["version"] = d["version"];
}

bool pathValid(const String &path) {
  if (!path.startsWith("/") || path.length() > 512 || path.indexOf('\\') >= 0 ||
      path.indexOf("//") >= 0 || !clean(path, 512)) return false;
  for (unsigned i = 1; i < path.length();) {
    int end = path.indexOf('/', i);
    String part = path.substring(i, end < 0 ? path.length() : unsigned(end));
    if (part.endsWith(".") || part.endsWith(" ") || part.indexOf(':') >= 0) return false;
    i += part.length() + 1;
  }
  return true;
}

// Read directory entries only. Opening every CSV just to count it is expensive on SD.
void trackCounts(Request *req, Response *res) {
  const String current = req->query("exclude", "");
  if (ensureSdIsAvailable().length()) return fail(res, "storage", 503);
  JsonDocument counts;
  for (const char *folder : {"/", "/uploaded", "/trash"}) {
    if (current == folder) continue;
    auto dir = SDFileSystem.open(folder);
    unsigned count = 0;
    while (dir && dir.isDirectory()) {
      bool directory = false;
      const String path = dir.getNextFileName(&directory);
      if (path.isEmpty()) break;
      if (!directory && path.endsWith(CSVFileWriter::EXTENSION) && path[path.lastIndexOf('/') + 1] != '.') ++count;
    }
    counts[folder] = count;
  }
  reply(res, counts);
}

void files(Request *req, Response *res, bool tracks) {
  String path = req->query("path", "/");
  String offset = req->query("offset", "0");
  if (!pathValid(path) || !number(offset, 0, 1000000)) return fail(res, "invalid");
  // SD is the only FatFs volume (internal storage uses SPIFFS). Use the
  // existing mount. f_readdir supplies size and type without opening each file.
  if (SD.cardType() == CARD_NONE) return fail(res, "storage", 503);
  FF_DIR dir;
  FRESULT result = f_opendir(&dir, ("0:" + path).c_str());
  if (result != FR_OK) {
    if ((result == FR_NO_PATH || result == FR_NO_FILE) && (path == "/uploaded" || path == "/trash")) {
      res->setHeader("Content-Type", "application/json");
      res->print("{\"files\":[],\"more\":false}");
      return;
    }
    return fail(res, "storage", 503);
  }

  int skip = offset.toInt(), count = 0;
  bool more = false;
  FILINFO file;
  res->setHeader("Content-Type", "application/json");
  res->print("{\"files\":[");
  while ((result = f_readdir(&dir, &file)) == FR_OK && file.fname[0]) {
    const bool directory = file.fattrib & AM_DIR;
    if (tracks && (directory || !String(file.fname).endsWith(CSVFileWriter::EXTENSION))) continue;
    if (skip) { --skip; continue; }
    if (count == 64) { more = true; break; }
    JsonDocument entry;
    entry["name"] = file.fname;
    entry["size"] = directory ? 0 : file.fsize;
    entry["dir"] = directory;
    if (entry.overflowed()) { result = FR_NOT_ENOUGH_CORE; break; }
    if (count++) res->print(',');
    if (!serializeJson(entry, *res)) break;
  }
  f_closedir(&dir);
  // Headers may already be on the wire. Never cache a partial page as complete.
  if (result != FR_OK) res->print("],\"error\":\"storage\",\"more\":false}");
  else res->print(more ? "],\"more\":true}" : "],\"more\":false}");
}

void fileAction(Request *req, Response *res, bool upload) {
  String path = getParameter(req->fields, "path");
  String action = getParameter(req->fields, "action");
  if (!pathValid(path) || path.endsWith("/")) return fail(res, "invalid");
  auto f = SDFileSystem.open(path);
  if (!f || f.isDirectory()) return fail(res, "missing", 404);
  f.close();
  String name = path.substring(path.lastIndexOf('/') + 1);
  bool trash = path.startsWith("/trash/");
  if (upload) {
    auto token = theObsConfig->getProperty<String>(C::PROPERTY_PORTAL_TOKEN);
    if (!path.endsWith(CSVFileWriter::EXTENSION) || trash || !token.length()) return fail(res, "invalid");
    return queuePortal(res, path);
  }
  if (action == "delete" && trash) {
    if (!SDFileSystem.remove(path)) return fail(res, "storage", 409);
  } else {
    String target;
    if (action == "trash" && !trash) {
      SDFileSystem.mkdir("/trash");
      target = "/trash/" + name;
    } else if (action == "restore" && (trash || path.startsWith("/uploaded/"))) target = "/" + name;
    else return fail(res, "invalid");
    if (SDFileSystem.exists(target)) return fail(res, "collision", 409);
    if (!SDFileSystem.rename(path, target)) return fail(res, "storage", 409);
  }
  ok(res);
}
} // namespace api
