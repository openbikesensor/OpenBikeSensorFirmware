#include "configSerial.h"
#include <cassert>
#include <numeric>

using Bytes = std::vector<uint8_t>;

static Bytes frame(uint8_t type, const Bytes &payload) {
  Bytes bytes{'I','M','P','R','O','V',1,type,uint8_t(payload.size())};
  bytes.insert(bytes.end(), payload.begin(), payload.end());
  bytes.push_back(std::accumulate(bytes.begin(), bytes.end(), 0));
  bytes.push_back('\n');
  return bytes;
}

static Bytes rpc(uint8_t type, uint8_t command, const std::vector<std::string> &fields) {
  Bytes payload{command, 0};
  for (const auto &field : fields) {
    payload.push_back(field.size());
    payload.insert(payload.end(), field.begin(), field.end());
  }
  payload[1] = payload.size() - 2;
  return frame(type, payload);
}

static Bytes nameRequest(uint8_t command, const std::string &name) {
  Bytes payload{command, uint8_t(name.size())};
  payload.insert(payload.end(), name.begin(), name.end());
  return frame(3, payload);
}

int main() {
  Stream serial;
  std::string url;
  std::string hostname = "obs";
  int attempts = 0;
  ObsImprov server([&](const std::string &ssid, const std::string &password) {
    ++attempts;
    return ssid == "B" && password == "correct";
  }, [&] { return url; }, [&](const std::string &name) {
    if (name == "fail") return std::string();
    if (!name.empty()) hostname = name;
    return hostname;
  }, &serial);
  auto check = [&](const Bytes &request, std::vector<Bytes> expected) {
    serial.frames.clear();
    for (size_t i = 0; i + 1 < request.size(); ++i) server.handle(request[i]);
    if (!expected.empty()) expected.insert(expected.begin(), frame(2, {0}));
    assert(serial.frames == expected);
  };
  // Four field prefixes and two RPC bytes leave 249 bytes for device info.
  const std::string version(246, 'v');
  server.setDeviceInfo("a", version, "b", "c");
  check(rpc(3, 3, {}), {rpc(4, 3, {"a", version, "b", "c"})});
  server.setDeviceInfo("a", version, "b", "cd");
  check(rpc(3, 3, {}), {frame(2, {255})});
  server.setDeviceInfo(std::string(256, 'x'), "", "", "");
  check(rpc(3, 3, {}), {frame(2, {255})});
  for (const auto *variant : {"OBS Classic", "OBS Pro v2.1", "OBS Pro v2.2/v2.3"}) {
    server.setDeviceInfo("OpenBikeSensor", "version", variant, "device");
    check(rpc(3, 3, {}), {rpc(4, 3, {"OpenBikeSensor", "version", variant, "device"})});
  }
  check(rpc(3, 6, {}), {rpc(4, 6, {"device"})});
  check(nameRequest(6, "rename"), {frame(2, {1})});
  check(rpc(3, 6, {}), {rpc(4, 6, {"device"})});
  check(rpc(3, 5, {}), {rpc(4, 5, {"obs"})});
  for (auto bad : {"-obs", "obs-", "obs.local", "a_b", "a b", "ä"}) {
    check(nameRequest(5, bad), {frame(2, {5})});
  }
  check(nameRequest(5, std::string("abc\0d", 5)), {frame(2, {5})});
  check(nameRequest(5, std::string(32, 'a')), {frame(2, {5})});
  check(nameRequest(5, "fail"), {frame(2, {255})});
  check(rpc(3, 5, {}), {rpc(4, 5, {"obs"})});
  const std::string longest(31, 'a');
  check(nameRequest(5, longest), {rpc(4, 5, {longest})});
  server.setStarting(true);
  check(nameRequest(5, "OBS-23"), {});
  assert(hostname == longest);
  server.setStarting(false);
  server.handle();
  assert((serial.frames == std::vector<Bytes>{frame(2, {0}), rpc(4, 5, {"OBS-23"})}));
  check(rpc(3, 5, {}), {rpc(4, 5, {"OBS-23"})});
  check(rpc(3, 7, {}), {rpc(4, 7, {"2"})});
  check(rpc(3, 2, {}), {frame(1, {2})});
  url = "https://192.168.1.42/";
  for (int i = 0; i < 10; ++i) {
    check(rpc(3, 2, {}), {frame(1, {4}), rpc(4, 2, {url})});
    check(rpc(3, 7, {}), {rpc(4, 7, {"3", url})});
  }
  url.clear();
  check(rpc(3, 7, {}), {rpc(4, 7, {"2"})});
  url = "https://192.168.1.43/";
  check(rpc(3, 7, {}), {rpc(4, 7, {"3", url})});
  check(rpc(3, 99, {}), {frame(2, {2})});
  check(frame(3, {1, 2, 255, 0}), {frame(2, {1})});
  check(frame(3, {1, 2, 0, 255}), {frame(2, {1})});
  assert(attempts == 0);
  server.setStarting(true);
  check(rpc(3, 2, {}), {frame(1, {2})});
  check(rpc(3, 7, {}), {rpc(4, 7, {"2"})});
  check(rpc(3, 1, {"B", "wrong"}), {});
  assert(attempts == 0);
  server.setStarting(false);
  server.handle();
  assert((serial.frames == std::vector<Bytes>{frame(2, {0}), frame(1, {3}), frame(2, {3})}));
  check(rpc(3, 1, {"B", "correct"}), {frame(1, {3}), frame(1, {4}), rpc(4, 1, {url})});
  assert(attempts == 2);

  ConfigSerial usb;
  server.setStarting(true);
  serial.frames.clear();
  serial.feed("OBS CAPA");
  assert(!usb.poll(serial, server, false));
  serial.feed("BILITIES\r\nOBS SELFTEST\nOBS SELF");
  serial.failNextRead = true;
  assert(!usb.poll(serial, server, false));
  assert(serial.frames.empty());
  assert(!usb.poll(serial, server, false));
  assert(serial.frames.size() == 1);
  assert(std::string(serial.frames[0].begin(), serial.frames[0].end()) ==
         "OBS CAPABILITIES {\"selftest\":1,\"ready\":false}\n");
  serial.frames.clear();
  serial.feed("TEST\r\n");
  serial.feed(rpc(3, 1, {"B", "correct"}));
  serial.feed(rpc(3, 3, {}));
  assert(!usb.poll(serial, server, false));
  assert(attempts == 2);
  assert((serial.frames == std::vector<Bytes>{frame(2, {0}),
      rpc(4, 3, {"OpenBikeSensor", "version", "OBS Pro v2.2/v2.3", "device"})}));
  serial.frames.clear();
  serial.feed("OBS CAPABILITIES\n");
  assert(usb.poll(serial, server, true));
  assert(!usb.poll(serial, server, true));
  assert(serial.frames.size() == 1);
  assert(std::string(serial.frames[0].begin(), serial.frames[0].end()) ==
         "OBS CAPABILITIES {\"selftest\":1,\"ready\":true}\n");
  assert(attempts == 2);
  server.setStarting(false);
  assert(!usb.poll(serial, server, true));
  assert(attempts == 3);

  // Even fragmented binary input containing complete commands is opaque.
  serial.frames.clear();
  for (auto c : rpc(3, 1, {"\nOBS SELFTEST\n", "\nOBS CAPABILITIES\n"})) {
    serial.input.push_back(c);
    assert(!usb.poll(serial, server, true));
  }
  assert((serial.frames == std::vector<Bytes>{frame(2, {0}), frame(1, {3}), frame(2, {3})}));
  serial.frames.clear();
  serial.feed("OBS CAPABILITIES extra\nOBS SELFTEST extra\nOBS SELFTEST\r\r\n");
  assert(!usb.poll(serial, server, true));
  assert(serial.frames.empty());
  serial.feed("OBS SELFTEST\n");
  assert(usb.poll(serial, server, true));
}
