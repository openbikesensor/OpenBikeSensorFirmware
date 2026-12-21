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

#include "VoltageMeter.h"
#include <esp_adc/adc_cali_scheme.h>
#include "globals.h"

/* Class to encapsulate voltage readings and smoothing thereof.
 * Still the values are not as accurate as expected, and it is not
 * clear if this is a error in the code or limitation of the ESP.
 * I read() 3.96V for 4.02V on my cheep voltage meter.
 *
 * We might add features like a trend (charging/discharging) and
 * possibly guess percentage later. We also need a "alert" threshold
 * where we just save all end exit.
 */
VoltageMeter::VoltageMeter(uint8_t batteryPin) : mBatteryPin(batteryPin) {
  log_i("Initializing VoltageMeter.");
  const adc_cali_line_fitting_config_t config = {
    .unit_id = ADC_UNIT_1,
    .atten = ADC_ATTEN_DB_12,
    .bitwidth = ADC_BITWIDTH_12,
    .default_vref = REF_VOLTAGE_MILLI_VOLT,
  };
  ESP_ERROR_CHECK_WITHOUT_ABORT(adc_cali_create_scheme_line_fitting(&config, &mCalibration));

  // Use Arduino's shared ADC driver, also used to detect the board variant.
  lastSmoothedReading = analogRead(mBatteryPin);
  for (int i = 0; i < MINIMUM_SAMPLES; i++) {
    readSmoothed();
    yield();
  }
  log_i("VoltageMeter initialized got %03.2fV.", read());
}

VoltageMeter::~VoltageMeter() {
  if (mCalibration) adc_cali_delete_scheme_line_fitting(mCalibration);
}

bool VoltageMeter::isWarningLevel() {
  return hasReadings() && (read() < VoltageMeter::BATTERY_WARNING_LEVEL);
}

bool VoltageMeter::hasReadings() {
  return read() > VoltageMeter::BATTERY_NO_READ_LEVEL;
}

double VoltageMeter::read() {
  int millivolts = 0;
  if (mCalibration) {
    ESP_ERROR_CHECK_WITHOUT_ABORT(adc_cali_raw_to_voltage(mCalibration, readSmoothed(), &millivolts));
  }
  return millivolts * 3.0 / 2000.0; // OBS PCB voltage divider
}

int8_t VoltageMeter::readPercentage() {
  if (!hasReadings()) {
    return -1;
  }
  auto voltage = read();
  int8_t percentage;
  if (voltage > 4.13) {
    percentage = 100;
  } else if (voltage > 3.67) { // 100% - 50%
    percentage = 108.696 * voltage - 348.914;
  } else if (voltage > 3.49) { //  50% - 25%
    percentage = 138.889 * voltage - 459.723;
  } else if (voltage > 3.12) { //  25% -  0%
    percentage = 67.568 * voltage - 210.812;
  } else {
    percentage = 0;
  }
  log_v("VoltageMeter: %.2fV %d%%", voltage, percentage);
  return percentage;
}

int VoltageMeter::readSmoothed() {
  lastSmoothedReading =
    (lastSmoothedReading * (SAMPLES_DIVIDE - 1) + analogRead(mBatteryPin)) / SAMPLES_DIVIDE;
  return lastSmoothedReading;
}
