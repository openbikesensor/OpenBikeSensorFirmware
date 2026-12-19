#include "httpForms.h"

#include <cstring>
#include <strings.h>

namespace obshttp {
namespace {
constexpr size_t maxBoundaryLength = 70;
constexpr size_t maxHeaderLineLength = 1024;
constexpr size_t maxPartHeaderBytes = 2048;

int hex(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

// Parse quoted form-data parameters without treating a filename as a field name.
std::string parameter(const std::string &header, const char *name) {
  size_t pos = header.find(';');
  while (pos != std::string::npos) {
    pos = header.find_first_not_of(" \t", pos + 1);
    if (pos == std::string::npos) return {};
    size_t eq = header.find('=', pos);
    if (eq == std::string::npos) return {};
    size_t start = eq + 1;
    bool quoted = start < header.size() && header[start] == '"';
    if (quoted) ++start;
    size_t end = header.find(quoted ? '"' : ';', start);
    if (quoted && end == std::string::npos) return {};
    if (eq - pos == strlen(name) && !strncasecmp(header.data() + pos, name, eq - pos)) {
      return header.substr(start, end - start);
    }
    pos = quoted ? header.find(';', end + 1) : end;
  }
  return {};
}

class Multipart {
public:
  explicit Multipart(const Source &source) : source(source) {}

  bool read(const std::string &boundary, const Sink &sink) {
    const std::string delimiter = "\r\n--" + boundary;
    std::string line;
    if (!readLine(line) || line != "--" + boundary) return false;
    bool receivedUpload = false;
    for (;;) {
      bool isUpload = false;
      if (!readPartHeaders(line, isUpload) || (isUpload && receivedUpload)) return false;
      if (!readPartBody(delimiter, isUpload ? &sink : nullptr)) return false;
      receivedUpload |= isUpload;
      if (buffer[begin] == '-') {
        begin += 2;
        // Browsers may omit the last CRLF.
        if (begin == end && !fill()) return receivedUpload && eof;
        return receivedUpload && readLine(line) && line.empty() && begin == end && !fill() && eof;
      }
      begin += 2; // CRLF before the next part
    }
  }

private:
  const Source &source;
  uint8_t buffer[1024];
  size_t begin = 0;
  size_t end = 0;
  bool eof = false;

  bool fill() {
    if (begin) {
      memmove(buffer, buffer + begin, end - begin);
      end -= begin;
      begin = 0;
    }
    if (end == sizeof(buffer)) return false;
    int count = source(buffer + end, sizeof(buffer) - end);
    eof = count == 0;
    if (count <= 0 || size_t(count) > sizeof(buffer) - end) return false;
    end += count;
    return true;
  }

  bool readLine(std::string &line) {
    line.clear();
    while (line.size() <= maxHeaderLineLength) {
      if (begin == end && !fill()) return false;
      char c = buffer[begin++];
      if (c == '\r') {
        if (begin == end && !fill()) return false;
        const char next = buffer[begin++];
        return next == '\n';
      }
      if (c == '\n' || c == 0) return false;
      line += c;
    }
    return false;
  }

  bool readPartHeaders(std::string &line, bool &isUpload) {
    size_t headerBytes = 0;
    while (readLine(line)) {
      if (line.empty()) return true;
      headerBytes += line.size() + 2;
      if (headerBytes > maxPartHeaderBytes) return false;
      if (!strncasecmp(line.c_str(), "Content-Disposition:", 20)) {
        isUpload = parameter(line, "name") == "upload";
      }
    }
    return false;
  }

  bool readPartBody(const std::string &delimiter, const Sink *sink) {
    const size_t needed = delimiter.size() + 2;
    for (;;) {
      // Keep any possible split delimiter, including its two-byte suffix.
      while (end - begin < needed) {
        if (!fill()) return false;
      }
      size_t pos = begin;
      for (; pos + needed <= end; ++pos) {
        if (buffer[pos] != '\r' || memcmp(buffer + pos, delimiter.data(), delimiter.size())) continue;
        const uint8_t *suffix = buffer + pos + delimiter.size();
        if (!memcmp(suffix, "--", 2) || !memcmp(suffix, "\r\n", 2)) break;
      }
      if (sink && pos > begin && !(*sink)(buffer + begin, pos - begin)) return false;
      begin = pos;
      if (pos + needed <= end) {
        begin += delimiter.size();
        return true;
      }
    }
  }
};
} // namespace

bool readUpload(const std::string &contentType, const Source &source, const Sink &sink) {
  if (strncasecmp(contentType.c_str(), "multipart/form-data;", 20)) return false;
  const std::string boundary = parameter(contentType, "boundary");
  if (boundary.empty() || boundary.size() > maxBoundaryLength ||
      boundary.find_first_of("\r\n") != std::string::npos) {
    return false;
  }
  return Multipart(source).read(boundary, sink);
}

bool decodeFormComponent(std::string &value) {
  size_t out = 0;
  for (size_t pos = 0; pos < value.size(); ++pos) {
    char c = value[pos];
    if (c == '%') {
      if (pos + 2 >= value.size()) return false;
      int high = hex(value[++pos]);
      int low = hex(value[++pos]);
      if (high < 0 || low < 0) return false;
      c = char(high * 16 + low);
    } else if (c == '+') {
      c = ' ';
    }
    if (!c) return false;
    value[out++] = c;
  }
  value.resize(out);
  return true;
}
} // namespace obshttp
