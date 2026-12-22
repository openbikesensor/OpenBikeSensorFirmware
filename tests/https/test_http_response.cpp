#include "httpResponseBody.h"

#include <cassert>
#include <string>
#include <vector>

using obshttp::ResponseBody;

struct httpd_req_t {
  std::vector<std::string> writes;
  unsigned timeout = 0;
  bool fixed = false;
  bool fail = false;
};

void obshttp::setTimeout(httpd_req_t *req, unsigned seconds) {
  req->timeout = seconds;
}

esp_err_t httpd_resp_send(httpd_req_t *req, const char *data, ssize_t count) {
  assert(req->timeout == obshttp::transferTimeout);
  assert(req->writes.empty());
  req->fixed = true;
  req->writes.emplace_back(data, count);
  return req->fail ? ESP_FAIL : ESP_OK;
}

esp_err_t httpd_resp_send_chunk(httpd_req_t *req, const char *data, ssize_t count) {
  assert(req->timeout == obshttp::transferTimeout);
  assert(!req->fixed);
  assert((data == nullptr) == (count == 0));
  req->writes.emplace_back(data ? data : "", count);
  return req->fail ? ESP_FAIL : ESP_OK;
}

static void write(ResponseBody &body, const std::string &value) {
  assert(body.write(reinterpret_cast<const uint8_t *>(value.data()), value.size()) == value.size());
}

int main() {
  const std::string block(512, 'x');
  const std::string binary("a\0b", 3);
  {
    httpd_req_t req;
    ResponseBody body(&req);
    assert(body.finalize() == ESP_OK);
    assert(body.finalize() == ESP_OK);
    assert(req.fixed && req.writes == std::vector<std::string>{""});
  }
  {
    httpd_req_t req;
    ResponseBody body(&req);
    assert(body.send(binary.data(), binary.size()) == ESP_OK);
    assert(body.write('x') == 0);
    assert(body.finalize() == ESP_OK);
    assert(req.fixed && req.writes == std::vector<std::string>{binary});
  }
  {
    httpd_req_t req;
    ResponseBody body(&req);
    write(body, binary);
    assert(body.write('!') == 1);
    assert(body.send("late", 4) == ESP_ERR_INVALID_STATE);
    assert(req.writes.empty());
    assert(body.finalize() == ESP_OK);
    assert(req.fixed && req.writes == std::vector<std::string>{binary + "!"});
  }
  {
    httpd_req_t req;
    ResponseBody body(&req);
    write(body, block);
    write(body, "a");
    write(body, "b");
    assert(req.writes.size() == 1);
    write(body, block);
    write(body, binary);
    assert(body.finalize() == ESP_OK);
    assert(body.finalize() == ESP_OK);
    assert((req.writes == std::vector<std::string>{block, "ab", block, binary, ""}));
  }
  {
    httpd_req_t req;
    ResponseBody body(&req);
    write(body, block.substr(1));
    write(body, "x");
    write(body, "y");
    body.flush();
    body.flush();
    assert((req.writes == std::vector<std::string>{block, "y"}));
    write(body, "z");
    body.unbuffered();
    write(body, binary);
    assert(req.writes.back() == binary);
    assert(body.finalize() == ESP_OK);
    assert((req.writes == std::vector<std::string>{block, "y", "z", binary, ""}));
  }
  {
    httpd_req_t req;
    ResponseBody body(&req);
    write(body, "prefix");
    req.fail = true;
    assert(body.write(reinterpret_cast<const uint8_t *>(block.data()), block.size()) == 0);
    assert(body.getWriteError());
    assert(!req.timeout);
    assert(body.write('x') == 0);
    assert(body.finalize() == ESP_FAIL);
    assert(req.writes == std::vector<std::string>{"prefix"});
  }
  {
    httpd_req_t req;
    ResponseBody body(&req);
    write(body, "pending");
    req.fail = true;
    assert(body.finalize() == ESP_FAIL);
    assert(body.finalize() == ESP_FAIL);
    assert(!req.timeout);
    assert(req.fixed && req.writes.size() == 1);
  }
}
