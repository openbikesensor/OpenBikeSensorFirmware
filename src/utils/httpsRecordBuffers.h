#ifndef OBS_HTTPS_RECORD_BUFFERS_H
#define OBS_HTTPS_RECORD_BUFFERS_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Call only while both listeners and outbound TLS clients are stopped.
bool reserveHttpsRecordBuffers(void);
void releaseHttpsRecordBuffers(void);

#ifdef __cplusplus
}
#endif

#endif
