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

#include <configServer.h>
#include <OpenBikeSensorFirmware.h>
#include <uploader.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <DNSServer.h>
#include "SPIFFS.h"
#include "Firmware.h"
#include "utils/timeutils.h"
#include "utils/sdCard.h"
#include "configSerial.h"
#include "displayPreview.h"
#include "variant.h"
#include <WiFi.h>
#include <esp_wifi.h>
#include <ff.h>
#include <esp_arduino_version.h>
#include <mbedtls/md.h>
#include <mbedtls/base64.h>
#include <cstdlib>
#include <mbedtls/x509_crt.h>
#include <array>
#include <memory>
#include <new>
#include <type_traits>

#include <esp_https_server.h>
#include <lwip/sockets.h>
#include <esp_chip_info.h>
#include <esp_event.h>
#include <esp_heap_caps.h>
#include <esp_idf_version.h>
#include <mbedtls/platform_util.h>
#include "utils/httpAssets.h"
#include "utils/obsClient.h"
#include "utils/gpsCapture.h"
#include "utils/httpsSpiffsStorage.h"
#include "utils/httpsValidity.h"

using obshttp::Request;
using obshttp::Response;

static const char *const HTML_ENTITY_FAILED_CROSS = "&#x274C;";
static const char *const HTML_ENTITY_OK_MARK = "&#x2705;";
static const char *const HTML_ENTITY_WASTEBASKET = "&#x1f5d1;";
static const size_t HTTP_UPLOAD_BUFLEN = 1024;

static ObsConfig *theObsConfig;
static uint8_t nativeKey[2048];
static uint8_t nativeCert[2048];
static size_t nativeCertLength;
static std::mutex serverStateMutex;
static bool nativeHttpsReady;
static bool httpOptIn;
static const IPAddress obsApAddress(172, 20, 0, 1);
enum class CertificateAction { None, Renew, Replace, Format };
static CertificateAction pendingAction;
static PowerAction pendingPower;
static bool recoveryOffered;
static bool recoveryArmed;
static httpd_handle_t secureServer, plainServer;
static constexpr auto internalHeap = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
// Boot low-water marks, sampled once per listener start. The first TLS
// handshake is usually the PIN challenge, before the first API request.
static size_t preHttpsMinimum;
static size_t firstTlsMinimum;
static size_t listenerFreeBytes;
// One socket, owned by the HTTPS server task. Reset on each TLS handshake.
static constexpr unsigned maxHttpsRequests = 4;
static unsigned httpsRequests;
static size_t tlsFreeBytes;
static void sampleTlsHeap(esp_https_server_user_cb_arg_t *event) {
  if (event->user_cb_state == HTTPD_SSL_USER_CB_SESS_CREATE) {
    httpsRequests = 0;
    if (firstTlsMinimum == SIZE_MAX) firstTlsMinimum = heap_caps_get_minimum_free_size(internalHeap);
    tlsFreeBytes = heap_caps_get_free_size(internalHeap);
  }
}
struct FirmwareDownload {
  String url;
  bool unsafe;
  bool flashApp;
};
static FirmwareDownload pendingFirmwareDownload;
static String firmwareDownloadStatus;
static bool firmwareDownloadFailed;
static String OBS_ID;
static String OBS_ID_SHORT;
static std::unique_ptr<DNSServer> dnsServer;
static ObsImprov *obsImprov = nullptr;
static bool alpPending;

// TODO
//  - Fix CSS Style for mobile && desktop
//  - a vs. button
//  - back navigation after save
static const char* const header =
  "<!DOCTYPE html>\n"
  "<html lang='en'><head><meta charset='utf-8'/><title>{title}</title><meta name='viewport' content='width=device-width,initial-scale=1.0' />"
// STYLE
    "<style>"
    "#file-input,input, button {width:100%;height:44px;border-radius:4px;margin:10px auto;font-size:15px;}"
    ".small {height:12px;width:12px;margin:2px}"
    "input, button, a.back {background:#f1f1f1;border:0;padding:0;text-align:center;}"
    "body {background:#3498db;font-family:'Open Sans',sans-serif;font-size:12px;color:#777}"
    "#file-input {padding:0 5px;border:1px solid #ddd;line-height:44px;text-align:left;display:block;cursor:pointer}"
    "#bar,#prgbar {background-color:#f1f1f1;border-radius:10px}"
    "#bar {background-color:#3498db;width:0%;height:10px}"
    "form {background:#fff;max-width:258px;margin:75px auto;padding:30px;border-radius:5px;text-align:center}"
    ".btn {background:#3498db;color:#fff;cursor:pointer}"
    "h1,h2, h3 {padding:0;margin:0;}"
    "h3 {padding:10px 0;margin-top:10px;margin-bottom:10px;border-top:3px solid #3498db;border-bottom:3px solid #3498db;}"
    "h1 a {color:#777}"
    "h2 {margin-top:5px}"
    "hr { border-top:1px solid #CCC;margin-left:10px;margin-right:10px;}"
    ".deletePrivacyArea, a.back {color: black; text-decoration: none; font-size: x-large;}"
    ".deletePrivacyArea:hover {color: red;}"
    "a.previous {text-decoration: none; display: inline-block; padding: 8px 16px;background-color: #f1f1f1; color: black;border-radius: 50%; font-family: 'Open Sans', sans-serif; font-size: 18px}"
    "a.previous:hover {background-color: #ddd; color: black;}"
    "ul.directory-listing {list-style: none; text-align: left; padding: 0; margin: 0; line-height: 1.5;}"
    "li.directory a {text-decoration: none; font-weight: bold;}"
    "li.file a {text-decoration: none;}"
    "</style>"

  "<link rel='icon' href='data:;base64,iVBORw0KGgo=' />"
  "<script>"
  "window.onload = function() {"
  "  if (window.location.pathname == '/') {"
  "    document.querySelectorAll('.previous')[0].style.display = 'none';"
  "  } else {"
  "    document.querySelectorAll('.previous')[0].style.display = '';"
  "  }"
  "}"
  "</script></head><body>"
  ""
  "<form action='{action}' method='POST'>"
  "<h1><a href='/legacy/'>OpenBikeSensor</a></h1>"
  "<h2>{subtitle}</h2>"
  "<p>Firmware version: {version}</p>"
  "<a href=\"javascript:history.back()\" class='previous'>&#8249;</a>";

static const char* const footer = "</form></body></html>";

// #########################################
// Upload form
// #########################################

static const char* const xhrUpload =
  "</form><form id='upload-form' action='{method}' method='POST' enctype='multipart/form-data'>"
  "<input type='file' name='upload' id='file' accept='{accept}'>"
  "<label id='file-input' for='file'>Choose file...</label>"
  "<input id='btn' type='submit' class=btn value='Upload'>"
  "<br><br>"
  "<div id='prg'></div>"
  "<br><div id='prgbar'><div id='bar'></div></div><br>"
  "<script>"
  ""
  "function hide(x) { x.style.display = 'none'; }"
  "function show(x) { x.style.display = 'block'; }"
  ""
  "hide(document.getElementById('file'));"
  "hide(document.getElementById('prgbar'));"
  "hide(document.getElementById('prg'));"
  ""
  "const form = document.getElementById('upload-form');"
  "const fileInput = document.getElementById('file');"
  "const fileLabel = document.getElementById('file-input');"
  "const button = document.getElementById('btn');"
  "const status = document.getElementById('prg');"
  "fileInput.addEventListener('change', function() {"
  "fileLabel.textContent = fileInput.files.length ? fileInput.files[0].name : 'Choose file...';"
  "});"
  "form.addEventListener('submit', function(e){"
  "e.preventDefault();"
  "if (!fileInput.files.length) { alert('No file chosen'); return; }"
  ""
  "hide(fileLabel);"
  "hide(button);"
  "show(document.getElementById('prgbar'));"
  "show(status);"
  "const bar = document.getElementById('bar');"
  "bar.style.width = '0%';"
  "status.textContent = 'Uploading file...';"
  ""
  "const xhr = new XMLHttpRequest();"
  "xhr.open(form.method, form.action, true);"
  "function failed(message) {"
  "status.textContent = message;"
  "show(fileLabel);"
  "show(button);"
  "}"
  "xhr.onload = function() {"
  "if (xhr.status === 200) status.textContent = xhr.responseText;"
  "else failed('Upload failed (HTTP ' + xhr.status + '): ' + xhr.responseText);"
  "};"
  "let uploaded = false;"
  "xhr.onerror = function() {"
  "failed(uploaded ? 'Connection lost while waiting for the result. Check the sensor before retrying.'"
  " : 'Connection lost during upload. Reconnect to the sensor and try again.');"
  "};"
  "xhr.upload.addEventListener('load', function() {"
  "uploaded = true;"
  "bar.style.width = '100%';"
  "status.textContent = 'File sent. Waiting for the sensor to process it...';"
  "});"
  "xhr.upload.addEventListener('progress', function(evt) {"
  "if (evt.lengthComputable) {"
  "const percent = Math.floor((evt.loaded * 100) / evt.total);"
  "status.textContent = 'Upload progress: ' + percent + '%';"
  "bar.style.width = percent + '%';"
  "}"
  "}, false);"
  "xhr.send(new FormData(form));"
  "});"
  ""
  "</script>";

// #########################################
// Navigation
// #########################################

static const char* const navigationIndex =
  "<a class=btn href='/'>Open new interface</a>"
  "<input type=button onclick=\"window.location.href='/upload'\" class=btn value='Upload Tracks'>"
  "<h3>Settings</h3>"
  "<input type=button onclick=\"window.location.href='/settings/general'\" class=btn value='General'>"
  "<input type=button onclick=\"window.location.href='/settings/privacy'\" class=btn value='Privacy Zones'>"
  "<input type=button onclick=\"window.location.href='/settings/wifi'\" class=btn value='Wifi'>"
  "<input type=button onclick=\"window.location.href='/settings/backup'\" class=btn value='Backup &amp; Restore'>"
  "<input type=button onclick=\"window.location.href='/settings/security'\" class=btn value='Security'>"
  "<h3>Maintenance</h3>"
  "<input type=button onclick=\"window.location.href='/updatesd'\" class=btn value='Update Firmware'>"
  "<input type=button onclick=\"window.location.href='/updateFlash'\" class=btn value='Update Flash App'>"
  "<input type=button onclick=\"window.location.href='/sd'\" class=btn value='Show SD Card Contents'>"
  "<input type=button onclick=\"window.location.href='/about'\" class=btn value='About'>"
  "<input type=button onclick=\"window.location.href='/delete'\" class=btn value='Delete'>"
  "<input type=button onclick=\"window.location.href='/reboot'\" class=btn value='Reboot'>";

static const char* const httpsRedirect =
  "<h3>HTTPS</h3>"
  "Tap the OBS button to view the SHA-256 fingerprint. Compare all four lines with the "
  "certificate in your browser before trusting it. Sign in as obs with the PIN displayed on the OBS."
  "<input type=button onclick=\"window.location.href='https://{host}'\" class=btn value='Goto https'>"
  "<input type=button onclick=\"window.location.href='/cert'\" class=btn value='Download Cert'>"
  "<hr/>If you are in a local network under your control with no risk of hostile external access, "
  "you can enable unencrypted access."
  "<input type='submit' name='http' id='http' class=btn value='Enable unencrypted access' />";

// #########################################
// Development
// #########################################

static const char* const development =
  "<h3>Development</h3>"
  "<input type=button onclick=\"window.location.href='/settings/development'\" class=btn value='Development'>";

// #########################################
// Reboot
// #########################################

static const char* const rebootIndex =
  "<h3>Device reboots now.</h3>";

static const char* const gpsColdIndex =
  "<h3>GPS cold start</h3>";

// #########################################
// Wifi
// #########################################

static const char* const wifiSettingsIndexPostfix =
  "<input type='submit' class='btn' value='Save'>"
;


static const char* const backupIndex =
  "<p>This backups and restores the device configuration incl. the Basic Config, Privacy Zones and Wifi Settings.</p>"
  "<h3>Backup</h3>"
  "<input type='button' onclick=\"window.location.href='/settings/backup.json'\" class=btn value='Download' />"
  "<h3>Restore</h3>";

static const char* const updateSdIndex =
  "<p>{description}</p>\n"
  "<h3>From Github (preferred)</h3>\n"
  "List also pre-releases<br><input type='checkbox' id='preReleases' onchange='selectFirmware()'>\n"
  "Ignore TLS Errors (see documentation)<br><input type='checkbox' id='ignoreSSL' onchange='selectFirmware()'>\n"
  "<script>\n"
  "let availableReleases;\n"
  "async function updateFirmwareList() {\n"
  "    (await fetch('{releaseApiUrl}')).json().then(res => {\n"
  "        availableReleases = res;\n"
  "        selectFirmware();\n"
  "    })\n"
  "}\n"
  "function selectFirmware() {\n"
  "   const displayPreReleases = (document.getElementById('preReleases').checked == true);\n"
  "   const ignoreSSL = (document.getElementById('ignoreSSL').checked == true);\n"
  "   url = \"\";\n"
  "   version = \"\";\n"
  "   availableReleases.filter(r => displayPreReleases || !r.prerelease).forEach(release => {\n"
  "           release.assets.filter(asset => asset.name.endsWith(\"flash.bin\") "
  "{firmwareFilter}"
  "           ).forEach(\n"
  "                asset => {\n"
  "                  if (!url) {\n"
  "                   version = release.name;\n"
  "                   url = asset.browser_download_url;\n"
  "                  }\n"
  "               }\n"
  "           )\n"
  "        }\n"
  "   )\n"
  "   if (url) {\n"
  "     document.getElementById('version').value = \"Update to \" + version;\n"
  "     document.getElementById('version').disabled = false;\n"
  "     document.getElementById('downloadUrl').value = url;\n"
  "     document.getElementById('directlink').href = url;\n"
  "   } else {\n"
  "     document.getElementById('version').value = \"No version found\";\n"
  "     document.getElementById('version').disabled = true;\n"
  "     document.getElementById('downloadUrl').value = \"\";\n"
  "     document.getElementById('directlink').href = \"\";\n"
  "   }\n"
  "   if (ignoreSSL) {\n"
  "    document.getElementById('unsafe').value = \"1\";\n"
  "   } else {\n"
  "    document.getElementById('unsafe').value = \"0\";\n"
  "   }\n"
  "}\n"
  "updateFirmwareList();\n"
  "</script>\n"
  "<input type='hidden' name='downloadUrl' id='downloadUrl' value=''/>\n"
  "<input type='hidden' name='unsafe' id='unsafe' value='0'/>\n"
  "<input type='submit' name='version' id='version' class=btn value='Update' />\n"
  "<script>"
  "const updateButton = document.getElementById('version');"
  "updateButton.form.addEventListener('submit', function() {"
  "  updateButton.value = 'Starting download...';"
  "  updateButton.disabled = true;"
  "});"
  "window.addEventListener('pageshow', function(event) {"
  "  if (event.persisted && availableReleases) selectFirmware();"
  "});"
  "</script>"
  "If the upgrade via the button above does not work<br/><a id=\"directlink\" href=\"\">download firmware.bin</a><br/> and upload manually below.\n"
  "<h3>File Upload</h3>";

// #########################################
// Config
// #########################################

static const char* const configIndex =
  "<h3>Sensor</h3>"
  "Offset Sensor Left<input name='offsetS1' placeholder='Offset Sensor Left' value='{offset1}'>"
  "<hr>"
  "Offset Sensor Right<input name='offsetS2' placeholder='Offset Sensor Right' value='{offset2}'>"
  "<hr>"
  "Swap Sensors (Left &#8660; Right)<input type='checkbox' name='displaySwapSensors' {displaySwapSensors}>"
  ""
  "<h3>Generic Display</h3>"
  "Invert<br>(black &#8660; white)<input type='checkbox' name='displayInvert' {displayInvert}>"
  "<hr>"
  "Flip<br>(upside down &#8661;)<input type='checkbox' name='displayFlip' {displayFlip}>"
  ""
  "<h3>Measurement Display</h3>"
  "Confirmation Time Window<br>(time in seconds to confirm until a new measurement starts)<input name='confirmationTimeWindow' placeholder='Seconds' value='{confirmationTimeWindow}'>"
  "<hr>"
  "Simple Mode<br>(all measurement display options below are ignored)<input type='checkbox' name='displaySimple' {displaySimple}>"
  "<hr>"
  "Show Left Measurement<input type='checkbox' name='displayLeft' {displayLeft}>"
  "<hr>"
  "Show Right Measurement<input type='checkbox' name='displayRight' {displayRight}>"
  "<hr>"
  "Show Satellites<input type='checkbox' name='displayGPS' {displayGPS}>"
  "<hr>"
  "Show Velocity<input type='checkbox' name='displayVELO' {displayVELO}>"
  "<hr>"
  "Show Confirmation Stats<input type='checkbox' name='displayNumConfirmed' {displayNumConfirmed}>"
  "<hr>"
  "Show raw details for distance sensors <input type='checkbox' name='displayDistanceDetail' {displayDistanceDetail}>"
  "<small>Displays raw, unfiltered distance sensor reading in cm (L=left/R=right) "
  "and reading-cycles per second (F) in the form <code>LLL|FF|RRR</code> in the 2nd display line.</small>"
  "<h3>Privacy Options</h3>"
  "<label for='absolutePrivacy'>Dont record at all in privacy areas</label>"
  "<input type='radio' id='absolutePrivacy' name='privacyOptions' value='absolutePrivacy' {absolutePrivacy}>"
  "<hr>"
  "<label for='noPosition'>Dont record position in privacy areas</label>"
  "<input type='radio' id='noPosition' name='privacyOptions' value='noPosition' {noPosition}>"
  "<hr>"
  "<label for='noPrivacy'>Record even in privacy areas</label>"
  "<input type='radio' id='noPrivacy' name='privacyOptions' value='noPrivacy' {noPrivacy}>"
  "<hr>"
  "Override Privacy when Pushing the Button<input type='checkbox' name='overridePrivacy' {overridePrivacy}>"
  "<h3>Upload User Data</h3>"
  "<input name='hostname' placeholder='API URL' value='{hostname}'>"
  "<hr>"
  "<input name='obsUserID' placeholder='API Key' value='{userId}' >"
  "<h3>Operation</h3>"
  "Enable Bluetooth <input type='checkbox' name='bluetooth' {bluetooth}>"
  "<input type=submit class=btn value=Save>";

static const char* const privacyIndexPostfix =
  "<input type='submit' class='btn' value='Save'>"
  "<hr>"
  "Location: <div id='gps'>{gps}</div> <a href='javascript:window.location.reload()'>&#8635;</a>"
  "<input type='submit' name='addCurrent' id='addCurrent' class=btn value='Add current location' />"
  "<script>"
  "async function updateLocation() {"
  "  if (document.readyState == 'complete') {"
  "    const gps = await fetch('/gps').then(res => res.text());"
  "    document.getElementById('gps').innerHTML = gps;"
  "  }"
  "  setTimeout(updateLocation, 1000);"
  "}"
  "setTimeout(updateLocation, 1000);"
  "</script>"
  ;

static const char* const deleteIndex =
  "<h3>Flash</h3>"
  "<p>Flash stores ssl certificate and configuration.</p>"
  "<label for='flash'>Format flash</label>"
  "<input type='checkbox' id='flash' name='flash' "
  "onchange=\"document.getElementById('flashCert').checked = document.getElementById('flashConfig').checked = document.getElementById('flash').checked;\">"
  "<label for='flashCert'>Delete all TLS keys, create a new certificate and restart. Verify the new fingerprint before updating saved trust.</label>"
  // Link https://support.mozilla.org/en-US/kb/Certificate-contains-the-same-serial-number-as-another-certificate ?
  "<input type='checkbox' id='flashCert' name='flashCert'>"
  "<label for='flashConfig'>Delete configuration, default settings will be used at the next start,"
  " consider storing a <a href='/settings/backup.json'>Backup</a> 1st.</label>"
  "<input type='checkbox' id='flashConfig' name='flashConfig'>"
  "<h3>Memory</h3>"
  "<label for='config'>Clear current configuration, wifi connection will stay.</label>"
  "<input type='checkbox' id='config' name='config'>"
  "<h3>SD Card</h3>"
  "<label for='sdcard'>Delete OBS related content (aid_ini.ubx, tracknumber.txt, current_14d.*, "
  "*.obsdata.csv, sdflash/*, trash/*, uploaded/*). The files are just removed from to filesystem "
  "part of the data might be still read from the card. Be patient.</label>"
  "<input type='checkbox' id='sdcard' name='sdcard'>"
  "<input type='submit' class='btn' value='Delete' onclick=\"return confirm('Are you sure?')\" />";

static const char* const settingsSecurityIndex =
  "<h3>HTTPS certificate</h3>"
  "<p>Tap the OBS button and compare all four SHA-256 lines with your browser before trusting "
  "a new certificate. Remove the old trust entry after replacement.</p>"
  "<label for='renewCert'>Generate a new P-256 certificate and restart. Keep legacy RSA for rollback.</label>"
  "<input type='checkbox' id='renewCert' name='renewCert'>"
  "<h3>Http</h3>"
  "<label for='pin'>Wish pin for http access, the pin will still be displayed on"
  " the OBS display. Pin must consist out of 3-8 numeric digits.</label>"
  "<input name='pin' type='number' value='{pin}' maxlength='8'>"
//  "<label for='httpAccess'>Allow full access via http. Do this only in networks you"
//  " have control over. All data send or retrieved from the OBS can be intercepted"
//  " from within your network as well as everybody in this network has full access to"
//  " your OBS. The setting wil be reset if you change the WiFi settings.</label>"
//  "<input type='checkbox' id='httpAccess' name='httpAccess' />"
  "<input type=submit class=btn value='Save'>"
//  "<h3>OBS SSL Cert</h3>"
//  "<label for='flashCert'>Delete all TLS keys, create a new certificate and restart. Verify the new fingerprint before updating saved trust.</label>"
//  "<input type=button onclick=\"window.location.href='/settings/deleteSslCert'\" class=btn value='Renew SSL Cert'>"
//  "<h3>CA Cert Management</h3>"
//  "For outgoing https connections the OBS has to trust different authorities (CA). "
//  "The OBS can not hold all well known authorities like your browser does "
//  "here you can add or remove the CAs your OBS trusts, usually you do not need "
//  "to modify this. You can not remove CAs trusted by the OBS by default, but "
//  "you can add additional CAs to trust here."
//  "{caList}";
;

// #########################################
static String getParameter(const std::vector<std::pair<String,String>> &params, const String& name, const String&  def = "") {
  for (const auto& param : params) {
    if (param.first == name) {
      return param.second;
    }
  }
  return def;
}


static String getParameter(Request *req, const String& name, const String&  def = "") {
  return req->query(name, def);
}

// Two live TLS sessions leave little contiguous heap. Avoid copying the
// complete page for each placeholder, especially on the Classic.
static void replaceHtml(String &body, const String &key, const String &value) {
  body.replace(key, ObsUtils::encodeForXmlAttribute(value));
}

static void handleNotFound(Request * req, Response * res);
static void handleIndex(Request * req, Response * res);
static void handleAbout(Request * req, Response * res);
static void handleReboot(Request * req, Response * res);
static void handleColdStartGPS(Request * req, Response * res);
static void handleFactoryResetGPS(Request *, Response * res);
static void handleBackup(Request * req, Response * res);
static void handleBackupDownload(Request * req, Response * res);
template<bool jsonReply> static void handleBackupRestore(Request * req, Response * res);
static void handleWifi(Request * req, Response * res);
static void handleWifiDeleteAction(Request * req, Response * res);
static void handleWifiSave(Request * req, Response * res);
static void handleConfig(Request * req, Response * res);
static void handleConfigSave(Request * req, Response * res);
static void handleFirmwareUpdateSd(Request * req, Response * res);
static void queueFirmwareDownload(Request *, Response *, bool flashApp, bool json = false);
static void handleFirmwareUpdateSdAction(Request * req, Response * res);
static void handleFirmwareUpdateSdUrlAction(Request * req, Response * res);
static void handleFirmwareDownloadStatus(Request *, Response * res);
static void handleFlashUpdate(Request * req, Response * res);
static void handleFlashFileUpdateAction(Request * req, Response * res);
static void handleFlashUpdateUrlAction(Request * req, Response * res);
#ifdef DEVELOP
static void handleDev(Request * req, Response * res);
static void handleDevAction(Request * req, Response * res);
#endif
static void handlePrivacyAction(Request * req, Response * res);
static void handleGps(Request * req, Response * res);
static void handleUpload(Request * req, Response * res);
static void handlePrivacy(Request *req, Response *res);
static void handlePrivacyDeleteAction(Request *req, Response *res);
static void handleSd(Request *req, Response *res);
static void handleDeleteFiles(Request *req, Response *res);
static void handleDelete(Request *req, Response *res);
template<bool jsonReply> static void handleDeleteAction(Request *req, Response *res);
static void handleDownloadCert(Request *req, Response * res);
static void handleSettingSecurity(Request *, Response * res);
static void handleSettingSecurityAction(Request * req, Response * res);

static void handleHttpsRedirect(Request *req, Response *res);
static void handleHttpAction(Request *req, Response *res);

bool configServerWasConnectedViaHttpFlag = false;
bool wifiNetworkIsTrusted = false;

static void tryWiFiConnect();
static uint16_t countFilesInRoot();
static String ensureSdIsAvailable();
static bool moveToUploaded(const String &fileName);

String getIp() {
  if (WiFi.status() != WL_CONNECTED) {
    return WiFi.softAPIP().toString();
  } else {
    return WiFi.localIP().toString();
  }
}

static String activeFingerprint;
static bool showingFingerprint;
static uint32_t fingerprintSince;

void updateDisplay(DisplayDevice * const display, String action = "") {
  showingFingerprint = false;
  if (action.isEmpty()) {
    display->showTextOnGrid(0, 0, "Ver.:");
    display->showTextOnGrid(1, 0, OBSVersion);

    if (WiFi.status() == WL_CONNECTED) {
      display->showTextOnGrid(0, 1, "SSID:");
      display->showTextOnGrid(1, 1, WiFi.SSID());
      display->showTextOnGrid(0, 2, "IP:");
      display->showTextOnGrid(1, 2, WiFi.localIP().toString());
    } else if (WiFiGenericClass::getMode() == WIFI_MODE_AP || WiFiGenericClass::getMode() == WIFI_MODE_APSTA) {
      // OK??
      display->showTextOnGrid(0, 1, "AP: " + WiFi.softAPSSID());
      display->showTextOnGrid(0, 2, "IP:");
      display->showTextOnGrid(1, 2, WiFi.softAPIP().toString());
      display->showTextOnGrid(0, 3, "Pass:");
      display->showTextOnGrid(1, 3, "12345678");
    } else {
      display->showTextOnGrid(0, 1, "wifi issue");
      display->showTextOnGrid(0, 2, WiFi.softAPIP().toString());
      display->showTextOnGrid(0, 3, "AP: " + WiFi.softAPSSID());
      display->showTextOnGrid(0, 4, "PW: 12345678");
      log_w("Unexpected wifi mode %d ", WiFiGenericClass::getMode());
    }
  } else {
    display->showTextOnGrid(0, 0,
                               theObsConfig->getProperty<String>(ObsConfig::PROPERTY_OBS_NAME));
    display->showTextOnGrid(0, 1, "IP:");
    display->showTextOnGrid(1, 1, getIp());
    display->showTextOnGrid(1, 2, "");
    display->showTextOnGrid(0, 2, action);
    display->showTextOnGrid(0, 3, "");
    display->showTextOnGrid(1, 3, "");
  }
}


static void showNetworkDetails() {
  obsDisplay->clear();
  updateDisplay(obsDisplay);
  obsDisplay->showTextOnGrid(0, 5, "Tap: TLS fingerprint");
}

bool toggleCertificateDisplay() {
  if (activeFingerprint.length() != 64) return false;
  if (showingFingerprint) {
    showNetworkDetails();
  } else {
    obsDisplay->clear();
    obsDisplay->showTextOnGrid(0, 0, "TLS SHA-256");
    for (unsigned row = 0; row < 4; ++row) {
      const String line = activeFingerprint.substring(row * 16, (row + 1) * 16);
      obsDisplay->showTextOnGrid(0, row + 1, line);
      log_i("TLS fingerprint %u/4 %s", row + 1, line.c_str());
    }
    obsDisplay->showTextOnGrid(0, 5, "Tap: network");
    showingFingerprint = true;
    fingerprintSince = millis();
  }
  return true;
}

using obshttp::Body;
static constexpr Body form{Body::Form, 8192};

struct Route {
  const char *path;
  httpd_method_t method;
  void (*handle)(Request *, Response *);
  Body body = {Body::None, 0};
};

static const char *sdCardTypeName() {
  switch (SD.cardType()) {
    case CARD_NONE: return "NONE";
    case CARD_MMC: return "MMC";
    case CARD_SD: return "SD";
    case CARD_SDHC: return "SDHC";
    default: return "UNKNOWN";
  }
}
static String appVersion(const esp_partition_t *partition);
static String wifiModeAsString();
static String wifiSatusAsString();
static String chipId() {
  // Preserve the byte order and formatting used by /about.
  const uint64_t mac = ESP.getEfuseMac();
  String id = String(uint32_t(mac), HEX) + String(uint32_t(mac >> 32), HEX);
  id.toUpperCase();
  return id;
}

static void certificateDetails(JsonObject info);
#include "configApi.inc"

// Keep legacy bookmarks safe to open. Only a submitted form may change state.
static void confirmAction(Response *res, const char *path, const String &question,
                          const String &index = "");
static bool confirmed(Request *req, Response *res) {
  if (getParameter(req->fields, "confirm") == "yes") return true;
  res->error(400);
  return false;
}

static const Route routes[] = {
  {"/api/v1/status", HTTP_GET, api::status},
  {"/api/v1/update/status", HTTP_GET, api::update},
  {"/api/v1/sensors", HTTP_GET, api::sensors},
  {"/api/v1/selftest", HTTP_GET, api::selfTest},
  {"/api/v1/selftest/frame", HTTP_GET, api::displayFrame},
  {"/api/v1/selftest/display", HTTP_POST, api::testDisplay},
  {"/api/v1/display/preview", HTTP_GET, api::displayPreview},
  {"/api/v1/selftest/sd", HTTP_POST, api::testSd},
  {"/api/v1/wifi/scan", HTTP_POST, api::scan},
  {"/api/v1/device", HTTP_GET, api::diagnostics},
  {"/api/v1/settings", HTTP_GET, api::settings},
  {"/api/v1/gps", HTTP_GET, api::receiver},
  {"/api/v1/gps/restart", HTTP_POST, [](Request *, Response *r) {
    if (gps.softResetGps()) api::ok(r); else api::fail(r, "receiver", 503);
  }},
  {"/api/v1/gps/cold", HTTP_POST, [](Request *, Response *r) {
    if (gps.coldStartGps()) api::ok(r); else api::fail(r, "receiver", 503);
  }},
  {"/api/v1/gps/statistics", HTTP_POST, [](Request *, Response *r) {
    gps.pollStatistics();
    api::ok(r);
  }},
  {"/api/v1/gps/capture/start", HTTP_POST, [](Request *q, Response *r) {
    const String seconds = getParameter(q->fields, "seconds", "60");
    const bool visible = seconds == "visible";
    if (!visible && !api::number(seconds, 1, 300)) return api::fail(r, "invalid");
    if (gpsCapture.start(visible ? 0 : seconds.toInt())) api::ok(r); else api::fail(r, "memory", 503);
  }, form},
  {"/api/v1/gps/capture", HTTP_GET, [](Request *, Response *r) {
    if (!gpsCapture.active()) return api::fail(r, "stopped", 409);
    r->setHeader("Content-Type", "application/octet-stream");
    gpsCapture.drain(*r);
  }},
  {"/api/v1/gps/capture/stop", HTTP_POST, [](Request *, Response *r) {
    gpsCapture.stop();
    api::ok(r);
  }},
  {"/api/v1/gps/factory", HTTP_POST, [](Request *, Response *r) {
    if (gps.factoryReset()) api::ok(r); else api::fail(r, "receiver", 503);
  }},
  {"/api/v1/power", HTTP_POST, [](Request *q, Response *r) {
    if (q->fields.size() != 1) return api::fail(r, "invalid");
    const String mode = getParameter(q->fields, "mode");
    if (mode == "server") pendingPower = PowerAction::Server;
    else if (mode == "road") pendingPower = PowerAction::Road;
    else if (mode == "off" && obsVariant() == ObsVariant::Pro21) pendingPower = PowerAction::Off;
    else return api::fail(r, "invalid");
    // The main loop takes over once dispatch has finished the response and released the lock.
    nativeHttpsReady = false;
    r->setStatusCode(202);
    api::ok(r);
  }, {Body::Form, 32}},
  {"/api/v1/reboot", HTTP_POST, [](Request *, Response *r) {
    r->setStatusCode(202);
    api::ok(r);
    r->finalize();
    delay(1000);
    ESP.restart();
  }},
  {"/api/v1/certificate/renew", HTTP_POST, [](Request *, Response *r) {
    pendingAction = CertificateAction::Renew;
    r->setStatusCode(202);
    api::ok(r);
  }},
  {"/api/v1/update/firmware", HTTP_POST, [](Request *q, Response *r) {
    queueFirmwareDownload(q, r, false, true);
  }, form},
  {"/api/v1/update/flash", HTTP_POST, [](Request *q, Response *r) {
    queueFirmwareDownload(q, r, true, true);
  }, form},
  {"/api/v1/tracks/counts", HTTP_GET, api::trackCounts},
  {"/api/v1/portal/check", HTTP_POST, [](Request *, Response *r) { api::queuePortal(r); }},
  {"/api/v1/portal/result", HTTP_GET, api::portalStatus},
  {"/api/v1/tracks", HTTP_GET, [](Request *q, Response *r) { api::files(q, r, true); }},
  {"/api/v1/files", HTTP_GET, [](Request *q, Response *r) { api::files(q, r, false); }},
  {"/api/v1/tracks/upload", HTTP_POST, [](Request *q, Response *r) { api::fileAction(q, r, true); }, form},
  {"/api/v1/files/action", HTTP_POST, [](Request *q, Response *r) { api::fileAction(q, r, false); }, form},
  {"/api/v1/settings/restore", HTTP_POST, handleBackupRestore<true>, {Body::Multipart, 16384}},
  {"/api/v1/settings/reset", HTTP_POST, handleDeleteAction<true>, form},
  {"/api/v1/settings/portal", HTTP_POST, [](Request *q, Response *r) { api::save(q, r, "portal"); }, form},
  {"/api/v1/settings/wifi", HTTP_POST, [](Request *q, Response *r) { api::save(q, r, "wifi"); }, form},
  {"/api/v1/settings/bike", HTTP_POST, [](Request *q, Response *r) { api::save(q, r, "bike"); }, form},
  {"/api/v1/settings/privacy", HTTP_POST, [](Request *q, Response *r) { api::save(q, r, "privacy"); }, form},
  {"/api/v1/settings/zone", HTTP_POST, [](Request *q, Response *r) { api::save(q, r, "zone"); }, form},
  {"/api/v1/settings/display", HTTP_POST, [](Request *q, Response *r) { api::save(q, r, "display"); }, form},
  {"/api/v1/settings/bluetooth", HTTP_POST, [](Request *q, Response *r) { api::save(q, r, "bluetooth"); }, form},
  {"/api/v1/settings/security", HTTP_POST, [](Request *q, Response *r) { api::save(q, r, "security"); }, form},
  {"/legacy/", HTTP_GET, handleIndex},
  {"/about", HTTP_GET, handleAbout},
  {"/reboot", HTTP_GET, [](Request *, Response *r) {
    confirmAction(r, "/reboot", "Reboot the OBS?");
  }},
  {"/reboot", HTTP_POST, handleReboot, form},
  {"/cold", HTTP_GET, [](Request *, Response *r) {
    confirmAction(r, "/cold", "Cold-start the GPS receiver?");
  }},
  {"/cold", HTTP_POST, handleColdStartGPS, form},
  {"/gps/factory", HTTP_POST, handleFactoryResetGPS, {Body::None, 0}},
  {"/settings/backup", HTTP_GET, handleBackup},
  {"/settings/backup.json", HTTP_GET, handleBackupDownload},
  {"/settings/restore", HTTP_POST, handleBackupRestore<false>, {Body::Multipart, 16384}},
  {"/settings/wifi", HTTP_GET, handleWifi},
  {"/settings/wifi/action", HTTP_POST, handleWifiSave, form},
  {"/settings/wifi/delete", HTTP_GET, [](Request *q, Response *r) {
    const String index = q->query("erase", "");
    if (!api::number(index, 0, theObsConfig->getNumberOfWifiConfigs() - 1)) return api::fail(r, "invalid");
    confirmAction(r, "/settings/wifi/delete", "Delete WiFi network #" + String(index.toInt() + 1) + "?", index);
  }},
  {"/settings/wifi/delete", HTTP_POST, handleWifiDeleteAction, form},
  {"/settings/general", HTTP_GET, handleConfig},
  {"/settings/general/action", HTTP_POST, handleConfigSave, form},
  {"/updateFlash", HTTP_GET, handleFlashUpdate},
  {"/updateFlash", HTTP_POST, handleFlashFileUpdateAction, {Body::Multipart, Firmware::FLASH_APP_PARTITION_SIZE}},
  {"/updateFlashUrl", HTTP_POST, handleFlashUpdateUrlAction, form},
  {"/updatesd", HTTP_GET, handleFirmwareUpdateSd},
  {"/updatesd", HTTP_POST, handleFirmwareUpdateSdAction, {Body::Multipart, Firmware::APP_PARTITION_SIZE}},
  {"/updateSdUrl", HTTP_POST, handleFirmwareUpdateSdUrlAction, form},
  {"/updateStatus", HTTP_GET, handleFirmwareDownloadStatus},
  {"/delete", HTTP_GET, handleDelete},
  {"/delete", HTTP_POST, handleDeleteAction<false>, form},
  {"/privacy_action", HTTP_POST, handlePrivacyAction, form},
  {"/gps", HTTP_GET, handleGps},
  {"/upload", HTTP_GET, [](Request *, Response *r) {
    confirmAction(r, "/upload", "Upload all new tracks to the configured portal?");
  }},
  {"/upload", HTTP_POST, handleUpload, form},
  {"/settings/privacy", HTTP_GET, handlePrivacy},
  {"/privacy_delete", HTTP_GET, [](Request *q, Response *r) {
    const String index = q->query("erase", "");
    if (!api::number(index, 0, theObsConfig->getNumberOfPrivacyAreas(0) - 1)) return api::fail(r, "invalid");
    confirmAction(r, "/privacy_delete", "Delete privacy zone #" + String(index.toInt() + 1) + "?", index);
  }},
  {"/privacy_delete", HTTP_POST, handlePrivacyDeleteAction, form},
  {"/sd", HTTP_GET, handleSd},
  {"/deleteFiles", HTTP_POST, handleDeleteFiles, form},
  {"/cert", HTTP_GET, handleDownloadCert},
  {"/settings/security", HTTP_GET, handleSettingSecurity},
  {"/settings/security", HTTP_POST, handleSettingSecurityAction, form},
};

static void createNativeHttpsServer();


bool configServerWasConnectedViaHttp() {
  return configServerWasConnectedViaHttpFlag;
}

void touchConfigServerHttp() {
  configServerWasConnectedViaHttpFlag = true;
}

String createPage(const String& content, const String& additionalContent = "") {
  configServerWasConnectedViaHttpFlag = true;
  String result;
  const size_t size = strlen(header) + content.length() + additionalContent.length() + strlen(footer);
  if (!result.reserve(size + 128)) return {};
  result += header;
  result += content;
  result += additionalContent;
  result += footer;

  return result;
}

static void replaceDefault(String &html, const String& subTitle, const String& action = "#") {
  configServerWasConnectedViaHttpFlag = true;
  replaceHtml(html, "{title}",OBS_ID_SHORT + " - " + subTitle);
  replaceHtml(html, "{version}", OBSVersion);
  replaceHtml(html, "{subtitle}", subTitle);
  replaceHtml(html, "{action}", action);
  obsDisplay->clear();
  updateDisplay(obsDisplay, "Menu: " + subTitle);
}

static String pageHeader(const String &title) {
  String html(header);
  replaceDefault(html, title);
  return html;
}

static void sendPlainText(Response * res, const String& data) {
  res->setHeader("Content-Type", "text/plain");
  res->send(data.c_str(), data.length());
}

static void sendHtml(Response * res, const String& data) {
  res->setHeader("Content-Type", "text/html");
  res->send(data.c_str(), data.length());
}

static void sendHtml(Response * res, const char * data) {
  res->setHeader("Content-Type", "text/html");
  res->send(data, strlen(data));
}

static void sendRedirect(Response * res, const String& location) {
  res->setHeader("Location", location.c_str());
  res->setStatusCode(302);
  res->finalize();
}

static void handleNotFound(Request * req, Response * res) {

  // Set the response status
  res->setStatusCode(404);

  res->setHeader("Content-Type", "text/html");
  res->print(pageHeader("Not Found"));
  res->println("<h3>404 Not Found</h3><p>The requested resource was not found on this server.</p>");
  res->println("<input type=button onclick=\"window.location.href='/legacy/'\" class='btn' value='Home' />");
  res->print(footer);
}

static void handleConfigSerial(bool ready) {
  static ConfigSerial configSerial;
  if (!configSerial.poll(Serial, *obsImprov, ready)) return;
  JsonDocument data;
  api::selfTestValues(data);
  String line;
  serializeJson(data, line);
  if (!data.overflowed() && line.length() == measureJson(data)) {
    Serial.printf("OBS SELFTEST %s\n", line.c_str());
  }
}

// Keep the UART on the main task. The ESP32 logger bypasses Serial's lock
// and can split frames if another task is writing to the same port.
static void pollServerStartup() {
  gps.handle();
  sensorManager->pollDistancesAlternating();
  button.handle();
  handleConfigSerial(true);
  delay(5);
}

static bool CreateWifiSoftAP(bool starting = false) {
  bool softAccOK;
  // disconnect(bool wifioff = true, bool eraseap = true) 
  // in the hopes of fixing an occasional issue when ap is not connectable any more after fw upgrade
  // https://forum.openbikesensor.org/t/verbindung-zum-obs-wlan-schlaegt-fehl-falsches-passwort/2353/9
  WiFi.disconnect(true, true); 
  log_i("Initialize SoftAP");
  String apName = OBS_ID;
  String APPassword = "12345678";

  // without this sometimes during firmware upgrades when upgrading esp-idf
  // the wifi SoftAP will not accept clients
  esp_wifi_restore();

  softAccOK  =  WiFi.softAP(apName.c_str(), APPassword.c_str(), 1, 0, 2);

  // Allow the AP interface to come up. During provisioning we are already
  // inside the parser, so never re-enter it from the error path.
  const auto start = millis();
  while (millis() - start < 2000) {
    if (starting) pollServerStartup();
    else delay(10);
  }
  /* Soft AP network parameters */
  IPAddress apIP = obsApAddress;
  IPAddress netMsk(255, 255, 255, 0);

  WiFi.softAPsetHostname(WiFi.getHostname());
  softAccOK = softAccOK && WiFi.softAPConfig(apIP, apIP, netMsk);
  WiFi.softAPsetHostname(WiFi.getHostname());
  if (softAccOK) {
    dnsServer = std::make_unique<DNSServer>();
    dnsServer->start(53, String(WiFi.getHostname()) + ".local", apIP);
    log_i("AP successful IP: %s", apIP.toString().c_str());
  } else {
    log_e("Soft AP Error. Name: %s Pass: %s", apName.c_str(), APPassword.c_str());
  }
  updateDisplay(obsDisplay);
  return softAccOK;
}

/* Actions to be taken when we get internet. */
static void wifiConnectedActions() {
  // Prefer low latency over battery life while serving configuration requests.
  ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_set_ps(WIFI_PS_NONE));
  log_i("Connected to %s, IP: %s",
        WiFi.SSID().c_str(), WiFi.localIP().toString().c_str());
  updateDisplay(obsDisplay);
  if (MDNS.begin(WiFi.getHostname())) {
    log_i("MDNS responder started");
  } else {
    log_e("Error setting up MDNS responder!");
  }
  // SNTP can take minutes. Neither Improv nor a stored TLS identity needs
  // to wait for it. ALP downloads do need a valid clock for TLS.
  TimeUtils::setClockByNtp(WiFi.gatewayIP().toString().c_str());
  alpPending = true;

  String ssid = WiFi.SSID();
  int configs = theObsConfig->getNumberOfWifiConfigs();
  for (int i = 0; i < configs; i++) {
    auto wifiConfig = theObsConfig->getWifiConfig(i);
    if (ssid == wifiConfig.ssid) {
      wifiNetworkIsTrusted = wifiConfig.trusted;
      break;
    }
  }
}

static std::string improvCallbackGetDeviceUrl() {
  if (WiFi.status() != WL_CONNECTED) return {};
  const IPAddress ip = WiFi.localIP();
  if (!uint32_t(ip) || uint32_t(ip) == UINT32_MAX) return {};
  return std::string("https://") + ip.toString().c_str() + "/";
}

static bool initWifi(const std::string &ssid, const std::string &password) {
  const String name(ssid.c_str());
  const String key(password.c_str());
  if (name.length() != ssid.size() || key.length() != password.size() ||
      !api::validWifiCredentials(name, key)) return false;

  obsDisplay->clear();
  obsDisplay->showTextOnGrid(0, 1, "SSID:");
  obsDisplay->showTextOnGrid(1, 1, name);
  obsDisplay->showTextOnGrid(0, 2, "Connecting (IMPROV)...");
  httpOptIn = wifiNetworkIsTrusted = false;
  // mDNS retains netif pointers across WiFi events. Stop its task before
  // switching modes destroys the old interface, then bind to the new one.
  MDNS.end();
  if (dnsServer) {
    dnsServer->stop();
    dnsServer.reset();
  }

  // Force a fresh association even when only the password changed.
  const bool reconnect = WiFi.getAutoReconnect();
  WiFi.setAutoReconnect(false);
  bool connected = false;
  if (WiFi.mode(WIFI_MODE_NULL) && WiFi.STA.begin() && WiFi.STA.connect(name.c_str(), key.c_str())) {
    const auto start = millis();
    while (millis() - start < 10000) {
      if (!improvCallbackGetDeviceUrl().empty() && WiFi.SSID() == name) {
        connected = true;
        break;
      }
      delay(50);
    }
  }
  if (connected && nativeHttpsReady && theObsConfig->saveVerifiedWifi(name, key)) {
    WiFi.setAutoReconnect(reconnect);
    wifiConnectedActions();
    return true;
  }

  if (CreateWifiSoftAP()) MDNS.begin(WiFi.getHostname());
  WiFi.setAutoReconnect(reconnect);
  obsDisplay->showTextOnGrid(0, 4, connected ? "Save failed." : "Connect failed.");
  return false;
}

static bool applyWifiHostname(const char *name) {
  // WiFi.setHostname supplies the default for future interfaces. Update
  // the live interface too, without disconnecting an active HTTPS client.
  if (!WiFi.setHostname(name)) return false;
  const auto mode = WiFi.getMode();
  if ((mode & WIFI_MODE_STA) && !WiFi.STA.setHostname(name)) return false;
  if ((mode & WIFI_MODE_AP) && !WiFi.softAPsetHostname(name)) return false;
  if (dnsServer && !dnsServer->start(53, String(name) + ".local", WiFi.softAPIP())) return false;
  return mdns_hostname_set(name) == ESP_OK;
}

static std::string improvHostname(const std::string &name) {
  const std::string previous = WiFi.getHostname();
  if (name.empty() || name == previous) return previous;
  const String value(name.c_str());
  if (value.length() != name.size()) return {};
  if (!applyWifiHostname(name.c_str()) || !theObsConfig->saveWifiHostname(value)) {
    if (!applyWifiHostname(previous.c_str())) log_e("Could not restore WiFi hostname");
    return {};
  }
  return name;
}

static void createImprovServer() {
  obsImprov = new ObsImprov(initWifi, [] {
    return nativeHttpsReady ? improvCallbackGetDeviceUrl() : std::string();
  }, improvHostname, &Serial);
  obsImprov->setDeviceInfo("OpenBikeSensor", OBSVersion,
                           obsVariantName(),
                           OBS_ID.c_str());
}

#if CONFIG_ESP_HTTPS_SERVER_EVENTS
static void logHttpsError(void *, esp_event_base_t, int32_t, void *eventData) {
  const auto &error = *static_cast<const esp_https_server_last_error_t *>(eventData);
  log_w("HTTPS TLS error: %s (%d), TLS code %d, free internal heap %u bytes, largest block %u bytes",
        esp_err_to_name(error.last_error), int(error.last_error), error.esp_tls_error_code,
        unsigned(heap_caps_get_free_size(internalHeap)), unsigned(heap_caps_get_largest_free_block(internalHeap)));
}
#endif

void startServer(ObsConfig *obsConfig) {
  theObsConfig = obsConfig;

  const uint64_t chipid_num = ESP.getEfuseMac();
  String esp_chipid = String((uint16_t)(chipid_num >> 32), HEX);
  esp_chipid += String((uint32_t)chipid_num, HEX);
  esp_chipid.toUpperCase();
  OBS_ID = "OpenBikeSensor-" + esp_chipid;
  OBS_ID_SHORT = "OBS-" + String((uint16_t)(ESP.getEfuseMac() >> 32), HEX);
  OBS_ID_SHORT.toUpperCase();

  obsDisplay->clear();
  obsDisplay->showTextOnGrid(0, 0, "Ver.:");
  obsDisplay->showTextOnGrid(1, 0, OBSVersion);

  obsDisplay->showTextOnGrid(0, 1, "SSID:");
  obsDisplay->showTextOnGrid(1, 1,
                             theObsConfig->getProperty<String>(ObsConfig::PROPERTY_WIFI_SSID));

  // We don't really need persistent wifi config from the ESP
  // - it will even potentially leave wifi credentials on ESPs.
  // additionally it can break softAP during ESP-Framework upgrades.
  // The main purpose seems to be to slightly speed up wifi 
  // config which is not so relevant for us.
  WiFi.persistent(false);
  const char *hostname = theObsConfig->getProperty<const char *>(ObsConfig::PROPERTY_WIFI_HOSTNAME);
  if (!WiFi.setHostname(hostname && ObsImprov::validHostname(hostname) ? hostname : "obs")) {
    log_e("Failed to set hostname");
  }

  createImprovServer();
  obsImprov->setStarting(true);
  handleConfigSerial(false);

  obsDisplay->showTextOnGrid(0, 3, "Start GPS...");
  gps.setStartupPoll([] {
    if (Serial.available()) handleConfigSerial(false);
  });
  gps.begin();
  gps.setStatisticsIntervalInSeconds(2);
  gps.setStartupPoll(nullptr);

  // A missing echo is itself a useful diagnostic. Allow a measurement
  // cycle but do not make readiness depend on a working sensor or Wi-Fi.
  const auto start = millis();
  while (!sensorManager->pollDistancesAlternating() && millis() - start < 250) {
    gps.handle();
    handleConfigSerial(false);
    delay(5);
  }
  pollServerStartup();
  tryWiFiConnect();
  pollServerStartup();

  if (WiFi.status() != WL_CONNECTED) {
    WiFi.mode(WIFI_MODE_NULL);
    CreateWifiSoftAP(true);
    touchConfigServerHttp(); // side effect do not allow track upload via button
    MDNS.begin(WiFi.getHostname());
  } else {
    wifiConnectedActions();
  }

#if CONFIG_ESP_HTTPS_SERVER_EVENTS
  ESP_ERROR_CHECK_WITHOUT_ABORT(
    esp_event_handler_register(ESP_HTTPS_SERVER_EVENT, HTTPS_SERVER_EVENT_ERROR, logHttpsError, nullptr));
#endif
  pollServerStartup();
  createNativeHttpsServer();
  obsImprov->setStarting(false);
}

static void tryWiFiConnect() {
  const int count = theObsConfig->getNumberOfWifiConfigs();
  if (!count) return;
  std::vector<WifiConfig> saved;
  for (int i = 0; i < count; ++i) saved.push_back(theObsConfig->getWifiConfig(i));

  // WiFiMulti.run blocks through the entire scan and association. Use
  // the same strongest-visible-network policy with cooperative waits.
  int found = WiFi.scanNetworks(true);
  while (found == WIFI_SCAN_RUNNING) {
    pollServerStartup();
    found = WiFi.scanComplete();
  }
  const WifiConfig *best = nullptr;
  int32_t strongest = INT32_MIN;
  int32_t channel = 0;
  std::array<uint8_t, 6> bssid{};
  for (int i = 0; i < found && i < 256; ++i) {
    const auto ssid = WiFi.SSID(i);
    const auto rssi = WiFi.RSSI(i);
    if (ssid.isEmpty() || rssi <= strongest) continue;
    for (const auto &network : saved) {
      if (network.ssid != ssid ||
          network.password.isEmpty() != (WiFi.encryptionType(i) == WIFI_AUTH_OPEN)) continue;
      best = &network;
      strongest = rssi;
      channel = WiFi.channel(i);
      memcpy(bssid.data(), WiFi.BSSID(i), bssid.size());
      break;
    }
  }
  WiFi.scanDelete();
  if (!best) return;

  WiFi.begin(best->ssid.c_str(), best->password.c_str(), channel, bssid.data());
  const auto start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 10000) {
    pollServerStartup();
  }
}

static void handleIndex(Request *, Response * res) {
// ###############################################################
// ### Index ###
// ###############################################################
  String html = createPage(navigationIndex);
  replaceDefault(html, "Navigation");
  sendHtml(res, html);
}

static String keyValue(const String& key, const String& value, const String& suffix = "") {
  return "<b>" + ObsUtils::encodeForXmlText(key) + ":</b> " + value + suffix + "<br />";
}

template <typename Number, std::enable_if_t<std::is_integral<Number>::value, int> = 0>
static String keyValue(const String& key, Number value, const String& suffix = "") {
  return keyValue(key, String(value), suffix);
}

static String appVersion(const esp_partition_t *partition) {
  esp_app_desc_t app_desc;
  esp_err_t ret = ESP_ERROR_CHECK_WITHOUT_ABORT(esp_ota_get_partition_description(partition, &app_desc));
  if (ret == ESP_OK) {
    char buffer[256];
    snprintf(buffer, sizeof(buffer),
             "App '%s', Version: '%s', IDF-Version: '%s', sha-256: %s, date: '%s', time: '%s'",
             app_desc.project_name, app_desc.version, app_desc.idf_ver,
             ObsUtils::sha256ToString(app_desc.app_elf_sha256).substring(0, 24).c_str(),
             app_desc.date, app_desc.time);
    return String(buffer);
  } else {
    return String("No app (") + String(esp_err_to_name(ret)) + String(")");
  }
}

static String wifiSatusAsString() {
  switch (WiFi.status()) {
    case WL_NO_SHIELD:
      return "No WiFi shield";
    case WL_IDLE_STATUS:
      return "Idle";
    case WL_NO_SSID_AVAIL:
      return "No SSID available";
    case WL_SCAN_COMPLETED:
      return "Scan completed";
    case WL_CONNECTED:
      return "Connected";
    case WL_CONNECT_FAILED:
      return "Connection failed";
    case WL_CONNECTION_LOST:
      return "Connection lost";
    case WL_DISCONNECTED:
      return "Disconnected";
    default:
      return "Unknown";
  }
}

static String wifiModeAsString() {
switch (WiFiClass::getMode()) {
    case WIFI_OFF:
      return "Off";
    case WIFI_STA:
      return "Station";
    case WIFI_AP:
      return "Access Point";
    case WIFI_AP_STA:
      return "Access Point and Station";
    default:
      return "Unknown";
  }
}

static String certificateTime(const mbedtls_x509_time &time) {
  char text[32];
  snprintf(text, sizeof(text), "%04d-%02d-%02d %02d:%02d:%02d UTC",
           time.year, time.mon, time.day, time.hour, time.min, time.sec);
  return String(text);
}

static bool currentUtc(HttpsUtc &now) {
  const time_t seconds = time(nullptr);
  struct tm utc{};
  if (!gmtime_r(&seconds, &utc)) return false;
  now = {utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday, utc.tm_hour, utc.tm_min, utc.tm_sec};
  return true;
}

static HttpsStoreResult generateIdentity(HttpsSpiffsStorage &storage, bool recovering) {
  // Wi-Fi supplies entropy. Station addresses change, so use the configured
  // fallback AP address in station mode and the live address in AP mode.
  const bool station = WiFi.status() == WL_CONNECTED;
  const IPAddress ip = station ? obsApAddress : WiFi.softAPIP();
  if ((!station && !(WiFi.getMode() & WIFI_MODE_AP)) || !uint32_t(ip)) return HttpsStoreResult::Invalid;
  const uint8_t address[] = {ip[0], ip[1], ip[2], ip[3]};
  HttpsUtc now{};
  HttpsValidity validity{};
  const bool clockSet = TimeUtils::systemTimeIsSet();
  if ((clockSet && !currentUtc(now)) ||
      !makeHttpsValidity(clockSet ? &now : nullptr, std::atoi(__DATE__ + 7), validity)) {
    return HttpsStoreResult::Invalid;
  }

  std::unique_ptr<obs_tls_ec_identity[]> buffers(new (std::nothrow) obs_tls_ec_identity[2]{});
  if (!buffers) return HttpsStoreResult::IoError;
  auto &pair = buffers[0];
  auto &scratch = buffers[1];
  HttpsStoreResult result = HttpsStoreResult::Invalid;
  if (obs_tls_generate_ec(&pair, validity.notBefore, validity.notAfter, address) == 0) {
    result = recovering ? recoverRetiredHttpsIdentity(storage, pair, scratch)
                        : commitHttpsIdentity(storage, pair, scratch);
  }
  obs_tls_clear_ec(&pair);
  obs_tls_clear_ec(&scratch);
  return result;
}

static HttpsUtc certificateUtc(const mbedtls_x509_time &t) {
  return {t.year, t.mon, t.day, t.hour, t.min, t.sec};
}

static const char *certificateStatus(const mbedtls_x509_crt &cert) {
  HttpsUtc now{};
  const bool clockSet = TimeUtils::systemTimeIsSet();
  if (clockSet && !currentUtc(now)) return "Clock unavailable";
  using Status = HttpsValidityStatus;
  switch (checkHttpsValidity(clockSet ? &now : nullptr, certificateUtc(cert.valid_from),
                             certificateUtc(cert.valid_to))) {
    case Status::UnknownTime: return "Clock not set";
    case Status::NotYetValid: return "Not yet valid";
    case Status::Valid: return "Valid";
    case Status::RenewSoon: return "Expires within 30 days";
    case Status::Expired: return "Expired";
    case Status::Invalid: return "Invalid dates";
  }
  return "Unknown";
}

static void certificateDetails(JsonObject info) {
  if (!nativeCertLength) {
    info["Status"] = "No certificate loaded";
    return;
  }
  info["Certificate SHA-256"] = activeFingerprint;
  mbedtls_x509_crt cert;
  mbedtls_x509_crt_init(&cert);
  if (mbedtls_x509_crt_parse_der_nocopy(&cert, nativeCert, nativeCertLength) == 0) {
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 1, 0)
    const auto keyType = mbedtls_pk_get_key_type(&cert.pk);
    const bool isEc = PSA_KEY_TYPE_IS_ECC(keyType);
    const char *keyName = isEc ? "EC" : (PSA_KEY_TYPE_IS_RSA(keyType) ? "RSA" : "Unknown");
#else
    const bool isEc = mbedtls_pk_can_do(&cert.pk, MBEDTLS_PK_ECKEY);
    const char *keyName = mbedtls_pk_get_name(&cert.pk);
#endif
    info["Public key"] = String(keyName) + " " + String(mbedtls_pk_get_bitlen(&cert.pk)) + " bits";
    info["Valid from"] = certificateTime(cert.valid_from);
    info["Valid until"] = certificateTime(cert.valid_to);
    if (isEc) info["Validity by device clock"] = certificateStatus(cert);
  } else {
    info["Status"] = "Certificate details unavailable";
  }
  mbedtls_x509_crt_free(&cert);
}

static void printCertificateInfo(Print *res) {
  JsonDocument info;
  certificateDetails(info.to<JsonObject>());
  res->print("<h3>HTTPS certificate</h3><div style='overflow-wrap:anywhere'>");
  for (JsonPair entry : info.as<JsonObject>()) {
    res->print(keyValue(entry.key().c_str(), entry.value().as<String>()));
  }
  res->print("</div>");
  if (nativeCertLength) res->print("<a href='/cert'>Download certificate</a>");
}

static void handleAbout(Request *req, Response *res) {
  // ESP-IDF discards request headers when the response starts.
  const String userAgent = req->header("user-agent");
  const String host = req->header("host");
  const String language = req->header("Accept-Language");
  res->setHeader("Content-Type", "text/html");
  res->print(pageHeader("About"));
  String page;
  gps.pollStatistics(); // takes ~100ms!

  res->print("<h3>ESP32</h3>");
  res->print(keyValue("Chip Model", ESP.getChipModel()));
  esp_chip_info_t chip;
  esp_chip_info(&chip);
  res->print(keyValue("Chip Revision", String("v") + chip.revision / 100 + "." + chip.revision % 100));
  res->print(keyValue("Heap size", ObsUtils::toScaledByteString(ESP.getHeapSize())));
  res->print(keyValue("Free heap", ObsUtils::toScaledByteString(ESP.getFreeHeap())));
  res->print(keyValue("Min. free heap", ObsUtils::toScaledByteString(ESP.getMinFreeHeap())));
  if (req->isOnListener(secureServer)) {
    res->print(keyValue("Listener free internal bytes", String(listenerFreeBytes)));
    res->print(keyValue("TLS session free internal bytes", String(tlsFreeBytes)));
    res->print(keyValue("Minimum internal bytes since boot", String(heap_caps_get_minimum_free_size(internalHeap))));
  }
  res->print(keyValue("Free internal bytes", String(heap_caps_get_free_size(internalHeap))));
  res->print(keyValue("Largest internal block", String(heap_caps_get_largest_free_block(internalHeap))));
  res->print(keyValue("Server stack low water (bytes)", String(uxTaskGetStackHighWaterMark(nullptr))));
  res->print(keyValue("Chip id", chipId()));
  res->print(keyValue("FlashApp Version", Firmware::getFlashAppVersion()));
  res->print(keyValue("IDF Version", esp_get_idf_version()));
  res->print(keyValue("Arduino Version", ESP_ARDUINO_VERSION_MAJOR + String(".") +
                                          ESP_ARDUINO_VERSION_MINOR + String(".") +
                                          ESP_ARDUINO_VERSION_PATCH));

  res->print(keyValue("App size", ObsUtils::toScaledByteString(ESP.getSketchSize())));
  res->print(keyValue("App space", ObsUtils::toScaledByteString(ESP.getFreeSketchSpace())));
  page += keyValue("App 'DEVELOP'",
#ifdef DEVELOP
    "true"
#else
    "false"
#endif
  );
#ifdef CONFIG_LOG_DEFAULT_LEVEL
  page += keyValue("Log default level", String(CONFIG_LOG_DEFAULT_LEVEL));
#endif
#ifdef CORE_DEBUG_LEVEL
  page += keyValue("Core debug level", String(CORE_DEBUG_LEVEL));
#endif
  res->print(page);
  page.clear();

  page += keyValue("Cores", ESP.getChipCores());
  page += keyValue("CPU frequency", ESP.getCpuFreqMHz(), "MHz");

  page += keyValue("SPIFFS size", ObsUtils::toScaledByteString(SPIFFS.totalBytes()));
  page += keyValue("SPIFFS used", ObsUtils::toScaledByteString(SPIFFS.usedBytes()));

  String files;
  auto dir = SPIFFS.open("/");
  auto file = dir.openNextFile();
  while(file) {
    files += "<br />";
    files += file.name();
    files += " ";
    files += ObsUtils::toScaledByteString(file.size());
    files += " ";
    files += TimeUtils::dateTimeToString(file.getLastWrite());
    file.close();
    file = dir.openNextFile();
  }
  dir.close();
  page += keyValue("SPIFFS files", files);
  page += keyValue("System date time",
                   TimeUtils::systemTimeIsSet() ? TimeUtils::dateTimeToString() : String("Clock not set"));
  page += keyValue("System millis", String(millis()));

  if (voltageMeter) {
    page += keyValue("Battery voltage", String(voltageMeter->read(), 2), "V");
  }
  res->print(page);
  page.clear();

  page += "<h3>App Partitions</h3>";
  const esp_partition_t *running = esp_ota_get_running_partition();
  page += keyValue("Current Partition", running->label);

  const esp_partition_t *ota0 = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0,
                                                         nullptr);
  page += keyValue("OTA-0 Partition", ota0->label);
  page += keyValue("OTA-0 Partition Size", ObsUtils::toScaledByteString(ota0->size));
  page += keyValue("OTA-0 App", appVersion(ota0));
  const esp_partition_t *ota1 = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1,
                                                         nullptr);
  page += keyValue("OTA-1 Partition", ota1->label);
  page += keyValue("OTA-1 Partition Size", ObsUtils::toScaledByteString(ota1->size));
  page += keyValue("OTA-1 App", appVersion(ota1));
  res->print(page);
  page.clear();

  page += "<h3>SD Card</h3>";
  page += keyValue("SD card size", ObsUtils::toScaledByteString(SD.cardSize()));

  page += keyValue("SD card type", sdCardTypeName());
  page += keyValue("SD fs size", ObsUtils::toScaledByteString(SD.totalBytes()));
  page += keyValue("SD fs used", ObsUtils::toScaledByteString(SD.usedBytes()));

  page += "<h3>TOF Sensors</h3>";
  page += keyValue("Left Sensor raw", sensorManager->getRawMedianDistance(LEFT_SENSOR_ID), "cm");
  page += keyValue("Left Sensor max duration", sensorManager->getMaxDurationUs(LEFT_SENSOR_ID), "&#xB5;s");
  page += keyValue("Left Sensor min duration", sensorManager->getMinDurationUs(LEFT_SENSOR_ID), "&#xB5;s");
  page += keyValue("Left Sensor last start delay", sensorManager->getLastDelayTillStartUs(LEFT_SENSOR_ID), "&#xB5;s");
  page += keyValue("Left Sensor signal errors", sensorManager->getNoSignalReadings(LEFT_SENSOR_ID));
  page += keyValue("Right Sensor raw", sensorManager->getRawMedianDistance(RIGHT_SENSOR_ID), "cm");
  page += keyValue("Right Sensor max duration", sensorManager->getMaxDurationUs(RIGHT_SENSOR_ID), "&#xB5;s");
  page += keyValue("Right Sensor min duration", sensorManager->getMinDurationUs(RIGHT_SENSOR_ID), "&#xB5;s");
  page += keyValue("Right Sensor last start delay", sensorManager->getLastDelayTillStartUs(RIGHT_SENSOR_ID), "&#xB5;s");
  page += keyValue("Right Sensor signal errors", sensorManager->getNoSignalReadings(RIGHT_SENSOR_ID));

  res->print(page);
  page.clear();
  page += "<h3>GPS</h3>";
  page += keyValue("GPS valid checksum", gps.getValidMessageCount());
  page += keyValue("GPS failed checksum", gps.getMessagesWithFailedCrcCount());
  page += keyValue("GPS receive buffer overflows", gps.getRxOverflowCount());
  page += keyValue("GPS unexpected chars", gps.getUnexpectedCharReceivedCount());
  page += keyValue("GPS hdop", gps.getCurrentGpsRecord().getHdopString());
  page += keyValue("GPS fix", String(gps.getCurrentGpsRecord().getFixStatus(), 16));
  page += keyValue("GPS fix flags", String(gps.getCurrentGpsRecord().getFixStatusFlags(), 16));
  page += keyValue("GPS satellites", gps.getValidSatellites());
  page += keyValue("GPS uptime", gps.getUptime(), "ms");
  page += keyValue("GPS noise level", gps.getLastNoiseLevel());
  page += keyValue("GPS Antenna Gain", gps.getLastAntennaGain());
  page += keyValue("GPS Jamming Level", gps.getLastJamInd());
  page += keyValue("GPS baud rate", gps.configuredBaudRate());
  page += keyValue("UART readback", gps.getBaudRate());
  page += keyValue("GPS ALP bytes", gps.getNumberOfAlpBytesSent());
  if (gps.is_neo6()) {
    page += keyValue("Backup at startup", gps.getStartupBackupSummary());
  }
  page += keyValue("GPS messages", gps.getMessagesHtml());

  page += "<h3>Display / Button</h3>";

  page += keyValue("Hardware", obsVariantName());
  page += keyValue("Button State", button.read());
  if (obsVariant() != ObsVariant::Pro21) {
    page += keyValue("Display i2c last error", obsDisplay->i2cError());
    page += keyValue("Display i2c speed", DisplayDevice::i2cClockHz / 1000, "KHz");
    page += keyValue("Display i2c timeout", DisplayDevice::i2cTimeoutMs, "ms");
  }

  page += "<h3>WiFi</h3>";
  page += keyValue("Mode", wifiModeAsString());
  if (WiFiGenericClass::getMode() == WIFI_MODE_AP || WiFiGenericClass::getMode() == WIFI_MODE_APSTA) {
    page += keyValue("AP SSID", WiFi.softAPSSID());
    page += keyValue("AP Hostname", WiFi.softAPgetHostname());
    page += keyValue("AP IP", WiFi.softAPIP().toString());
    page += keyValue("AP MAC", WiFi.softAPmacAddress());
    page += keyValue("AP BSSID", WiFi.softAPmacAddress());
    page += keyValue("AP Clients", WiFi.softAPgetStationNum());
  } else {
    page += keyValue("SSID", WiFi.SSID());
    page += keyValue("Hostname", WiFiClass::getHostname());
    page += keyValue("Local IP", WiFi.localIP().toString());
    page += keyValue("Gateway IP", WiFi.gatewayIP().toString());
    page += keyValue("Subnet Mask", WiFi.subnetMask().toString());
    page += keyValue("MAC", WiFi.macAddress());
    page += keyValue("RSSI", WiFi.RSSI(), "dBm");
    page += keyValue("DNS", WiFi.dnsIP().toString());
    page += keyValue("Status", wifiSatusAsString());
    page += keyValue("AutoReconnect", WiFi.getAutoReconnect() == 0 ? "Disabled" : "Enabled");
    page += keyValue("BSSID", WiFi.BSSIDstr());
  }
  page += keyValue("Channel", WiFi.channel());

  page += "<h3>HTTP</h3>";
  page += keyValue("Connection protocol", req->isOnListener(secureServer) ? "HTTPS" : "HTTP");
  page += keyValue("User Agent", ObsUtils::encodeForXmlText(userAgent));
  page += keyValue("Request Host", ObsUtils::encodeForXmlText(host));
  page += keyValue("Client IP", req->clientIp().toString());
  page += keyValue("Language", ObsUtils::encodeForXmlText(language));

  res->print(page);
  page.clear();
  printCertificateInfo(res);
  res->print(footer);
}

static void confirmAction(Response *res, const char *path, const String &question, const String &index) {
  String content;
  if (index.length()) content = "<input type=hidden name=erase value='" + index + "'>";
  content += "<button class=btn type=submit name=confirm value=yes>Confirm</button>"
             "<a class=btn href='/legacy/'>Cancel</a>";
  String html = createPage(content);
  replaceDefault(html, question, path);
  sendHtml(res, html);
}

static void handleReboot(Request *req, Response * res) {
  if (!confirmed(req, res)) return;
  String html = createPage(rebootIndex);
  replaceDefault(html, "Reboot");
  sendHtml(res, html);
  res->finalize();
  delay(1000);
  ESP.restart();
}

static void handleColdStartGPS(Request *req, Response * res) {
  if (!confirmed(req, res)) return;
  String html = createPage(gpsColdIndex);
  replaceDefault(html, "Navigation");
  sendHtml(res, html);
  gps.coldStartGps();
  res->finalize();
}

/* Plain-text compatibility endpoint for USB/GPS tools. */
static void handleFactoryResetGPS(Request *, Response * res) {
  const bool cleared = gps.factoryReset();
  res->setStatusCode(cleared ? 200 : 500);
  sendPlainText(res, cleared ? "GPS reset to factory defaults - switch the OBS off and on again.\n"
                             : "GPS did not confirm clearing its saved config.\n");
}


static void handleBackup(Request *, Response * res) {
  String html = createPage(backupIndex, xhrUpload);
  replaceDefault(html, "Backup & Restore");
  replaceHtml(html, "{method}", "/settings/restore");
  replaceHtml(html, "{accept}", ".json");
  sendHtml(res, html);
}

static void handleBackupDownload(Request *, Response * res) {
  const String fileName
    = String(theObsConfig->getProperty<String>(ObsConfig::PROPERTY_OBS_NAME)) + "-" + OBSVersion;
  res->setHeader("Content-Disposition",
                 (String("attachment; filename=\"") + fileName + ".json\"").c_str());
  res->setHeader("Content-Type", "application/json");
  log_d("Sending config for backup %s:", fileName.c_str());
  String data = theObsConfig->asJsonString();
  res->send(data.c_str(), data.length());
}

template<bool jsonReply> static void handleBackupRestore(Request *req, Response *res) {
  String json;
  bool invalid = false;
  const int uploadError = req->upload([&json, &invalid](const uint8_t *bytes, size_t count) {
    invalid = memchr(bytes, 0, count) != nullptr;
    return !invalid && json.concat(reinterpret_cast<const char *>(bytes), count);
  });
  if (uploadError || json.isEmpty()) {
    const int status = invalid || !uploadError ? 400 : uploadError;
    if (jsonReply) return api::fail(res, "invalidBackup", status);
    res->error(status);
    return;
  }
  sensorManager->detachInterrupts();
  const String previous = theObsConfig->asJsonString();
  int status = 500;
  if (previous.length()) {
    if (!theObsConfig->parseJson(json, true)) status = 400;
    else if (theObsConfig->saveConfig()) status = 200;
    if (status == 200) theObsConfig->fill(config);
    else theObsConfig->parseJson(previous);
  }
  sensorManager->attachInterrupts();
  if (jsonReply) {
    if (status == 200) return api::ok(res);
    return api::fail(res, status == 400 ? "invalidBackup" : "storage", status);
  }
  if (status == 200) sendPlainText(res, "OK");
  else res->error(status);
}

static void handleWifi(Request *, Response * res) {
  String page;
  page = "<br />Please note that the WiFi password is stored as plain Text on the OBS"
      " and can be read by anyone with access to the device. ";
  for (int idx = 0; idx < theObsConfig->getNumberOfWifiConfigs(); ++idx) {
    auto wifi = theObsConfig->getWifiConfig(idx);
    page += "<h3>WiFi #" + String(idx + 1) + "</h3>";
    const String &index = String(idx);
    page += "SSID<input name='ssid" + index + "' value='"
            + ObsUtils::encodeForXmlAttribute(wifi.ssid) + "' />";
    page += "Password<input name='pass" + index + "' type='password' value='******'"
            " onclick='value=\"\"' />";
    page += "Private<input name='private" + index + "' type='checkbox' "
            + String(wifi.trusted ? "checked" : "") + " />";
    page += "<a class='deleteWifi' href='/settings/wifi/delete?erase=" + index + "'>&#x2716;</a>";
  }

  page += "<h3>New WiFi</h3>";
  page += "SSID<input name='newSSID' placeholder='ssid' />";
  page += "Password<input type='password' name='newPassword' placeholder='secret' />";
  page += "Private<input type='checkbox' name='newPrivate' />";
  page += "<small>Select private only for trusted, none public networks, others on the same net will be able to "
          "control your device. Allows direct, unencrypted access to the device.</small>";

  String html = createPage(page, wifiSettingsIndexPostfix);
  replaceDefault(html, "WiFi Settings", "/settings/wifi/action");

  sendHtml(res, html);
}

static void handleWifiDeleteAction(Request *req, Response *res) {
  if (!confirmed(req, res)) return;
  const String erase = getParameter(req->fields, "erase");
  if (!api::number(erase, 0, theObsConfig->getNumberOfWifiConfigs() - 1)) return api::fail(res, "invalid");
  if (theObsConfig->removeWifiConfig(erase.toInt())) {
    theObsConfig->saveConfig();
  }
  sendRedirect(res, "/settings/wifi");
}

static bool updateWifi(const std::vector<std::pair<String, String>> &params) {
  bool modified = false;
  for (int pos = 0; pos < theObsConfig->getNumberOfWifiConfigs(); ++pos) {
    String idx = String(pos);
    String ssid = getParameter(params, "ssid" + idx);
    String password = getParameter(params, "pass" + idx);
    bool trusted = getParameter(params, "private" + idx) == "on";

    auto oldWifi = theObsConfig->getWifiConfig(pos);
    if (password == "******") {
      password = oldWifi.password;
    }
    if ((ssid != oldWifi.ssid) || (password != oldWifi.password) || (trusted != oldWifi.trusted)) {
      log_i("Update wifi %d!", pos);
      WifiConfig newWifiConfig;
      newWifiConfig.password = password;
      newWifiConfig.ssid = ssid;
      newWifiConfig.trusted = trusted;
      theObsConfig->setWifiConfig(pos, newWifiConfig);
      modified = true;
    }
  }
  return modified;
}


static bool addWifi(const std::vector<std::pair<String, String>> &params) {
  bool modified = false;

  String ssid = getParameter(params, "newSSID");
  String password = getParameter(params, "newPassword");
  bool trusted = getParameter(params, "newPrivate") == "on";

  if ((ssid != "") && (password != "")) {
    log_i("New wifi!");
    WifiConfig newWifiConfig;
    newWifiConfig.password = password;
    newWifiConfig.ssid = ssid;
    newWifiConfig.trusted = trusted;
    theObsConfig->addWifiConfig(newWifiConfig);
    modified = true;
  }
  return modified;
}

static void handleWifiSave(Request *req, Response *res) {
  const auto &params = req->fields;
  bool modified = false;

  modified = updateWifi(params);
  if (addWifi(params)) {
    modified = true;
  }
  if (modified) {
    theObsConfig->saveConfig();
    sendRedirect(res, "/settings/wifi");
  } else {
    sendRedirect(res, "/legacy/");
  }
}

static void handleConfigSave(Request * req, Response * res) {
  const auto &params = req->fields;

  theObsConfig->setBitMaskProperty(0, ObsConfig::PROPERTY_DISPLAY_CONFIG, DisplaySatellites,
                                   getParameter(params, "displayGPS") == "on");
  theObsConfig->setBitMaskProperty(0, ObsConfig::PROPERTY_DISPLAY_CONFIG, DisplayVelocity,
                                   getParameter(params, "displayVELO") == "on");
  theObsConfig->setBitMaskProperty(0, ObsConfig::PROPERTY_DISPLAY_CONFIG, DisplaySimple,
                                   getParameter(params, "displaySimple") == "on");
  theObsConfig->setBitMaskProperty(0, ObsConfig::PROPERTY_DISPLAY_CONFIG, DisplayLeft,
                                   getParameter(params, "displayLeft") == "on");
  theObsConfig->setBitMaskProperty(0, ObsConfig::PROPERTY_DISPLAY_CONFIG, DisplayRight,
                                   getParameter(params, "displayRight") == "on");
  // NOT a display setting!?
  theObsConfig->setBitMaskProperty(0, ObsConfig::PROPERTY_DISPLAY_CONFIG, DisplaySwapSensors,
                                   getParameter(params, "displaySwapSensors") == "on");
  theObsConfig->setBitMaskProperty(0, ObsConfig::PROPERTY_DISPLAY_CONFIG, DisplayInvert,
                                   getParameter(params, "displayInvert") == "on");
  theObsConfig->setBitMaskProperty(0, ObsConfig::PROPERTY_DISPLAY_CONFIG, DisplayFlip,
                                   getParameter(params, "displayFlip") == "on");
  theObsConfig->setBitMaskProperty(0, ObsConfig::PROPERTY_DISPLAY_CONFIG, DisplayNumConfirmed,
                                   getParameter(params, "displayNumConfirmed") == "on");
  theObsConfig->setBitMaskProperty(0, ObsConfig::PROPERTY_DISPLAY_CONFIG, DisplayDistanceDetail,
                                   getParameter(params, "displayDistanceDetail") == "on");
  theObsConfig->setProperty(0, ObsConfig::PROPERTY_CONFIRMATION_TIME_SECONDS,
                            atoi(getParameter(params, "confirmationTimeWindow").c_str()));
  theObsConfig->setProperty(0, ObsConfig::PROPERTY_BLUETOOTH,
                            (bool) (getParameter(params, "bluetooth") == "on"));
  theObsConfig->setProperty(0, ObsConfig::PROPERTY_PORTAL_TOKEN,
                            getParameter(params, "obsUserID"));
  theObsConfig->setProperty(0, ObsConfig::PROPERTY_PORTAL_URL,
                            getParameter(params, "hostname"));

  std::vector<int> offsets;
  offsets.push_back(atoi(getParameter(params, "offsetS2").c_str()));
  offsets.push_back(atoi(getParameter(params, "offsetS1").c_str()));
  theObsConfig->setOffsets(0, offsets);

  // TODO: cleanup
  const String privacyOptions = getParameter(params, "privacyOptions");
  const String overridePrivacy = getParameter(params, "overridePrivacy");
  theObsConfig->setBitMaskProperty(0, ObsConfig::PROPERTY_PRIVACY_CONFIG, AbsolutePrivacy,
                                   privacyOptions == "absolutePrivacy");
  theObsConfig->setBitMaskProperty(0, ObsConfig::PROPERTY_PRIVACY_CONFIG, NoPosition,
                                   privacyOptions == "noPosition");
  theObsConfig->setBitMaskProperty(0, ObsConfig::PROPERTY_PRIVACY_CONFIG, NoPrivacy,
                                   privacyOptions == "noPrivacy");
  theObsConfig->setBitMaskProperty(0, ObsConfig::PROPERTY_PRIVACY_CONFIG, OverridePrivacy,
                                   overridePrivacy == "on");

  theObsConfig->saveConfig();

  sendRedirect(res, "/settings/general");
}


static void handleConfig(Request *, Response * res) {
  String html = createPage(configIndex);
  replaceDefault(html, "General", "/settings/general/action");

// Form data
  const std::vector<int> offsets
    = theObsConfig->getIntegersProperty(ObsConfig::PROPERTY_OFFSET);
  replaceHtml(html, "{offset1}", String(offsets[LEFT_SENSOR_ID]));
  replaceHtml(html, "{offset2}", String(offsets[RIGHT_SENSOR_ID]));
  replaceHtml(html, "{hostname}",
               theObsConfig->getProperty<String>(ObsConfig::PROPERTY_PORTAL_URL));
  replaceHtml(html, "{userId}",
               theObsConfig->getProperty<String>(ObsConfig::PROPERTY_PORTAL_TOKEN));
  replaceHtml(html, "{confirmationTimeWindow}",
               String(theObsConfig->getProperty<String>(ObsConfig::PROPERTY_CONFIRMATION_TIME_SECONDS)));

  const uint displayConfig = (uint) theObsConfig->getProperty<uint>(
    ObsConfig::PROPERTY_DISPLAY_CONFIG);
  bool displaySimple = displayConfig & DisplaySimple;
  bool displayGPS = displayConfig & DisplaySatellites;
  bool displayLeft = displayConfig & DisplayLeft;
  bool displayRight = displayConfig & DisplayRight;
  bool displayVelo = displayConfig & DisplayVelocity;
  bool displaySwapSensors = displayConfig & DisplaySwapSensors;
  bool displayInvert = displayConfig & DisplayInvert;
  bool displayFlip = displayConfig & DisplayFlip;
  bool displayNumConfirmed = displayConfig & DisplayNumConfirmed;
  bool displayDistanceDetail = displayConfig & DisplayDistanceDetail;

  replaceHtml(html, "{displaySimple}", displaySimple ? "checked" : "");
  replaceHtml(html, "{displayGPS}", displayGPS ? "checked" : "");
  replaceHtml(html, "{displayVELO}", displayVelo ? "checked" : "");
  replaceHtml(html, "{displayLeft}", displayLeft ? "checked" : "");
  replaceHtml(html, "{displayRight}", displayRight ? "checked" : "");
  replaceHtml(html, "{displaySwapSensors}", displaySwapSensors ? "checked" : "");
  replaceHtml(html, "{displayInvert}", displayInvert ? "checked" : "");
  replaceHtml(html, "{displayFlip}", displayFlip ? "checked" : "");
  replaceHtml(html, "{displayNumConfirmed}", displayNumConfirmed ? "checked" : "");
  replaceHtml(html, "{displayDistanceDetail}", displayDistanceDetail ? "checked" : "");

  replaceHtml(html, "{bluetooth}",
               theObsConfig->getProperty<bool>(ObsConfig::PROPERTY_BLUETOOTH) ? "checked" : "");

  const uint privacyConfig = (uint) theObsConfig->getProperty<int>(
    ObsConfig::PROPERTY_PRIVACY_CONFIG);
  const bool absolutePrivacy = privacyConfig & AbsolutePrivacy;
  const bool noPosition = privacyConfig & NoPosition;
  const bool noPrivacy = privacyConfig & NoPrivacy;
  const bool overridePrivacy = privacyConfig & OverridePrivacy;

  replaceHtml(html, "{absolutePrivacy}", absolutePrivacy ? "checked" : "");
  replaceHtml(html, "{noPosition}", noPosition ? "checked" : "");
  replaceHtml(html, "{noPrivacy}", noPrivacy ? "checked" : "");
  replaceHtml(html, "{overridePrivacy}", overridePrivacy ? "checked" : "");

  sendHtml(res, html);
}

/* Upload tracks found on SD card to the portal server->
 * This method also takes care to give appropriate feedback
 * to the user about the progress. If httpRequest is true
 * a html response page is created. Also the progress can be
 * seen on the display if connected.
 */
void uploadTracks(Response *res) {
  const String &portalToken
    = theObsConfig->getProperty<String>(ObsConfig::PROPERTY_PORTAL_TOKEN);
  Uploader uploader(
    theObsConfig->getProperty<String>(ObsConfig::PROPERTY_PORTAL_URL), portalToken);

  configServerWasConnectedViaHttpFlag = true;
  SDFileSystem.mkdir("/uploaded");

  String sdErrorMessage = ensureSdIsAvailable();
  if (sdErrorMessage != "") {
    if (res) {
      res->setStatusCode(500);
      res->print(sdErrorMessage);
    }
    obsDisplay->showTextOnGrid(0, 3, "Error:");
    obsDisplay->showTextOnGrid(0, 4, sdErrorMessage);
    return;
  }

  String html = pageHeader("Upload Tracks");
  html += "<h3>Uploading tracks...</h3>";
  html += "<div>";
  if (res) {
    res->setHeader("Content-Type", "text/html");
    res->unbuffered();
    res->print(html);
  }
  html.clear();

  if (portalToken.isEmpty()) {
    if (res) {
      html += "</div><h3>API Key not set</h3/>";
      html += "See <a href='https://www.openbikesensor.org/benutzer-anleitung/konfiguration.html'>";
      html += "configuration</a>.</div>";
      html += "<input type=button onclick=\"window.location.href='/legacy/'\" class='btn' value='OK' />";
      html += footer;
      res->print(html);
    }
    obsDisplay->showTextOnGrid(0, 3, "Error:");
    obsDisplay->showTextOnGrid(0, 4, "API Key not set");
    return;
  }

  const uint16_t numberOfFiles = countFilesInRoot();

  uint16_t currentFileIndex = 0;
  uint16_t okCount = 0;
  uint16_t failedCount = 0;
  File root = SDFileSystem.open("/");
  File file = root.openNextFile();
  while (file) {
    const String fileName(String("/") + file.name());
    log_d("Upload file: %s", fileName.c_str());
    if (!file.isDirectory()
        && fileName.endsWith(CSVFileWriter::EXTENSION)) {
      const String friendlyFileName = ObsUtils::stripCsvFileName(fileName);
      currentFileIndex++;

      obsDisplay->showTextOnGrid(0, 4, friendlyFileName);
      obsDisplay->drawProgressBar(3, currentFileIndex, numberOfFiles);
      if (res) {
        res->print(friendlyFileName);
      }
      const boolean uploaded = uploader.upload(fileName);
      file.close();
      if (uploaded) {
        moveToUploaded(fileName);
        html += "<a href='" + ObsUtils::encodeForXmlAttribute(uploader.getLastLocation())
                + "' title='" + ObsUtils::encodeForXmlAttribute(uploader.getLastStatusMessage())
                + "' target='_blank'>" + HTML_ENTITY_OK_MARK  + "</a>";
        okCount++;
      } else {
        html += "<a href='#' title='" + ObsUtils::encodeForXmlAttribute(uploader.getLastStatusMessage())
                + "'>" + HTML_ENTITY_FAILED_CROSS + "</a><p><tt>" + ObsUtils::encodeForXmlAttribute(uploader.getLastStatusMessage()) + "</tt></p>";
        failedCount++;
      }
      if (res) {
        html += "<br />\n";
        res->print(html);
      }
      html.clear();
      obsDisplay->clearProgressBar(5);
    } else {
      file.close();
    }
    file = root.openNextFile();
  }
  root.close();

  obsDisplay->clearProgressBar(3);
  obsDisplay->showTextOnGrid(0, 4, "");
  obsDisplay->showTextOnGrid(1, 3, "Upload done.");
  obsDisplay->showTextOnGrid(0, 5, "OK:");
  obsDisplay->showTextOnGrid(1, 5, String(okCount));
  obsDisplay->showTextOnGrid(2, 5, "Failed:");
  obsDisplay->showTextOnGrid(3, 5, String(failedCount));
  if (res) {
    html += "</div><h3>...all files done</h3/>";
    html += keyValue("OK", okCount);
    html += keyValue("Failed", failedCount);
    html += "<input type=button onclick=\"window.location.href='/legacy/'\" class='btn' value='OK' />";
    html += footer;
    res->print(html);
  }
}

static bool moveToUploaded(const String &fileName) {
  const String name = fileName.substring(fileName.lastIndexOf('/') + 1);
  const String base = "/uploaded/" + name.substring(0, name.length() - CSVFileWriter::EXTENSION.length());
  for (int i = 0; i <= 100; ++i) {
    String target = base + (i ? "-" + String(i) : String()) + CSVFileWriter::EXTENSION;
    if (!SDFileSystem.exists(target)) return SDFileSystem.rename(fileName, target);
  }
  return false;
}

static void handleUpload(Request *req, Response * res) {
  if (!confirmed(req, res)) return;
  uploadTracks(res);
}

static String getGpsStatusString() {
  String gpsString;
  auto gpsData = gps.getCurrentGpsRecord();
  if (!gps.moduleIsAlive()) {
    gpsString = "OFF?";
  } else if (gpsData.hasValidFix()) {
    gpsString = "Latitude:&nbsp;" + gpsData.getLatString() +
                +" Longitude:&nbsp;" + gpsData.getLongString() +
                +" Altitude:&nbsp;" + gpsData.getAltitudeMetersString()
                + "m HDOP:&nbsp;"
                + gpsData.getHdopString();
  } else {
    gpsString = "no&nbsp;fix " + String(gps.getValidSatellites()) + "&nbsp;satellites "
       " SN:&nbsp;" + gps.getLastNoiseLevel();
  }
  return gpsString;
}

static void handlePrivacy(Request *, Response *res) {
  String privacyPage;
  for (int idx = 0; idx < theObsConfig->getNumberOfPrivacyAreas(0); ++idx) {
    auto pa = theObsConfig->getPrivacyArea(0, idx);
    privacyPage += "<h3>Privacy Area #" + String(idx + 1) + "</h3>";
    const String &index = String(idx);
    privacyPage += "Latitude <input name=latitude" + index
                   + " placeholder='latitude' value='" + String(pa.latitude, 6) + "' />";
    privacyPage += "<input type='hidden' name='oldLatitude" + index + "' value='" + String(pa.latitude, 6) + "' />";

    privacyPage += "Longitude <input name='longitude" + index
                   + "' placeholder='longitude' value='" + String(pa.longitude, 6) + "' />";
    privacyPage += "<input type='hidden' name='oldLongitude" + index + "' value='" + String(pa.longitude, 6) + "' />";

    privacyPage += "Radius (m) <input name='radius" + index
                   + "' placeholder='radius' value='" + String(pa.radius, 0) + "' />";
    privacyPage += "<input type='hidden' name='oldRadius" + index + "' value='" + String(pa.radius, 0) + "' />";
    privacyPage += "<a class='deletePrivacyArea' href='/privacy_delete?erase=" + index + "'>&#x2716;</a>";
  }

  privacyPage += "<h3>New Privacy Area</h3>";
  privacyPage += "Latitude<input name='newlatitude' placeholder='latitude' />";
  privacyPage += "Longitude<input name='newlongitude' placeholder='longitude' />";
  privacyPage += "Radius (m)<input name='newradius' placeholder='radius' value='500' />";

  String html = createPage(privacyPage, privacyIndexPostfix);
  replaceDefault(html, "Privacy Zones", "/privacy_action");
  html.replace("{gps}", getGpsStatusString());
  sendHtml(res, html);
}

static void handlePrivacyDeleteAction(Request *req, Response *res) {
  if (!confirmed(req, res)) return;
  const String erase = getParameter(req->fields, "erase");
  if (!api::number(erase, 0, theObsConfig->getNumberOfPrivacyAreas(0) - 1)) return api::fail(res, "invalid");
  theObsConfig->removePrivacyArea(0, erase.toInt());
  theObsConfig->saveConfig();
  sendRedirect(res, "/settings/privacy");
}

static bool makeCurrentLocationPrivate() {
  bool modified = false;
  auto gpsRecord = gps.getCurrentGpsRecord();
  if (gpsRecord.hasValidFix()) {
    theObsConfig->addPrivacyArea(
      0,
      Gps::newPrivacyArea(
          gpsRecord.getLatitude(), gpsRecord.getLongitude(), 500));
    modified = true;
  }
  return modified;
}

static bool updatePrivacyAreas(const std::vector<std::pair<String, String>> &params) {
  bool modified = false;
  for (int pos = 0; pos < theObsConfig->getNumberOfPrivacyAreas(0); ++pos) {
    String idx = String(pos);
    String latitude = getParameter(params, "latitude" + idx);
    String oldLatitude = getParameter(params, "oldLatitude" + idx);
    String longitude = getParameter(params, "longitude" + idx);
    String oldLongitude = getParameter(params, "oldLongitude" + idx);
    String radius = getParameter(params, "radius" + idx);
    String oldRadius = getParameter(params, "oldRadius" + idx);

    if ((latitude != "") && (longitude != "") && (radius != "")
      && ((latitude != oldLatitude) || (longitude != oldLongitude) || (radius != oldRadius))) {
      latitude.replace(",", ".");
      longitude.replace(",", ".");
      log_i("Update privacyArea %d!", pos);
      theObsConfig->setPrivacyArea(
        0, pos,
        Gps::newPrivacyArea(atof(latitude.c_str()), atof(longitude.c_str()),
                            atoi(radius.c_str())));
      modified = true;
    }
  }
  return modified;
}

static bool addPrivacyArea(const std::vector<std::pair<String, String>> &params) {
  bool modified = false;
  String latitude = getParameter(params, "newlatitude");
  latitude.replace(",", ".");
  String longitude = getParameter(params, "newlongitude");
  longitude.replace(",", ".");
  String radius = getParameter(params, "newradius");

  if ((latitude != "") && (longitude != "") && (radius != "")) {
    log_i("New valid privacyArea!");
    theObsConfig->addPrivacyArea(
      0,
      Gps::newPrivacyArea(atof(latitude.c_str()), atof(longitude.c_str()),
                         atoi(radius.c_str())));
    modified = true;
  }
  return modified;
}

static void handlePrivacyAction(Request *req, Response *res) {
  const auto &params = req->fields;
  bool modified = false;

  if (!getParameter(params, "addCurrent").isEmpty()) {
    modified = makeCurrentLocationPrivate();
  } else {
    modified = updatePrivacyAreas(params);
    if (addPrivacyArea(params)) {
      modified = true;
    }
  }
  if (modified) {
    theObsConfig->saveConfig();
    sendRedirect(res, "/settings/privacy");
  } else {
    sendRedirect(res, "/legacy/");
  }
}

static void handleGps(Request * req, Response * res) {
  sendPlainText(res, getGpsStatusString());
}

static void handleFlashUpdate(Request *, Response * res) {
  String html = createPage(updateSdIndex, xhrUpload);
  replaceDefault(html, "Update Flash App", "/updateFlashUrl");
  replaceHtml(html, "{firmwareFilter}", "");
  String flashAppVersion = Firmware::getFlashAppVersion();
  if (!flashAppVersion.isEmpty()) {
    replaceHtml(html, "{description}",
                       "Installed Flash App version is " + flashAppVersion + ".");
  } else {
    html.replace("{description}",
                        "Install or repair the Flash App here before updating OBS firmware.");
  }
  replaceHtml(html, "{method}", "/updateFlash");
  replaceHtml(html, "{accept}", ".bin");
  replaceHtml(html, "{releaseApiUrl}",
                     "https://api.github.com/repos/openbikesensor/OpenBikeSensorFlash/releases");
  sendHtml(res, html);
}

void updateProgress(size_t pos, size_t all) {
  obsDisplay->drawProgressBar(4, pos, all);
}

static void queueFirmwareDownload(Request *req, Response *res, bool flashApp, bool json) {
  auto url = getParameter(req->fields, "downloadUrl");
  if (json && (!url.startsWith("https://") || !api::clean(url, 2048))) return api::fail(res, "invalid");
  // A stale browser may still offer Classic firmware from before the unified release.
  const char *releases = "https://github.com/openbikesensor/OpenBikeSensorFirmware/releases/download/";
  if (!flashApp && isObsPro() && url.startsWith(releases) && url.endsWith("/firmware.bin")) {
    unsigned major = 0, minor = 0, build = 0;
    if (sscanf(url.c_str() + strlen(releases), "v%u.%u.%u", &major, &minor, &build) != 3 ||
        (!major && (minor < 24 || (minor == 24 && build < 1072))))
      return api::fail(res, "proFirmware");
  }
  if (url.isEmpty()) {
    res->setStatusCode(400);
    sendPlainText(res, "Missing firmware download URL.");
    return;
  }
  res->setStatusCode(202);
  firmwareDownloadStatus.clear();
  firmwareDownloadFailed = false;
  if (json || req->header("Accept") == "application/json") api::ok(res);
  else sendHtml(res, R"HTML(<!doctype html><meta charset="utf-8"><title>Firmware update</title>
<p id="status" role="status">Downloading firmware. Wait for the sensor to finish before checking the result.</p>
<p><button id="check-status" type="button">Check update status</button></p>
<p><a href="/about">About</a> · <a href="/updatesd">Update Firmware</a></p>
<script>
const checkStatus = document.getElementById('check-status');
checkStatus.addEventListener('click', function() {
  checkStatus.disabled = true;
  const xhr = new XMLHttpRequest();
  xhr.open('GET', '/updateStatus');
  xhr.timeout = 4000;
  xhr.onloadend = function() {
    checkStatus.disabled = false;
    document.getElementById('status').textContent = xhr.status === 200
      ? xhr.responseText
      : 'Status unavailable. Check again when the sensor is back in server mode.';
  };
  xhr.send();
});
</script>)HTML");
  if (res->finalize() == ESP_OK) {
    touchConfigServerHttp();
    pendingFirmwareDownload = {std::move(url), getParameter(req->fields, "unsafe") == "1", flashApp};
  }
}

static void handleFirmwareDownloadStatus(Request *, Response *res) {
  sendPlainText(res, firmwareDownloadStatus.isEmpty()
                     ? "The device is online. Open About to check the running firmware version."
                     : firmwareDownloadStatus);
}

static void handleFlashUpdateUrlAction(Request *req, Response *res) {
  queueFirmwareDownload(req, res, true);
}

static void handleFlashFileUpdateAction(Request *req, Response *res) {
  sensorManager->detachInterrupts();
  firmwareDownloadStatus.clear();
  firmwareDownloadFailed = false;
  FlashAppWriter writer;
  const int uploadError = req->upload([&writer](const uint8_t *data, size_t count) {
    if (!writer.write(data, count)) return false;
    obsDisplay->drawWaitBar(4, writer.written() / 4096);
    return true;
  });
  const bool json = req->header("Accept") == "application/json";
  if (!uploadError && writer.finish()) {
    if (json) api::ok(res);
    else sendHtml(res, "Flash App update successful!");
    obsDisplay->showTextOnGrid(0, 3, "Success...");
  } else {
    const int status = uploadError == 413 ? 413 : !writer.acceptedHeader() ? 400 : 500;
    if (json) api::fail(res, writer.acceptedHeader() ? "flashInterrupted" : "badFlash", status);
    else {
      res->setStatusCode(status);
      res->print("Flash App update failed.");
    }
    obsDisplay->showTextOnGrid(0, 3, "Error");
  }
  sensorManager->attachInterrupts();
}

static void handleDeleteFiles(Request *req, Response * res) {
  const auto &params = req->fields;
  String path = getParameter(params, "path");
  if (path != "/trash") {
    SD.mkdir("/trash");
  }
  bool moveToRoot = !getParameter(params, "move").isEmpty();

  String html;
  if (moveToRoot) {
    html = pageHeader("Move to /");
    html += "<h3>Moving files</h3>";
    html += "<div>In: " + ObsUtils::encodeForXmlText(path);
    html += "</div><br /><div>";
  } else {
    html = pageHeader("Delete Files");
    html += "<h3>Deleting files</h3>";
    html += "<div>In: " + ObsUtils::encodeForXmlText(path);
    html += "</div><br /><div>";
  }
  res->setHeader("Content-Type", "text/html");
  res->print(html);
  html.clear();

  for (const auto& param : params) {
    if (param.first == "delete") {
      String file = param.second;

      String fullName = path + (path.endsWith("/") ? "" : "/") + file;

      html += ObsUtils::encodeForXmlText(file) + " &#10140; ";
      if (moveToRoot) {
        if (SD.rename(fullName, "/" + file)) {
          log_i("Moved '%s' to /", fullName.c_str());
          html += HTML_ENTITY_OK_MARK;
        } else {
          log_w("Failed to moved '%s' to /", fullName.c_str());
          html += HTML_ENTITY_FAILED_CROSS;
        }
      } else if (path != "/trash") {
        if (SD.rename(fullName, "/trash/" + file)) {
          log_i("Moved '%s'.", fullName.c_str());
          html += HTML_ENTITY_WASTEBASKET;
        } else {
          log_w("Failed to move '%s'.", fullName.c_str());
          html += HTML_ENTITY_FAILED_CROSS;
        }
      } else {
        if (SD.remove(fullName)) {
          log_i("Deleted '%s'.", fullName.c_str());
          html += HTML_ENTITY_WASTEBASKET;
        } else {
          log_w("Failed to delete '%s'.", fullName.c_str());
          html += HTML_ENTITY_FAILED_CROSS;
        }
      }
      html += "<br />\n";
      res->print(html);
      html.clear();
    }
  }
  html += "</div>";
  html += "<input type=button onclick=\"window.location.href='/sd?path="
    + ObsUtils::encodeForUrl(path) + "'\" class='btn' value='Back' />";
  html += footer;
  res->print(html);
}


static void handleSd(Request *req, Response *res) {
  String path = getParameter(req, "path", "/");

  if (!api::pathValid(path)) return api::fail(res, "invalid");
  File file = SDFileSystem.open(path);

  if (!file) {
    handleNotFound(req, res);
    return;
  }

  if (file.isDirectory()) {
    String html = header;
    replaceDefault(html, "SD Card Contents " + String(file.name()), "/deleteFiles");

    html += "<input type='hidden' name='path' value='" + ObsUtils::encodeForXmlAttribute(path) + "'/>";
    html += "<ul class=\"directory-listing\">";
    res->setHeader("Content-Type", "text/html");
    res->print(html);
    html.clear();
    obsDisplay->showTextOnGrid(0, 3, "Path:");
    obsDisplay->showTextOnGrid(1, 3, path);

    if (!path.endsWith("/")) {
      path += "/";
    }

// Iterate over directories
    File child = file.openNextFile();
    uint16_t counter = 0;
    while (child) {
      obsDisplay->drawWaitBar(5, counter++);

      auto fileName = String(child.name());
      auto fileTip = ObsUtils::encodeForXmlAttribute(
        TimeUtils::dateTimeToString(child.getLastWrite())
        + " - " + ObsUtils::toScaledByteString(child.size()));

      fileName = ObsUtils::encodeForXmlAttribute(fileName);
      bool isDirectory = child.isDirectory();
      html +=
        ("<li class=\""
         + String(isDirectory ? "directory" : "file")
         + "\" title='" + fileTip + "'>"
         + "<input class='small' type='checkbox' value='" + fileName + "' name='delete'"
         + String(isDirectory ? "disabled" : "")
         + "><a href=\"/sd?path="
         + path + String(child.name())
         + "\">"
         + String(isDirectory ? "&#x1F4C1;" : "&#x1F4C4;")
         + fileName
         + String(isDirectory ? "/" : "")
         + "</a></li>");

      child.close();
      child = file.openNextFile();

      if (html.length() >= (HTTP_UPLOAD_BUFLEN - 80)) {
        if (!res->print(html)) {
          obsDisplay->clearProgressBar(5);
          return;
        }
        html.clear();
      }
    }
    file.close();
    if (counter > 0) {
      html += "<hr/>";
      html += "<li class=\"file\"><input class='small' type='checkbox' id='select-all' "
              "onclick='Array.prototype.slice.call(document.getElementsByClassName(\"small\")).filter("
                             "e=>!e.disabled).forEach(e=>e.checked=checked)"
              "'> select/deselect all</li>";
    }
    html += "</ul>";

    if (path != "/") {
      String back = path.substring(
        0, path.lastIndexOf('/', path.length() - 2));
      if (back.isEmpty()) {
        back = "/";
      }
      html += "<input type=button onclick=\"window.location.href='/sd?path="
              + ObsUtils::encodeForUrl(back) + "'\" class='btn' value='Up' />";
    } else {
      html += "<input type=button onclick=\"window.location.href='/legacy/'\" "
              "class='btn' value='Home' />";
    }

    if (counter > 0) {
      if (path == "/uploaded/") {
        html += "<hr /><p>Move for new upload will move selected files to the root directory, where "
                "they will be considered as new tracks and uploaded to the portal with the next "
                "Track upload.</p><input type='submit' class='btn' name='move' value='Move for new upload' />";
      }
      if (path == "/trash/") {
        html += "<hr /><input type='submit' class='btn' value='Delete Selected' />";
      } else {
        html += "<hr /><input type='submit' class='btn' value='Move to Trash' />";
      }
    }
    html += footer;
    res->print(html);
    obsDisplay->clearProgressBar(5);
    return;
  }

  String dataType;
  if (path.endsWith(".htm")) {
    dataType = "text/html";
  } else if (path.endsWith(".css")) {
    dataType = "text/css";
  } else if (path.endsWith(".js")) {
    dataType = "application/javascript";
  } else if (path.endsWith(".png")) {
    dataType = "image/png";
  } else if (path.endsWith(".gif")) {
    dataType = "image/gif";
  } else if (path.endsWith(".jpg")) {
    dataType = "image/jpeg";
  } else if (path.endsWith(".ico")) {
    dataType = "image/x-icon";
  } else if (path.endsWith(".xml")) {
    dataType = "text/xml";
  } else if (path.endsWith(".pdf")) {
    dataType = "application/pdf";
  } else if (path.endsWith(".zip")) {
    dataType = "application/zip";
  } else if (path.endsWith(".csv")) {
    dataType = "text/csv";
  } else if (path.endsWith(".txt")) {
    dataType = "text/plain";
  }

  auto fileName = String(file.name());
  fileName = fileName.substring((int) (fileName.lastIndexOf("/") + 1));
  res->setHeader("Content-Disposition", (String("attachment; filename=\"") + fileName + String("\"")).c_str());
  if (dataType) {
    res->setHeader("Content-Type", dataType.c_str());
  }

  // The body is chunked. Give the SPA a total without changing HTTP framing.
  res->setHeader("X-File-Size", String(file.size()));
  res->unbuffered();
  uint8_t buffer[HTTP_UPLOAD_BUFLEN];
  size_t read;
  while ((read = file.read(buffer, HTTP_UPLOAD_BUFLEN)) > 0) {
    size_t written = res->write(buffer, read);
    if (written != read) {
      log_d("Broken http connection wanted to write %d, but only %d written, abort.", read, written);
      break;
    }
  }
  file.close();
}

static String ensureSdIsAvailable() {
  String result = "";
  File root = SDFileSystem.open("/");
  if (!root) {
    result = "Failed to open SD directory";
  } else if (!root.isDirectory()) {
    result = "SD root is not a directory?";
  }
  root.close();
  return result;
}

static uint16_t countFilesInRoot() {
  uint16_t numberOfFiles = 0;
  File root = SDFileSystem.open("/");
  File file = root.openNextFile("r");
  while (file) {
    if (!file.isDirectory()
        && String(file.name()).endsWith(CSVFileWriter::EXTENSION)) {
      numberOfFiles++;
      obsDisplay->drawWaitBar(4, numberOfFiles);
    }
    file = root.openNextFile();
  }
  root.close();
  obsDisplay->clearProgressBar(4);
  return numberOfFiles;
}

static bool checkHttpPin(const String &incomingPassword) {
  configServerWasConnectedViaHttpFlag = true;
  if (showingFingerprint) showNetworkDetails();

  String httpPin = theObsConfig->getProperty<String>(ObsConfig::PROPERTY_HTTP_PIN);

  if (httpPin.length() < 1) {
    // Generate a new random PIN
    char defaultHttpPin[7];
    snprintf(defaultHttpPin, 7, "%06u", static_cast<unsigned>(esp_random() % 1000000));
    httpPin = String(defaultHttpPin);

    // Store the PIN so it does not change
    theObsConfig->setProperty(0, ObsConfig::PROPERTY_HTTP_PIN, httpPin);
    theObsConfig->saveConfig();
  }

  if (httpPin.length() && incomingPassword == httpPin) {
    obsDisplay->cleanGridCell(1, 3);
    return true;
  }

  obsDisplay->clearProgressBar(5);
  obsDisplay->cleanGridCell(0, 3);
  obsDisplay->cleanGridCell(0, 4);
  obsDisplay->cleanGridCell(1, 3);
  obsDisplay->cleanGridCell(1, 4);
  // Intentionally expose the PIN over USB as well as on the display.
  // It guards against unexpected remote access, not possession of a lost device.
  log_i("HTTP password: %s", httpPin.c_str());
  obsDisplay->showTextOnGrid(1, 3, httpPin, MEDIUM_FONT);
  return false;
}

static std::string httpAuthChallenge() {
  return std::string("Basic realm=\"") + OBS_ID_SHORT.c_str() + "\"";
}

static void handleHttpsRedirect(Request *req, Response *res) {
  String html = createPage(httpsRedirect);
  replaceDefault(html, "Https Redirect", "/http");
  String host(req->header("host").c_str());
  if (!host || host == "") {
    host = getIp();
  }
  replaceHtml(html, "{host}", host);
  sendHtml(res, html);
}

static void handleHttpAction(Request *req, Response *res) {
  const String host = req->header("Host");
  const String referer = req->header("Referer");
  // The HTTP landing page offers an explicit fallback. Match its Referer
  // with or without the default port. The opt-in lasts until reboot or Wi-Fi
  // reconfiguration via Improv. The PIN is still required and travels in
  // cleartext over HTTP.
  if (host.length() && (referer == "http://" + host + "/" ||
                        referer == "http://" + host + ":80/")) {
    httpOptIn = true;
  }
  sendRedirect(res, "/");
}

PowerAction configServerHandle() {
  if (pendingPower != PowerAction::None) return pendingPower;
  if (showingFingerprint && millis() - fingerprintSince >= 10000) showNetworkDetails();
  if (dnsServer) {
    dnsServer->processNextRequest();
  }
  if (obsImprov) handleConfigSerial(true);
  if (alpPending && WiFi.status() == WL_CONNECTED && TimeUtils::systemTimeIsSet()) {
    alpPending = false;
    if ((!gps.moduleIsAlive() || gps.is_neo6()) && ObsSD::mount()) AlpData::update(obsDisplay);
  }
  return PowerAction::None;
}

static void handleFirmwareUpdateSd(Request *, Response * res) {
  String html = createPage(updateSdIndex, xhrUpload);
  replaceDefault(html, "Update Firmware", "/updateSdUrl");
  // Both branches are fixed JavaScript expressions inside a script element.
  html.replace("{firmwareFilter}", isObsPro()
                ? " || asset.name.endsWith(\"firmware-obspro.bin\")"
                : " || asset.name.endsWith(\"firmware.bin\")");
  replaceHtml(html, "{releaseApiUrl}",
              "https://api.github.com/repos/openbikesensor/OpenBikeSensorFirmware/releases?per_page=5");
  String flashAppVersion = Firmware::getFlashAppVersion();
  if (!flashAppVersion.isEmpty()) {
    replaceHtml(html, "{description}",
                       "Update Firmware, device reboots after download. "
                       "Current Flash App version is " + flashAppVersion + ".");
  } else {
    html.replace("{description}",
                       "<a href='/updateFlash'>Install or repair the Flash App first.</a>");
  }
  replaceHtml(html, "{method}", "/updatesd");
  replaceHtml(html, "{accept}", ".bin");

  sendHtml(res, html);
}

static bool mkSdFlashDir() {
  bool success = true;
  if (!SD.exists("/sdflash")) {
    if (SD.mkdir("/sdflash")) {
      log_i("Created sdflash directory.");
    } else {
      success = false;
      log_e("Error creating sdflash directory.");
    }
  }
  return success;
}

static constexpr auto stagedFirmware = "/sdflash/obsnew.tmp";
static constexpr auto flashAppRequired = "Flash App missing or invalid. Reinstall it from Update Flash App.";

static String activateSdFirmware(bool received, bool *invalid = nullptr) {
  // FatFS cannot rename over an existing file. Keep the previous image
  // until the new one has passed validation and the boot switch succeeds.
  constexpr auto target = "/sdflash/app.bin";
  constexpr auto previous = "/sdflash/obsold.tmp";
  String error = received ? Firmware::checkSdFirmware(stagedFirmware) : String("SD transfer failed.");
  if (invalid) *invalid = received && !error.isEmpty();
  if (error.isEmpty() && Firmware::getFlashAppVersion().isEmpty()) error = flashAppRequired;
  const bool replace = SD.exists(target);
  if (error.isEmpty() && replace && (SD.exists(previous) || !SD.rename(target, previous))) {
    error = "Cannot back up app.bin.";
  }
  if (error.isEmpty()) {
    if (SD.rename(stagedFirmware, target)) {
      if (Firmware::switchToFlashApp()) {
        if (replace) SD.remove(previous);
        return {};
      }
      SD.remove(target);
    }
    error = "Failed to activate firmware.";
    if (replace && !SD.rename(previous, target)) error = "Recover app.bin from obsold.tmp.";
  }
  if (SD.exists(stagedFirmware)) SD.remove(stagedFirmware);
  return error;
}

static void handleFirmwareUpdateSdUrlAction(Request * req, Response * res) {
  queueFirmwareDownload(req, res, false);
}

static void handleFirmwareUpdateSdAction(Request * req, Response * res) {
  const bool json = req->header("Accept") == "application/json";
  if (Firmware::getFlashAppVersion().isEmpty()) {
    if (json) return api::fail(res, "repair", 409);
    res->setStatusCode(409);
    sendPlainText(res, flashAppRequired);
    return;
  }
  if (!mkSdFlashDir() || SD.exists(stagedFirmware)) {
    obsDisplay->showTextOnGrid(0, 3, "Error");
    obsDisplay->showTextOnGrid(0, 4, "SD staging unavailable");
    if (json) return api::fail(res, "staging", 503);
    res->setStatusCode(500);
    sendHtml(res, "SD staging unavailable");
    return;
  }
  File file = SD.open(stagedFirmware, FILE_WRITE);
  size_t written = 0;
  bool sdWriteFailed = false;
  int uploadError = 500;
  log_i("Receiving firmware file for SD staging");
  if (file) {
    uploadError = req->upload([&file, &written, &sdWriteFailed](const uint8_t *data, size_t count) {
      const size_t stored = file.write(data, count);
      written += stored;
      if (stored != count) {
        sdWriteFailed = true;
        return false;
      }
      if (written / 16384 != (written - count) / 16384) {
        obsDisplay->drawWaitBar(4, written / 16384);
      }
      return true;
    });
  }
  file.close();
  obsDisplay->clearProgressBar(4);
  if (!uploadError && written) {
    log_i("Firmware file received (%u bytes). Validating staged image.", unsigned(written));
  }
  bool invalid = false;
  const String error = activateSdFirmware(!uploadError && written, &invalid);
  if (error.isEmpty()) {
    log_i("Firmware validated. Rebooting into the Flash App.");
    sendPlainText(res, "Firmware verified. The sensor will reboot into the Flash App to install it.");
    res->finalize();
    delay(1000);
    ESP.restart();
  } else {
    const String message = sdWriteFailed ? String("SD write failed.") : error;
    log_w("Firmware file update failed after %u bytes: %s", unsigned(written), message.c_str());
    const int status = uploadError ? uploadError : invalid ? 400 : 500;
    if (json) {
      if (invalid || status == 413) return api::fail(res, "badFirmware", status);
      if (uploadError) return api::fail(res, status == 400 ? "incomplete" : "storage", status);
    }
    res->setStatusCode(status);
    sendPlainText(res, message);
  }
}

static void printCertificatePem(Print *out, const uint8_t *der, size_t length) {
  out->print("-----BEGIN CERTIFICATE-----\n");
  // 48 DER bytes encode to one 64-character PEM line.
  while (length) {
    const size_t count = std::min(length, size_t(48));
    uint8_t line[65];
    size_t encoded;
    mbedtls_base64_encode(line, sizeof(line), &encoded, der, count);
    line[encoded++] = '\n';
    out->write(line, encoded);
    der += count;
    length -= count;
  }
  out->print("-----END CERTIFICATE-----\n");
}

namespace {

bool matches(const char *uri, size_t pathLength, const char *path) {
  return pathLength == strlen(path) && !memcmp(uri, path, pathLength);
}

esp_err_t methodNotAllowed(Response &res, const char *allowed) {
  res.setHeader("Allow", allowed);
  return res.error(405);
}

esp_err_t serveAsset(const obshttp::Asset &asset, httpd_req_t *request, Request &req, Response &res) {
  if (request->method != HTTP_GET && request->method != HTTP_HEAD) {
    return methodNotAllowed(res, "GET, HEAD");
  }
  if (!req.complete()) return res.error(400);
  res.setHeader("Vary", "Accept-Encoding");
  if (!obshttp::acceptsGzip(req.headerView("Accept-Encoding"))) return res.error(406);

  res.setHeader("Content-Type", asset.contentType);
  res.setHeader("Content-Encoding", "gzip");
  res.setHeader("Cache-Control", asset.cacheControl);
  res.setHeader("ETag", asset.etag);
  const bool unchanged = obshttp::matchesETag(req.headerView("If-None-Match"), asset.etag);
  if (unchanged) res.setStatusCode(304);
  // IDF sends the representation length but skips the body for a null pointer.
  return res.send(unchanged || request->method == HTTP_HEAD ? nullptr : asset.data, asset.size);
}

bool canReuseHttps(httpd_req_t *request, const Request &req) {
  if (request->method != HTTP_GET || !req.complete() || httpsRequests >= maxHttpsRequests) return false;
  if (!httpd_req_get_hdr_value_len(request, "Connection")) return true;

  // Be conservative for unknown tokens, mixed lists and allocation failures.
  String connection = req.header("Connection");
  connection.trim();
  return connection.equalsIgnoreCase("keep-alive");
}

bool authenticate(httpd_req_t *request, const Request &req, Response &res, bool &reuse) {
  const bool authenticated = checkHttpPin(req.basicPassword());
  if (request->handle == secureServer) {
    ++httpsRequests;
    reuse = authenticated && canReuseHttps(request, req);
    res.setHeader("Connection", reuse ? "keep-alive" : "close");
  }
  if (!authenticated) res.setHeader("WWW-Authenticate", httpAuthChallenge().c_str());
  return authenticated;
}

esp_err_t dispatchRoute(httpd_req_t *request, size_t pathLength, Request &req, Response &res) {
  // Dynamic handlers can be expensive. Only static assets support HEAD.
  bool get = false;
  bool post = false;
  for (const Route &route : routes) {
    if (!matches(request->uri, pathLength, route.path)) continue;
    get |= route.method == HTTP_GET;
    post |= route.method == HTTP_POST;
    if (request->method != route.method) continue;

    if (const int error = req.prepare(route.body)) return res.error(error);
    route.handle(&req, &res);
    return res.finalize();
  }
  if (get && post) return methodNotAllowed(res, "GET, POST");
  if (get || post) return methodNotAllowed(res, get ? "GET" : "POST");
  if (request->method == HTTP_HEAD) return res.error(404);
  handleNotFound(&req, &res);
  return res.finalize();
}

esp_err_t dispatch(httpd_req_t *request, Request &req, bool &reuse) {
  std::lock_guard<std::mutex> lock(serverStateMutex);
  if (!nativeHttpsReady || pendingAction != CertificateAction::None || api::portalPending ||
      !pendingFirmwareDownload.url.isEmpty()) return ESP_FAIL;
  Response res(request);
  const char *uri = request->uri;
  const size_t pathLength = strcspn(uri, "?");
  res.setHeader("Server", String("OBS/") + OBSVersion);
  if (request->handle == plainServer && !wifiNetworkIsTrusted && !httpOptIn) {
    if (request->method == HTTP_HEAD) return methodNotAllowed(res, "GET");
    if (request->method == HTTP_GET && matches(uri, pathLength, "/cert")) {
      handleDownloadCert(&req, &res);
    } else if (request->method == HTTP_POST && matches(uri, pathLength, "/http")) {
      handleHttpAction(&req, &res);
    } else {
      handleHttpsRedirect(&req, &res);
    }
    return res.finalize();
  }

  // Check access before resolving a route or reading a potentially large body.
  if (!authenticate(request, req, res, reuse)) return res.error(401);
  if (const auto *asset = obshttp::findAsset(uri, pathLength)) {
    return serveAsset(*asset, request, req, res);
  }
  res.setHeader("Cache-Control", "no-store");
  return dispatchRoute(request, pathLength, req, res);
}

esp_err_t serve(httpd_req_t *request) {
  obshttp::setTimeout(request, 0); // Headers complete. Bound body reads and writes separately.
  Request req(request);
  bool reuse = false;
  const esp_err_t result = dispatch(request, req, reuse);
  // Otherwise IDF drains the entire declared body after a rejected request.
  if (result != ESP_OK || !req.complete()) return ESP_FAIL;
  obshttp::setTimeout(request, obshttp::headerTimeout);
  if (request->handle == plainServer) return ESP_OK;
  const int socket = httpd_req_to_sockfd(request);
  if (reuse) {
    // IDF waits indefinitely for readable sockets between requests. Bound
    // that wait here, after dispatch has released serverStateMutex. Leave
    // all reads (including TLS shutdown) to the native HTTPS transport.
    fd_set readable;
    FD_ZERO(&readable);
    FD_SET(socket, &readable);
    timeval idle{0, 300000};
    if (select(socket + 1, &readable, nullptr, nullptr, &idle) > 0) return ESP_OK;
  }
  return httpd_sess_trigger_close(request->handle, socket);
}

esp_err_t registerRoutes(httpd_handle_t listener) {
  for (auto method : {HTTP_GET, HTTP_POST, HTTP_PUT, HTTP_DELETE, HTTP_OPTIONS, HTTP_PATCH, HTTP_HEAD}) {
    const httpd_uri_t handler = {"/*", method, serve, nullptr};
    esp_err_t result = httpd_register_uri_handler(listener, &handler);
    if (result != ESP_OK) return result;
  }
  return ESP_OK;
}

void nativeHttpsError(const char *message) {
  mbedtls_platform_zeroize(nativeKey, sizeof(nativeKey));
  nativeCertLength = 0;
  updateDisplay(obsDisplay, "HTTPS error");
  obsDisplay->showTextOnGrid(0, 3, message);
}

} // namespace

std::mutex &configServerMutex() {
  return serverStateMutex;
}

static void stopListeners() {
  // No state lock here. A server task can still be waiting for the lock.
  if (plainServer) httpd_stop(plainServer);
  if (secureServer) httpd_ssl_stop(secureServer);
  obshttp::stopTimeouts();
  plainServer = nullptr;
  secureServer = nullptr;
  mbedtls_platform_zeroize(nativeKey, sizeof(nativeKey));
  nativeCertLength = 0;
  activeFingerprint.clear();
  showingFingerprint = false;
}

void processServerTransfer() {
  FirmwareDownload download;
  {
    std::lock_guard<std::mutex> lock(serverStateMutex);
    if (pendingFirmwareDownload.url.isEmpty() && !api::portalPending) return;
    api::portalPending = false;
    download = std::move(pendingFirmwareDownload);
    pendingFirmwareDownload = {};
    nativeHttpsReady = false;
  }
  // Stop from the Arduino loop, where no HTTP request owns this task.
  // Reclaim server memory and prevent new handshakes during the download.
  stopListeners();
  if (download.url.isEmpty()) {
    api::runPortal();
    createNativeHttpsServer();
    return;
  }
  obsDisplay->showTextOnGrid(0, 3, "Downloading...");
  log_i("Firmware download started, free heap %u, largest internal block %u",
        unsigned(ESP.getFreeHeap()), unsigned(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)));

  Firmware firmware(String("OBS/") + OBSVersion);
  String error;
  if (download.flashApp) {
    sensorManager->detachInterrupts();
    if (!firmware.downloadToFlash(download.url, updateProgress, download.unsafe)) {
      error = firmware.getLastMessage();
      if (error.isEmpty()) error = "Flash App download failed";
    }
    sensorManager->attachInterrupts();
    obsDisplay->clearProgressBar(4);
  } else if (!mkSdFlashDir() || SD.exists(stagedFirmware)) {
    error = "SD staging unavailable.";
  } else if (Firmware::getFlashAppVersion().isEmpty()) {
    error = flashAppRequired;
  } else {
    bool received = firmware.downloadToSd(download.url, stagedFirmware, download.unsafe);
    error = activateSdFirmware(received);
    if (!received && firmware.getLastMessage().length()) error = firmware.getLastMessage();
    if (error.isEmpty()) {
      obsDisplay->showTextOnGrid(0, 3, "Success...");
      delay(1000);
      ESP.restart();
    }
  }

  if (error.isEmpty()) {
    firmwareDownloadStatus = "Flash App update successful.";
  } else {
    log_e("Firmware update failed: %s", error.c_str());
    firmwareDownloadFailed = true;
    firmwareDownloadStatus = "Update failed. " + error;
  }
  createNativeHttpsServer();
}

void processCertificateAction() {
  CertificateAction action;
  {
    std::lock_guard<std::mutex> lock(serverStateMutex);
    if (recoveryOffered) {
      // A button held to enter configuration mode must not confirm recovery.
      if (button.getState() == LOW && button.read() == LOW) recoveryArmed = true;
      if (recoveryArmed && button.getState() == HIGH && button.getCurrentStateMillis() >= 6000) {
        pendingAction = CertificateAction::Replace;
        recoveryOffered = false;
      }
    }
    action = pendingAction;
    if (action == CertificateAction::None) return;
    pendingAction = CertificateAction::None;
    nativeHttpsReady = false;
  }
  stopListeners();
  obsDisplay->clear();
  obsDisplay->showTextOnGrid(0, 1, "Creating TLS key...");
  HttpsSpiffsStorage storage;
  bool success = true;
  if (action != CertificateAction::Renew) {
    success = retireHttpsIdentity(storage) == HttpsStoreResult::Ok;
    if (success && action == CertificateAction::Format) {
      SPIFFS.end();
      success = SPIFFS.format() && SPIFFS.begin(false);
    }
  }
  if (success) {
    success = generateIdentity(storage, action != CertificateAction::Renew) == HttpsStoreResult::Ok;
  }
  if (!success) {
    log_e("TLS identity change failed. Check stored generation on reboot.");
    obsDisplay->showTextOnGrid(0, 2, "TLS change failed");
    delay(4000);
  }
  ESP.restart();
}

static void createNativeHttpsServer() {
  HttpsSpiffsStorage storage;
  HttpsIdentityBuffers identity{nativeKey, sizeof(nativeKey), nativeCert, sizeof(nativeCert)};
  auto status = loadHttpsIdentity(storage, identity);
  if (status == HttpsStoreResult::Absent) {
    obsDisplay->showTextOnGrid(0, 4, "Creating TLS key...");
    const uint32_t started = millis();
    status = generateIdentity(storage, false);
    log_i("TLS provisioning took %u ms", unsigned(millis() - started));
    if (status == HttpsStoreResult::Ok) status = loadHttpsIdentity(storage, identity);
  }
  if (status != HttpsStoreResult::Ok) {
    if (status == HttpsStoreResult::MissingGeneration) {
      log_e("EC files present without obs_tls/generation");
      nativeHttpsError("TLS marker lost");
    } else {
      log_e("Could not load HTTPS identity (%d).", int(status));
      nativeHttpsError(status == HttpsStoreResult::Retired ? "TLS retired" : "TLS load failed");
    }
    if (status == HttpsStoreResult::Retired || status == HttpsStoreResult::MissingGeneration ||
        status == HttpsStoreResult::Invalid || status == HttpsStoreResult::Incomplete ||
        status == HttpsStoreResult::TooLarge) {
      touchConfigServerHttp();
      recoveryOffered = true;
      obsDisplay->showTextOnGrid(0, 4, "Hold 6s: erase TLS");
      obsDisplay->showTextOnGrid(0, 5, "keys and restart");
    }
    return;
  }
  nativeCertLength = identity.certLength;

  httpd_ssl_config_t config = HTTPD_SSL_CONFIG_DEFAULT();
  config.servercert = nativeCert;
  config.servercert_len = nativeCertLength;
  config.prvtkey_pem = nativeKey;
  config.prvtkey_len = identity.keyLength;
  config.port_secure = 443;
  config.tls_handshake_timeout_ms = 4000;
  config.user_cb = sampleTlsHeap;
  // Queue concurrent connections in the TCP backlog until this response ends.
  config.httpd.max_open_sockets = 1;
  config.httpd.lru_purge_enable = false;

  // Use the SDK HTTPS task stack size on both listeners (10 KiB).
  config.httpd.uri_match_fn = httpd_uri_match_wildcard;
  httpd_config_t plain = HTTPD_DEFAULT_CONFIG();
  plain.server_port = 80;
  plain.ctrl_port = config.httpd.ctrl_port + 1;
  plain.stack_size = config.httpd.stack_size;
  plain.uri_match_fn = config.httpd.uri_match_fn;
  plain.max_open_sockets = 2;
  plain.lru_purge_enable = true;

  preHttpsMinimum = heap_caps_get_minimum_free_size(internalHeap);
  firstTlsMinimum = SIZE_MAX;
  esp_err_t result = obshttp::startTimeouts(plain, config.httpd);
  if (result == ESP_OK) result = httpd_ssl_start(&secureServer, &config);
  if (result == ESP_OK) result = httpd_start(&plainServer, &plain);
  if (result == ESP_OK) {
    std::lock_guard<std::mutex> lock(serverStateMutex);
    result = registerRoutes(secureServer);
    if (result == ESP_OK) result = registerRoutes(plainServer);
    listenerFreeBytes = heap_caps_get_free_size(internalHeap);
    nativeHttpsReady = result == ESP_OK;
  }
  if (result != ESP_OK) {
    log_e("Native HTTPS startup failed: %s", esp_err_to_name(result));
    stopListeners();
    nativeHttpsError("Server failed");
    return;
  }
  uint8_t digest[32];
  if (mbedtls_md(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                 nativeCert, nativeCertLength, digest) == 0) {
    std::lock_guard<std::mutex> lock(serverStateMutex);
    activeFingerprint = ObsUtils::sha256ToString(digest);
    toggleCertificateDisplay();
  }
  log_i("Native HTTPS ready on port 443");
}

static void handleDownloadCert(Request *req, Response * res) {
  if (!nativeCertLength) {
    handleNotFound(req, res);
    return;
  }
  res->setHeader("Content-Type", "application/octet-stream");
  res->setHeader("Content-Disposition", "attachment; filename=\"obs.crt\"");
  printCertificatePem(res, nativeCert, nativeCertLength);
  res->finalize();
}

static void handleDelete(Request *, Response * res) {
  String html = createPage(deleteIndex);
  replaceDefault(html, "Danger: Delete", "/delete");
  replaceHtml(html, "{description}",
                       "Warning there is not safety question!");
  sendHtml(res, html);
}

static bool clearSdDirectory(const char *path, bool tracksOnly = false) {
  if (!SD.exists(path)) return !tracksOnly;
  File dir = SD.open(path);
  if (!dir || !dir.isDirectory()) return false;
  bool ok = true;
  while (auto entry = dir.openNextFile()) {
    if (entry.isDirectory()) continue;
    String name = entry.path();
    entry.close();
    if (!tracksOnly || name.endsWith("obsdata.csv")) ok &= SD.remove(name);
  }
  dir.close();
  if (!tracksOnly) ok &= SD.rmdir(path);
  return ok;
}

static bool deleteAllFromSd() {
  if (ensureSdIsAvailable().length()) return false;
  bool ok = clearSdDirectory("/", true);
  for (const char *dir : {"/trash", "/uploaded", "/sdflash"}) ok &= clearSdDirectory(dir);
  const String files[] = {"/tracknumber.txt", "/aid_ini.ubx", LAST_MODIFIED_HEADER_FILE_NAME,
                          ALP_DATA_FILE_NAME, ALP_NEW_DATA_FILE_NAME};
  for (const auto &name : files) {
    if (SD.exists(name)) ok &= SD.remove(name);
  }
  return ok;
}

template<bool jsonReply> static void handleDeleteAction(Request *req, Response *res) {
  auto selected = [&](const char *key) { return getParameter(req->fields, key) == "on"; };
  JsonDocument result;
  if (selected("flash")) {
    pendingAction = CertificateAction::Format;
    result["flash"] = "queued";
  } else {
    if (selected("flashConfig")) result["flashConfig"] = theObsConfig->removeConfig() ? "done" : "failed";
    if (selected("flashCert")) {
      pendingAction = CertificateAction::Replace;
      result["flashCert"] = "queued";
    }
  }
  if (selected("config")) {
    // An empty PIN makes checkHttpPin() generate one and persist the entire
    // configuration on the next request, defeating a memory-only reset.
    const String pin = theObsConfig->getProperty<String>(ObsConfig::PROPERTY_HTTP_PIN);
#ifdef CUSTOM_OBS_DEFAULT_CONFIG
    bool ok = theObsConfig->parseJson(CUSTOM_OBS_DEFAULT_CONFIG);
#else
    bool ok = theObsConfig->parseJson("{}");
#endif
    if (ok && !selected("flashConfig") && !selected("flash"))
      ok = theObsConfig->setProperty(0, ObsConfig::PROPERTY_HTTP_PIN, pin);
    if (ok) theObsConfig->fill(config);
    result["config"] = ok ? "done" : "failed";
  }
  if (selected("sdcard")) result["sdcard"] = deleteAllFromSd() ? "done" : "failed";
  if (jsonReply) {
    if (!result.size()) return api::fail(res, "invalid");
    if (selected("flash") || selected("flashCert")) res->setStatusCode(202);
    return api::reply(res, result);
  }
  if (req->header("Accept") == "application/json") return api::ok(res);
  sendRedirect(res, "/legacy/");
}

static void handleSettingSecurity(Request *, Response * res) {
  String html = createPage(settingsSecurityIndex);
  replaceDefault(html, "Settings Security", "/settings/security");
  replaceHtml(html, "{pin}",
      theObsConfig->getProperty<String>(ObsConfig::PROPERTY_HTTP_PIN));
  sendHtml(res, html);
}

static void handleSettingSecurityAction(Request * req, Response * res) {
  const auto &params = req->fields;
  const auto pin = getParameter(params, "pin");
  if (pin && pin.length() > 3) {
    theObsConfig->setProperty(0, ObsConfig::PROPERTY_HTTP_PIN, pin);
    theObsConfig->saveConfig();
  }
  if (getParameter(params, "renewCert") == "on") pendingAction = CertificateAction::Renew;
  if (req->header("Accept") == "application/json") return api::ok(res);
  sendRedirect(res, "/settings/security");
}

