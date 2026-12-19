#ifndef OPENBIKESENSORFIRMWARE_HTTPS_VALIDITY_H
#define OPENBIKESENSORFIRMWARE_HTTPS_VALIDITY_H

// UTC calendar fields, independent of the SDK's time_t width.
struct HttpsUtc {
  int year, month, day, hour, minute, second;
};

struct HttpsValidity {
  char notBefore[15];
  char notAfter[15];
};

// Pass nullptr only when the device clock is unset. A malformed date fails
// issuance instead of silently selecting the longer offline window.
bool makeHttpsValidity(const HttpsUtc *now, int buildYear, HttpsValidity &output);

enum class HttpsValidityStatus { Invalid, UnknownTime, NotYetValid, Valid, RenewSoon, Expired };

// Advisory only. Re-evaluate the stored P-256 leaf after clock corrections.
HttpsValidityStatus checkHttpsValidity(const HttpsUtc *now, HttpsUtc start, HttpsUtc end);

#endif
