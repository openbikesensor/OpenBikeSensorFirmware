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

#include <utils/obsutils.h>
#include <utils/button.h>
#include <utils/timeutils.h>
#include <utils/sdCard.h>
#include "OpenBikeSensorFirmware.h"
#include "variant.h"
#include "displayRide.h"
#include "displayNight.h"
#include "fonts/OBS-Icons.h"
#include "bluetooth/AccessoryManager.h"
#include "bluetooth/PassMeasurement.h"
#include "bluetooth/StartCondition.h"

#include "SPIFFS.h"
#ifdef OBS_BMP280
#include <Wire.h>
#include <Adafruit_BMP280.h>
#endif
#include <algorithm>
#include <driver/rtc_io.h>
#include <esp_attr.h>
#include <esp_bt.h>
#include <esp_system.h>
#include <esp_partition.h>
#include <esp_sleep.h>
#include <esp_timer.h>
#include <memory>
#include <rom/rtc.h>

#ifndef BUILD_NUMBER
#define BUILD_NUMBER "local"
#endif
//#define DEVELOP

// --- Global variables ---
// Version only change the "vN.M" part if needed.
const char *OBSVersion = "v0.24" BUILD_NUMBER;

const uint8_t LEFT_SENSOR_ID = 1;
const uint8_t RIGHT_SENSOR_ID = 0;

const uint32_t LONG_BUTTON_PRESS_TIME_MS = 2000;


// PINs
const int PUSHBUTTON_PIN = 2;
const int POWER_KEY_PIN = 13;
const uint8_t GPS_POWER_PIN = 12;
const uint8_t BatterieVoltage_PIN = 34;

int confirmedMeasurements = 0;
int numButtonReleased = 0;
DataSet *datasetToConfirm = nullptr;
static uint32_t recordingStarted = 0;

Button button(PUSHBUTTON_PIN);

Config config;

DisplayDevice* obsDisplay;
std::unique_ptr<SensorManager> sensorManager;
static BluetoothManager* bluetoothManager;
static bool bluetoothStarted;
static AccessoryManager* accessoryManager;
static display::Ride ride;

Gps gps;

static const long BLUETOOTH_INTERVAL_MILLIS = 100;
static long lastBluetoothInterval = 0;

static const long DISPLAY_INTERVAL_MILLIS = 200;
static long lastDisplayInterval = 0;

#ifdef OBS_BMP280
static float temperature = NAN;
static Adafruit_BMP280 *bmp280 = nullptr;
#else
static constexpr float temperature = NAN;
#endif


VoltageMeter* voltageMeter;


// --- Local variables ---
unsigned long measureInterval = 1000;
unsigned long timeOfMinimum = millis();
unsigned long startTimeMillis = 0;
unsigned long currentTimeMillis = millis();

uint16_t minDistanceToConfirm = MAX_SENSOR_VALUE;
uint16_t minDistanceToConfirmIndex = 0;
bool transmitConfirmedData = false;

CircularBuffer<DataSet*, 10> dataBuffer;

FileWriter* writer;



// Enable dev-mode. Allows to
// - set wifi config
// - prints more detailed log messages to serial (WIFI password)
//#define DEVELOP

int lastMeasurements = 0 ;

uint8_t batteryPercentage();
void serverLoop();
void handleButtonInServerMode();
bool loadConfig(ObsConfig &cfg);
void copyCollectedSensorData(DataSet *set);

void setupSensors() {
  const bool swapSensors = config.displayConfig & DisplaySwapSensors;
  if (isObsPro()) {
    std::unique_ptr<PGASensorManager> manager(new PGASensorManager);
    for (uint8_t id = 0; id < NUMBER_OF_TOF_SENSORS; ++id) {
      PGASensorInfo sensor{};
      sensor.pins = pgaPins(swapSensors ? id : 1 - id, obsVariant());
      sensor.sensorLocation = id == RIGHT_SENSOR_ID ? "Right" : "Left";
      manager->registerSensor(sensor, id);
    }
    sensorManager = std::move(manager);
  } else {
    std::unique_ptr<HCSR04SensorManager> manager(new HCSR04SensorManager);
    for (uint8_t id = 0; id < NUMBER_OF_TOF_SENSORS; ++id) {
      HCSR04SensorInfo sensor{};
      const bool firstChannel = (id == RIGHT_SENSOR_ID) == swapSensors;
      sensor.triggerPin = firstChannel ? 25 : 15;
      sensor.echoPin = firstChannel ? 26 : 4;
      sensor.sensorLocation = id == RIGHT_SENSOR_ID ? "Right" : "Left";
      manager->registerSensor(sensor, id);
    }
    sensorManager = std::move(manager);
  }

  sensorManager->setOffsets(config.sensorOffsets);

  sensorManager->setPrimarySensor(LEFT_SENSOR_ID);
}

static void setupBluetooth(const ObsConfig &cfg, const String &trackUniqueIdentifier) {
  const auto accessory = AccessoryStore::load();
  if (cfg.getProperty<bool>(ObsConfig::PROPERTY_BLUETOOTH)) {
    bluetoothManager = new BluetoothManager;
    bluetoothStarted = bluetoothManager->init(
      cfg.getProperty<String>(ObsConfig::PROPERTY_OBS_NAME),
      config.sensorOffsets[LEFT_SENSOR_ID],
      config.sensorOffsets[RIGHT_SENSOR_ID],
      batteryPercentage,
      trackUniqueIdentifier);
    obsDisplay->startupIcon(4, bluetoothStarted ? ObsIcons::bleAdv : ObsIcons::warn,
                            bluetoothStarted ? nullptr : "Bluetooth failed");
  } else {
    bluetoothManager = nullptr;
    if (!accessory) {
      ESP_ERROR_CHECK_WITHOUT_ABORT(
        esp_bt_mem_release(ESP_BT_MODE_BTDM)); // no bluetooth at all here.
    }
  }
  // A paired button works without the setting, which only allows other devices to connect.
  if (accessory) {
    accessoryManager = new AccessoryManager;
    if (!accessoryManager->begin(cfg.getProperty<String>(ObsConfig::PROPERTY_OBS_NAME), *accessory)) {
      log_e("Accessory failed to start");
      obsDisplay->startupIcon(4, ObsIcons::warn, "Button failed");
    }
  }
}

static void reportBluetooth() {
  const uint32_t currentInterval = currentTimeMillis / BLUETOOTH_INTERVAL_MILLIS;
  if (bluetoothManager && lastBluetoothInterval != currentInterval) {
    const uint16_t left_median = sensorManager->getRawMedianDistance(LEFT_SENSOR_ID);
    const uint16_t right_median = sensorManager->getRawMedianDistance(RIGHT_SENSOR_ID);
    log_d("Reporting BT: %d/%d cm", left_median, right_median);
    lastBluetoothInterval = currentInterval;
    bluetoothManager->newSensorValues(currentTimeMillis, left_median, right_median);
  }
}

static void buttonBluetooth(const DataSet &dataSet, uint16_t index, bool live) {
  if (!bluetoothManager || !bluetoothManager->hasConnectedClients()) {
    return;
  }
  // The current interval is copied into its DataSet only after the polling loop.
  const auto event = passMeasurement(
    dataSet.millis, index, live ? sensorManager->lastReadingCount : dataSet.measurements,
    live ? sensorManager->startOffsetMilliseconds : dataSet.startOffsetMilliseconds,
    live ? sensorManager->reading(LEFT_SENSOR_ID).echoDurationMicroseconds : dataSet.readDurationsLeftInMicroseconds,
    live ? sensorManager->reading(RIGHT_SENSOR_ID).echoDurationMicroseconds : dataSet.readDurationsRightInMicroseconds,
    maxMeasurementDurationUs());
  bluetoothManager->newPassEvent(event.timestamp, event.left, event.right);
}

constexpr uint32_t PRO21_SHUTDOWN_HOLD_MS = 5000;
constexpr uint32_t PRO21_SHOW_SHUTDOWN_AFTER_MS = 1000;
constexpr uint32_t PRO21_SERVER_MODE_HOLD_MS = 1000;
constexpr uint32_t PRO21_KEY_PULSE_MS = 300;
static esp_timer_handle_t pro21PowerTimer;

// Keep the IP5303 awake even while setup or a network operation blocks.
static void keepPro21Powered(void*) {
  static uint32_t lastEdge = millis();
  const bool keyActive = digitalRead(POWER_KEY_PIN);
  if (millis() - lastEdge >= (keyActive ? PRO21_KEY_PULSE_MS : 5000)) {
    digitalWrite(POWER_KEY_PIN, !keyActive);
    lastEdge = millis();
  }
}

static void startPro21PowerTimer() {
  const esp_timer_create_args_t args = {keepPro21Powered, nullptr, ESP_TIMER_TASK, "pro21Power"};
  if (ESP_ERROR_CHECK_WITHOUT_ABORT(esp_timer_create(&args, &pro21PowerTimer)) == ESP_OK) {
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_timer_start_periodic(pro21PowerTimer, 100000));
  }
}

static void powerOffPro21() {
  obsDisplay->clearTextLine(4);
  obsDisplay->showTextOnGrid(0, 4, "Release to power off");
  while (button.getState() == HIGH) {
    delay(20);
    button.handle();
  }

  obsDisplay->clearTextLine(4);
  obsDisplay->showTextOnGrid(0, 4, "Powering off...");
  if (writer) {
    writer->flush();
  }
  if (accessoryManager) {
    accessoryManager->leave();
  }
  if (pro21PowerTimer) {
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_timer_stop(pro21PowerTimer));
  }
  digitalWrite(POWER_KEY_PIN, LOW);
  delay(1000); // Separate the shutdown double press from the last keep-alive pulse.

  obsDisplay->enterPowerSave();

  // Two short KEY pulses tell the IP5303 to turn off.
  log_i("Pro v2.1 power off");
  for (int pulse = 0; pulse < 2; ++pulse) {
    digitalWrite(POWER_KEY_PIN, HIGH);
    delay(PRO21_KEY_PULSE_MS);
    digitalWrite(POWER_KEY_PIN, LOW);
    delay(PRO21_KEY_PULSE_MS);
  }

  // With USB connected the ESP32 can remain powered. Allow the same button to wake it.
  rtc_gpio_pullup_dis(static_cast<gpio_num_t>(PUSHBUTTON_PIN));
  rtc_gpio_pulldown_dis(static_cast<gpio_num_t>(PUSHBUTTON_PIN));
  ESP_ERROR_CHECK_WITHOUT_ABORT(esp_sleep_enable_ext1_wakeup(1ULL << PUSHBUTTON_PIN, ESP_EXT1_WAKEUP_ALL_LOW));
  esp_deep_sleep_start();
}

static bool showPro21ShutdownProgress(bool canUpload = false) {
  static bool visible = false;
  if (button.getState() == LOW) {
    if (visible) {
      obsDisplay->clearTextLine(4);
      obsDisplay->clearProgressBar(5);
      visible = false;
    }
    return false;
  }

  const uint32_t heldMs = button.getCurrentStateMillis();
  if (heldMs < PRO21_SHOW_SHUTDOWN_AFTER_MS) {
    return false;
  }
  if (!visible) {
    obsDisplay->clearTextLine(4);
  }
  const bool showUpload = canUpload && heldMs >= LONG_BUTTON_PRESS_TIME_MS
                                  && heldMs < PRO21_SHUTDOWN_HOLD_MS;
  obsDisplay->showTextOnGrid(0, 4, showUpload ? "Release to upload" : "Hold to power off");
  obsDisplay->drawProgressBar(5, std::min(heldMs, PRO21_SHUTDOWN_HOLD_MS) - PRO21_SHOW_SHUTDOWN_AFTER_MS,
                             PRO21_SHUTDOWN_HOLD_MS - PRO21_SHOW_SHUTDOWN_AFTER_MS);
  visible = true;
  if (heldMs >= PRO21_SHUTDOWN_HOLD_MS) {
    powerOffPro21();
  }
  return true;
}

static void setupHardware(ObsVariant variant) {
  const bool pro21 = variant == ObsVariant::Pro21;
  if (pro21 && (esp_sleep_get_wakeup_causes() & (1U << ESP_SLEEP_WAKEUP_EXT1))) {
    rtc_gpio_deinit(static_cast<gpio_num_t>(PUSHBUTTON_PIN));
  }
  button.begin(pro21);
  pinMode(BatterieVoltage_PIN, INPUT);

  if (pro21) {
    pinMode(POWER_KEY_PIN, OUTPUT);
    digitalWrite(POWER_KEY_PIN, LOW);
    startPro21PowerTimer();
  } else if (variant == ObsVariant::Classic) {
    pinMode(POWER_KEY_PIN, OUTPUT);
    digitalWrite(POWER_KEY_PIN, LOW);
    pinMode(GPS_POWER_PIN, OUTPUT);
    digitalWrite(GPS_POWER_PIN, HIGH);
  }
  static DisplayDevice display(variant);
  obsDisplay = &display;
}

static bool pro21RequestsServerMode() {
  const uint32_t started = millis();
  while (button.read() == HIGH) {
    if (millis() - started >= PRO21_SERVER_MODE_HOLD_MS) {
      return true;
    }
    delay(10);
  }
  return false;
}

// Retain the request for one software restart only, without writing flash.
static constexpr uint32_t SERVER_BOOT = 0x4f425357;
static constexpr uint32_t PAIR_SHUTTER_BOOT = 0x4f425048;
static constexpr uint32_t PAIR_REMOTE_BOOT = 0x4f425052;
RTC_NOINIT_ATTR static volatile uint32_t nextBoot;
RTC_NOINIT_ATTR static volatile uint32_t pairingResult;

/** Handles a wireless press that began before recording. Returns true to skip waiting. */
static bool handleStartupPress(const AccessoryManager::Press &press) {
  const auto action = remote::actionOf(press.type, true);
  accessoryManager->answer(press, action);
  if (action == remote::Result::ConfigMode) {
    log_i("Configuration mode requested by the wireless button");
    obsDisplay->startupIcon(5, ObsIcons::wifiSearch);
    accessoryManager->leave();
    nextBoot = SERVER_BOOT;
    esp_restart();
  }
  return action == remote::Result::GpsSkipped;
}

/** Tells if the recording can start without a press. Speed only counts while it is up to date. */
static bool canStartRecording(StartCondition &condition) {
  // Signed, because the time of the measurement is calculated and can be slightly ahead.
  const bool fresh = int32_t(millis() - gps.getCurrentGpsRecord().getCreatedAtMillisTicks()) < 3000;
  return condition.update(gps.hasFix(), fresh ? gps.getSpeed() : -1,
                          accessoryManager && accessoryManager->isReady(), millis());
}

/** Waits for a GPS fix, and for a wireless button if there is no wired one. */
static void waitForStart(bool pro21, bool wiredButton) {
  enum class Screen { Startup, Gps, Button };
  const uint32_t started = millis();
  uint32_t lastDetails = started;
  Screen screen = Screen::Startup;
  bool batteryLow = false;
  StartCondition condition(accessoryManager && !wiredButton);
  while (!canStartRecording(condition)) {
    obsDisplay->service();
    currentTimeMillis = millis();
    gps.handle();
    gps.superviseAcquisition();
    reportBluetooth();
    if (AccessoryManager::Press press; accessoryManager && accessoryManager->takePress(press)
        && handleStartupPress(press)) {
      log_d("Skipped waiting by wireless button");
      break;
    }
    if (!batteryLow && screen == Screen::Startup && accessoryManager && accessoryManager->isBatteryLow()) {
      batteryLow = true;
      obsDisplay->startupIcon(4, ObsIcons::batteryLow, "Button battery low");
    }
    if (pro21) {
      button.handle();
      if (showPro21ShutdownProgress()) {
        continue;
      }
    }
    const Screen next = gps.hasFix() && condition.isButtonMissing() ? Screen::Button
                        : currentTimeMillis - started >= 7000 ? Screen::Gps : screen;
    if (next != Screen::Startup && (next != screen || currentTimeMillis - lastDetails >= 1000)) {
      if (next != screen) obsDisplay->clear();
      screen = next;
      lastDetails = currentTimeMillis;
      if (screen == Screen::Gps) {
        gps.showWaitStatus();
        obsDisplay->showTextOnGrid(0, 5, condition.isButtonMissing() ? "Waiting for button" : "Press to skip");
      } else {
        obsDisplay->showTextOnGrid(0, 0, "Waiting for button");
        obsDisplay->showTextOnGrid(0, 2, "Press your wireless");
        obsDisplay->showTextOnGrid(0, 3, "button once");
        obsDisplay->showTextOnGrid(0, 5, "Or just start riding");
      }
    }
    if (pro21 ? button.gotPressed() : button.read() == HIGH) {
      log_d("Skipped waiting...");
      break;
    }
  }
  if (gps.getCurrentGpsRecord().hasValidFix()) {
    gps.superviseAcquisition();
  }
}

// Server mode leaves too little memory for BLE, so pairing gets a boot of its own.
[[noreturn]] static void pairAccessory(AccessoryKind kind, const ObsConfig &cfg) {
  obsDisplay->clear();
  obsDisplay->showTextOnGrid(0, 0, "Pairing button");
  obsDisplay->showTextOnGrid(0, 2, "Hold it close");
  obsDisplay->showTextOnGrid(0, 5, "Press to cancel");
  const auto result = AccessoryManager::pair(
    kind, cfg.getProperty<String>(ObsConfig::PROPERTY_OBS_NAME), [] {
      obsDisplay->service();
      return button.read() == HIGH;
    });
  log_i("Pairing result %u", unsigned(result));
  obsDisplay->clear();
  obsDisplay->showTextOnGrid(0, 0, result == PairingResult::Paired ? "Button paired" : "Pairing failed");
  while (button.read() == HIGH) {
    delay(20); // Holding it during startup has a meaning of its own.
  }
  delay(1500);
  pairingResult = uint32_t(result);
  nextBoot = SERVER_BOOT;
  esp_restart();
}

void setup() {
  const uint32_t requestedBoot = esp_reset_reason() == ESP_RST_SW ? nextBoot : 0;
  const bool restartInServer = requestedBoot == SERVER_BOOT;
  if (restartInServer) setPairingResult(PairingResult(pairingResult));
  nextBoot = 0;
  pairingResult = 0;
  Serial.begin(115200);
  log_i("openbikesensor.org - OBS/%s", OBSVersion);

  const ObsVariant variant = detectObsVariant();
  const bool pro21 = variant == ObsVariant::Pro21;
  setupHardware(variant);

  obsDisplay->showLogo(OBSVersion);

  const bool serverModeRequestedAtPowerOn = pro21 && pro21RequestsServerMode();
  if (pro21) {
    // The remaining part of the power-on press must not control the running firmware.
    button.begin(true, true);
  }

  voltageMeter = new VoltageMeter; // takes a moment, so do it here
  if (voltageMeter->hasReadings()) {
    const int percent = voltageMeter->readPercentage();
    if (const auto *icon = display::batteryIcon(percent)) obsDisplay->startupIcon(3, icon);
    delay(333); // Added for user experience
  }
  if (voltageMeter->isWarningLevel()) {
    obsDisplay->startupIcon(3, ObsIcons::batteryLow, "Low battery");
    delay(5000);
  }

  //##############################################################
  // Load, print and save config
  //##############################################################
  ObsConfig cfg; // this one is valid in setup!
  bool configIsNew = loadConfig(cfg);

  //##############################################################
  // Handle SD
  //##############################################################
  int8_t sdCount = 0;
  while (!ObsSD::mount()) {
    if (++sdCount == 1) obsDisplay->startupIcon(1, ObsIcons::sdMissing, "SD unavailable");
    if (button.read() == HIGH || sdCount > 10) {
      break;
    }
    delay(200);
  }

  if (ObsSD::mount()) {
    obsDisplay->startupIcon(1, ObsIcons::sd, sdCount ? OBSVersion : nullptr);
  }
  delay(333); // Added for user experience

  if (requestedBoot == PAIR_SHUTTER_BOOT || requestedBoot == PAIR_REMOTE_BOOT) {
    pairAccessory(requestedBoot == PAIR_REMOTE_BOOT ? AccessoryKind::Remote : AccessoryKind::Shutter, cfg);
  }

  //##############################################################
  // Initialize distance sensors
  //##############################################################

  setupSensors();

  //##############################################################
  // Check, if the button is pressed
  // Enter configuration mode and enable OTA
  //##############################################################
  bool triggerServerMode = restartInServer;
  const int usbPrefix = Serial.peek();
  if (usbPrefix == 'I' || usbPrefix == 'O') {
    log_i("USB configuration request, will start in server mode.");
    triggerServerMode = true;
  }
  if (configIsNew) {
    log_i("Config was freshly generated, will start in server mode.");
    triggerServerMode = true;
  }
  const bool wiredButton = cfg.getProperty<bool>(ObsConfig::PROPERTY_WIRED_BUTTON);
  if (hasNoButton(wiredButton, AccessoryStore::load().has_value())) {
    log_i("No button is connected or paired, will start in server mode.");
    triggerServerMode = true;
  }

  if (serverModeRequestedAtPowerOn || button.read() == HIGH || triggerServerMode) {
    obsDisplay->startupIcon(5, ObsIcons::wifiSearch);
    ESP_ERROR_CHECK_WITHOUT_ABORT(
      esp_bt_mem_release(ESP_BT_MODE_BTDM)); // no bluetooth at all here.

    delay(200);
    startServer(&cfg);
    while (true) {
      yield();
      serverLoop();
    }
  }
  SPIFFS.end();
  WiFiGenericClass::mode(WIFI_OFF);

  // Early, so that a wireless button is connected when waiting for GPS begins.
  const String trackUniqueIdentifier = ObsUtils::createTrackUuid();
  setupBluetooth(cfg, trackUniqueIdentifier);

  gps.begin();
  const bool alive = gps.getValidMessageCount() > 0;
  obsDisplay->startupIcon(0, alive ? ObsIcons::gpsSatellite : ObsIcons::gpsError,
                          alive ? nullptr : "GPS not responding");

  //##############################################################
  // Prepare CSV file
  //##############################################################

  if (ObsSD::mount()) {
    writer = new CSVFileWriter;
    writer->writeHeader(trackUniqueIdentifier);
    obsDisplay->startupIcon(2, ObsIcons::record);
  } else {
    obsDisplay->startupIcon(2, ObsIcons::recordOff, "Recording disabled");
  }

  gps.handle();
#ifdef OBS_BMP280
  if (!pro21) {
    static Adafruit_BMP280 sensor(&Wire);
    if (sensor.begin(BMP280_ADDRESS_ALT, BMP280_CHIPID)) {
      bmp280 = &sensor;
      temperature = sensor.readTemperature();
    }
  }
#endif

  gps.handle();

  gps.setStatisticsIntervalInSeconds(1); // get regular updates.

  waitForStart(pro21, wiredButton);
  if (writer) writer->setFileName();

  // now we have a fix only rate updates, could be set to 0?
  gps.setStatisticsIntervalInSeconds(0);

  gps.enableSbas();
  gps.handle(1100); // Added for user experience
  gps.pollStatistics();
  obsDisplay->clear();
  recordingStarted = millis();
  if (accessoryManager) accessoryManager->recordingStarted();
}

void serverLoop() {
  processCertificateAction();
  processServerTransfer();
  std::lock_guard<std::mutex> lock(configServerMutex());
  gps.handle();
  obsDisplay->service();
  const auto power = configServerHandle();
  if (power != PowerAction::None) {
    delay(350); // Allow the HTTP acknowledgement to reach the client.
    if (power == PowerAction::Off) powerOffPro21();
    nextBoot = power == PowerAction::Server ? SERVER_BOOT
             : power == PowerAction::PairShutter ? PAIR_SHUTTER_BOOT
             : power == PowerAction::PairRemote ? PAIR_REMOTE_BOOT : 0;
    esp_restart();
  }
  sensorManager->pollDistancesAlternating();
  handleButtonInServerMode();
}

void handleButtonInServerMode() {
  button.handle();
  const bool canUpload = !configServerWasConnectedViaHttp();
  const bool pro21 = obsVariant() == ObsVariant::Pro21;
  if (pro21 && showPro21ShutdownProgress(canUpload)) {
    return;
  }
  const bool released = button.gotPressed();
  if (released && button.getPreviousStateMillis() < LONG_BUTTON_PRESS_TIME_MS &&
      toggleCertificateDisplay()) {
    return;
  }
  if (canUpload) {
    if (released) {
      if (pro21 && button.getPreviousStateMillis() >= LONG_BUTTON_PRESS_TIME_MS) {
        uploadTracks();
        return;
      }
      obsDisplay->showTextOnGrid(0, 3, "Press the button for");
      obsDisplay->showTextOnGrid(0, 4, "automatic track upload.");
      obsDisplay->clearProgressBar(5);
    } else if (!pro21 && button.getPreviousStateMillis() > 0 && button.getState() == HIGH) {
      const uint32_t buttonPressedMs = button.getCurrentStateMillis();
      obsDisplay->drawProgressBar(5, buttonPressedMs, LONG_BUTTON_PRESS_TIME_MS);
      if (buttonPressedMs > LONG_BUTTON_PRESS_TIME_MS) {
        uploadTracks();
      }
    }
  }
}

void writeDataset(const uint8_t confirmationSensorID, DataSet *dataset) {
  if (dataset->confirmedDistances.empty()) {
    if (writer) {
      writer->append(*dataset);
    }
  }
  // write record as many times as we have confirmed values
  for (int i = 0; i < dataset->confirmedDistances.size(); i++) {
    // make sure the distance reported is the one that was confirmed
    dataset->sensorValues[confirmationSensorID] = dataset->confirmedDistances[i];
    dataset->confirmed = 1 + dataset->confirmedDistancesIndex[i];
    confirmedMeasurements++;
    if (writer) {
      writer->append(*dataset);
    }
  }
}

static void updateDisplayGps(display::MeasurementData &data) {
  using namespace display;
  const auto fix = gps.getCurrentGpsRecord();
  const bool fresh = gps.getValidMessageCount() && millis() - fix.getCreatedAtMillisTicks() < 3000;
  const bool valid = fresh && fix.hasValidFix();
  const int hdop = fix.getHdopHundredths();
  data.speed = valid ? int(gps.getSpeed()) : -1;
  data.hdop = valid && hdop > 0 && hdop < 9999 ? hdop : -1;
  const uint32_t mm = fix.horizontalAccuracyMm();
  if (valid && mm && mm != UINT32_MAX) data.accuracyDm = int((mm + 50ULL) / 100);
  data.satellites = fresh ? gps.getValidSatellites() : -1;
  data.gps = ride.reception(gps.getValidMessageCount() > 0, valid, mm);
  if (data.options & AutoContrast) {
    const auto now = time(nullptr);
    static NightMode night;
    if (now > TimeUtils::PAST_TIME)
      data.night = night.update(now, valid, valid ? fix.getLatitude() : 0, valid ? fix.getLongitude() : 0);
  }
}

static display::MeasurementData measurementDisplayData(bool insidePrivacyArea) {
  const auto &left = sensorManager->reading(LEFT_SENSOR_ID);
  const auto &right = sensorManager->reading(RIGHT_SENSOR_ID);
  using namespace display;
  MeasurementData data{};
  data.options = config.displayConfig;
  data.rawLeft = left.rawDistance;
  data.rawRight = right.rawDistance;
  data.rate = lastMeasurements;
  data.confirmed = numButtonReleased;
  updateDisplayGps(data);
  if (bluetoothStarted)
    data.ble = bluetoothManager->hasConnectedClients() ? Bluetooth::Connected : Bluetooth::Advertising;
  if (writer) data.sd = writer->writeFailed() ? Storage::Error : Storage::Ready;
  data.temperature = isfinite(temperature) ? int(temperature) : INT16_MIN;
  data.battery = voltageMeter->readPercentage();
  if (mode(data.options) == Mode::Nerd && data.battery >= 0 &&
      (field(data.options, 0) == Field::Voltage || field(data.options, 1) == Field::Voltage ||
       field(data.options, 2) == Field::Voltage))
    data.centivolts = lround(voltageMeter->read() * 100);
  else data.centivolts = -1;
  data.insidePrivacyArea = insidePrivacyArea;
  data.recording = data.sd == Storage::Ready &&
                   !(insidePrivacyArea && (config.privacyConfig & (AbsolutePrivacy | OverridePrivacy)));
  data.warning = data.sd != Storage::Ready || (data.battery >= 0 && data.battery <= 5) ||
                 (bluetoothManager && !bluetoothStarted) || data.gps == Reception::Missing;
  ride.update(data, currentTimeMillis, datasetToConfirm ? minDistanceToConfirm : MAX_SENSOR_VALUE);
  if (obsVariant() == ObsVariant::Pro21) data.shift = false;
  return data;
}

/**
 * Confirms the closest pass within the confirmation window, or a pass without
 * a left reading if there is none.
 * @return the confirmed distance in cm, MAX_SENSOR_VALUE for no reading
 */
static uint16_t confirmPass(DataSet &currentSet) {
  const uint16_t distance = datasetToConfirm ? minDistanceToConfirm : MAX_SENSOR_VALUE;
  ride.confirm(currentTimeMillis, distance);

  transmitConfirmedData = true;
  numButtonReleased++;
  if (datasetToConfirm != nullptr) {
    datasetToConfirm->confirmedDistances.push_back(minDistanceToConfirm);
    datasetToConfirm->confirmedDistancesIndex.push_back(minDistanceToConfirmIndex);
    buttonBluetooth(*datasetToConfirm, minDistanceToConfirmIndex, datasetToConfirm == &currentSet);
    datasetToConfirm = nullptr;
  } else { // confirming an overtake without left measure
    currentSet.confirmedDistances.push_back(MAX_SENSOR_VALUE);
    currentSet.confirmedDistancesIndex.push_back(sensorManager->getCurrentMeasureIndex());
    buttonBluetooth(currentSet, sensorManager->getCurrentMeasureIndex(), true);
  }
  minDistanceToConfirm = MAX_SENSOR_VALUE; // ready for next confirmation
  return distance;
}

static void handleWirelessPress(DataSet &currentSet) {
  AccessoryManager::Press press;
  if (!accessoryManager || !accessoryManager->takePress(press)) {
    return;
  }
  if (remote::beganBeforeRecording(press.beganAt, recordingStarted)) {
    // It was meant to skip waiting for GPS or to open the configuration mode.
    handleStartupPress(press);
  } else if (remote::actionOf(press.type, false) == remote::Result::PassConfirmed) {
    log_i("Wireless button pressed");
    accessoryManager->passConfirmed(&press, confirmPass(currentSet));
  } else {
    accessoryManager->answer(press, remote::Result::NoFunction);
  }
}

void loop() {
  //specify which sensors value can be confirmed by pressing the button, should be configurable
  const uint8_t confirmationSensorID = LEFT_SENSOR_ID;
  std::unique_ptr<DataSet> currentSet(new DataSet);
  uint32_t thisLoopTow;

  if (gps.hasTowTicks()) {
    /* only Timeinfo is reliably set until now! */
    GpsRecord incoming = gps.getIncomingGpsRecord();
    // Use the GPS measurement epoch for the dataset timestamp.
    startTimeMillis = incoming.getCreatedAtMillisTicks();
    thisLoopTow = incoming.getTow();
    currentSet->time = incoming.getWeek() != 0
        ? TimeUtils::gpsToUtc(incoming.getWeek(), thisLoopTow / 1000)
        : time(nullptr);
  } else {
    startTimeMillis = (millis() / 1000) * 1000;
    currentSet->time = time(nullptr);
    thisLoopTow = 0;
  }
  currentSet->millis = startTimeMillis;
  currentSet->batteryLevel = voltageMeter->read();

  lastMeasurements = sensorManager->reading(confirmationSensorID).numberOfTriggers;

  sensorManager->reset(startTimeMillis);

  // if the detected minimum was measured more than 5s ago, it is discarded and cannot be confirmed
  int timeDelta = (int) (currentTimeMillis - timeOfMinimum);
  if (datasetToConfirm != nullptr &&
      timeDelta > (config.confirmationTimeWindow * 1000)) {
    log_d("minimum %dcm unconfirmed - resetting", minDistanceToConfirm);
    minDistanceToConfirm = MAX_SENSOR_VALUE;
    datasetToConfirm = nullptr;
  }

  int loops = 0;
  // do loop until gps clock ticks
  while (gps.currentTowEquals(thisLoopTow)) {
    loops++;
    currentTimeMillis = millis();
    button.handle(currentTimeMillis);
    // read GPS data before a possible break below, otherwise a stale TOW of 0
    // (e.g. after a GNSS restart without valid time) never gets updated
    gps.handle();
    // No GPS Mode:
    if (thisLoopTow == 0 && ((startTimeMillis / 1000) != (currentTimeMillis / 1000)) ) {
      break;
    }
    if (sensorManager->pollDistancesAlternating()) {
      // if a new minimum on the selected sensor is detected, the value and the time of detection will be stored
      const uint16_t reading = sensorManager->sensorValues[confirmationSensorID];
      if (reading > 0 && reading < minDistanceToConfirm) {
        minDistanceToConfirm = reading;
        minDistanceToConfirmIndex = sensorManager->getCurrentMeasureIndex();
        // if there was no measurement of this sensor for this index, it is the
        // one before. This happens with fast confirmations.
        while (minDistanceToConfirmIndex > 0
               && sensorManager->reading(confirmationSensorID).echoDurationMicroseconds[minDistanceToConfirmIndex] <= 0) {
            minDistanceToConfirmIndex--;
        }
        datasetToConfirm = currentSet.get();
        timeOfMinimum = currentTimeMillis;
      }
    }
    gps.handle();
    if (lastDisplayInterval != (currentTimeMillis / DISPLAY_INTERVAL_MILLIS)) {
      lastDisplayInterval = currentTimeMillis / DISPLAY_INTERVAL_MILLIS;
      if (obsVariant() != ObsVariant::Pro21 || !showPro21ShutdownProgress()) {
        obsDisplay->showValues(measurementDisplayData(currentSet->isInsidePrivacyArea));
      }
      obsDisplay->service();
    }
    gps.handle();
    reportBluetooth();

    if (button.gotPressed()) { // after button was released, detect long press here
      log_i("Pass button released");
      const uint16_t distance = confirmPass(*currentSet);
      if (accessoryManager) accessoryManager->passConfirmed(nullptr, distance);
    }
    handleWirelessPress(*currentSet);

    // TODO: Add support for temperature reading from PGA460
#ifdef OBS_BMP280
    if (bmp280) temperature = bmp280->readTemperature();
#endif

    gps.handle();
  } // end measureInterval while

  currentSet->gpsRecord = gps.getCurrentGpsRecord();
  const bool isInsidePrivacyArea = gps.isInsidePrivacyArea();
  currentSet->isInsidePrivacyArea = isInsidePrivacyArea;
  if (currentSet->gpsRecord.getTow() == thisLoopTow) {
    copyCollectedSensorData(currentSet.get());
    log_d("NEW SET: TOW: %u GPSms: %u, SETms: %u, GPS UTC: %s, SET UTC: %s, innerLoops: %d, buffer: %d, write time %3ums, loop time: %4ums, measurements: %2d",
          currentSet->gpsRecord.getTow(), currentSet->gpsRecord.getCreatedAtMillisTicks(),
          currentSet->millis,
          TimeUtils::dateTimeToString(TimeUtils::gpsToUtc(currentSet->gpsRecord.getWeek(), currentSet->gpsRecord.getTow() / 1000)).c_str(),
          TimeUtils::dateTimeToString(currentSet->time).c_str(),
          loops, dataBuffer.size(), writer ? writer->getWriteTimeMillis() : 0,
          currentTimeMillis - startTimeMillis, lastMeasurements);
    dataBuffer.push(currentSet.release());
  } else {
    // If we lost time somewhere so GPS data is wrong!
    log_e("There is something wrong expected TOW: %d != gps tow: %d",
          thisLoopTow, currentSet->gpsRecord.getTow());
    if (datasetToConfirm == currentSet.get()) {
      datasetToConfirm = nullptr;
      minDistanceToConfirm = MAX_SENSOR_VALUE;
    }
  }

  // A privacy zone often ends a ride and power may be cut shortly afterwards.
  // Save pre-zone rows even if confirmation delayed them past zone entry.
  // Leave pending measurements alone and defer SD access while the button is held.
  static bool privacyFlushPending = false;
  const bool suppressingRows = isInsidePrivacyArea &&
      (config.privacyConfig & (AbsolutePrivacy | OverridePrivacy));

  // convert all data that does not wait for confirmation.
  while ((!dataBuffer.isEmpty() && dataBuffer.first() != datasetToConfirm) || dataBuffer.isFull()) {
    DataSet* dataset = dataBuffer.shift();
    writeDataset(confirmationSensorID, dataset);
    if (suppressingRows && !dataset->isInsidePrivacyArea) {
      privacyFlushPending = true;
    }
    // if we are about to delete the to be confirmed dataset, take care for this.
    if (datasetToConfirm == dataset) {
      datasetToConfirm = nullptr;
      minDistanceToConfirm = MAX_SENSOR_VALUE;
    }
    delete dataset;
  }

  static bool wasInsidePrivacyArea = false;
  if (suppressingRows && !wasInsidePrivacyArea) {
    privacyFlushPending = true;
  }
  wasInsidePrivacyArea = isInsidePrivacyArea;

  if (transmitConfirmedData || (privacyFlushPending && !button.read())) {
    privacyFlushPending = false;
    // so no confirmed sets might be lost
    if (writer) {
      writer->flush();
    }
    // there might be a confirmed value in the current set and also already a
    // new value to be confirmed flagged in the current set.
    // In this case the dataset is kept until we know if there are further
    // confirmed values in the set to be written.
    if (dataBuffer.isEmpty() || dataBuffer.first()->confirmedDistancesIndex.empty()) {
      log_d("Confirmed data flushed to sd.");
      transmitConfirmedData = false;
    }
  }
  log_d("Time in loop: %lums %d inner loops, %d measures, %s, TOW: %d",
        currentTimeMillis - startTimeMillis, loops, lastMeasurements,
        TimeUtils::timeToString().c_str(), thisLoopTow);
}

void copyCollectedSensorData(DataSet *set) {// Write the minimum values of the while-loop to a set
  for (uint8_t id = 0; id < NUMBER_OF_TOF_SENSORS; ++id) {
    set->sensorValues.push_back(sensorManager->reading(id).minDistance);
  }
  set->measurements = sensorManager->lastReadingCount;
  memcpy(&(set->readDurationsRightInMicroseconds),
         &(sensorManager->reading(0).echoDurationMicroseconds), set->measurements * sizeof(int32_t));
  memcpy(&(set->readDurationsLeftInMicroseconds),
         &(sensorManager->reading(1).echoDurationMicroseconds), set->measurements * sizeof(int32_t));
  memcpy(&(set->startOffsetMilliseconds),
         &(sensorManager->startOffsetMilliseconds), set->measurements * sizeof(uint16_t));
}

uint8_t batteryPercentage() {
  uint8_t result = 0;
  if (voltageMeter) {
    result = voltageMeter->readPercentage();
  }
  return result;
}

static bool isSpiffsErased() {
  const esp_partition_t *partition = esp_partition_find_first(
      ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "spiffs");
  if (!partition) return false;

  uint8_t block[256];
  for (size_t offset = 0; offset < partition->size; offset += sizeof(block)) {
    const size_t length = std::min(sizeof(block), static_cast<size_t>(partition->size) - offset);
    if (esp_partition_read(partition, offset, block, length) != ESP_OK) return false;
    for (size_t i = 0; i < length; ++i) {
      if (block[i] != 0xff) return false;
    }
  }
  return true;
}

bool loadConfig(ObsConfig &cfg) {
  bool isNew = false;

  if (!SPIFFS.begin(false) && !(isSpiffsErased() && SPIFFS.format() && SPIFFS.begin(false))) {
    log_e("An Error has occurred while mounting SPIFFS");
    obsDisplay->startupIcon(5, ObsIcons::error, "Config error - reboot");
    while (true) {
      obsDisplay->service();
      delay(1000);
    }
  }

  SPI.begin(18, 19, 23, 5);
  SPI.setDataMode(SPI_MODE0);
  if (ObsSD::mount() && SD.exists("/obs.json")) {
    obsDisplay->startupIcon(5, ObsIcons::sd, "Init from SD.");
    log_i("Configuration init from SD.");
    delay(1000);
    File f = SD.open("/obs.json");
    if (cfg.loadConfig(f)) {
      cfg.saveConfig();
      obsDisplay->startupIcon(5, ObsIcons::ok, "done.");
    } else {
      obsDisplay->startupIcon(5, ObsIcons::error, "format error.");
    }
    f.close();
    SD.remove("/obs.json");
    delay(5000);
    isNew = true;
  } else {
    log_d("No configuration init from SD.");
  }

  log_i("Load cfg");
  if (!cfg.loadConfig()) {
    obsDisplay->startupIcon(5, ObsIcons::warn, "Config...RESET");
    isNew = true;
    cfg.saveConfig(); // save the new config - next boot will allow obs mode
  }

  cfg.printConfig();

  // TODO: Select Profile missing here or below!
  // Copy data to static view on cfg!
  cfg.fill(config);

  // Setup display, this is not the right place ;)
  if (config.displayConfig & DisplayInvert) {
    obsDisplay->invert();
  } else {
    obsDisplay->normalDisplay();
  }
  if (config.displayConfig & DisplayFlip) {
    obsDisplay->flipScreen();
  }

  delay(333); // Added for user experience
  return isNew;
}
