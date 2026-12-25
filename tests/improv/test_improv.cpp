#include "obsimprov.h"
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

int main() {
  Stream serial;
  std::string url;
  int attempts = 0;
  ObsImprov server([&](const std::string &ssid, const std::string &password) {
    ++attempts;
    return ssid == "B" && password == "correct";
  }, [&] { return url; }, &serial);
  auto check = [&](const Bytes &request, std::vector<Bytes> expected) {
    serial.frames.clear();
    for (size_t i = 0; i + 1 < request.size(); ++i) server.handle(request[i]);
    if (!expected.empty()) expected.insert(expected.begin(), frame(2, {0}));
    assert(serial.frames == expected);
  };
  for (const auto *variant : {"OBS Classic", "OBS Pro v2.1", "OBS Pro v2.2/v2.3"}) {
    server.setDeviceInfo("OpenBikeSensor", "version", variant, "device");
    check(rpc(3, 3, {}), {rpc(4, 3, {"OpenBikeSensor", "version", variant, "device"})});
  }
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
}
