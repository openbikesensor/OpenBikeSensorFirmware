#ifndef OBS_HTTP_FORMS_H
#define OBS_HTTP_FORMS_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace obshttp {

// A source returns zero at the declared end of the body and -1 on failure.
// The sink must stage data until readUpload confirms the closing boundary.
using Source = std::function<int(uint8_t *, size_t)>;
using Sink = std::function<bool(const uint8_t *, size_t)>;
bool readUpload(const std::string &contentType, const Source &source, const Sink &sink);
bool decodeFormComponent(std::string &value);

} // namespace obshttp
#endif
