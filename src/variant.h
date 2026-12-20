/*
 * Copyright (C) 2019-2023 OpenBikeSensor Contributors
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

#ifndef VARIANT_H
#define VARIANT_H


#include <stdint.h>

enum class ObsVariant { Classic, Pro21, Pro22Or23 };

struct PgaPins {
  uint8_t clock;
  uint8_t mosi;
  uint8_t miso;
};

ObsVariant detectObsVariant();
ObsVariant obsVariant();
const char* obsVariantName();
bool isObsPro();
PgaPins pgaPins(uint8_t channel, ObsVariant variant);

// General settings
#define NUMBER_OF_TOF_SENSORS 2
#define MAX_SENSOR_VALUE 999
#define MAX_NUMBER_MEASUREMENTS_PER_INTERVAL 30 //  is 1000/SENSOR_QUIET_PERIOD_AFTER_START_MICRO_SEC/2
#define MEDIAN_DISTANCE_MEASURES 3

#define MIN_DISTANCE_MEASURED_CM 2
constexpr int CLASSIC_MAX_DISTANCE_CM = 320;
constexpr int PRO_MAX_DISTANCE_CM = 600;

#define MICRO_SEC_TO_CM_DIVIDER 58 // sound speed 340M/S, 2 times back and forward
#define MIN_DURATION_MICRO_SEC (MIN_DISTANCE_MEASURED_CM * MICRO_SEC_TO_CM_DIVIDER)
constexpr int CLASSIC_MAX_DURATION_US = CLASSIC_MAX_DISTANCE_CM * MICRO_SEC_TO_CM_DIVIDER;

int maxMeasurementDurationUs();

#endif
