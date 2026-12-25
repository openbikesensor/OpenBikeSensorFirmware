#include "config.h"
#include "SPIFFS.h"
#include <cassert>

int main() {
  ObsConfig config;
  config.loadConfig();
  assert(config.saveVerifiedWifi("B", "first"));
  assert(config.saveVerifiedWifi("B", "first"));
  assert(SPIFFS.writes == 1);
  assert(config.loadConfig());
  assert(config.getWifiConfig(0).ssid == "B");
  assert(!config.getWifiConfig(0).trusted);

  assert(config.parseJson(R"({"obs":[{"wifiSsid":"A","wifiPassword":"old"}]})"));
  assert(config.saveVerifiedWifi("B", "second"));
  assert(config.loadConfig());
  assert(config.getNumberOfWifiConfigs() == 2);
  assert(config.getWifiConfig(0).ssid == "A");
  assert(config.getWifiConfig(0).password == "old");
  assert(config.getWifiConfig(1).ssid == "B");
  auto b = config.getWifiConfig(1);
  b.trusted = true;
  assert(config.setWifiConfig(1, b));
  assert(config.saveVerifiedWifi("B", "third"));
  assert(config.loadConfig());
  assert(config.getNumberOfWifiConfigs() == 2);
  assert(config.getWifiConfig(1).trusted);
  assert(config.getWifiConfig(1).password == "third");

  SPIFFS.full = true;
  const auto saved = SPIFFS.files;
  assert(!config.saveVerifiedWifi("C", "failed"));
  assert(SPIFFS.files == saved);
  assert(config.getNumberOfWifiConfigs() == 2);
  SPIFFS.full = false;

  for (auto path : {"/cfg.obs", "/cfg.tmp"}) {
    SPIFFS.failRename = path;
    assert(!config.saveVerifiedWifi("B", "failed"));
    assert(config.getWifiConfig(1).password == "third");
    assert(config.loadConfig());
    assert(config.getWifiConfig(1).password == "third");
  }
  // Simulate a boot where only the backup was readable.
  SPIFFS.files["/cfg.obs"] = "{";
  assert(config.loadConfig());
  assert(!config.saveVerifiedWifi("B", "failed"));
  assert(config.loadConfig());
  assert(config.getWifiConfig(1).password == "third");
  SPIFFS.failRename.clear();
  assert(config.saveVerifiedWifi("B", "retry"));
  assert(config.loadConfig());
  assert(config.getWifiConfig(1).password == "retry");

  // A missing JsonVariant serialized as String would also spell "null".
  assert(config.saveWifiHostname("null"));
  assert(config.loadConfig());
  assert(config.getProperty<const char *>(ObsConfig::PROPERTY_WIFI_HOSTNAME));
  const auto writes = SPIFFS.writes;
  assert(config.saveWifiHostname("obs-42"));
  assert(config.saveWifiHostname("obs-42"));
  assert(SPIFFS.writes == writes + 1);
  assert(config.loadConfig());
  assert(config.getProperty<String>(ObsConfig::PROPERTY_WIFI_HOSTNAME) == "obs-42");
  SPIFFS.full = true;
  assert(!config.saveWifiHostname("failed"));
  assert(config.getProperty<String>(ObsConfig::PROPERTY_WIFI_HOSTNAME) == "obs-42");
  assert(config.loadConfig());
  assert(config.getProperty<String>(ObsConfig::PROPERTY_WIFI_HOSTNAME) == "obs-42");
  assert(config.getWifiConfig(1).password == "retry");
}
