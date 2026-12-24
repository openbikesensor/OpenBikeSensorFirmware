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

#include "displays.h"
#include <Wire.h>

#include "fonts/logos.h"

DisplayDevice::DisplayDevice(ObsVariant variant) {
  mFlipped = variant != ObsVariant::Pro21;
  if (variant == ObsVariant::Pro21) {
    static U8G2_ST7567_JLX12864_F_4W_HW_SPI lcd(U8G2_R0, 12, 27, 4);
    m_display = &lcd;
  } else {
    if (variant == ObsVariant::Classic) {
      Wire.beginTransmission(0x3c);
      mStartupAck = Wire.endTransmission() == 0;
      if (!mStartupAck) log_w("Display not found");
    }
    static U8G2_SSD1306_128X64_NONAME_F_HW_I2C oled(U8G2_R0, U8X8_PIN_NONE);
    m_display = &oled;
  }
  m_display->begin();
  m_display->setFlipMode(mFlipped);
  m_display->setContrast(variant == ObsVariant::Pro21 ? 112 : 74);
  m_display->setFontPosTop();
  m_display->setFontMode(1);
  m_display->setDrawColor(WHITE);
  m_display->updateDisplay();
}

void DisplayDevice::showNumConfirmed() {
  String val = String(confirmedMeasurements);
  if (confirmedMeasurements <= 9) {
    val = "0" + val;
  }
  this->prepareTextOnGrid(2, 4, val, MEDIUM_FONT);
  this->prepareTextOnGrid(3, 5, "conf");
}

void DisplayDevice::showNumButtonPressed() {
  String val = String(numButtonReleased);
  if (numButtonReleased <= 9) {
    val = "0" + val;
  }
  this->prepareTextOnGrid(0, 4, val, MEDIUM_FONT);
  this->prepareTextOnGrid(1, 5, "press");
}

void DisplayDevice::displaySimple(uint16_t value) {
  if (value == MAX_SENSOR_VALUE) {
    this->prepareTextOnGrid(0, 0,
                            "", HUGE_FONT, -7, 0);
  } else {
    this->prepareTextOnGrid(0, 0,
                            ObsUtils::to3DigitString(value), HUGE_FONT, -7, 0);
  }
  this->prepareTextOnGrid(3, 2, "cm", MEDIUM_FONT, -7, -5);
}

void DisplayDevice::showValues(
  uint16_t sensor1MinDistance, const char* sensor1Location, uint16_t sensor1RawDistance,
  uint16_t sensor2MinDistance, const char* sensor2Location, uint16_t sensor2RawDistance, uint16_t sensor2Distance,
  uint16_t minDistanceToConfirm,  int16_t batteryPercentage,
  float temperature, int lastMeasurements, boolean insidePrivacyArea,
  double speed, uint8_t satellites) {

  handleHighlight();

  uint16_t value1 = sensor1MinDistance;
  if (minDistanceToConfirm != MAX_SENSOR_VALUE) {
    value1 = minDistanceToConfirm;
  }
  if (config.displayConfig & DisplaySimple) {
    displaySimple(value1);
  } else {
    if (config.displayConfig & DisplayLeft) {
      String loc1 = sensor1Location;
      if (insidePrivacyArea) {
        loc1 = "(" + loc1 + ")";
      }
      this->prepareTextOnGrid(0, 0, loc1);
      if (value1 == MAX_SENSOR_VALUE) {
        this->prepareTextOnGrid(0, 1, "---", LARGE_FONT);
      } else {
        this->prepareTextOnGrid(0, 1,
                                ObsUtils::to3DigitString(value1), LARGE_FONT);
      }
    }
    // Show sensor2, when DisplayRight is configured
    if (config.displayConfig & DisplayRight) {
      uint16_t value2 = sensor2Distance;
      String loc2 = sensor2Location;
      this->prepareTextOnGrid(3, 0, loc2);
      if (value2 == MAX_SENSOR_VALUE || value2 == 0) {
        this->prepareTextOnGrid(2, 1, "---", LARGE_FONT, 5, 0);
      } else {
        this->prepareTextOnGrid(2, 1,
                                ObsUtils::to3DigitString(value2), LARGE_FONT, 5, 0);
      }
    }
  } // NOT SIMPLE
  if (config.displayConfig & DisplayDistanceDetail) {
    const int bufSize = 64;
    char buffer[bufSize];
// #ifdef NERD_SENSOR_DISTANCE
    snprintf(buffer, bufSize - 1, "%03d|%02d|%03d", sensor1RawDistance,
             lastMeasurements, sensor2RawDistance);
// #endif
#ifdef NERD_HEAP
    snprintf(buffer, bufSize - 1, "%03d|%02d|%uk", sensor1RawDistance,
             lastMeasurements, ESP.getFreeHeap() / 1024);
#endif
#ifdef NERD_VOLT
    snprintf(buffer, bufSize - 1, "%03d|%02d|%3.2fV", sensor1RawDistance,
             lastMeasurements, voltageMeter->read());
#endif
#ifdef NERD_GPS
    snprintf(buffer, bufSize - 1, "%02ds|%s|%03u",
             satellites,
             gps.getHdopAsString().c_str(), gps.getLastNoiseLevel() );
#endif
    this->prepareTextOnGrid(0, 4, buffer, MEDIUM_FONT);
  } else if (config.displayConfig & DisplayNumConfirmed) {
    showNumButtonPressed();
    showNumConfirmed();
  } else {
    // Show GPS info, when DisplaySatellites is configured
    if (config.displayConfig & DisplaySatellites) {
      showGPS(satellites);
    }

    // Show velocity, when DisplayVelocity is configured
    if (config.displayConfig & DisplayVelocity) {
      showSpeed(speed);
    }
  }
  if (batteryPercentage >= -1) {
    showBatterieValue(batteryPercentage);
  }
  if (!(config.displayConfig & DisplaySimple) && isfinite(temperature)) {
    showTemperatureValue(static_cast<int16_t>(temperature));
  }

  m_display->updateDisplay();

}

void DisplayDevice::showGPS(uint8_t sats) {
  String val = String(sats);
  if (sats <= 9) {
    val = "0" + val;
  }
  this->prepareTextOnGrid(2, 4, val, MEDIUM_FONT);
  this->prepareTextOnGrid(3, 5, "sats");
}

void DisplayDevice::showBatterieValue(int16_t input_val){

    uint8_t x_offset_batterie_logo = 65;
    uint8_t y_offset_batterie_logo = 2;
    int8_t xlocation = 2;

     if ((config.displayConfig & DisplaySimple)){
       x_offset_batterie_logo += 32;
       xlocation += 1;
     }

     if(input_val >= 0){
       String val = String(input_val);
      //showLogo(true);
      this->showTextOnGrid(xlocation, 0, val + "%", TINY_FONT, 6, 0);

       if(input_val > 90){
         cleanBattery(x_offset_batterie_logo, y_offset_batterie_logo);
         m_display->drawXBM(x_offset_batterie_logo, y_offset_batterie_logo, 8, 9, BatterieLogo1);
       }else if (input_val > 70)
       {
         cleanBattery(x_offset_batterie_logo, y_offset_batterie_logo);
         m_display->drawXBM(x_offset_batterie_logo, y_offset_batterie_logo, 8, 9, BatterieLogo2);
       }else if (input_val> 50)
       {
         cleanBattery(x_offset_batterie_logo, y_offset_batterie_logo);
         m_display->drawXBM(x_offset_batterie_logo, y_offset_batterie_logo, 8, 9, BatterieLogo3);
       }else if (input_val > 30)
       {
         cleanBattery(x_offset_batterie_logo, y_offset_batterie_logo);
         m_display->drawXBM(x_offset_batterie_logo, y_offset_batterie_logo, 8, 9, BatterieLogo4);
       }else if (input_val >10)
       {
         cleanBattery(x_offset_batterie_logo, y_offset_batterie_logo);
         m_display->drawXBM(x_offset_batterie_logo, y_offset_batterie_logo, 8, 9, BatterieLogo5);
       }else
       {
         cleanBattery(x_offset_batterie_logo, y_offset_batterie_logo);
         m_display->drawXBM(x_offset_batterie_logo, y_offset_batterie_logo, 8, 9, BatterieLogo6);
       }

		}
	}

void DisplayDevice::showTemperatureValue(int16_t input_val){
    uint8_t x_offset_temp_logo = 30;
    uint8_t y_offset_temp_logo = 2;
    cleanTemperatur(x_offset_temp_logo,y_offset_temp_logo);
    m_display->drawXBM(x_offset_temp_logo, y_offset_temp_logo, 8, 9, TempLogo);
    String val = String(input_val);
    this->showTextOnGrid(1, 0, val + "°C", TINY_FONT);
}

void DisplayDevice::showSpeed(double velocity) {
  const int bufSize = 4;
  char buffer[bufSize];
  if (velocity >= 0) {
    snprintf(buffer, bufSize - 1, "%02d", (int) velocity);
  } else {
    snprintf(buffer, bufSize - 1, "--");
  }
  this->prepareTextOnGrid(0, 4, buffer, MEDIUM_FONT);
  this->prepareTextOnGrid(1, 5, "km/h");
}

uint8_t DisplayDevice::currentLine() const {
  return mCurrentLine;
}

uint8_t DisplayDevice::newLine() {
  if (mCurrentLine >= 5) {
    scrollUp();
  }
  return ++mCurrentLine;
}

uint8_t DisplayDevice::scrollUp() {
  for (uint8_t i = 0; i < 5; i++) {
    prepareTextOnGrid(2, i, obsDisplay->get_gridTextofCell(2, i + 1));
  }
  m_display->updateDisplay();
  return mCurrentLine--;
}

uint8_t DisplayDevice::startLine() {
  return mCurrentLine = 0;
}

void DisplayDevice::highlight(uint32_t highlightTimeMillis) {
  mHighlightTill = millis() + highlightTimeMillis;
  if (!mHighlighted) {
    setInversion(!mInverted);
    mHighlighted = true;
  }
}

void DisplayDevice::handleHighlight() {
  if (mHighlighted && mHighlightTill < millis()) {
    setInversion(mInverted);
    mHighlighted = false;
  }
}
