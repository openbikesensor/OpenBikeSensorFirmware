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

// Based on https://lastminuteengineers.com/esp32-ota-web-updater-arduino-ide/
// The information provided on the LastMinuteEngineers.com may be used, copied,
// remix, transform, build upon the material and distributed for any purposes
// only if provided appropriate credit to the author and link to the original article.

#ifndef OBS_CONFIG_SERVER_H
#define OBS_CONFIG_SERVER_H


#include <Arduino.h>
#include <mutex>
#include <WiFi.h>
#include <ESPmDNS.h>
#include "bluetooth/AccessoryStore.h"
#include "utils/configHttp.h"

#include "config.h"
#include "globals.h"
#include "gps.h"

void startServer(ObsConfig *pConfig);
bool configServerWasConnectedViaHttp();
void uploadTracks(obshttp::Response *res = nullptr);
enum class PowerAction { None, Server, Road, Off, PairShutter, PairRemote };
PowerAction configServerHandle();
/** Outcome of the pairing that preceded this start of the server. */
void setPairingResult(PairingResult result);

void processCertificateAction();
void processServerTransfer();
// Share device state between the Arduino loop and the native server task.
std::mutex &configServerMutex();
bool toggleCertificateDisplay();


#endif
